#ifndef SDOS_HTTP_REQUEST_HEADERS_H
#define SDOS_HTTP_REQUEST_HEADERS_H

#define HTTP_DEFAULT_USER_AGENT "User-Agent: SDOS-HTTP/0.3\r\n"

static int request_has_header(const char* headers,const char* name) {
    const char* p=headers;
    while(p&&*p) {
        const char* end=p;while(*end&&*end!='\r'&&*end!='\n')end++;
        const char* q=p;const char* n=name;
        while(q<end&&*n) {
            char a=*q,b=*n;
            if(a>='A'&&a<='Z')a+=32;
            if(b>='A'&&b<='Z')b+=32;
            if(a!=b)break;
            q++;n++;
        }
        if(!*n&&q<end&&*q==':')return 1;
        p=end;while(*p=='\r'||*p=='\n')p++;
    }
    return 0;
}

#endif
