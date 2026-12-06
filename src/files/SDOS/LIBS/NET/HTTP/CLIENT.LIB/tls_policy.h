#ifndef SDOS_HTTP_TLS_POLICY_H
#define SDOS_HTTP_TLS_POLICY_H
#include "user_api.h"

/* Optional, per-request ABI. Existing request exports always validate TLS.
   No wildcard, persistent/global trust or automatic upload replay. The caller
   must bind consent to a tab/session and choose which requests may use it. */
#define HTTP_TLS_ALLOW_CERT_ERROR 1U
#define HTTP_TLS_CERT_TIME 2U
#define HTTP_TLS_CERT_NAME 4U
#define HTTP_TLS_CERT_TRUST 8U
struct HttpTlsPolicy {
    u32 size, flags, certificate_error;
    u16 port, reserved;
    char host[256];
};
static int http_tls_certificate_error(int error) {
    return error == -1054 || error == -1056 || error == -1062;
}
static int http_tls_policy_valid(const struct HttpTlsPolicy* p) {
    if(!p || p->size!=sizeof(*p) || !(p->flags&HTTP_TLS_ALLOW_CERT_ERROR) || (p->flags&~15U) ||
       p->reserved || !p->port || !p->host[0] ||
       (p->certificate_error!=54&&p->certificate_error!=56&&p->certificate_error!=62))return 0;
    for(unsigned i=0;i<sizeof(p->host);i++) {
        unsigned char c=(unsigned char)p->host[i];
        if(!c)return 1;
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='-'||c=='_'))return 0;
    }
    return 0;
}
/* Extra bits represent separately accepted certificate errors, never a generic
   validation-off flag. certificate_error names the current explicit consent. */
static unsigned http_tls_policy_errors(const struct HttpTlsPolicy* p) {
    return (p->flags&14U)|(p->certificate_error==54?HTTP_TLS_CERT_TIME:
        p->certificate_error==56?HTTP_TLS_CERT_NAME:HTTP_TLS_CERT_TRUST);
}
static int http_tls_policy_matches(const struct HttpTlsPolicy* p,const char* host,u16 port) {
    if(!http_tls_policy_valid(p)||!host||port!=p->port)return 0;
    unsigned i=0;
    for(;i<sizeof(p->host);i++) {
        unsigned char a=p->host[i],b=host[i];
        if(a>='A'&&a<='Z')a+=32;
        if(b>='A'&&b<='Z')b+=32;
        if(a!=b)return 0;
        if(!a)return 1;
    }
    return 0;
}
#endif
