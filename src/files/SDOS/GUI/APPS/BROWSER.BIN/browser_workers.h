/* Include after browser_crypto.h. Parent integration:
   js_workers_init() after js_frames_init/library resolution and js->open();
   route page worker-* commands to js_workers_host(owner,...);
   js_workers_service(now) on an idle browser tick;
   js_workers_free() BEFORE js->close() / library teardown.
   Worker runtimes have a separate deny-by-default host, never a DOM document. */
#define JS_WORKER_LIMIT 4
#define JS_WORKER_MESSAGES 32
#define JS_WORKER_SOURCE_MAX (256U*1024U)
#define JS_WORKER_QUEUE_MAX (2U*1024U*1024U)
struct JsWorker {
    unsigned id;
    int owner,realm,pending,stopped;
    char url[BROWSER_URL_MAX],origin[BROWSER_URL_MAX],name[129];
    char* source;usize length;
};
struct JsWorkerMessage {unsigned id;int owner,kind;u8* data;usize size;};
struct JsWorkerState {
    struct JsWorker workers[JS_WORKER_LIMIT];
    struct JsWorkerMessage messages[JS_WORKER_MESSAGES];
    unsigned count,cursor;usize bytes;int servicing;
    char metadata[BROWSER_URL_MAX*4+1024];
};
static struct JsWorkerState* js_worker_state;
static const struct WebWorkerApi* js_worker_api;
static unsigned js_next_worker_id=1;
static struct JsWorker* js_worker_by_id(unsigned id) {
    if(js_worker_state)for(unsigned i=0;i<JS_WORKER_LIMIT;i++)if(js_worker_state->workers[i].id==id)return &js_worker_state->workers[i];
    return 0;
}
static struct JsFrame* js_worker_owner(struct JsWorker* w) {
    struct JsFrame* owner=w?js_frame_by_realm(w->owner):0;
    return owner&&js_frame_access_live(owner)&&owner->scripts&&!owner->opaque&&!ci_equal(owner->origin,"null")?owner:0;
}
static void js_worker_drop(unsigned at) {
    struct JsWorkerMessage* m=&js_worker_state->messages[at];
    js_worker_state->bytes-=m->size;js_kernel->mem_free(m->data);
    for(unsigned i=at+1;i<js_worker_state->count;i++)js_worker_state->messages[i-1]=js_worker_state->messages[i];
    js_worker_state->count--;
}
static void js_worker_drop_messages(unsigned id,int incoming_only) {
    for(unsigned i=0;i<js_worker_state->count;)if(js_worker_state->messages[i].id==id&&(!incoming_only||js_worker_state->messages[i].kind==1))js_worker_drop(i);else i++;
}
static int js_worker_enqueue(struct JsWorker* w,int kind,const u8* bytes,usize size) {
    if(size>1024U*1024U||(!bytes&&size)||js_worker_state->count>=JS_WORKER_MESSAGES||size>JS_WORKER_QUEUE_MAX-js_worker_state->bytes)return -1;
    u8* copy=js_kernel->mem_alloc(size+1);if(!copy)return -1;
    for(usize i=0;i<size;i++)copy[i]=bytes[i];copy[size]=0;
    struct JsWorkerMessage* m=&js_worker_state->messages[js_worker_state->count++];
    *m=(struct JsWorkerMessage){.id=w->id,.owner=w->owner,.kind=kind,.data=copy,.size=size};
    js_worker_state->bytes+=size;return 0;
}
static void js_worker_release_runtime(struct JsWorker* w) {
    if(w->realm>0&&js_worker_api)js_worker_api->close(w->realm);
    w->realm=-1;js_kernel->mem_free(w->source);w->source=0;w->length=0;w->pending=0;
}
static void js_worker_fail(struct JsWorker* w,const char* message) {
    usize length=str_len(message);if(length>4095)length=4095;
    if(js_worker_enqueue(w,2,(const u8*)message,length))browser_debug_log(2,"Worker error queue exhausted");
    w->stopped=2;js_worker_drop_messages(w->id,1);
}
static int js_worker_native(void* opaque,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* out) {
    struct JsWorker* w=opaque;struct JsFrame* owner=js_worker_owner(w);
    if(ci_equal(op,"worker-live")){out->kind=1;out->number=w&&!w->stopped&&owner?1:0;return 0;}
    if(!w||w->stopped||!owner)return -1;
    if(ci_equal(op,"pump"))return js_host(owner,"pump","",0,0,0,0,out);
    if(ci_equal(op,"crypto-random"))return browser_random_reply(n,count,out);
    if(ci_equal(op,"log")){browser_debug_log(count?(int)n[0]:0,text);return 0;}
    if(ci_equal(op,"worker-post"))return !count&&size?js_worker_enqueue(w,0,bytes,size):-1;
    if(ci_equal(op,"worker-error"))return js_worker_enqueue(w,2,(const u8*)text,str_len(text)>4095?4095:str_len(text));
    if(ci_equal(op,"worker-close")){w->stopped=2;js_worker_drop_messages(w->id,1);return 0;}
    /* No DOM, frames, storage, filesystem, arbitrary network, audio or canvas. */
    return -1;
}
static int js_workers_host(struct JsFrame* owner,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* out) {
    if(!js_worker_state||!js_worker_api||!owner||!js_frame_access_live(owner)||!owner->scripts||owner->opaque||ci_equal(owner->origin,"null"))return -1;
    if(ci_equal(op,"worker-create")){
        if(count||size>JS_WORKER_SOURCE_MAX||(!bytes&&size)||js_next_worker_id>2147483647U)return -1;
        usize split=0;while(text[split]&&text[split]!='\n')split++;
        if(!text[split]||split>=BROWSER_URL_MAX||str_len(text+split+1)>128)return -1;
        struct JsWorker* w=0;
        for(unsigned i=0;i<JS_WORKER_LIMIT;i++)if(!js_worker_state->workers[i].id){w=&js_worker_state->workers[i];break;}
        if(!w)return -1;
        char url[BROWSER_URL_MAX];for(usize i=0;i<split;i++)url[i]=text[i];url[split]=0;
        if(!ci_starts(url,"blob:")||!resource_same_origin(owner->origin,url+5))return -1;
        char* source=js_kernel->mem_alloc(size+1);if(!source)return -1;
        for(usize i=0;i<size;i++)source[i]=(char)bytes[i];source[size]=0;
        *w=(struct JsWorker){.id=js_next_worker_id++,.owner=owner->realm,.realm=-1,.pending=1,.source=source,.length=size};
        str_copy(w->url,url,sizeof(w->url));str_copy(w->origin,js_frame_effective_origin(owner),sizeof(w->origin));str_copy(w->name,text+split+1,sizeof(w->name));
        out->kind=1;out->number=w->id;return 0;
    }
    if(count!=1||!n||!(n[0]>=1&&n[0]<=2147483647.0)||n[0]!=(unsigned)n[0])return -1;
    struct JsWorker* w=js_worker_by_id((unsigned)n[0]);
    if(!w)return 0; /* A terminated handle never aliases another worker. */
    if(w->owner!=owner->realm||js_worker_owner(w)!=owner)return -1;
    if(ci_equal(op,"worker-terminate")){w->stopped=1;js_worker_drop_messages(w->id,0);return 0;}
    if(ci_equal(op,"worker-send")){if(w->stopped)return 0;return size?js_worker_enqueue(w,1,bytes,size):-1;}
    return -1;
}
static int js_worker_quote(char* out,usize cap,usize* used,const char* value) {
    static const char hex[]="0123456789abcdef";
    if(*used+1>=cap)return -1;out[(*used)++]='"';
    for(usize i=0;value[i];i++){
        u8 c=(u8)value[i];if(*used+7>=cap)return -1;
        if(c=='"'||c=='\\'){out[(*used)++]='\\';out[(*used)++]=(char)c;}
        else if(c<32){out[(*used)++]='\\';out[(*used)++]='u';out[(*used)++]='0';out[(*used)++]='0';out[(*used)++]=hex[c>>4];out[(*used)++]=hex[c&15];}
        else out[(*used)++]=(char)c;
    }
    out[(*used)++]='"';out[*used]=0;return 0;
}
static int js_worker_start(struct JsWorker* w) {
    w->realm=js_worker_api->open(js_worker_native,w);if(w->realm<1)return -1;
    if(js_worker_api->eval(w->realm,js_frame_state->crypto,js_frame_state->crypto_size,"CRYPTO.JS")||
       js_worker_api->eval(w->realm,js_frame_state->streams,js_frame_state->streams_size,"STREAMS.JS")||
       js_worker_api->eval(w->realm,js_frame_state->worker,js_frame_state->worker_size,"WORKER.JS"))return -1;
    char* data=js_worker_state->metadata;usize cap=sizeof(js_worker_state->metadata),used=0;
    str_copy(data,"{\"url\":",cap);used=str_len(data);if(js_worker_quote(data,cap,&used,w->url))return -1;
    str_append(data,cap,",\"origin\":");used=str_len(data);if(js_worker_quote(data,cap,&used,w->origin))return -1;
    str_append(data,cap,",\"name\":");used=str_len(data);if(js_worker_quote(data,cap,&used,w->name))return -1;
    str_append(data,cap,"}");
    if(js_worker_api->call(w->realm,"__workerInit",data,0,0,0,0))return -1;
    int rc=js_worker_api->eval(w->realm,w->source,w->length,w->url);
    js_kernel->mem_free(w->source);w->source=0;w->length=0;w->pending=0;return rc;
}
static int js_workers_init(void) {
    if(!js_frame_state||!js_kernel)return -1;
    web_worker_api_t get=(web_worker_api_t)browser_js_export("sdworker_api");
    js_worker_api=get?get():0;
    if(!js_worker_api||js_worker_api->version!=1){js_worker_api=0;return -1;}
    js_worker_state=js_kernel->mem_alloc(sizeof(*js_worker_state));if(!js_worker_state)return -1;
    for(usize i=0;i<sizeof(*js_worker_state);i++)((u8*)js_worker_state)[i]=0;
    return 0;
}
static void js_workers_service(u32 now) {
    (void)now;
    if(!js_worker_state||js_worker_state->servicing||js_host_depth||js_busy||js_exit_requested||js_layout_locked||g_media_api)return;
    js_worker_state->servicing=1;
    u32 started=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
    for(unsigned i=0;i<JS_WORKER_LIMIT;i++){
        struct JsWorker* w=&js_worker_state->workers[i];if(!w->id)continue;
        if(!js_worker_owner(w))w->stopped=1;
        if(w->stopped){
            if(w->stopped==1)js_worker_drop_messages(w->id,0);else js_worker_drop_messages(w->id,1);
            js_worker_release_runtime(w);
            int retained=0;for(unsigned j=0;j<js_worker_state->count;j++)if(js_worker_state->messages[j].id==w->id)retained=1;
            if(!retained)*w=(struct JsWorker){0};
        }
    }
    struct JsWorker* selected=0;
    for(unsigned step=0;step<JS_WORKER_LIMIT;step++){
        unsigned index=(js_worker_state->cursor+step)%JS_WORKER_LIMIT;struct JsWorker* w=&js_worker_state->workers[index];
        if(w->id&&!w->stopped){selected=w;js_worker_state->cursor=(index+1)%JS_WORKER_LIMIT;break;}
    }
    if(selected&&selected->pending&&js_worker_start(selected))js_worker_fail(selected,js_worker_api->error());
    for(unsigned delivered=0,at=0;delivered<8&&at<js_worker_state->count;){
        if(js_kernel->uptime_ms&&(u32)(js_kernel->uptime_ms()-started)>=16)break;
        struct JsWorkerMessage m=js_worker_state->messages[at];struct JsWorker* w=js_worker_by_id(m.id);
        if(!w||w->owner!=m.owner||w->stopped==1||!js_worker_owner(w)){js_worker_drop(at);continue;}
        if(m.kind==1&&(w->pending||w->stopped)){if(w->stopped)js_worker_drop(at);else at++;continue;}
        for(unsigned i=at+1;i<js_worker_state->count;i++)js_worker_state->messages[i-1]=js_worker_state->messages[i];
        js_worker_state->count--;js_worker_state->bytes-=m.size;delivered++;
        double ids[]={m.id};
        if(m.kind==1){if(js_worker_api->call(w->realm,"__workerMessage","",ids,1,m.data,m.size))js_worker_fail(w,js_worker_api->error());}
        else if(js_call_in(m.owner,m.kind==2?"__workerError":"__workerMessage",m.kind==2?(char*)m.data:"",ids,1,m.kind==2?0:m.data,m.kind==2?0:m.size))js_log_error();
        js_kernel->mem_free(m.data);
        if(js_kernel->uptime_ms&&(u32)(js_kernel->uptime_ms()-started)>=16)break;
    }
    if(selected&&!selected->pending&&!selected->stopped&&(!js_kernel->uptime_ms||(u32)(js_kernel->uptime_ms()-started)<16)){
        double tick[]={now};
        if(js_worker_api->call(selected->realm,"__workerTick","",tick,1,0,0)||js_worker_api->jobs(selected->realm))js_worker_fail(selected,js_worker_api->error());
    }
    js_worker_state->servicing=0;
}
static void js_workers_free(void) {
    if(js_worker_state){
        for(unsigned i=0;i<JS_WORKER_LIMIT;i++)if(js_worker_state->workers[i].id)js_worker_release_runtime(&js_worker_state->workers[i]);
        while(js_worker_state->count)js_worker_drop(0);
        js_kernel->mem_free(js_worker_state);js_worker_state=0;
    }
    js_worker_api=0;
}
