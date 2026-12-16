/* Only native transport work is allowed in the I/O pump. JS callbacks are
   delivered later from the outer event loop, never on a decoder/JS stack. */
#include "browser_http_headers.h"
#include "browser_net_thread.h"
#define JS_PARALLEL_REQUESTS 4
/* Stages: 0 free, 1 async HTTP poll, 2 hop finished, 3 synchronous fallback,
   4 completing, 5 waiting to retry, 6 on the network thread. */
struct JsPendingRequest {
    struct JsRequest request;
    struct HttpResponse response;
    struct JsReceive receive;
    struct HttpStreamSink sink;
    struct HttpAsyncRequest* http;
    char url[BROWSER_URL_MAX],next[BROWSER_URL_MAX+HTTP_RESPONSE_LOCATION_MAX];
    char headers[8192];
    unsigned log;
    unsigned retries;
    u32 retry_at;
    int stage,error,hops;
    /* Network-thread requests: current method (redirects may drop it to GET),
       TLS policy carried across hops, and the in-flight job. */
    struct JsNetJob* job;
    int threaded,method,tls_known,tls_restricted,drop_type;
    struct HttpTlsPolicy tls;
};
static struct JsPendingRequest* js_pending;
static int js_polling;
static unsigned js_poll_cursor;

static void js_network_attach(struct JsPendingRequest* p) {
    p->response.body=p->receive.buffer.data;
    p->response.body_length=p->receive.buffer.size;
    p->response.body_capacity=p->receive.buffer.capacity;
    p->response.body_owned=p->receive.buffer.data!=0;
    p->receive.buffer.data=0;p->receive.buffer.size=p->receive.buffer.capacity=0;
}
static void js_network_cancel(void) {
    if(!js_pending)return;
    for(unsigned i=0;i<JS_PARALLEL_REQUESTS;i++) {
        struct JsPendingRequest* p=&js_pending[i];
        if(p->http&&js_async_close)js_async_close(p->http);
        if(p->stage==6){js_net_abandon(p->job,&p->request);p->job=0;}
        if(p->stage==1||p->stage==6)browser_net_end(p->log,p->response.status,-10003,p->receive.buffer.size);
        js_kernel->mem_free(p->receive.buffer.data);
        local_response_free(js_kernel,&p->response);
        js_request_release(&p->request);
    }
    js_kernel->mem_free(js_pending);js_pending=0;js_polling=0;js_poll_cursor=0;
}
static void js_network_poll_io(void) {
    if(!js_pending||js_polling||js_exit_requested)return;
    js_polling=1;
    u32 started=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
    for(unsigned n=0;n<JS_PARALLEL_REQUESTS;n++) {
        struct JsPendingRequest* p=&js_pending[js_poll_cursor++%JS_PARALLEL_REQUESTS];
        if(p->stage&&p->stage!=4&&p->request.realm&&!js_frame_by_realm(p->request.realm)){
            if(p->http)js_async_close(p->http);p->http=0;
            if(p->stage==6){js_net_abandon(p->job,&p->request);p->job=0;browser_net_end(p->log,0,-10003,0);}
            js_kernel->mem_free(p->receive.buffer.data);p->receive.buffer.data=0;
            local_response_free(js_kernel,&p->response);js_request_release(&p->request);p->stage=0;continue;
        }
        if(p->stage==6) {
            struct JsNetJob* j=p->job;
            browser_net_update(p->log,j->received);
            if(j->state!=JS_JOB_DONE)continue;
            JS_NET_FENCE();
            p->response=j->response;p->error=j->rc;
            response_init(&j->response);js_net_free_job(j);p->job=0;
            browser_net_end(p->log,p->response.status,p->error,p->response.body_length);
            p->stage=2;continue;
        }
        if(p->stage!=1||!js_async_poll)continue;
        int rc=js_async_poll(p->http,65536);
        if(rc) {
            js_async_close(p->http);p->http=0;
            p->error=p->receive.error?p->receive.error:rc<0?rc:0;
            if(!p->error&&!p->receive.buffer.data&&resource_append(&p->receive.buffer,0,0))p->error=-10002;
            browser_net_end(p->log,p->response.status,p->error,p->receive.buffer.size);
            js_network_attach(p);p->stage=2;
        }
        if(js_kernel->uptime_ms&&(u32)(js_kernel->uptime_ms()-started)>=4)break;
    }
    js_polling=0;
}
static int js_thread_start(struct JsPendingRequest* p) {
    if(!js_request_origin(p->request.realm,p->url))return -10004;
    if(js_http_open())return -10007;
    int method=p->method;
    if((method&&(!js_http_post||!js_kernel->mem_realloc))||(method==2&&!js_http_modern))return -10007;
    if(!resource_request_headers((const u8*)p->request.headers,str_len(p->request.headers)))return -10007;
    struct JsNetJob* j=js_kernel->mem_alloc(sizeof(*j));if(!j)return -10002;
    for(usize i=0;i<sizeof(*j);i++)((u8*)j)[i]=0;
    char safe[BROWSER_SCRIPT_HEADERS_MAX];
    if(!resource_split_headers(p->request.headers,safe,j->content_type)){js_kernel->mem_free(j);return -10007;}
    if(p->drop_type)j->content_type[0]=0;
    struct JsFrame* frame=js_frame_by_realm(p->request.realm);const char* base=frame?frame->url:g_url;
    if(!p->tls_known) {
        const struct HttpTlsPolicy* approved=browser_tls_resource(&browser_tls,base,p->url);
        if(approved)p->tls=*approved;
        p->tls_restricted=approved!=0;p->tls_known=1;
    }
    j->tls=p->tls;j->has_tls=p->tls.flags!=0;
    browser_request_headers_for(p->url,base,p->request.image?BROWSER_DEST_IMAGE:BROWSER_DEST_EMPTY,
        method?BROWSER_FETCH_UPLOAD:0,safe,!p->request.omit_credentials,j->headers,sizeof(j->headers)-BROWSER_SCRIPT_HEADERS_MAX);
    str_append(j->headers,sizeof(j->headers),safe);
    if(j->content_type[0]&&!method) {
        str_append(j->headers,sizeof(j->headers),"Content-Type: ");str_append(j->headers,sizeof(j->headers),j->content_type);
        str_append(j->headers,sizeof(j->headers),"\r\n");
    }
    if(method) {
        char origin[BROWSER_URL_MAX];usize i=0;
        while(base[i]&&i+1<sizeof(origin)&&!(i>7&&(base[i]=='/'||base[i]=='?'||base[i]=='#'))){origin[i]=base[i];i++;}
        origin[i]=0;str_append(j->headers,sizeof(j->headers),"Origin: ");str_append(j->headers,sizeof(j->headers),origin);
        str_append(j->headers,sizeof(j->headers),"\r\n");
        j->body=p->request.body;j->body_size=p->request.body_size;
        char message[80]="Fetch ";str_append(message,sizeof(message),method==2?"PUT":"POST");str_append(message,sizeof(message),": ");
        append_usize_text(message,sizeof(message),j->body_size);
        str_append(message,sizeof(message)," body bytes (contents not logged)");browser_debug_log(0,message);
    }
    str_copy(j->url,p->url,sizeof(j->url));j->method=method;
    p->log=browser_net_begin(p->url);
    if(js_net_submit(j)) {
        js_kernel->mem_free(j);browser_net_end(p->log,0,-10003,0);
        /* No worker: this request falls back to the event-loop path. */
        p->threaded=0;p->stage=3;return 0;
    }
    p->threaded=1;p->job=j;p->stage=6;return 0;
}
static int js_thread_redirect(struct JsPendingRequest* p) {
    if(p->error)return 0;
    if(!p->request.omit_credentials)
        browser_cookies_store_response(js_kernel,p->url,p->response.headers,p->response.headers_length);
    if(!resource_redirect(p->response.status)||!p->response.location[0])return 0;
    if(p->request.redirect_error){p->error=-10005;return 0;}
    if(p->hops>=7){p->error=-10006;return 0;}
    absolute_url_from(p->url,p->response.location,p->next,sizeof(p->next));
    for(usize i=0;p->next[i];i++)if(p->next[i]=='#'){p->next[i]=0;break;}
    if(str_len(p->next)>=sizeof(p->url)||!js_request_origin(p->request.realm,p->next)){p->error=-10004;return 0;}
    if(!browser_tls_same_origin(p->url,p->next)) {
        if(p->tls_restricted&&(!ci_starts(p->next,"https://")||
           (p->method&&!resource_redirect_drops_body(p->response.status,p->method)))){p->error=-10004;return 0;}
        p->tls.flags=0;
    }
    if(resource_redirect_drops_body(p->response.status,p->method)) {
        p->method=0;p->drop_type=1;resource_drop_content_range(p->request.headers);
    }
    local_response_free(js_kernel,&p->response);response_init(&p->response);
    str_copy(p->url,p->next,sizeof(p->url));p->hops++;
    p->error=js_thread_start(p);
    if(p->error)p->stage=2;
    return !p->error;
}
static int js_network_start_hop(struct JsPendingRequest* p) {
    if(!js_request_origin(p->request.realm,p->url))return -10004;
    /* HTTPS (and HTTP without the async client) goes to the network thread. */
    if(js_net_available()&&!ci_starts(p->url,"file://")&&(!js_async_open||!ci_starts(p->url,"http://")))
        return js_thread_start(p);
    /* Old clients, local files, and TLS retain the checked synchronous path.
       Never silently send an HTTPS request over an unencrypted socket. */
    if(!js_async_open||!ci_starts(p->url,"http://")){p->stage=3;return 0;}
    {
        struct JsFrame* frame=js_frame_by_realm(p->request.realm);
        browser_request_headers_for(p->url,frame?frame->url:g_url,
            p->request.image?BROWSER_DEST_IMAGE:BROWSER_DEST_EMPTY,0,p->request.headers,
            !p->request.omit_credentials,p->headers,sizeof(p->headers)-BROWSER_SCRIPT_HEADERS_MAX);
    }
    str_append(p->headers,sizeof(p->headers),p->request.headers);
    p->log=browser_net_begin(p->url);
    p->receive=(struct JsReceive){{js_kernel,0,0,0,BROWSER_SCRIPT_RESOURCE_LIMIT},p->log,0};
    p->sink=(struct HttpStreamSink){&p->receive,js_receive_headers,js_receive_data};
    int rc=js_async_open(js_kernel,p->url,p->headers,0,&p->sink,&p->response,&p->http);
    if(rc){browser_net_end(p->log,p->response.status,rc,0);return rc;}
    p->stage=1;return 0;
}
static int js_network_redirect(struct JsPendingRequest* p) {
    if(p->error)return 0;
    if(!p->request.omit_credentials)
        browser_cookies_store_response(js_kernel,p->url,p->response.headers,p->response.headers_length);
    if(!resource_redirect(p->response.status)||!p->response.location[0])return 0;
    if(p->request.redirect_error){p->error=-10005;return 0;}
    if(p->hops>=7){p->error=-10006;return 0;}
    absolute_url_from(p->url,p->response.location,p->next,sizeof(p->next));
    for(usize i=0;p->next[i];i++)if(p->next[i]=='#'){p->next[i]=0;break;}
    if(str_len(p->next)>=sizeof(p->url)||!js_request_origin(p->request.realm,p->next)){p->error=-10004;return 0;}
    local_response_free(js_kernel,&p->response);response_init(&p->response);
    str_copy(p->url,p->next,sizeof(p->url));p->hops++;
    p->error=js_network_start_hop(p);
    if(p->error)p->stage=2;
    return !p->error;
}
static void browser_js_network(void) {
    if(!js||js_busy||js_host_depth||js_exit_requested)return;
    if(!js_pending) {
        if(js_read==js_write)return;
        js_pending=js_kernel->mem_alloc(sizeof(*js_pending)*JS_PARALLEL_REQUESTS);
        if(!js_pending){
            struct HttpResponse response;response_init(&response);js_busy=1;
            js_request_finish(&js_requests[js_read%BROWSER_SCRIPT_REQUEST_COUNT],&response,-10002);
            js_read++;js_busy=0;return;
        }
        for(usize i=0;i<sizeof(*js_pending)*JS_PARALLEL_REQUESTS;i++)((u8*)js_pending)[i]=0;
    }
    js_network_poll_io();
    js_busy=1;
    /* Complete at most one resource per turn; image decode/JS callbacks must
       leave opportunities for input, painting, and the remaining downloads. */
    for(unsigned i=0;i<JS_PARALLEL_REQUESTS;i++) {
        struct JsPendingRequest* p=&js_pending[i];
        if(p->stage==5) {
            u32 now=js_kernel->uptime_ms?js_kernel->uptime_ms():p->retry_at;
            if(!browser_retry_due(now,p->retry_at))continue;
            p->error=p->threaded?js_thread_start(p):js_network_start_hop(p);
            if(p->error)p->stage=2;
            continue;
        }
        if(p->stage!=2)continue;
        if(browser_retryable(p->request.method,p->error,p->retries)) {
            u32 now=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
            p->retry_at=now+browser_retry_delay(p->retries);
            browser_retry_notice(++p->retries,p->error);
            local_response_free(js_kernel,&p->response);response_init(&p->response);
            p->error=0;p->stage=5;continue;
        }
        if(p->threaded?js_thread_redirect(p):js_network_redirect(p))continue;
        p->response.redirects=(usize)p->hops;p->stage=4;
        js_request_finish(&p->request,&p->response,p->error);
        p->stage=0;break;
    }
    if(js_exit_requested){js_busy=0;return;}
    int live=0,fallback=-1;
    for(unsigned i=0;i<JS_PARALLEL_REQUESTS;i++) {
        if(js_pending[i].stage==1||js_pending[i].stage==2||js_pending[i].stage==5||js_pending[i].stage==6)live++;
        if(js_pending[i].stage==3)fallback=(int)i;
    }
    if(fallback>=0&&!live) {
        struct JsPendingRequest* p=&js_pending[fallback];p->stage=4;
        js_fetch_destination=p->request.image?BROWSER_DEST_IMAGE:BROWSER_DEST_EMPTY;
        p->error=js_request_method_policy_in(p->request.realm,p->url,p->request.headers,p->request.method,p->request.body,p->request.body_size,
                                   p->request.redirect_error,p->request.omit_credentials,&p->response,1,0);
        p->response.redirects+=(usize)p->hops;
        js_request_finish(&p->request,&p->response,p->error);p->stage=0;
        js_busy=0;return;
    }
    for(unsigned i=0;fallback<0&&i<JS_PARALLEL_REQUESTS&&js_read!=js_write;i++) {
        struct JsPendingRequest* p=&js_pending[i];if(p->stage)continue;
        struct JsRequest* queued=&js_requests[js_read%BROWSER_SCRIPT_REQUEST_COUNT];
        /* Uploads are ordered behind outstanding reads. Existing TLS uploads
           are not replayed and cannot starve an in-progress async download. */
        if((queued->method||!ci_starts(queued->url,"http://"))&&live&&!js_net_available())break;
        for(usize at=0;at<sizeof(*p);at++)((u8*)p)[at]=0;
        p->request=*queued;queued->body=0;queued->body_size=0;js_read++;
        str_copy(p->url,p->request.url,sizeof(p->url));p->method=p->request.method;
        if(p->request.method&&js_net_available()&&!ci_starts(p->url,"file://")&&!js_http_open()) {
            p->error=js_thread_start(p);
            if(p->error)p->stage=2;
            if(p->stage==3)fallback=(int)i;else live++;
        }
        else if(p->request.method||js_http_open()){p->stage=3;fallback=(int)i;}
        else {
            p->error=js_network_start_hop(p);
            if(p->error)p->stage=2;
            if(p->stage==3)fallback=(int)i;else live++;
        }
    }
    js_busy=0;
    /* Preserve single-call behavior for old clients (and existing callers of
       the synchronous path), without recursive event-loop entry. */
    if(fallback>=0&&!live) {
        struct JsPendingRequest* p=&js_pending[fallback];p->stage=4;js_busy=1;
        js_fetch_destination=p->request.image?BROWSER_DEST_IMAGE:BROWSER_DEST_EMPTY;
        p->error=js_request_method_policy_in(p->request.realm,p->url,p->request.headers,p->request.method,p->request.body,p->request.body_size,
                                   p->request.redirect_error,p->request.omit_credentials,&p->response,1,0);
        js_request_finish(&p->request,&p->response,p->error);p->stage=0;js_busy=0;
    }
}
