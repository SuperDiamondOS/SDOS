#include "http.h"
static int copy_string(char* out,u32 cap,const char* in){u32 n=(u32)rs_len(in);if(n>=cap)return -1;rs_copy(out,in,n+1);return 0;}
static char* find_char(char* s,char c){while(*s&&*s!=c)s++;return *s?s:0;}
static char* line_end(char* s){while(*s){if(s[0]=='\r'&&s[1]=='\n')return s;s++;}return 0;}
static int header_value(struct RsRequest* r,u32 bit,char* dst,u32 cap,const char* value){
    if(r->seen&bit)return -1;r->seen|=bit;return copy_string(dst,cap,value);
}
static int parse_headers(char* raw,struct RsRequest* r){
    char* end=line_end(raw);if(!end)return -1;*end=0;char* next=end+2;
    char* space=find_char(raw,' ');if(!space)return -1;*space++=0;
    char* version=find_char(space,' ');if(!version)return -1;*version++=0;
    if(!rs_equal(version,"HTTP/1.1")||space[0]!='/'||copy_string(r->method,sizeof(r->method),raw)||copy_string(r->path,sizeof(r->path),space))return -1;
    while(*next){
        end=line_end(next);if(!end)return -1;*end=0;
        if(!*next)break;
        char* colon=find_char(next,':');if(!colon||colon==next)return -1;*colon++=0;
        for(char* p=next;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'))return -1;
        while(*colon==' '||*colon=='\t')colon++;
        char* tail=colon+rs_len(colon);while(tail>colon&&(tail[-1]==' '||tail[-1]=='\t'))*--tail=0;
        for(char* p=colon;*p;p++)if(((u8)*p<32&&*p!='\t')||(u8)*p==127)return -1;
        int rc=0;
        if(rs_fold(next,"Host"))rc=header_value(r,1,r->host,sizeof(r->host),colon);
        else if(rs_fold(next,"Origin"))rc=header_value(r,2,r->origin,sizeof(r->origin),colon);
        else if(rs_fold(next,"Cookie"))rc=header_value(r,4,r->cookie,sizeof(r->cookie),colon);
        else if(rs_fold(next,"Content-Type"))rc=header_value(r,8,r->type,sizeof(r->type),colon);
        else if(rs_fold(next,"Sec-Fetch-Site"))rc=header_value(r,16,r->site,sizeof(r->site),colon);
        else if(rs_fold(next,"Referer"))rc=header_value(r,64,r->referer,sizeof(r->referer),colon);
        else if(rs_fold(next,"Content-Length")){
            if(r->seen&32||!*colon)return -1;r->seen|=32;
            for(char* p=colon;*p;p++){if(*p<'0'||*p>'9'||r->length>2048)return -1;r->length=r->length*10+(u32)(*p-'0');}
            if(r->length>2048)return -1;
        }else if(rs_fold(next,"Transfer-Encoding")||rs_fold(next,"Expect"))return -1;
        if(rc)return -1;next=end+2;
    }
    return 0;
}
static int hex(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
static int decode(char* out,u32 cap,const char* s,u32 n){
    u32 used=0;
    for(u32 i=0;i<n;i++){
        u8 c=(u8)s[i];if(c=='+')c=' ';
        else if(c=='%'){if(i+2>=n||hex(s[i+1])<0||hex(s[i+2])<0)return -1;c=(u8)(hex(s[i+1])*16+hex(s[i+2]));i+=2;}
        if(c<32||c>126||used+1>=cap)return -1;out[used++]=(char)c;
    }
    out[used]=0;return 0;
}
int rs_form_field(const char* key){
    static const char* names[]={"password","csrf","mode","wifi_password","confirm","ack_open","ssid","setup_secret","admin_confirm","router_mode","address","channel","wifi_enabled","reset","mac","action","label","port1","port2","port3","port4","port5","port6","port7","port8","username","step","revision","uplink","quota_scope","quota_period","interval","anchor","limit_up","limit_down","limit_total","rate_up","rate_down","priority","hidden_ssid","guest_mode","device_id"};
    for(int i=0;i<F_COUNT;i++)if(rs_equal(key,names[i]))return i;
    return -1;
}
int rs_form_parse(struct RsForm* f,const char* body,u32 size){
    u32 i=0;while(i<size){
        u32 begin=i;while(i<size&&body[i]!='='&&body[i]!='&')i++;
        if(i==size||body[i]!='=')return -1;
        char key[32];if(decode(key,sizeof(key),body+begin,i-begin))return -1;
        begin=++i;while(i<size&&body[i]!='&')i++;
        int field=rs_form_field(key);
        if(field<0)return -1;u64 bit=1ULL<<field;
        if((f->seen&bit)||decode(f->value[field],128,body+begin,i-begin))return -1;
        f->seen|=bit;if(i<size&&++i==size)return -1;
    }
    return 0;
}
int rs_cookie(char out[65],const char* cookie,const char* name){
    int found=0;*out=0;u32 prefix=(u32)rs_len(name);
    while(*cookie){
        while(*cookie==' '||*cookie=='\t')cookie++;const char* end=cookie;while(*end&&*end!=';')end++;
        const char* tail=end;while(tail>cookie&&(tail[-1]==' '||tail[-1]=='\t'))tail--;
        if((usize)(tail-cookie)>=prefix+1&&rs_constant(cookie,name,prefix)&&cookie[prefix]=='='){
            if(found||(usize)(tail-cookie)!=prefix+65)return -1;
            for(u32 i=prefix+1;i<prefix+65;i++)if(hex(cookie[i])<0)return -1;
            rs_copy(out,cookie+prefix+1,64);out[64]=0;found=1;
        }
        cookie=*end?end+1:end;
    }
    return 0;
}
void rs_reply(struct RsClient* c,int code,const char* type,const char* body,const char* extra){
    struct RsText t={c->response,0,sizeof(c->response),0};
    rs_text(&t,"HTTP/1.1 ");rs_number(&t,(u32)code);
    rs_text(&t,code==200?" OK":code==303?" See Other":code==400?" Bad Request":code==401?" Unauthorized":code==403?" Forbidden":code==404?" Not Found":code==405?" Method Not Allowed":code==409?" Conflict":code==413?" Content Too Large":code==429?" Too Many Requests":code==431?" Request Header Fields Too Large":" Service Unavailable");
    rs_text(&t,"\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: same-origin\r\nX-Frame-Options: DENY\r\nContent-Security-Policy: default-src 'none'; script-src 'self'; connect-src 'self'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'\r\nContent-Type: ");
    rs_text(&t,type);rs_text(&t,"\r\nContent-Length: ");rs_number(&t,(u32)rs_len(body));rs_text(&t,"\r\n");
    if(extra)rs_text(&t,extra);rs_text(&t,"\r\n");rs_text(&t,body);
    if(t.error){const char* fallback="HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";rs_zero(c->response,sizeof(c->response));rs_copy(c->response,fallback,rs_len(fallback)+1);t.length=(u32)rs_len(fallback);}
    c->response_length=t.length;c->response_offset=0;c->answered=1;
    rs_zero(c->request,sizeof(c->request));
}
void rs_http(struct RsApp* a,struct RsClient* c){
    if(c->answered||c->auth_wait)return;
    u32 end=0;
    for(u32 i=0;i+3<c->rx_length;i++)if(c->request[i]=='\r'&&c->request[i+1]=='\n'&&c->request[i+2]=='\r'&&c->request[i+3]=='\n'){end=i+4;break;}
    if(!end){if(c->rx_length>=2048)rs_reply(c,431,"text/plain","Headers too large.\n",0);return;}
    if(end>2048){rs_reply(c,431,"text/plain","Headers too large.\n",0);return;}
    for(u32 i=0;i<end;i++)if(!c->request[i]){rs_reply(c,400,"text/plain","Invalid header byte.\n",0);return;}
    char raw[2049];rs_copy(raw,c->request,end);raw[end]=0;
    struct RsRequest r;rs_zero(&r,sizeof(r));
    if(parse_headers(raw,&r)){rs_reply(c,400,"text/plain","Invalid HTTP headers or framing.\n",0);}
    else if(c->rx_length>=end+r.length)rs_dispatch(a,c,&r,c->request+end);
    rs_zero(&r,sizeof(r));rs_zero(raw,sizeof(raw));
}
