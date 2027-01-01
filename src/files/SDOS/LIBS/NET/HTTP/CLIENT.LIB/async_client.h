#ifndef SDOS_HTTP_ASYNC_CLIENT_H
#define SDOS_HTTP_ASYNC_CLIENT_H

#define HTTP_ASYNC_IO_MAX 4096U
#define HTTP_ASYNC_SEND_MAX 512U
#define HTTP_ASYNC_TOTAL_MS 60000U

enum HttpAsyncPhase { HTTP_ASYNC_CONNECTING, HTTP_ASYNC_SENDING, HTTP_ASYNC_READING };
struct HttpAsyncRequest {
    const struct KernelApi* api;
    struct HttpResponse* response;
    struct HttpStreamSink sink;
    struct HttpWireStream wire;
    struct TcpSocket socket;
    struct ParsedUrl parsed;
    int library, phase, result, polling;
    int (*start)(const struct KernelApi*, struct TcpSocket*, const char*, u16, u32);
    int (*poll)(struct TcpSocket*);
    int (*send)(struct TcpSocket*, const void*, usize);
    int (*recv)(struct TcpSocket*, void*, usize, usize*, u32);
    int (*close)(struct TcpSocket*);
    u32 started, progress;
    usize request_length, sent;
    char request[HTTP_REQUEST_MAX];
    char extra[HTTP_REQUEST_MAX];
    u8 input[HTTP_ASYNC_IO_MAX];
};

static int async_token(u8 c) {
    if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9'))return 1;
    return c=='!'||c=='#'||c=='$'||c=='%'||c=='&'||c=='\''||c=='*'||
           c=='+'||c=='-'||c=='.'||c=='^'||c=='_'||c=='`'||c=='|'||c=='~';
}

static int async_url_valid(const char* url) {
    usize n=0;
    if(!url)return 0;
    while(n<MAX_URL && url[n]) {
        u8 c=(u8)url[n++];
        if(c<=32U||c==127U||c=='\\')return 0;
    }
    return n>0 && n<MAX_URL;
}

/* Normalize only the line endings we accept; never silently truncate a header.
   Host and connection/framing controls belong exclusively to this client. */
static int async_headers(const char* headers, char* out) {
    usize length=0, used=0;
    out[0]=0;
    if(!headers)return 1;
    while(length<HTTP_REQUEST_MAX && headers[length])length++;
    if(length==HTTP_REQUEST_MAX)return 0;
    const char* p=headers;const char* limit=headers+length;
    while(p<limit) {
        const char* end=p;while(end<limit && *end!='\r' && *end!='\n')end++;
        const char* colon=p;while(colon<end && *colon!=':') {
            if(!async_token((u8)*colon))return 0;
            colon++;
        }
        if(colon==p||colon==end)return 0;
        usize name=(usize)(colon-p);
        if(stream_name(p,name,"Host")||stream_name(p,name,"Connection")||
           stream_name(p,name,"Proxy-Connection")||stream_name(p,name,"Keep-Alive")||
           stream_name(p,name,"Content-Length")||stream_name(p,name,"Content-Range")||
           stream_name(p,name,"Transfer-Encoding")||stream_name(p,name,"Trailer")||
           stream_name(p,name,"Expect")||stream_name(p,name,"Upgrade"))return 0;
        const char* value=colon+1;
        for(const char* q=value;q<end;q++)
            if(((u8)*q<32U && *q!='\t')||(u8)*q==127U)return 0;
        if(stream_name(p,name,"Accept-Encoding")) {
            while(value<end && (*value==' '||*value=='\t'))value++;
            const char* tail=end;while(tail>value&&(tail[-1]==' '||tail[-1]=='\t'))tail--;
            if(!stream_name(value,(usize)(tail-value),"identity"))return 0;
        }
        usize size=(usize)(end-p);
        if(size+3U>HTTP_REQUEST_MAX-used)return 0;
        /* Private control lines (X-SDOS-Profile) are validated but not sent.
           This client always uses HTTP/1.1 with Connection after Host. */
        if(!request_is_control(p,end)) {
            memcpy(out+used,p,size);used+=size;out[used++]='\r';out[used++]='\n';
        }
        p=end;
        if(p<limit) {
            if(limit-p<2 || p[0]!='\r'||p[1]!='\n')return 0;
            p+=2;
        }
    }
    out[used]=0;return 1;
}

static int async_append(struct HttpAsyncRequest* r,const char* text) {
    usize n=str_len(text);
    if(n>=sizeof(r->request)-r->request_length)return 0;
    memcpy(r->request+r->request_length,text,n+1U);r->request_length+=n;return 1;
}

static int async_build_request(struct HttpAsyncRequest* r) {
    r->request_length=r->sent=0;r->request[0]=0;
    if(!async_append(r,"GET ")||!async_append(r,r->parsed.path)||
       !async_append(r," HTTP/1.1\r\nHost: ")||!async_append(r,r->parsed.host))return 0;
    if(r->parsed.port!=80U) {
        char port[8];port[0]=0;append_uint(port,sizeof(port),r->parsed.port);
        if(!async_append(r,":")||!async_append(r,port))return 0;
    }
    if(!async_append(r,"\r\nConnection: close\r\n"))return 0;
    if(!request_has_header(r->extra,"User-Agent") &&
       !async_append(r,HTTP_DEFAULT_USER_AGENT))return 0;
    if(!request_has_header(r->extra,"Accept-Encoding") &&
       !async_append(r,"Accept-Encoding: identity\r\n"))return 0;
    return async_append(r,r->extra)&&async_append(r,"\r\n");
}

static int async_terminal(struct HttpAsyncRequest* r,int result) {
    if(r->socket.handle && r->close)r->close(&r->socket);
    r->result=result;r->response->error=result<0?result:0;return result;
}

void http_async_close_impl(struct HttpAsyncRequest* r) {
    if(!r)return;
    const struct KernelApi* api=r->api;
    if(r->socket.handle && r->close)r->close(&r->socket);
    if(r->library>0)api->lib_close(r->library);
    api->mem_free(r);
}

int http_async_open_impl(const struct KernelApi* api,const char* url,const char* headers,
                         int follow,const struct HttpStreamSink* sink,
                         struct HttpResponse* response,struct HttpAsyncRequest** out) {
    if(out)*out=0;
    if(!response)return HTTP_ERR_BAD_ARGS;
    memset(response,0,sizeof(*response));
    if(!out||!api||!api->mem_alloc||!api->mem_free||!api->uptime_ms||
       !sink||!sink->data)return response->error=HTTP_ERR_BAD_ARGS;
    if(!async_url_valid(url))return response->error=HTTP_ERR_BAD_URL;
    str_copy(response->final_url,url,sizeof(response->final_url));
    /* Reject HTTPS before loading a transport or allocating any request state. */
    if(starts_with_ci(url,"https://"))return response->error=HTTP_ASYNC_UNSUPPORTED;
    struct HttpAsyncRequest* r=api->mem_alloc(sizeof(*r));
    if(!r)return response->error=HTTP_ERR_OUT_OF_MEMORY;
    memset(r,0,sizeof(*r));r->api=api;r->response=response;r->sink=*sink;
    int rc=HTTP_ERR_BAD_URL;
    if(!parse_url(url,&r->parsed)||r->parsed.https||!r->parsed.port)goto fail;
    for(usize i=0;r->parsed.host[i];i++) {
        u8 c=(u8)r->parsed.host[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||
             c=='.'||c=='-'||c=='_'||(r->parsed.host[0]=='['&&(c=='['||c==':'||c==']'))))goto fail;
    }
    rc=HTTP_ERR_BAD_ARGS;
    if(!async_headers(headers,r->extra)||!async_build_request(r))goto fail;
    rc=HTTP_ERR_TRANSPORT_LOAD;
    if(!api->lib_open||!api->lib_get_export||!api->lib_close)goto fail;
    r->library=api->lib_open(SDOS_TCP_LIBRARY);
    if(r->library<=0)goto fail;
    r->start=(int (*)(const struct KernelApi*,struct TcpSocket*,const char*,u16,u32))
        api->lib_get_export(r->library,"tcp_start");
    r->poll=(int (*)(struct TcpSocket*))api->lib_get_export(r->library,"tcp_poll");
    r->send=(int (*)(struct TcpSocket*,const void*,usize))api->lib_get_export(r->library,"tcp_send");
    r->recv=(int (*)(struct TcpSocket*,void*,usize,usize*,u32))api->lib_get_export(r->library,"tcp_recv");
    r->close=(int (*)(struct TcpSocket*))api->lib_get_export(r->library,"tcp_close");
    if(!r->start||!r->poll||!r->send||!r->recv||!r->close)goto fail;
    r->wire.api=api;r->wire.sink=&r->sink;r->wire.response=response;
    r->wire.follow_redirects=follow!=0;
    r->started=r->progress=api->uptime_ms();
    rc=r->start(api,&r->socket,r->parsed.host,r->parsed.port,HTTP_TIMEOUT_MS);
    if(rc!=0 && rc!=2){rc=HTTP_ERR_TCP_CONNECT;goto fail;}
    /* Confirm handshake status on a later turn before sending any HTTP bytes. */
    r->phase=HTTP_ASYNC_CONNECTING;
    *out=r;return 0;
fail:
    response->error=rc;http_async_close_impl(r);return rc;
}

static int async_complete(struct HttpAsyncRequest* r) {
    int rc=stream_finish(&r->wire);
    if(rc)return async_terminal(r,rc);
    if(r->wire.redirect && r->wire.follow_redirects) {
        /* Starting another TCP connection here could synchronously resolve DNS.
           Surface the hop, rather than blocking or pretending it was followed. */
        const char* target=r->response->location;
        if(!async_url_valid(target))return async_terminal(r,HTTP_ERR_BAD_URL);
        if(starts_with_ci(target,"https://"))return async_terminal(r,HTTP_ASYNC_UNSUPPORTED);
        return async_terminal(r,HTTP_ASYNC_REDIRECT);
    }
    return async_terminal(r,1);
}

static int async_poll_step(struct HttpAsyncRequest* r,usize budget) {
    if(r->result)return r->result;
    u32 now=r->api->uptime_ms();
    if((u32)(now-r->progress)>=HTTP_TIMEOUT_MS ||
       (u32)(now-r->started)>=HTTP_ASYNC_TOTAL_MS)return async_terminal(r,HTTP_ASYNC_TIMEOUT);
    if(!budget)return 0;
    if(r->phase==HTTP_ASYNC_CONNECTING) {
        int rc=r->poll(&r->socket);
        if(rc==2)return 0;
        if(rc!=0)return async_terminal(r,HTTP_ERR_TCP_CONNECT);
        r->phase=HTTP_ASYNC_SENDING;r->progress=now;return 0;
    }
    if(r->phase==HTTP_ASYNC_SENDING) {
        usize n=r->request_length-r->sent;
        if(n>HTTP_ASYNC_SEND_MAX)n=HTTP_ASYNC_SEND_MAX;
        if(n>budget)n=budget;
        int rc=r->send(&r->socket,r->request+r->sent,n);
        if(rc==2)return 0;
        if(rc!=0)return async_terminal(r,HTTP_ERR_TCP_IO);
        r->sent+=n;r->progress=now;
        if(r->sent==r->request_length)r->phase=HTTP_ASYNC_READING;
        return 0;
    }
    /* Drain ready bytes, not a single tiny read per UI frame. Both byte and
       time budgets keep a fast connection from monopolizing the event loop. */
    usize remaining=budget>65536U?65536U:budget;
    for(unsigned reads=0;reads<16&&remaining;reads++) {
        usize capacity=remaining,got=0;
        if(capacity>sizeof(r->input))capacity=sizeof(r->input);
        int rc=r->recv(&r->socket,r->input,capacity,&got,0U);
        if(got>capacity || (rc!=0 && rc!=1 && got))return async_terminal(r,HTTP_ERR_TCP_IO);
        if(rc==2)return 0;
        if(rc!=0 && rc!=1)return async_terminal(r,HTTP_ERR_TCP_IO);
        if(got) {
            r->progress=r->api->uptime_ms();remaining-=got;
            int parsed=stream_receive(&r->wire,r->input,got);
            if(parsed<0)return async_terminal(r,r->wire.error?r->wire.error:HTTP_ERR_TCP_IO);
            if(parsed>0)return async_complete(r);
        }
        if(rc==1)return async_complete(r);
        if(!got||budget<=sizeof(r->input)||(u32)(r->api->uptime_ms()-now)>=1U)break;
    }
    return 0;
}

int http_async_poll_impl(struct HttpAsyncRequest* r,usize byte_budget) {
    if(!r || r->polling)return HTTP_ERR_BAD_ARGS;
    r->polling=1;
    int rc=async_poll_step(r,byte_budget);
    r->polling=0;return rc;
}
#endif
