#ifndef SDOS_BROWSER_TLS_H
#define SDOS_BROWSER_TLS_H
#include "http_client.h"
struct BrowserTlsRetry {
    usize allocation, length;
    char method[8];
    char* url;
    char* type;
    u8* body;
};
struct BrowserTlsState {
    struct HttpTlsPolicy accepted, pending;
    struct BrowserTlsRetry* retry;
    int warning, upload, security;
};
enum { BROWSER_TLS_UNKNOWN, BROWSER_TLS_VERIFIED, BROWSER_TLS_UNVERIFIED, BROWSER_TLS_HTTP };
static void browser_tls_retry_free(const struct KernelApi* api,struct BrowserTlsRetry* retry) {
    if(!retry)return;
    usize n=retry->allocation;volatile u8* bytes=(volatile u8*)retry;
    while(n--)*bytes++=0;
    api->mem_free(retry);
}
static void browser_tls_discard(const struct KernelApi* api,struct BrowserTlsState* state) {
    browser_tls_retry_free(api,state->retry);state->retry=0;state->warning=0;
}
static usize browser_tls_length(const char* text,usize limit) {
    usize n=0;if(text)while(n<limit&&text[n])n++;return n;
}
static int browser_tls_hold(const struct KernelApi* api,struct BrowserTlsState* state,
    const char* url,const char* method,const char* type,const void* body,usize length) {
    usize un=browser_tls_length(url,1024),tn=browser_tls_length(type,1024),mn=browser_tls_length(method,8);
    if(!api||!api->mem_alloc||!api->mem_free||!un||un==1024||tn==1024||!mn||mn==8||
       length>16U*1024U*1024U||(length&&!body))return 0;
    usize n=sizeof(struct BrowserTlsRetry)+un+tn+2+length;
    struct BrowserTlsRetry* r=api->mem_alloc(n);if(!r)return 0;
    for(usize i=0;i<n;i++)((u8*)r)[i]=0;
    r->allocation=n;r->length=length;r->url=(char*)(r+1);r->type=r->url+un+1;r->body=(u8*)r->type+tn+1;
    for(usize i=0;i<un;i++)r->url[i]=url[i];
    for(usize i=0;i<tn;i++)r->type[i]=type[i];
    for(usize i=0;i<mn;i++)r->method[i]=method[i];
    for(usize i=0;i<length;i++)r->body[i]=((const u8*)body)[i];
    browser_tls_retry_free(api,state->retry);state->retry=r;return 1;
}
static int browser_tls_origin(const char* url,struct HttpTlsPolicy* p) {
    static const char prefix[]="https://";
    *p=(struct HttpTlsPolicy){0};
    if(!url)return 0;
    for(unsigned i=0;i<8;i++){
        unsigned char c=url[i];if(c>='A'&&c<='Z')c+=32;if(c!=prefix[i])return 0;
    }
    url+=8;unsigned n=0,port=443;
    while(*url&&*url!='/'&&*url!='?'&&*url!='#'&&*url!=':') {
        if(n>=sizeof(p->host)-1)return 0;
        p->host[n++]=*url++;
    }
    if(*url==':') {
        url++;port=0;if(*url<'0'||*url>'9')return 0;
        while(*url>='0'&&*url<='9'){
            port=port*10+*url++-'0';if(port>65535)return 0;
        }
        if(*url&&*url!='/'&&*url!='?'&&*url!='#')return 0;
    }
    p->size=sizeof(*p);p->flags=HTTP_TLS_ALLOW_CERT_ERROR;p->port=(u16)port;
    p->certificate_error=62;return http_tls_policy_valid(p);
}
static int browser_tls_warn(struct BrowserTlsState* state,const char* url,int error,int upload) {
    state->warning=0;
    if(!http_tls_certificate_error(error)||!browser_tls_origin(url,&state->pending))return 0;
    state->pending.certificate_error=(u32)(-1000-error);
    state->warning=1;state->upload=upload;state->security=BROWSER_TLS_UNVERIFIED;return 1;
}
static const struct HttpTlsPolicy* browser_tls_request(const struct BrowserTlsState* state,
    const char* url,int upload,int redirected) {
    struct HttpTlsPolicy origin;
    (void)upload;
    if(redirected||!browser_tls_origin(url,&origin)||
       !http_tls_policy_matches(&state->accepted,origin.host,origin.port))return 0;
    return &state->accepted;
}
static const struct HttpTlsPolicy* browser_tls_resource(const struct BrowserTlsState* state,
    const char* initiator,const char* target) {
    if(!browser_tls_request(state,initiator,0,0))return 0;
    return browser_tls_request(state,target,0,0);
}
static int browser_tls_same_origin(const char* a,const char* b) {
    struct HttpTlsPolicy x,y;
    return browser_tls_origin(a,&x)&&browser_tls_origin(b,&y)&&http_tls_policy_matches(&x,y.host,y.port);
}
static int browser_tls_continue(struct BrowserTlsState* state) {
    if(!state->warning||!http_tls_policy_valid(&state->pending))return 0;
    if(http_tls_policy_matches(&state->accepted,state->pending.host,state->pending.port))
        state->pending.flags|=http_tls_policy_errors(&state->accepted);
    state->accepted=state->pending;state->warning=0;return 1;
}
#endif
