#ifndef SDOS_BROWSER_HTTP_HEADERS_H
#define SDOS_BROWSER_HTTP_HEADERS_H

#include "browser_cookie.h"

#define BROWSER_USER_AGENT "SDOS Browser QuickJS"
#define BROWSER_USER_AGENT_HEADER "User-Agent: " BROWSER_USER_AGENT "\r\n"

/* Only native callers build these headers. Page-supplied headers must first
   pass resource_request_headers(), which rejects User-Agent and Cookie. */
static usize browser_request_headers(const char* url,int credentials,char* out,usize capacity) {
    static const char identity[]=BROWSER_USER_AGENT_HEADER;
    usize used=sizeof(identity)-1U;
    if(!out||!capacity)return 0;
    out[0]=0;
    if(capacity<sizeof(identity))return 0;
    for(usize i=0;i<sizeof(identity);i++)out[i]=identity[i];
    if(credentials)used+=browser_cookies_build_header(url,out+used,capacity-used);
    return used;
}

#endif
