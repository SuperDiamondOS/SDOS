/* Only native transport work is allowed in the I/O pump. JS callbacks are
   delivered later from the outer event loop, never on a decoder/JS stack. */
#include "browser_http_headers.h"
#define JS_PARALLEL_REQUESTS 4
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
        if(p->stage==1)browser_net_end(p->log,p->response.status,-10003,p->receive.buffer.size);
        js_kernel->mem_free(p->receive.buffer.data);
        local_response_free(js_kernel,&p->response);
        js_request_release(&p->request);
    }
    js_kernel->mem_free(js_pending);js_pending=0;js_polling=0;js_poll_cursor=0;
}
static void js_network_poll_io(void) {
    if(!js_pending||!js_async_poll||js_polling||js_exit_requested)return;
    js_polling=1;
    u32 started=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
    for(unsigned n=0;n<JS_PARALLEL_REQUESTS;n++) {
        struct JsPendingRequest* p=&js_pending[js_poll_cursor++%JS_PARALLEL_REQUESTS];
        if(p->stage&&p->stage!=4&&p->request.realm&&!js_frame_by_realm(p->request.realm)){
            if(p->http)js_async_close(p->http);p->http=0;
            js_kernel->mem_free(p->receive.buffer.data);p->receive.buffer.data=0;
            local_response_free(js_kernel,&p->response);js_request_release(&p->request);p->stage=0;continue;
        }
        if(p->stage!=1)continue;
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
static int js_network_start_hop(struct JsPendingRequest* p) {
    if(!js_request_origin(p->request.realm,p->url))return -10004;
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
            p->error=js_network_start_hop(p);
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
        if(js_network_redirect(p))continue;
        p->response.redirects=(usize)p->hops;p->stage=4;
        js_request_finish(&p->request,&p->response,p->error);
        p->stage=0;break;
    }
    if(js_exit_requested){js_busy=0;return;}
    int live=0,fallback=-1;
    for(unsigned i=0;i<JS_PARALLEL_REQUESTS;i++) {
        if(js_pending[i].stage==1||js_pending[i].stage==2||js_pending[i].stage==5)live++;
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
        if((queued->method||!ci_starts(queued->url,"http://"))&&live)break;
        for(usize at=0;at<sizeof(*p);at++)((u8*)p)[at]=0;
        p->request=*queued;queued->body=0;queued->body_size=0;js_read++;
        str_copy(p->url,p->request.url,sizeof(p->url));
        if(p->request.method||js_http_open()){p->stage=3;fallback=(int)i;}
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
