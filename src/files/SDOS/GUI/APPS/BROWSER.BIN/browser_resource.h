#ifndef SDOS_BROWSER_RESOURCE_H
#define SDOS_BROWSER_RESOURCE_H
#include "http_client.h"

#define BROWSER_SCRIPT_RESOURCE_LIMIT (16U*1024U*1024U)
#define BROWSER_SCRIPT_HEADERS_MAX 2048U
#define BROWSER_SCRIPT_BODY_LIMIT (1024U*1024U)
#define BROWSER_SCRIPT_QUEUED_BODY_LIMIT (8U*1024U*1024U)
#define BROWSER_SCRIPT_REQUEST_COUNT 128U

static int resource_name(const char* name,usize length,const char* wanted) {
    usize i=0;
    while(i<length&&wanted[i]) {
        char c=name[i];if(c>='A'&&c<='Z')c+=32;
        if(c!=wanted[i])return 0;
        i++;
    }
    return i==length&&!wanted[i];
}
static int resource_request_headers(const u8* bytes,usize size) {
    static const char* forbidden[]={"accept-charset","accept-encoding","access-control-request-headers","access-control-request-method","connection","content-length","cookie","cookie2","date","dnt","expect","host","keep-alive","origin","permissions-policy","referer","set-cookie","set-cookie2","te","trailer","transfer-encoding","upgrade","user-agent","via","x-sdos-url","x-http-method","x-http-method-override","x-method-override"};
    if(size>=BROWSER_SCRIPT_HEADERS_MAX || (size&&!bytes))return 0;
    usize at=0;
    while(at<size) {
        usize begin=at;
        while(at<size&&bytes[at]!=':') {
            u8 c=bytes[at++];
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='!'||c=='#'||c=='$'||c=='%'||c=='&'||c=='\''||c=='*'||c=='+'||c=='-'||c=='.'||c=='^'||c=='_'||c=='`'||c=='|'||c=='~'))return 0;
        }
        if(at==size||at==begin)return 0;
        usize length=at-begin;
        const char* name=(const char*)bytes+begin;
        for(usize i=0;i<sizeof(forbidden)/sizeof(*forbidden);i++)if(resource_name(name,length,forbidden[i]))return 0;
        if((length>=6&&resource_name(name,6,"proxy-"))||(length>=4&&resource_name(name,4,"sec-"))||
           (length>=7&&resource_name(name,7,"x-sdos-")))return 0; /* x-sdos-*: private client control */
        at++;
        while(at<size&&bytes[at]!='\r') {
            u8 c=bytes[at++];if((c<32&&c!='\t')||c>=127)return 0;
        }
        if(at+1>=size||bytes[at+1]!='\n')return 0;
        at+=2;
    }
    return 1;
}

/* Keep body metadata separate from extra headers: the native HTTP client emits
   Content-Type itself for nonempty POSTs, and redirects must discard it on GET. */
static int resource_split_headers(const char* input,char* extra,char* content_type) {
    usize at=0,used=0;int seen_type=0;content_type[0]=extra[0]=0;
    while(input&&input[at]) {
        usize begin=at,colon=at;
        while(input[at]&&input[at]!='\r')at++;
        if(!input[at]||input[at+1]!='\n')return 0;
        while(colon<at&&input[colon]!=':')colon++;
        if(resource_name(input+begin,colon-begin,"content-type")) {
            if(seen_type++)return 0;
            usize value=colon+1,end=at;
            while(value<end&&(input[value]==' '||input[value]=='\t'))value++;
            while(end>value&&(input[end-1]==' '||input[end-1]=='\t'))end--;
            for(usize i=0;i<end-value;i++)content_type[i]=input[value+i];
            content_type[end-value]=0;
        } else {
            for(usize i=begin;i<at+2;i++)extra[used++]=input[i];
            extra[used]=0;
        }
        at+=2;
    }
    return 1;
}
static int resource_redirect(int status) {
    return status==301||status==302||status==303||status==307||status==308;
}
static int resource_redirect_drops_body(int status,int method) {
    return (method==1&&(status==301||status==302))||(method!=0&&status==303);
}
static void resource_drop_content_range(char* headers) {
    usize at=0,used=0;
    while(headers[at]) {
        usize begin=at,colon=at;while(headers[at]&&headers[at]!='\r')at++;
        while(colon<at&&headers[colon]!=':')colon++;
        if(headers[at])at+=2;
        if(!resource_name(headers+begin,colon-begin,"content-range"))
            for(usize i=begin;i<at;i++)headers[used++]=headers[i];
    }
    headers[used]=0;
}
static int resource_http_origin(const char* url,char out[512]) {
    usize at=0,used=0;const char* http="http";
    if(!url)return 0;
    for(;at<4;at++){char c=url[at];if(c>='A'&&c<='Z')c+=32;if(c!=http[at])return 0;}
    int secure=url[at]=='s'||url[at]=='S';if(secure)at++;
    if(url[at]!=':'||url[at+1]!='/'||url[at+2]!='/')return 0;
    out[used++]=(char)('0'+secure);out[used++]=':';at+=3;usize start=at;
    while(url[at]&&url[at]!='/'&&url[at]!='?'&&url[at]!='#'&&url[at]!=':') {
        char c=url[at++];if(c>='A'&&c<='Z')c+=32;
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='-'||c=='_')||used>=500)return 0;
        out[used++]=c;
    }
    if(at==start)return 0;
    unsigned port=secure?443:80;
    if(url[at]==':') {
        port=0;start=++at;
        while(url[at]>='0'&&url[at]<='9') {port=port*10U+(unsigned)(url[at++]-'0');if(port>65535)return 0;}
        if(at==start||!port)return 0;
    }
    if(url[at]&&url[at]!='/'&&url[at]!='?'&&url[at]!='#')return 0;
    for(usize i=at;url[i];i++)if((u8)url[i]<=32||(u8)url[i]>=127||url[i]=='\\')return 0;
    out[used++]=':';out[used++]=(char)('a'+(port>>12));out[used++]=(char)('a'+((port>>8)&15));
    out[used++]=(char)('a'+((port>>4)&15));out[used++]=(char)('a'+(port&15));out[used]=0;return 1;
}
static int resource_same_origin(const char* page,const char* target) {
    char a[512],b[512];if(!resource_http_origin(page,a)||!resource_http_origin(target,b))return 0;
    usize at=0;while(a[at]&&a[at]==b[at])at++;return a[at]==b[at];
}
static int resource_classic_script_allowed(const char* page,const char* target) {
    char source[512],destination[512];
    if(!resource_http_origin(page,source)||!resource_http_origin(target,destination))return 0;
    /* Classic <script src> may load from a CDN without exposing a fetch
       response. HTTPS documents must not execute an HTTP downgrade. */
    return source[0]!='1'||destination[0]=='1';
}

struct BrowserResourceBuffer {
    const struct KernelApi* api;
    char* data;
    usize size,capacity,limit;
    void (*service)(void);
};
static int resource_append(struct BrowserResourceBuffer* b,const u8* bytes,usize size) {
    if(b->size>b->limit||size>b->limit-b->size)return -1;
    usize wanted=b->size+size+1;
    if(wanted>b->capacity) {
        usize capacity=b->capacity?b->capacity:4096U;
        while(capacity<wanted) {
            if(capacity>(b->limit+1U)/2U){capacity=b->limit+1U;break;}
            capacity*=2U;
        }
        if(capacity>b->limit+1U)capacity=b->limit+1U;
        char* data=b->api->mem_alloc(capacity);if(!data)return -1;
        for(usize at=0;at<b->size;) {
            usize end=at+32768U;if(end>b->size)end=b->size;
            for(;at<end;at++)data[at]=b->data[at];
            if(b->service)b->service();
        }
        b->api->mem_free(b->data);b->data=data;b->capacity=capacity;
    }
    for(usize i=0;i<size;i++)b->data[b->size+i]=(char)bytes[i];
    b->size+=size;b->data[b->size]=0;return 0;
}
static int resource_check_length(const struct HttpResponse* r,usize limit) {
    const char* h=r->headers;usize at=0;
    while(h&&at<r->headers_length) {
        usize start=at;
        while(at<r->headers_length&&h[at]!='\r'&&h[at]!='\n')at++;
        usize end=at,colon=start;while(colon<end&&h[colon]!=':')colon++;
        if(colon<end&&resource_name(h+start,colon-start,"content-length")) {
            usize value=0,i=colon+1;
            while(i<end&&(h[i]==' '||h[i]=='\t'))i++;
            usize digits=i;
            while(i<end&&h[i]>='0'&&h[i]<='9') {
                usize digit=(usize)(h[i++]-'0');
                if(value>limit/10U||(value==limit/10U&&digit>limit%10U))return -1;
                value=value*10U+digit;
            }
            if(i==digits)return -1;
            while(i<end&&(h[i]==' '||h[i]=='\t'))i++;
            if(i!=end)return -1;
        }
        while(at<r->headers_length&&(h[at]=='\r'||h[at]=='\n'))at++;
    }
    return 0;
}
/* Header-stage optimization only: never move an existing body. Returns -1 for
   invalid/oversized framing, -2 for allocation failure, or 0 on success/skip. */
static int resource_reserve(struct BrowserResourceBuffer* b,const struct HttpResponse* r) {
    if(!b||!r||!b->api||!b->api->mem_alloc)return -1;
    const char* h=r->headers;usize n=r->headers_length,at=0,length=0;
    int found=0,transfer=0;
    if(n>32768U||(!h&&n))return -1;
    while(at<n) {
        usize begin=at;
        while(at<n&&h[at]!='\r'&&h[at]!='\n') {
            u8 c=(u8)h[at++];if((c<32U&&c!='\t')||c==127U)return -1;
        }
        usize end=at,colon=begin;
        if(n-at<2U||h[at]!='\r'||h[at+1]!='\n')return -1;
        at+=2U;
        if(begin==end){if(at!=n)return -1;break;}
        if(!begin&&end>=5U&&h[0]=='H'&&h[1]=='T'&&h[2]=='T'&&h[3]=='P'&&h[4]=='/')continue;
        while(colon<end&&h[colon]!=':')colon++;
        if(colon==begin||colon==end)return -1;
        for(usize i=begin;i<colon;i++) {
            u8 c=(u8)h[i];
            if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||
                 c=='!'||c=='#'||c=='$'||c=='%'||c=='&'||c=='\''||c=='*'||
                 c=='+'||c=='-'||c=='.'||c=='^'||c=='_'||c=='`'||c=='|'||c=='~'))return -1;
        }
        if(resource_name(h+begin,colon-begin,"transfer-encoding"))transfer=1;
        if(resource_name(h+begin,colon-begin,"content-length")) {
            usize i=colon+1U,value=0;
            while(i<end&&(h[i]==' '||h[i]=='\t'))i++;
            usize digits=i;
            while(i<end&&h[i]>='0'&&h[i]<='9') {
                usize digit=(usize)(h[i++]-'0');
                if(value>b->limit/10U||(value==b->limit/10U&&digit>b->limit%10U))return -1;
                value=value*10U+digit;
            }
            if(i==digits)return -1;
            while(i<end&&(h[i]==' '||h[i]=='\t'))i++;
            if(i!=end||(found&&length!=value)||value==(usize)-1)return -1;
            found=1;length=value;
        }
    }
    if(found&&transfer)return -1;
    if(!found||transfer||r->status<200||r->status==204||r->status==205||
       r->status==304||resource_redirect(r->status)||b->data||b->size)return 0;
    char* data=b->api->mem_alloc(length+1U);
    if(!data)return -2;
    data[0]=0;b->data=data;b->capacity=length+1U;return 0;
}
#endif
