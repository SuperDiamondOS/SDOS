#ifndef SDOS_BROWSER_HTTP_HEADERS_H
#define SDOS_BROWSER_HTTP_HEADERS_H

#include "browser_cookie.h"
#include "browser_extensions.h"

#define BROWSER_USER_AGENT "SDOS Browser QuickJS"
#define BROWSER_USER_AGENT_HEADER "User-Agent: " BROWSER_USER_AGENT "\r\n"

/* Only native callers build these headers. Page-supplied headers must first
   pass resource_request_headers(), which rejects User-Agent, Cookie, Sec-*
   and the private X-SDOS-* control lines. Identity headers come from enabled
   extensions (browser_extensions.h), defaulting to BROWSER_USER_AGENT; the
   Cookie line is always last. extra (page headers appended later by the
   caller) only lets extensions avoid duplicating Accept/Accept-Language. */
static usize browser_request_headers_for(const char* url,const char* initiator,int destination,
                                         unsigned flags,const char* extra,int credentials,
                                         char* out,usize capacity) {
    struct BrowserFetchInfo info={url,initiator,extra,destination,flags};
    usize used;
    if(!out||!capacity)return 0;
    out[0]=0;
    used=browser_extensions_headers(&info,out,capacity);
    if(!used) {
        /* Overflow fallback: plain default identity. */
        static const char identity[]=BROWSER_USER_AGENT_HEADER;
        if(capacity<sizeof(identity))return 0;
        for(usize i=0;i<sizeof(identity);i++)out[i]=identity[i];
        used=sizeof(identity)-1U;
    }
    if(credentials)used+=browser_cookies_build_header(url,out+used,capacity-used);
    return used;
}

/* Legacy form: an untyped subresource initiated by nothing in particular. */
static usize browser_request_headers(const char* url,int credentials,char* out,usize capacity) {
    return browser_request_headers_for(url,0,BROWSER_DEST_EMPTY,0,0,credentials,out,capacity);
}

#endif
