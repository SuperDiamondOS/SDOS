/* Network worker thread (KernelApi.thread_create).

   HTTPS requests, uploads and anything else the event loop used to perform
   synchronously (with cooperative UI servicing) now run on a separate kernel
   task. DNS, connect, the TLS handshake and the transfer then never stall
   input, painting or page JavaScript; fetch() promises settle whenever the
   worker finishes, like in other browsers.

   The worker only performs one transport hop on a job it exclusively owns.
   Origin policy, request headers and cookies, redirects, retries, DevTools
   records and every JS callback stay on the event loop (browser_network.h).

   Ownership: the event loop allocates a job and queues it. The worker moves
   it QUEUED -> RUNNING -> DONE; the event loop then takes the response and
   frees the job. A job abandoned by navigation is marked ABANDONED and the
   worker frees it when it is done with it (it may be mid-transfer). The
   worker holds its own HTTP library reference so page teardown can never
   unload code it is running, and it exits after a short idle period. */
#if defined(__i386__)||defined(__x86_64__)
#define JS_NET_THREADS 1
#define JS_NET_CAS(p,a,b) __sync_bool_compare_and_swap((p),(a),(b))
#define JS_NET_FENCE() __sync_synchronize()
#else
/* No kernel threads on this architecture: everything uses the old path. */
#define JS_NET_THREADS 0
#define JS_NET_CAS(p,a,b) (*(p)==(a)?(*(p)=(b),1):0)
#define JS_NET_FENCE() ((void)0)
#endif
#define JS_NET_QUEUE 16U
#define JS_NET_IDLE_MS 250U
#define JS_NET_STACK (256U*1024U)
enum {JS_JOB_QUEUED=1,JS_JOB_RUNNING,JS_JOB_DONE,JS_JOB_ABANDONED};
struct JsNetJob {
    volatile int state;
    int method,rc,has_tls,owns_body;
    struct HttpTlsPolicy tls;
    u8* body;usize body_size;
    volatile usize received;
    struct HttpResponse response;
    struct BrowserResourceBuffer buffer;
    int receive_error;
    char url[BROWSER_URL_MAX],content_type[BROWSER_SCRIPT_HEADERS_MAX],headers[8192];
};
static struct JsNetJob* volatile js_net_queue[JS_NET_QUEUE];
static volatile unsigned js_net_head,js_net_tail; /* event loop writes head, worker tail */
static volatile int js_net_worker_live;
static int js_net_disabled;
static int js_net_limit_hit; /* worker only */

static int js_net_available(void) {
    return JS_NET_THREADS&&!js_net_disabled&&js_kernel&&js_kernel->thread_create;
}
static void js_net_free_job(struct JsNetJob* j) {
    js_kernel->mem_free(j->buffer.data);
    local_response_free(js_kernel,&j->response);
    if(j->owns_body)js_kernel->mem_free(j->body);
    js_kernel->mem_free(j);
}

/* ---- worker side ---- */
static void* js_net_alloc(usize size) {
    if(size>2U*BROWSER_SCRIPT_RESOURCE_LIMIT){js_net_limit_hit=1;return 0;}
    return js_kernel->mem_alloc(size);
}
static void* js_net_realloc(void* data,usize size) {
    if(size>2U*BROWSER_SCRIPT_RESOURCE_LIMIT){js_net_limit_hit=1;return 0;}
    return js_kernel->mem_realloc(data,size);
}
static int js_net_headers(void* context,const struct HttpResponse* response) {
    struct JsNetJob* j=context;
    int rc=resource_reserve(&j->buffer,response);
    if(rc){j->receive_error=rc==-2?-10002:-10001;return -1;}
    return 0;
}
static int js_net_data(void* context,const u8* bytes,usize size) {
    struct JsNetJob* j=context;
    int rc=resource_append(&j->buffer,bytes,size);
    if(rc)j->receive_error=size>j->buffer.limit-j->buffer.size?-10001:-10002;
    j->received=j->buffer.size;
    return rc;
}
static void js_net_perform(struct JsNetJob* j,http_request_stream_t stream,http_request_ex_alloc_t post) {
    const struct HttpTlsPolicy* tls=j->has_tls?&j->tls:0;
    response_init(&j->response);
    if(j->method) {
        if(!post||!js_kernel->mem_realloc){j->rc=-10007;return;}
        /* Bound every allocation the HTTP client makes for the reply. */
        struct KernelApi bounded=*js_kernel;
        bounded.mem_alloc=js_net_alloc;bounded.mem_realloc=js_net_realloc;js_net_limit_hit=0;
        int rc=browser_tls_allocated(&bounded,post,j->method==2?"PUT":"POST",j->url,j->content_type,
            j->body,j->body_size,j->headers,0,&j->response,tls);
        if(js_net_limit_hit||j->response.body_length>BROWSER_SCRIPT_RESOURCE_LIMIT||
           (!rc&&resource_check_length(&j->response,BROWSER_SCRIPT_RESOURCE_LIMIT)))rc=-10001;
        j->received=j->response.body_length;j->rc=rc;
        return;
    }
    j->buffer=(struct BrowserResourceBuffer){js_kernel,0,0,0,BROWSER_SCRIPT_RESOURCE_LIMIT};
    struct HttpStreamSink sink={j,js_net_headers,js_net_data};
    int rc=browser_tls_stream(js_kernel,stream,j->url,j->headers,0,&sink,&j->response,tls);
    if(j->receive_error)rc=j->receive_error;
    if(!rc&&!j->buffer.data)rc=resource_append(&j->buffer,0,0);
    j->response.body=j->buffer.data;j->response.body_length=j->buffer.size;
    j->response.body_capacity=j->buffer.capacity;j->response.body_owned=j->buffer.data!=0;
    j->buffer.data=0;j->buffer.size=j->buffer.capacity=0;
    j->rc=rc;
}
static void js_net_worker(void* unused) {
    (void)unused;
    const struct KernelApi* k=js_kernel;
    int library=-1;http_request_stream_t stream=0;http_request_ex_alloc_t post=0;
    const char* paths[]={"/SDOS/LIBS/NET/HTTP/CLIENT.LIB","/SDOS/LIBS/NET/HTTP.LIB"};
    for(unsigned i=0;i<2&&library<0;i++) {
        library=k->lib_open(paths[i]);if(library<0)continue;
        stream=(http_request_stream_t)k->lib_get_export(library,"http_request_stream");
        if(!stream){k->lib_close(library);library=-1;continue;}
        post=(http_request_ex_alloc_t)k->lib_get_export(library,"http_request_ex_alloc");
    }
    u32 idle=k->uptime_ms?k->uptime_ms():0;
    for(;;) {
        struct JsNetJob* j=0;
        if(js_net_tail!=js_net_head) {
            JS_NET_FENCE();j=js_net_queue[js_net_tail%JS_NET_QUEUE];JS_NET_FENCE();js_net_tail++;
        }
        if(j) {
            if(JS_NET_CAS(&j->state,JS_JOB_QUEUED,JS_JOB_RUNNING)) {
                if(stream)js_net_perform(j,stream,post);else j->rc=-10007;
                JS_NET_FENCE();
                if(!JS_NET_CAS(&j->state,JS_JOB_RUNNING,JS_JOB_DONE))js_net_free_job(j);
            } else js_net_free_job(j); /* abandoned before it started */
            idle=k->uptime_ms?k->uptime_ms():0;
            continue;
        }
        if(!k->uptime_ms||(u32)(k->uptime_ms()-idle)>=JS_NET_IDLE_MS) {
            js_net_worker_live=0;JS_NET_FENCE();
            /* A job queued while we were deciding to exit is still served. */
            if(js_net_tail!=js_net_head&&JS_NET_CAS(&js_net_worker_live,0,1))continue;
            break;
        }
        k->yield();
    }
    if(library>=0)k->lib_close(library);
}

/* ---- event loop side ---- */
static int js_net_submit(struct JsNetJob* j) {
    if(!js_net_available()||js_net_head-js_net_tail>=JS_NET_QUEUE)return -1;
    if(JS_NET_CAS(&js_net_worker_live,0,1)&&js_kernel->thread_create(js_net_worker,0,JS_NET_STACK)<0) {
        js_net_worker_live=0;js_net_disabled=1;
        browser_debug_log(1,"Network thread unavailable; requests run on the event loop.");
        return -1;
    }
    j->state=JS_JOB_QUEUED;
    js_net_queue[js_net_head%JS_NET_QUEUE]=j;JS_NET_FENCE();js_net_head++;JS_NET_FENCE();
    return 0;
}
/* Navigation/cancel: the request body moves to the job if it is in flight. */
static void js_net_abandon(struct JsNetJob* j,struct JsRequest* request) {
    if(!j)return;
    if(request&&request->body) {
        j->body=request->body;j->owns_body=1;
        js_queued_body_bytes-=request->body_size;request->body=0;request->body_size=0;
    }
    JS_NET_FENCE();
    if(JS_NET_CAS(&j->state,JS_JOB_QUEUED,JS_JOB_ABANDONED)||
       JS_NET_CAS(&j->state,JS_JOB_RUNNING,JS_JOB_ABANDONED))return; /* worker frees it */
    js_net_free_job(j);
}
