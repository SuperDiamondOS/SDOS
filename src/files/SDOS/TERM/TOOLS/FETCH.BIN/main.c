/* FETCH: download a file of any size over plain HTTP and save it.
   Usage: FETCH http://host[:port]/path OUTPUT
   Unlike CURL (8 KiB responses) the body is held in one heap allocation
   sized from Content-Length, so it suits drivers, kernels and images.
   The response must be HTTP 200 with a Content-Length header. */
#include "user_api.h"
#include "../../../LIBS/NET/TCP.LIB/transport.h"

static const struct KernelApi* api;
static void print_u(usize v){char t[24];int n=0;do{t[n++]=(char)('0'+v%10);v/=10;}while(v);char o[25];int i=0;while(n)o[i++]=t[--n];o[i]=0;api->print(o);}
static int prefix(const char* s,const char* p){while(*p){char a=*s++,b=*p++;if(a>='A'&&a<='Z')a+=32;if(a!=b)return 0;}return 1;}
static u32 handle;
static int tcp(u32 op,void* data,usize length,usize* done,u32 timeout){
    struct NetTransportRequest r={NET_TRANSPORT_VERSION,handle,0,0,{0},data,length,0,timeout};
    int rc=api->net_transport(op,&r,sizeof(r));if(done)*done=r.transferred;return rc;
}
void app_main(const struct KernelApi* a) {
    api=a;
    const char* p=api->get_command_line();if(!p)p="";
    while(*p==' ')p++;
    static char url[512],out[256],host[128],path[384];
    usize n=0;while(*p&&*p!=' '&&n+1<sizeof(url))url[n++]=*p++;url[n]=0;
    while(*p==' ')p++;
    n=0;while(*p&&*p!=' '&&n+1<sizeof(out))out[n++]=*p++;out[n]=0;
    if(!prefix(url,"http://")||!out[0]){api->print("Usage: FETCH http://host[:port]/path OUTPUT\n");return;}
    const char* h=url+7;u32 port=80;n=0;
    int six=*h=='[';                        /* [IPv6 address] */
    while(*h&&*h!='/'&&(six||*h!=':')&&n+1<sizeof(host)){if(*h==']')six=0;host[n++]=*h++;}
    host[n]=0;
    if(*h==':'){port=0;h++;while(*h>='0'&&*h<='9')port=port*10+(u32)(*h++-'0');}
    n=0;if(*h!='/')path[n++]='/';while(*h&&n+1<sizeof(path))path[n++]=*h++;path[n]=0;
    if(!host[0]||!port||port>65535||!api->net_transport){api->print("FETCH: bad URL or no network API\n");return;}
    struct NetTransportRequest o={NET_TRANSPORT_VERSION,0,host,(u16)port,{0},0,0,0,10000};
    int rc=api->net_transport(NET_TCP_OPEN,&o,sizeof(o));
    if(rc){api->print("FETCH: connect failed ");print_u((usize)-rc);api->print("\n");return;}
    handle=o.handle;
    static char request[640];n=0;
    const char* parts[]={"GET ",path," HTTP/1.0\r\nHost: ",host,"\r\nConnection: close\r\n\r\n"};
    for(int i=0;i<5;i++)for(const char* s=parts[i];*s&&n+1<sizeof(request);)request[n++]=*s++;
    if(tcp(NET_TCP_SEND,request,n,0,10000)){api->print("FETCH: send failed\n");goto close;}
    /* Headers (up to 4 KiB), possibly with the start of the body. */
    static char head[4096];usize used=0,end=0;
    while(!end){
        usize got=0;if(used>=sizeof(head)){api->print("FETCH: headers too long\n");goto close;}
        rc=tcp(NET_TCP_RECV,head+used,sizeof(head)-used,&got,15000);
        if(rc){api->print("FETCH: no response\n");goto close;}
        used+=got;
        for(usize i=3;i<used;i++)if(head[i-3]=='\r'&&head[i-2]=='\n'&&head[i-1]=='\r'&&head[i]=='\n'){end=i+1;break;}
    }
    if(!(prefix(head,"http/1.0 200")||prefix(head,"http/1.1 200"))){api->print("FETCH: server did not answer 200\n");goto close;}
    usize length=0;int have=0;
    for(usize i=0;i<end;i++)if((i==0||head[i-1]=='\n')&&prefix(head+i,"content-length:")){
        const char* q=head+i+15;while(*q==' ')q++;while(*q>='0'&&*q<='9'){length=length*10+(usize)(*q-'0');q++;have=1;}}
    if(!have){api->print("FETCH: no Content-Length\n");goto close;}
    u8* body=api->mem_alloc(length?length:1);
    if(!body){api->print("FETCH: out of memory\n");goto close;}
    usize filled=used-end;if(filled>length)filled=length;
    for(usize i=0;i<filled;i++)body[i]=(u8)head[end+i];
    usize shown=0;
    while(filled<length){
        usize got=0;rc=tcp(NET_TCP_RECV,body+filled,length-filled,&got,15000);
        if(rc==1||rc<0||(rc==2&&!got)){api->print("FETCH: connection ended early\n");api->mem_free(body);goto close;}
        filled+=got;
        if(filled-shown>=262144){shown=filled;print_u(filled/1024);api->print(" KiB...\n");}
    }
    if(api->fs_write_file(out,body,length)){api->print("FETCH: cannot write ");api->print(out);api->print("\n");}
    else{api->print("FETCH: saved ");print_u(length);api->print(" bytes to ");api->print(out);api->print("\n");}
    api->mem_free(body);
close:
    tcp(NET_TCP_CLOSE,0,0,0,0);
}
