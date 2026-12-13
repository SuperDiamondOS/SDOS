#ifndef SDOS_HTTP_REQUEST_HEADERS_H
#define SDOS_HTTP_REQUEST_HEADERS_H

#define HTTP_DEFAULT_USER_AGENT "User-Agent: SDOS-HTTP/0.3\r\n"

/* Private control line from trusted native callers (the browser) to
   CLIENT.LIB/BEARSSL.LIB. It is consumed by the client and never written to
   the wire. "X-SDOS-Profile: chromium" selects HTTP/1.1 request framing with
   Connection directly after Host, no built-in Accept/Accept-Language/
   Accept-Charset defaults (the caller supplies them), and the Chromium-shaped
   TLS ClientHello. Without the line (CURL.BIN, old callers) nothing changes.
   Pages cannot set it: the browser rejects script headers named x-sdos-*. */
#define HTTP_PROFILE_HEADER "X-SDOS-Profile"
#define HTTP_PROFILE_NONE 0
#define HTTP_PROFILE_CHROMIUM 1

static int request_name_is(const char* p,const char* end,const char* name) {
    while(p<end&&*name) {
        char a=*p,b=*name;
        if(a>='A'&&a<='Z')a+=32;
        if(b>='A'&&b<='Z')b+=32;
        if(a!=b)return 0;
        p++;name++;
    }
    return !*name&&p<end&&*p==':';
}

static int request_has_header(const char* headers,const char* name) {
    const char* p=headers;
    while(p&&*p) {
        const char* end=p;while(*end&&*end!='\r'&&*end!='\n')end++;
        if(request_name_is(p,end,name))return 1;
        p=end;while(*p=='\r'||*p=='\n')p++;
    }
    return 0;
}

/* True when the line [p,end) is a private control line. */
static int request_is_control(const char* p,const char* end) {
    return request_name_is(p,end,HTTP_PROFILE_HEADER);
}

static int request_profile(const char* headers) {
    const char* p=headers;
    while(p&&*p) {
        const char* end=p;while(*end&&*end!='\r'&&*end!='\n')end++;
        if(request_is_control(p,end)) {
            const char* v=p;while(v<end&&*v!=':')v++;
            v++;while(v<end&&(*v==' '||*v=='\t'))v++;
            const char* want="chromium";const char* q=v;
            while(q<end&&*want) {
                char c=*q;if(c>='A'&&c<='Z')c+=32;
                if(c!=*want)break;
                q++;want++;
            }
            while(q<end&&(*q==' '||*q=='\t'))q++;
            if(!*want&&q==end)return HTTP_PROFILE_CHROMIUM;
        }
        p=end;while(*p=='\r'||*p=='\n')p++;
    }
    return HTTP_PROFILE_NONE;
}

/* Copies headers to out without control lines, normalizing each to CRLF.
   Returns the length, or (usize)-1 if out is too small. */
static usize request_public_headers(const char* headers,char* out,usize capacity) {
    usize used=0;const char* p=headers;
    if(!capacity)return (usize)-1;
    out[0]=0;
    while(p&&*p) {
        const char* end=p;while(*end&&*end!='\r'&&*end!='\n')end++;
        if(end>p&&!request_is_control(p,end)) {
            usize n=(usize)(end-p);
            if(n+3U>capacity-used)return (usize)-1;
            for(usize i=0;i<n;i++)out[used+i]=p[i];
            used+=n;out[used++]='\r';out[used++]='\n';out[used]=0;
        }
        p=end;while(*p=='\r'||*p=='\n')p++;
    }
    return used;
}

#endif
