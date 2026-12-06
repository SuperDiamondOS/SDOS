#ifndef SDOS_HTTP_STREAM_PARSER_H
#define SDOS_HTTP_STREAM_PARSER_H
#include "http_client.h"

#define HTTP_STREAM_HEADER_MAX 32768U
struct HttpWireStream {
    const struct KernelApi* api;
    const struct HttpStreamSink* sink;
    struct HttpResponse* response;
    u32 remaining, chunk_left, trailer_bytes, informational;
    int header_done, has_length, chunked, chunk_state, done, redirect, error, follow_redirects;
    char line[128];
    usize line_size;
};
static int stream_name(const char* s,usize n,const char* name) {
    usize i=0;
    while(name[i] && i<n) {
        char a=s[i],b=name[i];if(a>='A'&&a<='Z')a+=32;if(b>='A'&&b<='Z')b+=32;
        if(a!=b)return 0;
        i++;
    }
    return !name[i] && i==n;
}
static int stream_decimal(const char* s,usize n,u32* out) {
    u32 value=0;usize i=0;
    while(i<n && (s[i]==' '||s[i]=='\t'))i++;
    usize begin=i;
    while(i<n && s[i]>='0' && s[i]<='9') {
        u32 digit=(u32)(s[i++]-'0');if(value>(0xffffffffU-digit)/10U)return 0;
        value=value*10U+digit;
    }
    if(i==begin)return 0;
    while(i<n && (s[i]==' '||s[i]=='\t'))i++;
    if(i!=n)return 0;
    *out=value;return 1;
}
static int stream_headers_ready(struct HttpWireStream* w) {
    struct HttpResponse* r=w->response;const char* h=r->headers;usize n=r->headers_length;
    if(n<12U || h[0]!='H'||h[1]!='T'||h[2]!='T'||h[3]!='P'||h[4]!='/')return 0;
    usize at=0;while(at<n && h[at]!=' ')at++;
    if(at+4U>=n || h[at+1]<'1'||h[at+1]>'5'||h[at+2]<'0'||h[at+2]>'9'||h[at+3]<'0'||h[at+3]>'9')return 0;
    if(h[at+4]!=' ' && h[at+4]!='\r')return 0;
    r->status=(h[at+1]-'0')*100+(h[at+2]-'0')*10+h[at+3]-'0';
    while(at+1U<n && !(h[at]=='\r'&&h[at+1]=='\n'))at++;
    at+=2U;
    while(at+2U<n) {
        usize end=at;while(end+1U<n && !(h[end]=='\r'&&h[end+1]=='\n'))end++;
        if(end==at)break;
        usize colon=at;while(colon<end && h[colon]!=':')colon++;
        if(colon==end)return 0;
        usize value=colon+1U;while(value<end && (h[value]==' '||h[value]=='\t'))value++;
        usize trimmed=end;while(trimmed>value && (h[trimmed-1U]==' '||h[trimmed-1U]=='\t'))trimmed--;
        if(stream_name(h+at,colon-at,"Content-Length")) {
            u32 length;if(!stream_decimal(h+value,trimmed-value,&length) || (w->has_length && length!=w->remaining))return 0;
            w->remaining=length;w->has_length=1;
        } else if(stream_name(h+at,colon-at,"Transfer-Encoding")) {
            if(!stream_name(h+value,trimmed-value,"chunked"))return 0;
            w->chunked=1;
        } else if(stream_name(h+at,colon-at,"Content-Encoding")) {
            if(!stream_name(h+value,trimmed-value,"identity"))return 0;
        } else if(stream_name(h+at,colon-at,"Location")) {
            usize length=trimmed-value;if(length>=sizeof(r->location))return 0;
            for(usize i=0;i<length;i++)r->location[i]=h[value+i];
            r->location[length]=0;
        }
        at=end+2U;
    }
    if(w->chunked && w->has_length)return 0;
    if(r->status<200) {
        if(r->status==101 || ++w->informational>16U)return 0;
        r->headers_length=0;r->location[0]=0;
        w->has_length=w->chunked=0;return 1;
    }
    w->header_done=1;
    w->redirect=(r->status==301||r->status==302||r->status==303||r->status==307||r->status==308) && r->location[0];
    if(w->redirect && w->follow_redirects){w->done=1;return 1;}
    if(w->sink->headers && w->sink->headers(w->sink->context,r)!=0)return 0;
    if(r->status==204 || r->status==304 || (w->has_length && !w->remaining))w->done=1;
    return 1;
}
static int stream_deliver(struct HttpWireStream* w,const u8* p,usize n) {
    if(n>0xffffffffU-w->response->body_length)return 0;
    if(n && w->sink->data(w->sink->context,p,n)!=0)return 0;
    w->response->body_length+=n;return 1;
}
static int stream_chunk_line(struct HttpWireStream* w) {
    usize n=w->line_size;
    if(n<2U || w->line[n-2U]!='\r'||w->line[n-1U]!='\n')return 0;
    n-=2U;
    if(w->chunk_state==4) {
        if(!n)w->done=1;
        w->line_size=0;return 1;
    }
    u32 size=0;usize i=0;
    while(i<n && w->line[i]!=';') {
        u8 c=(u8)w->line[i++];u32 d;
        if(c>='0'&&c<='9')d=c-'0';else if(c>='a'&&c<='f')d=c-'a'+10U;
        else if(c>='A'&&c<='F')d=c-'A'+10U;else return 0;
        if(size>(0xffffffffU-d)/16U)return 0;
        size=size*16U+d;
    }
    if(!i || w->line[0]==';')return 0;
    w->chunk_left=size;w->chunk_state=size?1:4;w->line_size=0;return 1;
}
static int stream_receive(void* ctx,const u8* data,usize size) {
    struct HttpWireStream* w=ctx;struct HttpResponse* r=w->response;
    while(size && !w->done) {
        if(!w->header_done) {
            if(!r->headers) {
                r->headers=w->api->mem_alloc(HTTP_STREAM_HEADER_MAX+1U);
                if(!r->headers){w->error=-7;return -1;}
                r->headers_capacity=HTTP_STREAM_HEADER_MAX+1U;r->headers_owned=1;
            }
            if(r->headers_length==HTTP_STREAM_HEADER_MAX)goto invalid;
            r->headers[r->headers_length++]=(char)*data++;size--;
            r->headers[r->headers_length]=0;
            usize n=r->headers_length;
            if(n>=4 && r->headers[n-4]=='\r'&&r->headers[n-3]=='\n'&&r->headers[n-2]=='\r'&&r->headers[n-1]=='\n')
                if(!stream_headers_ready(w))goto invalid;
            continue;
        }
        if(!w->chunked) {
            usize n=size;if(w->has_length && n>w->remaining)n=w->remaining;
            if(!stream_deliver(w,data,n))goto invalid;
            data+=n;size-=n;
            if(w->has_length){w->remaining-=n;if(!w->remaining)w->done=1;}
        } else if(w->chunk_state==1) {
            usize n=size;if(n>w->chunk_left)n=w->chunk_left;
            if(!stream_deliver(w,data,n))goto invalid;
            data+=n;size-=n;w->chunk_left-=n;
            if(!w->chunk_left)w->chunk_state=2;
        } else if(w->chunk_state==2 || w->chunk_state==3) {
            if(*data++!=(w->chunk_state==2?'\r':'\n'))goto invalid;
            size--;
            w->chunk_state=w->chunk_state==2?3:0;
        } else {
            if(w->line_size==sizeof(w->line))goto invalid;
            char c=(char)*data++;size--;
            if(w->chunk_state==4 && ++w->trailer_bytes>HTTP_STREAM_HEADER_MAX)goto invalid;
            w->line[w->line_size++]=c;
            if(c=='\n' && !stream_chunk_line(w))goto invalid;
        }
    }
    return w->done?1:0;
invalid:
    w->error=-8;return -1;
}
static int stream_finish(struct HttpWireStream* w) {
    if(w->error)return w->error;
    if(w->done)return 0;
    if(w->header_done && !w->chunked && !w->has_length)return 0;
    return -4;
}
#endif
