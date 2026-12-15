#include "node_host.h"
#include "web_api.h"
#include "web_limits.h"
#include "quickjs.h"
#include "web_canvas.h"
#include <string.h>
#include <math.h>
#ifdef SDOS_WEB_DIAGNOSTICS
#include <stdio.h>
#endif

static JSRuntime* runtime;
#define WEB_REALM_LIMIT 16
#define WEB_WORKER_LIMIT 4
#define WEB_MESSAGE_LIMIT (1024U*1024U)
#define WEB_EVENT_ENTRIES 11
struct WebRealm {
    JSContext* context;
    JSRuntime* worker_runtime;
    web_host_call host;
    void* opaque;
    int id,closed;
    JSClassID object_class,array_class,buffer_class;
    JSValue window_proxy;
    struct WindowAlias* aliases;
    JSValue event_entries[WEB_EVENT_ENTRIES];
};
struct WindowAlias {struct WindowAlias* next;JSValue value;int id;};
/* A weak identity index: the wrapper owns this entry, not the index. The
   target is traced by QuickJS, so callback/DOM cycles remain collectible. */
struct BridgeValue {struct BridgeValue* next;JSValue value,wrapper;int from,to;};
static struct BridgeValue* bridge_values;
static JSClassID bridge_object_class,bridge_function_class;
static unsigned bridge_depth,bridge_operations;
static const char* const event_entry_names[WEB_EVENT_ENTRIES]={"__message","__frameLoaded","__input","__key","__fieldValue","__resize","__visibility","__loaded","__imageDone","__workerMessage","__workerError"};
static struct WebRealm* event_trust_realm;
static int event_trust_kind=-1,event_trust_available;
static struct WebRealm realms[WEB_REALM_LIMIT];
static struct WebRealm worker_realms[WEB_WORKER_LIMIT];
static struct WebRealm* active_realm;
/* Not reset on root navigation: an old child handle must never name a new one. */
static u32 next_generation=1;
static char last_error[4096];
static char first_job_error[4096];
static const char* operation;
static u32 started,interrupts,budget_ms,interrupt_limit;
/* Wall clock at the current entry's start, for the host watchdog. */
static u32 entry_wall;
/* Set when the host watchdog stops the page: every later entry fails until
   the runtime is closed and reopened. */
static int killed;
static int executing;
static int broken;
static int native_work;
static int servicing;
static u32 execution_epoch;
static u32 last_pump;
#define WEB_CANVAS_OWNER_LIMIT 8192
/* Logical IDs are untrusted JS numbers. Private negative raster IDs avoid
   the rasterizer's coordinate clamp and never overlap legacy positive IDs.
   Reservations also cover compressed images which have no raster yet. */
struct CanvasOwner {int id,realm,materialized;};
static struct CanvasOwner canvas_owners[WEB_CANVAS_OWNER_LIMIT];
static int realm_canvases;
static int busy(void){return executing||servicing||native_work;}
#if defined(__SDOS__) || defined(SDOS_WEB_STACK_TEST)
#define WEB_PRIVATE_STACK 1
#define WEB_STACK_BYTES (512U*1024U)
static u8* script_stack;
extern int web_stack_enter(int (*entry)(void*),void* argument,void* top);
static void release_script_stack(void) {
    if(script_stack&&node_api)node_api->mem_free(script_stack);
    script_stack=0;
}
#else
#define WEB_PRIVATE_STACK 0
static void release_script_stack(void) {}
#endif
static struct WebRealm* find_realm(int id) {
    if(id<0)return 0;
    for(int i=0;i<WEB_REALM_LIMIT;i++)
        if(realms[i].context&&!realms[i].closed&&realms[i].id==id)return &realms[i];
    for(int i=0;i<WEB_WORKER_LIMIT;i++)
        if(worker_realms[i].context&&!worker_realms[i].closed&&worker_realms[i].id==id)return &worker_realms[i];
    return 0;
}
static struct WebRealm* context_realm(JSContext* ctx) {
    struct WebRealm* r=JS_GetContextOpaque(ctx);
    return r&&!r->closed&&r->context==ctx?r:0;
}
static int canvas_id(double value) {
    if(!isfinite(value)||value<1||value>2147483647.0)return 0;
    int id=(int)value;return value==(double)id?id:0;
}
static struct CanvasOwner* canvas_owner(int id,int create,int realm) {
    if(id<=0)return 0;
    unsigned at=((u32)id*2654435761U)&(WEB_CANVAS_OWNER_LIMIT-1);
    struct CanvasOwner* free_slot=0;
    for(unsigned i=0;i<WEB_CANVAS_OWNER_LIMIT;i++,at=(at+1)&(WEB_CANVAS_OWNER_LIMIT-1)){
        struct CanvasOwner* entry=&canvas_owners[at];
        if(entry->id==id)return entry;
        if(entry->id<0&&!free_slot)free_slot=entry;
        if(!entry->id){if(!free_slot)free_slot=entry;break;}
    }
    if(!create||!free_slot)return 0;
    *free_slot=(struct CanvasOwner){.id=id,.realm=realm};return free_slot;
}
static int raster_id(const struct CanvasOwner* owner){return -1-(int)(owner-canvas_owners);}
static int canvas_owned(const struct CanvasOwner* owner,const struct WebRealm* r) {
    return owner&&r&&!r->closed&&owner->realm==r->id;
}
static int canvas_authorized(struct WebRealm* r,const char* op,const double* n,usize count) {
    if(!realm_canvases)return 1;
    /* Ownership protects existing storage; the host must also validate first
       claims against its DOM/image namespace. Old root-only hosts are not
       asked about an operation they do not implement. Once frames are enabled
       this is fail-closed, including after the last child has been removed. */
    struct WebReply reply={0};
    return r->host(r->opaque,"canvas-authorize",op,n,count,0,0,&reply)==0&&
        reply.kind==1&&reply.number==1;
}
static void canvas_owner_release(struct CanvasOwner* owner,int forget) {
    if(owner->materialized){
        double n[]={raster_id(owner)};
        (void)web_canvas_command("canvas-release","",n,1,0,0);owner->materialized=0;
    }
    if(forget)*owner=(struct CanvasOwner){.id=-1};
}
static void close_realm_canvases(int realm) {
    for(unsigned i=0;i<WEB_CANVAS_OWNER_LIMIT;i++)
        if(canvas_owners[i].id>0&&canvas_owners[i].realm==realm)canvas_owner_release(&canvas_owners[i],1);
}
static const u32* canvas_pixels(int id,int* w,int* h) {
    struct CanvasOwner* owner=canvas_owner(id,0,0);
    if(owner){
        if(!owner->materialized||!find_realm(owner->realm))return 0;
        if(active_realm&&!canvas_owned(owner,active_realm))return 0;
        if(executing&&!active_realm)return 0;
        return web_canvas_pixels(raster_id(owner),w,h);
    }
    /* The idle C compositor is trusted. Preserve its old single-realm raw
       raster test path; JS and multi-realm clients never receive this fallback. */
    return id>0&&!realm_canvases&&!busy()?web_canvas_pixels(id,w,h):0;
}
static int realm_canvas_command(struct WebRealm* r,const char* op,const char* text,double* n,usize count,const u8* bytes,usize size) {
    if(!count)return -1;
    int id=canvas_id(n[0]);if(!id)return -1;
    struct CanvasOwner* owner=canvas_owner(id,0,0);
    if(owner&&!canvas_owned(owner,r))return -1;
    if(!canvas_authorized(r,op,n,count))return -1;
    if(!strcmp(op,"canvas-create")){
        if(count!=3)return -1;
        int fresh=!owner;
        if(!owner)owner=canvas_owner(id,1,r->id);
        if(!owner)return -1;
        n[0]=raster_id(owner);
        int rc=web_canvas_command(op,text,n,count,bytes,size);n[0]=id;
        if(!rc)owner->materialized=1;
        else if(fresh)canvas_owner_release(owner,1);
        return rc;
    }
    if(!owner)return -1;
    if(!strcmp(op,"canvas-release")){canvas_owner_release(owner,0);return 0;}
    if(!owner->materialized)return -1;
    struct CanvasOwner* source=0;int source_id=0;
    if(!strcmp(op,"canvas-image")){
        if(count!=17||!(source_id=canvas_id(n[1])))return -1;
        source=canvas_owner(source_id,0,0);
        /* Check before lazy decode as well as before pixel access. Otherwise
           guessing a deferred image ID would fetch another realm's asset. */
        if(!canvas_owned(source,r))return -1;
        if(!source->materialized){
            struct WebReply reply={0};double requested[]={source_id};
            int rc=r->host(r->opaque,"image-prepare","",requested,1,0,0,&reply);
            if(rc||!source->materialized)return -1;
        }
        n[1]=raster_id(source);
    }
    n[0]=raster_id(owner);
    int rc=web_canvas_command(op,text,n,count,bytes,size);
    n[0]=id;if(source)n[1]=source_id;
    return rc;
}
static int realm_image_request(struct WebRealm* r,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* reply) {
    if(count!=1)return -1;
    int id=canvas_id(n[0]);if(!id)return -1;
    struct CanvasOwner* owner=canvas_owner(id,0,0);int fresh=!owner;
    if(owner&&!canvas_owned(owner,r))return -1;
    if(!canvas_authorized(r,op,n,count))return -1;
    if(!strcmp(op,"image-prepare")){
        if(!canvas_owned(owner,r))return -1;
    }else{
        if(owner&&!canvas_owned(owner,r))return -1;
        if(!owner)owner=canvas_owner(id,1,r->id);
        if(!owner)return -1;
    }
    int rc=r->host(r->opaque,op,text,n,count,bytes,size,reply);
    if(rc&&fresh)canvas_owner_release(owner,1);
    return rc;
}
void web_service_pump(void) {
    if(!node_api||!node_api->uptime_ms||servicing)return;
    u32 now=node_api->uptime_ms();
    if((u32)(now-last_pump)<16)return;
    last_pump=now;
    servicing=1;
    /* Only native I/O/cursor work: no JS, DOM rebuild or partial-frame paint. */
    /* QuickJS reports a job's context only after it returns. The root host's
       pump is a realm-neutral cursor/network service, not script dispatch. */
    struct WebRealm* r=active_realm;
    if(!r)r=find_realm(0);
    /* n[0]: wall-clock ms the current entry has run (0 while idle). */
    double running=executing?(double)(u32)(now-entry_wall):0;
    if(r&&!r->closed&&r->host){struct WebReply reply={0};r->host(r->opaque,"pump","",&running,1,0,0,&reply);
        /* Host watchdog: the page stopped responding; stop all its script. */
        if(reply.kind==1&&reply.number==1)killed=1;}
    if(node_api->yield)node_api->yield();
    u32 after=node_api->uptime_ms();
    if(executing&&!native_work)started+=(u32)(after-now);
    last_pump=after;
    servicing=0;
}
static void copy_error(const char* s) {
    unsigned n=0;
    while(s&&*s&&n+1<sizeof(last_error))last_error[n++]=*s++;
    if(operation&&n+4<sizeof(last_error)){last_error[n++]=' ';last_error[n++]='[';for(unsigned i=0;operation[i]&&n+2<sizeof(last_error);i++)last_error[n++]=operation[i];last_error[n++]=']';}
    last_error[n]=0;
}
static int entry_error(const char* text) {
    /* A rejected callback reentry must not replace the live operation name. */
    usize n=0;
    while(text[n]&&n+1<sizeof(last_error)){last_error[n]=text[n];n++;}
    last_error[n]=0;return -1;
}
#ifdef __SDOS__
static void abort_web(void) {
    node_abort_armed=0;executing=native_work=servicing=0;broken=1;
    copy_error("JavaScript runtime aborted; page disabled");
    /* An assertion can leave QuickJS inconsistent. Never run its destructors. */
    memset(realms,0,sizeof(realms));memset(worker_realms,0,sizeof(worker_realms));active_realm=0;runtime=0;bridge_values=0;web_canvas_close();
    memset(canvas_owners,0,sizeof(canvas_owners));realm_canvases=0;node_heap_cleanup();
}
/* The saved frame must remain live throughout each public runtime operation. */
#define WEB_GUARD(failure) do { if(sdos_context_save(node_abort_target)){abort_web();return failure;} node_abort_armed=1; } while(0)
#define WEB_UNGUARD() (node_abort_armed=0)
#else
#define WEB_GUARD(failure) ((void)0)
#define WEB_UNGUARD() ((void)0)
#endif
#ifdef SDOS_WEB_DIAGNOSTICS
/* Sampling profiler: every 16th interrupt records the top JS stack frames. */
struct DiagSample{char text[200];unsigned count;};
static struct DiagSample diag_samples[96];static unsigned diag_sample_count,diag_sampling;
static void diag_sample(void){
    JSContext* c=active_realm&&active_realm->context?active_realm->context:realms[0].context;
    if(diag_sampling||!c)return;
    diag_sampling=1;
    JSValue v=JS_Eval(c,"new Error().stack",17,"<sample>",JS_EVAL_TYPE_GLOBAL);
    if(JS_IsException(v)){JSValue e=JS_GetException(c);JS_FreeValue(c,e);}
    else{const char* s=JS_ToCString(c,v);
        if(s){char key[200];unsigned n=0,lines=0;const char* p=s;
            while(*p&&lines<4){const char* e=p;while(*e&&*e!='\n')e++;
                if(!strstr(p,"<sample>")||strstr(p,"<sample>")>e){while(*p==' ')p++;
                    if(!strncmp(p,"at ",3))p+=3;
                    while(p<e&&n+2<sizeof(key))key[n++]=*p++;key[n++]='|';lines++;}
                p=*e?e+1:e;}
            key[n]=0;JS_FreeCString(c,s);
            unsigned i=0;for(;i<diag_sample_count;i++)if(!strcmp(diag_samples[i].text,key))break;
            if(i==diag_sample_count&&i<96){memcpy(diag_samples[i].text,key,n+1);diag_samples[i].count=0;diag_sample_count++;}
            if(i<96)diag_samples[i].count++;}}
    JS_FreeValue(c,v);diag_sampling=0;
}
static void diag_report(void){
    for(unsigned k=0;k<10;k++){unsigned best=0;int at=-1;
        for(unsigned i=0;i<diag_sample_count;i++)if(diag_samples[i].count>best){best=diag_samples[i].count;at=(int)i;}
        if(at<0)break;fprintf(stderr,"  SAMPLE %u %s\n",best,diag_samples[at].text);diag_samples[at].count=0;}
    diag_sample_count=0;
}
#endif
static int interrupted(JSRuntime* rt,void* opaque) {
    (void)rt;(void)opaque;
#ifdef SDOS_WEB_DIAGNOSTICS
    if(!(interrupts%16))diag_sample();
#endif
    if(killed)return 1;
    u32 elapsed=node_api->uptime_ms?(u32)(node_api->uptime_ms()-started):0;
    if(++interrupts>interrupt_limit || elapsed>budget_ms){
#ifdef SDOS_WEB_DIAGNOSTICS
        fprintf(stderr,"WEB BUDGET: op=%s realm=%d elapsed=%u/%u interrupts=%u/%u\n",
                operation?operation:"",active_realm?active_realm->id:0,elapsed,budget_ms,interrupts,interrupt_limit);
#endif
        /* Only this callback is interrupted. Whether the whole page must stop
           is the host's wall-clock decision (pump reply), which also covers
           pages that keep scheduling over-budget work. */
        return 1;
    }
    web_service_pump();
    return killed;
}
static int result(JSContext* context,JSValue value) {
    int failed=JS_IsException(value);
    if(failed) {
        JSValue e=JS_GetException(context);const char* s=JS_ToCString(context,e);
        if(!s){
            /* Error.toString itself can overflow on an exhausted native stack. */
            JSValue message=JS_GetPropertyStr(context,e,"message");
            if(JS_IsString(message))s=JS_ToCString(context,message);
            JS_FreeValue(context,message);
        }
        copy_error(s?s:"JavaScript exception");if(s)JS_FreeCString(context,s);
        /* Keep the source frames: a minified site's bare "not a function"
           message otherwise gives DevTools no location to investigate. */
        JSValue stack=JS_GetPropertyStr(context,e,"stack");
        if(JS_IsString(stack)) {
            const char* frames=JS_ToCString(context,stack);
            if(frames&&frames[0]){
                usize at=strlen(last_error);if(at+1<sizeof(last_error))last_error[at++]='\n';
                for(usize i=0;frames[i]&&at+1<sizeof(last_error);i++)last_error[at++]=frames[i];
                last_error[at]=0;
            }
            if(frames)JS_FreeCString(context,frames);
        }
        JS_FreeValue(context,stack);JS_FreeValue(context,e);
        if(JS_HasException(context)){e=JS_GetException(context);JS_FreeValue(context,e);}
    }
    JS_FreeValue(context,value);return failed?-1:0;
}
static JSValue event_epoch(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;(void)argc;(void)argv;
    if(!context_realm(ctx))return JS_ThrowTypeError(ctx,"iframe realm is closed");
    return JS_NewUint32(ctx,execution_epoch);
}
static int event_entry_index(const char* name) {
    for(int i=0;i<WEB_EVENT_ENTRIES;i++)if(!strcmp(name,event_entry_names[i]))return i;
    return -1;
}
static JSValue bind_event_entry(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;struct WebRealm* r=context_realm(ctx);
    if(!r||argc!=2||!JS_IsString(argv[0])||!JS_IsFunction(ctx,argv[1]))return JS_ThrowTypeError(ctx,"Invalid native event entry");
    const char* name=JS_ToCString(ctx,argv[0]);if(!name)return JS_EXCEPTION;
    int kind=event_entry_index(name);JS_FreeCString(ctx,name);
    if(kind<0)return JS_ThrowTypeError(ctx,"Unknown native event entry");
    if(JS_IsFunction(ctx,r->event_entries[kind])){
        if(JS_VALUE_GET_PTR(r->event_entries[kind])==JS_VALUE_GET_PTR(argv[1]))return JS_UNDEFINED;
        return JS_ThrowTypeError(ctx,"Native event entry already bound");
    }
    r->event_entries[kind]=JS_DupValue(ctx,argv[1]);return JS_UNDEFINED;
}
static JSValue take_event_trust(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;struct WebRealm* r=context_realm(ctx);
    if(!r||r!=event_trust_realm||!event_trust_available||!executing||native_work||servicing||argc!=1||!JS_IsString(argv[0]))return JS_FALSE;
    const char* name=JS_ToCString(ctx,argv[0]);if(!name)return JS_EXCEPTION;
    int matches=event_trust_kind>=0&&!strcmp(name,event_entry_names[event_trust_kind]);JS_FreeCString(ctx,name);
    if(!matches)return JS_FALSE;
    event_trust_available=0;return JS_TRUE;
}
static JSValue native(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;
    struct WebRealm* r=context_realm(ctx);
    if(!r||!r->host)return JS_ThrowTypeError(ctx,"iframe realm is closed");
    if(argc<2)return JS_ThrowTypeError(ctx,"native operation requires name and text");
    size_t text_length=0;
    const char* op=JS_ToCString(ctx,argv[0]);const char* text=JS_ToCStringLen(ctx,&text_length,argv[1]);
    if(!op||!text){if(op)JS_FreeCString(ctx,op);if(text)JS_FreeCString(ctx,text);return JS_EXCEPTION;}
    if(r->worker_runtime&&strcmp(op,"encode")&&strcmp(op,"decode")&&strcmp(op,"now")&&
       strcmp(op,"pump")&&strcmp(op,"log")&&strcmp(op,"crypto-random")&&
       strcmp(op,"worker-post")&&strcmp(op,"worker-close")&&strcmp(op,"worker-live")&&strcmp(op,"worker-error")){
        JS_FreeCString(ctx,op);JS_FreeCString(ctx,text);return JS_ThrowTypeError(ctx,"Operation is unavailable in a worker");
    }
    JSValue out=JS_UNDEFINED;
    if(!strcmp(op,"encode"))out=JS_NewArrayBufferCopy(ctx,(const u8*)text,text_length);
    else {
        double* numbers=0;uint32_t count=0;size_t size=0;u8* bytes=0;int bad=0;
        if(argc>2&&!JS_IsUndefined(argv[2])) {
            JSValue len=JS_GetPropertyStr(ctx,argv[2],"length");
            bad=JS_ToUint32(ctx,&count,len);JS_FreeValue(ctx,len);
            if(count>8192)bad=1;
            if(!bad&&count){numbers=js_malloc(ctx,count*sizeof(double));if(!numbers)bad=1;}
            for(u32 i=0;!bad&&i<count;i++) {
                JSValue v=JS_GetPropertyUint32(ctx,argv[2],i);
                bad=JS_ToFloat64(ctx,&numbers[i],v);JS_FreeValue(ctx,v);
                if(!bad&&!isfinite(numbers[i]))bad=1;
            }
        }
        if(argc>3&&!JS_IsUndefined(argv[3])){bytes=JS_GetArrayBuffer(ctx,&size,argv[3]);if(!bytes&&JS_HasException(ctx))bad=1;}
        if(bad)out=JS_ThrowRangeError(ctx,"invalid native data or command too large");
        else if(!strcmp(op,"decode"))out=JS_NewStringLen(ctx,(const char*)(bytes?bytes:(u8*)""),size);
        else if(!strcmp(op,"now"))out=JS_NewFloat64(ctx,node_api->uptime_ms?node_api->uptime_ms():0);
        else {
            struct WebReply reply={0};
            u32 before=node_api->uptime_ms?node_api->uptime_ms():0;
            native_work++;
            struct WebRealm* previous=active_realm;active_realm=r;
            /* Short native calls may otherwise outpace QuickJS interrupts. */
            web_service_pump();
            int rc;
            if(!strncmp(op,"canvas-",7))rc=realm_canvas_command(r,op,text,numbers,count,bytes,size);
            else if(!strcmp(op,"image")||!strcmp(op,"image-prepare"))rc=realm_image_request(r,op,text,numbers,count,bytes,size,&reply);
            else rc=r->host(r->opaque,op,text,numbers,count,bytes,size,&reply);
            /* Software painting and kernel waits are not JavaScript CPU time. */
            if(node_api->uptime_ms)started+=(u32)(node_api->uptime_ms()-before);
            native_work--;
            active_realm=previous;
            if(rc<0)
                out=JS_ThrowTypeError(ctx,"SDOS browser: unsupported or failed %s",op);
            else if(reply.kind==1)out=JS_NewFloat64(ctx,reply.number);
            else if(reply.kind==2)out=JS_NewStringLen(ctx,reply.data?reply.data:"",reply.length);
            else if(reply.kind==3)out=JS_NewArrayBufferCopy(ctx,reply.data,reply.length);
        }
        if(numbers)js_free(ctx,numbers);
    }
    JS_FreeCString(ctx,op);JS_FreeCString(ctx,text);return out;
}
static JSValue clone_error(JSContext* ctx,const char* message) {
    if(JS_HasException(ctx)){JSValue e=JS_GetException(ctx);JS_FreeValue(ctx,e);}
    JSValue e=JS_NewError(ctx);
    if(JS_IsException(e))return e;
    if(JS_DefinePropertyValueStr(ctx,e,"name",JS_NewString(ctx,"DataCloneError"),JS_PROP_C_W_E)<0||
       JS_DefinePropertyValueStr(ctx,e,"message",JS_NewString(ctx,message),JS_PROP_C_W_E)<0){
        JS_FreeValue(ctx,e);return JS_EXCEPTION;
    }
    return JS_Throw(ctx,e);
}
struct CloneScan {JSValue* values;u32* slots;u32 count,capacity;usize remaining;};
static u32 clone_hash(JSValueConst v){
    uintptr_t p=(uintptr_t)JS_VALUE_GET_PTR(v);return (u32)((p>>3)^(p>>17));
}
static int clone_scan_value(JSContext* ctx,struct CloneScan* s,JSValueConst v) {
    if(JS_IsSymbol(v)||JS_IsFunction(ctx,v))return -1;
    if(JS_IsString(v)){
        size_t len=0;const char* text=JS_ToCStringLen(ctx,&len,v);
        if(!text)return -1;
        JS_FreeCString(ctx,text);
        if(len>s->remaining)return -1;
        s->remaining-=len;return 0;
    }
    if(!JS_IsObject(v))return 0;
    if(s->capacity){
        u32 at=clone_hash(v)&(s->capacity*2-1);
        while(s->slots[at]){
            if(JS_VALUE_GET_PTR(s->values[s->slots[at]-1])==JS_VALUE_GET_PTR(v))return 0;
            at=(at+1)&(s->capacity*2-1);
        }
    }
    if(s->count==s->capacity){
        if(s->capacity==65536)return -1;
        u32 capacity=s->capacity?s->capacity*2:32;
        JSValue* values=js_realloc(ctx,s->values,capacity*sizeof(*values));
        if(!values)return -1;
        s->values=values;
        u32* slots=js_mallocz(ctx,capacity*2*sizeof(*slots));
        if(!slots)return -1;
        for(u32 i=0;i<s->count;i++){
            u32 at=clone_hash(values[i])&(capacity*2-1);
            while(slots[at])at=(at+1)&(capacity*2-1);
            slots[at]=i+1;
        }
        js_free(ctx,s->slots);s->slots=slots;s->capacity=capacity;
    }
    u32 at=clone_hash(v)&(s->capacity*2-1);
    while(s->slots[at])at=(at+1)&(s->capacity*2-1);
    s->values[s->count++]=JS_DupValue(ctx,v);s->slots[at]=s->count;
    return 0;
}
static int clone_preflight(JSContext* ctx,struct WebRealm* r,JSValueConst value) {
    /* QuickJS's writer expands sparse arrays without interrupt checkpoints.
       Bound that work before calling it, without invoking property getters. */
    struct CloneScan s={.remaining=WEB_MESSAGE_LIMIT};
    int rc=clone_scan_value(ctx,&s,value);
    for(u32 i=0;!rc&&i<s.count;i++){
        JSValue v=s.values[i];JSClassID type=JS_GetClassID(v);
        if(type==r->buffer_class){
            size_t size=0;
            if(!JS_GetArrayBuffer(ctx,&size,v)||size>s.remaining)rc=-1;
            else s.remaining-=size;
        }else if(type==r->object_class||type==r->array_class){
            if(type==r->array_class){
                uint32_t length=0;JSValue len=JS_GetPropertyStr(ctx,v,"length");
                rc=JS_ToUint32(ctx,&length,len);JS_FreeValue(ctx,len);
                if(rc||length>s.remaining){rc=-1;break;}
                s.remaining-=length;
            }
            JSPropertyEnum* props=0;uint32_t count=0;
            rc=JS_GetOwnPropertyNames(ctx,&props,&count,v,JS_GPN_STRING_MASK|JS_GPN_ENUM_ONLY);
            if(rc)break;
            if(count>s.remaining)rc=-1;
            else s.remaining-=count;
            for(u32 p=0;!rc&&p<count;p++){
                JSPropertyDescriptor d={0};int found=JS_GetOwnProperty(ctx,&d,v,props[p].atom);
                if(found<0){rc=-1;break;}
                if(found){
                    rc=(d.flags&JS_PROP_GETSET)?-1:clone_scan_value(ctx,&s,d.value);
                    JS_FreeValue(ctx,d.value);JS_FreeValue(ctx,d.getter);JS_FreeValue(ctx,d.setter);
                }
                if((p&127)==127)web_service_pump();
            }
            JS_FreePropertyEnum(ctx,props,count);
        }else{
            size_t offset,length,element;
            JSValue buffer=JS_GetTypedArrayBuffer(ctx,v,&offset,&length,&element);
            if(JS_IsException(buffer)){
                /* Other classes are either atomic (Date, boxed primitives) or
                   are rejected by the serializer, including Proxy and SAB. */
                JSValue e=JS_GetException(ctx);JS_FreeValue(ctx,e);
            }else {rc=clone_scan_value(ctx,&s,buffer);JS_FreeValue(ctx,buffer);}
        }
        if((i&127)==127)web_service_pump();
    }
    for(u32 i=0;i<s.count;i++)JS_FreeValue(ctx,s.values[i]);
    js_free(ctx,s.values);js_free(ctx,s.slots);return rc;
}
static JSValue pack_message(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;
    struct WebRealm* r=context_realm(ctx);
    if(!r)return JS_ThrowTypeError(ctx,"iframe realm is closed");
    if(clone_preflight(ctx,r,argc?argv[0]:JS_UNDEFINED))return clone_error(ctx,"Value cannot be cloned or exceeds message limits");
    size_t size=0;
    u8* data=JS_WriteObject(ctx,&size,argc?argv[0]:JS_UNDEFINED,JS_WRITE_OBJ_REFERENCE);
    if(!data)return clone_error(ctx,"Value cannot be cloned");
    JSValue out=size<=WEB_MESSAGE_LIMIT?JS_NewArrayBufferCopy(ctx,data,size):
        clone_error(ctx,"Message exceeds 1 MiB");
    js_free(ctx,data);return out;
}
static JSValue unpack_message(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;
    if(!context_realm(ctx))return JS_ThrowTypeError(ctx,"iframe realm is closed");
    size_t size=0;
    u8* data=argc?JS_GetArrayBuffer(ctx,&size,argv[0]):0;
    if(!data||!size||size>WEB_MESSAGE_LIMIT)return clone_error(ctx,"Invalid message buffer or size");
    /* No BYTECODE, SAB or ROM_DATA: every receiver owns fresh data and objects. */
    JSValue out=JS_ReadObject(ctx,data,size,JS_READ_OBJ_REFERENCE);
    return JS_IsException(out)?clone_error(ctx,"Invalid serialized message"):out;
}
static JSValue bridge_denied(JSContext* ctx) {
    JSValue e=JS_NewError(ctx);
    if(JS_IsException(e))return e;
    JS_DefinePropertyValueStr(ctx,e,"name",JS_NewString(ctx,"SecurityError"),JS_PROP_C_W_E);
    JS_DefinePropertyValueStr(ctx,e,"message",JS_NewString(ctx,"Frame reference is inaccessible or revoked"),JS_PROP_C_W_E);
    return JS_Throw(ctx,e);
}
static int bridge_host(struct WebRealm* r,int id,int mode) {
    if(!r||!r->host||!executing||servicing||native_work)return -1;
    struct WebReply reply={0};double n[]={id,mode};
    struct WebRealm* previous=active_realm;active_realm=r;native_work++;
    int rc=r->host(r->opaque,"frame-access","",n,2,0,0,&reply);
    native_work--;active_realm=previous;
    if(rc||reply.kind!=1||!isfinite(reply.number)||reply.number<0||reply.number>2147483647.0||reply.number!=(double)(int)reply.number)return -1;
    return (int)reply.number;
}
static int bridge_allowed(struct WebRealm* from,struct WebRealm* to) {
    return from&&to&&!from->worker_runtime&&!to->worker_runtime&&bridge_host(from,to->id,1)==to->id&&bridge_host(to,from->id,1)==from->id;
}
static struct BridgeValue* bridge_data(JSValueConst value) {
    struct BridgeValue* p=JS_GetOpaque(value,bridge_object_class);
    return p?p:JS_GetOpaque(value,bridge_function_class);
}
static void bridge_finalize(JSRuntime* rt,JSValue value) {
    struct BridgeValue* p=bridge_data(value);if(!p)return;
    struct BridgeValue** link=&bridge_values;
    while(*link&&*link!=p)link=&(*link)->next;
    if(*link)*link=p->next;
    JS_FreeValueRT(rt,p->value);js_free_rt(rt,p);
}
static void bridge_mark(JSRuntime* rt,JSValueConst value,JS_MarkFunc* mark) {
    struct BridgeValue* p=bridge_data(value);if(p)JS_MarkValue(rt,p->value,mark);
}
static void bridge_release(struct WebRealm* r) {
    JSRuntime* rt=r->worker_runtime?r->worker_runtime:runtime;
    /* Releasing one target can finalize other wrappers. Restart the weak-list
       walk after each release rather than following a potentially freed next. */
    for(;;){
        struct BridgeValue* p=bridge_values;
        while(p&&(JS_IsUndefined(p->value)||(p->from!=r->id&&p->to!=r->id)))p=p->next;
        if(!p)break;
        JSValue value=p->value;p->value=JS_UNDEFINED;JS_FreeValueRT(rt,value);
    }
    while(r->aliases){struct WindowAlias* a=r->aliases;r->aliases=a->next;JS_FreeValueRT(rt,a->value);js_free_rt(rt,a);}
    JS_FreeValueRT(rt,r->window_proxy);r->window_proxy=JS_UNDEFINED;
    for(int i=0;i<WEB_EVENT_ENTRIES;i++){JS_FreeValueRT(rt,r->event_entries[i]);r->event_entries[i]=JS_UNDEFINED;}
}
static JSValue bridge_value(struct WebRealm* from,struct WebRealm* to,JSValueConst value,int raw_window) {
    JSContext* ctx=to->context;
    if(!JS_IsObject(value)||from==to)return JS_DupValue(ctx,value);
    if(!bridge_allowed(from,to))return bridge_denied(ctx);
    struct BridgeValue* p=bridge_data(value);
    if(p){
        struct WebRealm* owner=find_realm(p->to);
        if(JS_IsUndefined(p->value)||p->from!=from->id||!bridge_allowed(from,owner))return bridge_denied(ctx);
        return bridge_value(owner,to,p->value,raw_window);
    }
    for(struct WindowAlias* a=from->aliases;a;a=a->next)if(JS_VALUE_GET_PTR(a->value)==JS_VALUE_GET_PTR(value)){
        struct WebRealm* owner=find_realm(bridge_host(from,a->id,0));
        if(!owner||!bridge_allowed(to,owner))return bridge_denied(ctx);
        JSValue global=JS_GetGlobalObject(owner->context),out=bridge_value(owner,to,global,raw_window);
        JS_FreeValue(ctx,global);return out;
    }
    if(!raw_window&&JS_IsFunction(ctx,to->window_proxy)){
        JSValue global=JS_GetGlobalObject(from->context);
        int is_window=JS_VALUE_GET_PTR(global)==JS_VALUE_GET_PTR(value);JS_FreeValue(ctx,global);
        if(is_window){
            int id=bridge_host(to,from->id,2);if(id<0)return bridge_denied(ctx);
            JSValue arg=JS_NewInt32(ctx,id);
            return JS_Call(ctx,to->window_proxy,JS_UNDEFINED,1,&arg);
        }
    }
    for(p=bridge_values;p;p=p->next)if(p->from==to->id&&p->to==from->id&&JS_IsObject(p->value)&&JS_VALUE_GET_PTR(p->value)==JS_VALUE_GET_PTR(value))return JS_DupValue(ctx,p->wrapper);
    JSValue wrapper=JS_NewObjectProtoClass(ctx,JS_NULL,JS_IsFunction(from->context,value)?bridge_function_class:bridge_object_class);
    if(JS_IsException(wrapper))return wrapper;
    p=js_mallocz(ctx,sizeof(*p));if(!p){JS_FreeValue(ctx,wrapper);return JS_EXCEPTION;}
    p->from=to->id;p->to=from->id;p->value=JS_DupValue(ctx,value);p->wrapper=wrapper;
    p->next=bridge_values;bridge_values=p;JS_SetOpaque(wrapper,p);
    if(JS_IsConstructor(from->context,value))JS_SetConstructorBit(ctx,wrapper,1);
    return wrapper;
}
struct BridgeTurn {struct WebRealm *from,*to,*previous;struct BridgeValue* p;};
static int bridge_enter(JSContext* ctx,JSValueConst value,struct BridgeTurn* t) {
    struct BridgeValue* p=bridge_data(value);
    t->from=context_realm(ctx);t->to=p?find_realm(p->to):0;t->p=p;
    if(!p||!t->from||p->from!=t->from->id||JS_IsUndefined(p->value)||!bridge_allowed(t->from,t->to)){bridge_denied(ctx);return -1;}
    /* This is an internal nested operation on the existing private stack and
       CPU budget. Never call begin/run_script or refresh the stack guard. */
    if(bridge_depth>=24||++bridge_operations>65536){JS_ThrowRangeError(ctx,"Frame membrane operation budget exceeded");return -1;}
    bridge_depth++;t->previous=active_realm;active_realm=t->to;return 0;
}
static JSValue bridge_finish(struct BridgeTurn* t,JSValue value) {
    int failed=JS_IsException(value);
    if(failed)value=JS_GetException(t->to->context);
    JSValue out=bridge_value(t->to,t->from,value,0);JS_FreeValue(t->to->context,value);
    active_realm=t->previous;bridge_depth--;
    return failed&&!JS_IsException(out)?JS_Throw(t->from->context,out):out;
}
static int bridge_integer(struct BridgeTurn* t,int rc) {
    JSValue out=bridge_finish(t,rc<0?JS_EXCEPTION:JS_NewInt32(t->to->context,rc));
    if(JS_IsException(out))return -1;
    JS_FreeValue(t->from->context,out);return rc;
}
static JSValue bridge_get(JSContext* ctx,JSValueConst obj,JSAtom atom,JSValueConst receiver) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return JS_EXCEPTION;
    JSValue self=bridge_value(t.from,t.to,receiver,0),out=JS_EXCEPTION;
    if(!JS_IsException(self))out=JS_GetPropertyInternal(t.to->context,t.p->value,atom,self,0);
    JS_FreeValue(ctx,self);return bridge_finish(&t,out);
}
static int bridge_set(JSContext* ctx,JSValueConst obj,JSAtom atom,JSValueConst value,JSValueConst receiver,int flags) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    JSValue self=bridge_value(t.from,t.to,receiver,0),v=JS_UNDEFINED;int rc=-1;
    if(!JS_IsException(self))v=bridge_value(t.from,t.to,value,0);
    if(!JS_IsException(self)&&!JS_IsException(v))rc=JS_SetPropertyInternal(t.to->context,t.p->value,atom,JS_DupValue(ctx,v),self,flags);
    JS_FreeValue(ctx,self);JS_FreeValue(ctx,v);return bridge_integer(&t,rc);
}
static int bridge_has(JSContext* ctx,JSValueConst obj,JSAtom atom) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    return bridge_integer(&t,JS_HasProperty(t.to->context,t.p->value,atom));
}
static int bridge_delete(JSContext* ctx,JSValueConst obj,JSAtom atom) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    return bridge_integer(&t,JS_DeleteProperty(t.to->context,t.p->value,atom,0));
}
static JSValue bridge_prototype(JSContext* ctx,JSValueConst obj) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return JS_EXCEPTION;
    return bridge_finish(&t,JS_GetPrototype(t.to->context,t.p->value));
}
static int bridge_set_prototype(JSContext* ctx,JSValueConst obj,JSValueConst proto) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    JSValue v=bridge_value(t.from,t.to,proto,0);
    int rc=JS_IsException(v)?-1:JS_SetPrototype(t.to->context,t.p->value,v);
    JS_FreeValue(ctx,v);return bridge_integer(&t,rc);
}
static int bridge_extensible(JSContext* ctx,JSValueConst obj) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    return bridge_integer(&t,JS_IsExtensible(t.to->context,t.p->value));
}
static int bridge_prevent_extensions(JSContext* ctx,JSValueConst obj) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    return bridge_integer(&t,JS_PreventExtensions(t.to->context,t.p->value));
}
static int bridge_keys(JSContext* ctx,JSPropertyEnum** tab,uint32_t* len,JSValueConst obj) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    return bridge_integer(&t,JS_GetOwnPropertyNames(t.to->context,tab,len,t.p->value,JS_GPN_STRING_MASK|JS_GPN_SYMBOL_MASK|JS_GPN_SET_ENUM));
}
static int bridge_descriptor(JSContext* ctx,JSPropertyDescriptor* desc,JSValueConst obj,JSAtom atom) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    JSPropertyDescriptor d={0};int rc=JS_GetOwnProperty(t.to->context,&d,t.p->value,atom);
    if(rc>0){
        if(desc){
            desc->flags=d.flags;desc->value=desc->getter=desc->setter=JS_UNDEFINED;
            desc->value=bridge_value(t.to,t.from,d.value,0);
            if(!JS_IsException(desc->value))desc->getter=bridge_value(t.to,t.from,d.getter,0);
            if(!JS_IsException(desc->value)&&!JS_IsException(desc->getter))desc->setter=bridge_value(t.to,t.from,d.setter,0);
            if(JS_IsException(desc->value)||JS_IsException(desc->getter)||JS_IsException(desc->setter)){
                JS_FreeValue(ctx,desc->value);JS_FreeValue(ctx,desc->getter);JS_FreeValue(ctx,desc->setter);rc=-1;
            }
        }
        JS_FreeValue(ctx,d.value);JS_FreeValue(ctx,d.getter);JS_FreeValue(ctx,d.setter);
    }
    return bridge_integer(&t,rc);
}
static int bridge_define(JSContext* ctx,JSValueConst obj,JSAtom atom,JSValueConst value,JSValueConst getter,JSValueConst setter,int flags) {
    struct BridgeTurn t;if(bridge_enter(ctx,obj,&t))return -1;
    JSValue v=bridge_value(t.from,t.to,value,0),g=JS_UNDEFINED,s=JS_UNDEFINED;int rc=-1;
    if(!JS_IsException(v))g=bridge_value(t.from,t.to,getter,0);
    if(!JS_IsException(v)&&!JS_IsException(g))s=bridge_value(t.from,t.to,setter,0);
    if(!JS_IsException(v)&&!JS_IsException(g)&&!JS_IsException(s))rc=JS_DefineProperty(t.to->context,t.p->value,atom,v,g,s,flags);
    JS_FreeValue(ctx,v);JS_FreeValue(ctx,g);JS_FreeValue(ctx,s);return bridge_integer(&t,rc);
}
static JSValue bridge_call(JSContext* ctx,JSValueConst fn,JSValueConst self,int argc,JSValueConst* argv,int flags) {
    struct BridgeTurn t;if(bridge_enter(ctx,fn,&t))return JS_EXCEPTION;
    JSValue receiver=JS_UNDEFINED,out=JS_EXCEPTION;JSValue* args=0;int count=0;
    if(argc>8192){JS_ThrowRangeError(t.to->context,"Too many frame call arguments");goto done;}
    receiver=bridge_value(t.from,t.to,self,0);if(JS_IsException(receiver))goto done;
    if(argc){args=js_malloc(ctx,(usize)argc*sizeof(*args));if(!args)goto done;}
    for(;count<argc;count++){args[count]=bridge_value(t.from,t.to,argv[count],0);if(JS_IsException(args[count]))goto done;}
    out=(flags&JS_CALL_FLAG_CONSTRUCTOR)?JS_CallConstructor2(t.to->context,t.p->value,receiver,argc,args):JS_Call(t.to->context,t.p->value,receiver,argc,args);
done:
    for(int i=0;i<count;i++)JS_FreeValue(ctx,args[i]);
    js_free(ctx,args);JS_FreeValue(ctx,receiver);return bridge_finish(&t,out);
}
static JSClassExoticMethods bridge_exotic={
    .get_own_property=bridge_descriptor,.get_own_property_names=bridge_keys,
    .delete_property=bridge_delete,.define_own_property=bridge_define,.has_property=bridge_has,
    .get_property=bridge_get,.set_property=bridge_set,.get_prototype=bridge_prototype,
    .set_prototype=bridge_set_prototype,.is_extensible=bridge_extensible,.prevent_extensions=bridge_prevent_extensions
};
static int bridge_init(void) {
    if(!bridge_object_class){JS_NewClassID(&bridge_object_class);JS_NewClassID(&bridge_function_class);}
    JSClassDef object={.class_name="FrameObject",.finalizer=bridge_finalize,.gc_mark=bridge_mark,.exotic=&bridge_exotic};
    JSClassDef function=object;function.class_name="FrameFunction";function.call=bridge_call;
    return JS_NewClass(runtime,bridge_object_class,&object)||JS_NewClass(runtime,bridge_function_class,&function);
}
static JSValue frame_window(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;int id;struct WebRealm* from=context_realm(ctx);
    if(!from||!argc||JS_ToInt32(ctx,&id,argv[0]))return bridge_denied(ctx);
    struct WebRealm* to=find_realm(bridge_host(from,id,0));
    if(!bridge_allowed(from,to))return JS_NULL;
    JSValue global=JS_GetGlobalObject(to->context),out=bridge_value(to,from,global,1);
    JS_FreeValue(ctx,global);return out;
}
static JSValue frame_self(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;(void)argc;(void)argv;struct WebRealm* r=context_realm(ctx);
    if(!r)return bridge_denied(ctx);
    int id=r->id?bridge_host(r,r->id,3):0,parent=r->id?bridge_host(r,r->id,4):0;
    if(id<0||parent<0)return bridge_denied(ctx);
    JSValue out=JS_NewArray(ctx);if(JS_IsException(out))return out;
    if(JS_SetPropertyUint32(ctx,out,0,JS_NewInt32(ctx,id))<0||JS_SetPropertyUint32(ctx,out,1,JS_NewInt32(ctx,parent))<0){JS_FreeValue(ctx,out);return JS_EXCEPTION;}
    return out;
}
static JSValue frame_bind(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;struct WebRealm* r=context_realm(ctx);
    if(!r||argc!=1||!JS_IsFunction(ctx,argv[0])||JS_IsFunction(ctx,r->window_proxy))return JS_ThrowTypeError(ctx,"Invalid frame proxy factory");
    r->window_proxy=JS_DupValue(ctx,argv[0]);return JS_UNDEFINED;
}
static JSValue frame_alias(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;int id;struct WebRealm* r=context_realm(ctx);
    if(!r||argc!=2||JS_ToInt32(ctx,&id,argv[0])||id<0||!JS_IsObject(argv[1]))return JS_ThrowTypeError(ctx,"Invalid frame proxy");
    unsigned count=0;
    for(struct WindowAlias* a=r->aliases;a;a=a->next){if(a->id==id)return JS_UNDEFINED;count++;}
    if(count>=8192)return JS_ThrowRangeError(ctx,"Frame proxy limit reached");
    struct WindowAlias* a=js_malloc(ctx,sizeof(*a));if(!a)return JS_EXCEPTION;
    *a=(struct WindowAlias){.id=id,.value=JS_DupValue(ctx,argv[1]),.next=r->aliases};r->aliases=a;
    return JS_UNDEFINED;
}
static JSValue frame_initial(JSContext*,JSValueConst,int,JSValueConst*);
/* Native forgiving-base64 (HTML atob/btoa). The JS versions were
   character-at-a-time loops and took seconds on large challenge payloads.
   Both return null for InvalidCharacterError; WEB.JS throws the DOMException.
   Strings travel as UTF-8, so a byte 0x80-0xFF is one two-byte sequence. */
static int base64_value(u8 c){
    if(c>='A'&&c<='Z')return c-'A';if(c>='a'&&c<='z')return c-'a'+26;
    if(c>='0'&&c<='9')return c-'0'+52;if(c=='+')return 62;if(c=='/')return 63;return -1;
}
static JSValue native_atob(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv){
    (void)self;if(argc<1)return JS_NULL;
    size_t length=0;const char* text=JS_ToCStringLen(ctx,&length,argv[0]);if(!text)return JS_EXCEPTION;
    u8* clean=js_malloc(ctx,length+1);if(!clean){JS_FreeCString(ctx,text);return JS_EXCEPTION;}
    size_t n=0;int bad=0;
    for(size_t i=0;i<length;i++){u8 c=(u8)text[i];
        if(c=='\t'||c=='\n'||c=='\f'||c=='\r'||c==' ')continue;clean[n++]=c;}
    JS_FreeCString(ctx,text);
    if(n%4==0&&n&&clean[n-1]=='='){n--;if(clean[n-1]=='=')n--;}
    if(n%4==1)bad=1;
    for(size_t i=0;!bad&&i<n;i++)if(base64_value(clean[i])<0)bad=1;
    if(bad){js_free(ctx,clean);return JS_NULL;}
    size_t bytes=n*3/4;u8* out=js_malloc(ctx,bytes*2+1);if(!out){js_free(ctx,clean);return JS_EXCEPTION;}
    size_t o=0;u32 buffer=0;int bits=0;
    for(size_t i=0;i<n;i++){buffer=(buffer<<6)|(u32)base64_value(clean[i]);bits+=6;
        if(bits>=8){bits-=8;u8 b=(u8)(buffer>>bits);buffer&=(1U<<bits)-1U;
            if(b<0x80)out[o++]=b;else{out[o++]=(u8)(0xC0|(b>>6));out[o++]=(u8)(0x80|(b&63));}}}
    js_free(ctx,clean);
    JSValue s=JS_NewStringLen(ctx,(const char*)out,o);js_free(ctx,out);return s;
}
static JSValue native_btoa(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv){
    (void)self;if(argc<1)return JS_NULL;
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t length=0;const char* text=JS_ToCStringLen(ctx,&length,argv[0]);if(!text)return JS_EXCEPTION;
    u8* in=js_malloc(ctx,length+1);if(!in){JS_FreeCString(ctx,text);return JS_EXCEPTION;}
    size_t n=0;int bad=0;
    for(size_t i=0;i<length&&!bad;i++){u8 c=(u8)text[i];
        if(c<0x80)in[n++]=c;
        else if((c==0xC2||c==0xC3)&&i+1<length&&((u8)text[i+1]&0xC0)==0x80){in[n++]=(u8)(((c&3)<<6)|((u8)text[i+1]&63));i++;}
        else bad=1;}
    JS_FreeCString(ctx,text);
    if(bad){js_free(ctx,in);return JS_NULL;}
    char* out=js_malloc(ctx,(n+2)/3*4+1);if(!out){js_free(ctx,in);return JS_EXCEPTION;}
    size_t o=0;
    for(size_t i=0;i<n;i+=3){u32 a=in[i],b=i+1<n?in[i+1]:0,c=i+2<n?in[i+2]:0;
        out[o++]=alphabet[a>>2];out[o++]=alphabet[((a&3)<<4)|(b>>4)];
        out[o++]=i+1<n?alphabet[((b&15)<<2)|(c>>6)]:'=';out[o++]=i+2<n?alphabet[c&63]:'=';}
    js_free(ctx,in);
    JSValue s=JS_NewStringLen(ctx,out,o);js_free(ctx,out);return s;
}
static int bind_method(JSContext* ctx,JSValueConst binding,const char* name,JSCFunction* fn) {
    JSValue method=JS_NewCFunction(ctx,fn,name,1);
    return JS_IsException(method)?-1:JS_DefinePropertyValueStr(ctx,binding,name,method,0);
}
static int bind_context(struct WebRealm* r) {
    JSContext* ctx=r->context;
    JS_SetContextOpaque(ctx,r);
    JSValue object=JS_NewObject(ctx),array=JS_NewArray(ctx),buffer=JS_NewArrayBufferCopy(ctx,0,0);
    int failed=JS_IsException(object)||JS_IsException(array)||JS_IsException(buffer);
    r->object_class=JS_GetClassID(object);r->array_class=JS_GetClassID(array);r->buffer_class=JS_GetClassID(buffer);
    JS_FreeValue(ctx,object);JS_FreeValue(ctx,array);JS_FreeValue(ctx,buffer);
    if(failed)return result(ctx,JS_EXCEPTION);
    JSValue g=JS_GetGlobalObject(ctx),binding=JS_NewCFunction(ctx,native,"__native",4);
    int rc=-1;
    if(!JS_IsException(binding)){
        JSAtom epoch=JS_NewAtom(ctx,"epoch");
        if(epoch){
            JSValue getter=JS_NewCFunction(ctx,event_epoch,"epoch",0);
            if(!JS_IsException(getter))rc=JS_DefinePropertyGetSet(ctx,binding,epoch,getter,JS_UNDEFINED,0);
            JS_FreeAtom(ctx,epoch);
        }
        if(rc>=0)rc=bind_method(ctx,binding,"packMessage",pack_message);
        if(rc>=0)rc=bind_method(ctx,binding,"unpackMessage",unpack_message);
        if(rc>=0&&!r->worker_runtime)rc=bind_method(ctx,binding,"frameWindow",frame_window);
        if(rc>=0&&!r->worker_runtime)rc=bind_method(ctx,binding,"frameSelf",frame_self);
        if(rc>=0&&!r->worker_runtime)rc=bind_method(ctx,binding,"frameBind",frame_bind);
        if(rc>=0&&!r->worker_runtime)rc=bind_method(ctx,binding,"frameAlias",frame_alias);
        if(rc>=0&&!r->worker_runtime)rc=bind_method(ctx,binding,"frameInitial",frame_initial);
        if(rc>=0)rc=bind_method(ctx,binding,"bindEventEntry",bind_event_entry);
        if(rc>=0)rc=bind_method(ctx,binding,"takeEventTrust",take_event_trust);
        if(rc>=0)rc=bind_method(ctx,binding,"atob",native_atob);
        if(rc>=0)rc=bind_method(ctx,binding,"btoa",native_btoa);
    }
    if(rc>=0)rc=JS_SetPropertyStr(ctx,g,"__native",binding);
    else JS_FreeValue(ctx,binding);
    JS_FreeValue(ctx,g);
    return rc<0?result(ctx,JS_EXCEPTION):0;
}
static void reap_closed(void) {
    /* The public QuickJS API has a runtime FIFO, not per-context cancellation.
       Retain closed contexts until that FIFO drains, keeping pctx valid even
       when its last queued job throws. Never reuse a still-quarantined slot. */
    if(!runtime||JS_IsJobPending(runtime))return;
    int freed=0;
    for(int i=1;i<WEB_REALM_LIMIT;i++)if(realms[i].context&&realms[i].closed){
        JS_FreeContext(realms[i].context);memset(&realms[i],0,sizeof(realms[i]));freed=1;
    }
    if(freed)JS_RunGC(runtime);
}
static int initial_host(struct WebRealm* source,int id,int generation,int phase,struct WebReply* reply) {
    double numbers[]={id,generation,phase};
    struct WebRealm* previous=active_realm;active_realm=source;native_work++;
    int rc=source->host(source->opaque,"frame-initial","",numbers,3,0,0,reply);
    native_work--;active_realm=previous;return rc;
}
static int initial_callback(JSContext* ctx,const char* name,const char* text,const double* numbers,unsigned count) {
    JSValue global=JS_GetGlobalObject(ctx),fn=JS_GetPropertyStr(ctx,global,name);
    JSValue args[]={JS_NewString(ctx,text),JS_NewArray(ctx),JS_UNDEFINED};int rc=-1;
    if(JS_IsException(fn)||JS_IsException(args[0])||JS_IsException(args[1]))goto done;
    for(unsigned i=0;i<count;i++)if(JS_SetPropertyUint32(ctx,args[1],i,JS_NewFloat64(ctx,numbers[i]))<0)goto done;
    JSValue result=JS_Call(ctx,fn,global,3,args);rc=JS_IsException(result)?-1:0;JS_FreeValue(ctx,result);
done:
    JS_FreeValue(ctx,fn);JS_FreeValue(ctx,global);JS_FreeValue(ctx,args[0]);JS_FreeValue(ctx,args[1]);return rc;
}
static JSValue frame_initial(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv) {
    (void)self;int id;struct WebRealm* source=context_realm(ctx);
    if(!source||!source->host||!executing||servicing||native_work)return bridge_denied(ctx);
    if(argc!=1)return JS_ThrowTypeError(ctx,"Initial iframe ID required");
    if(JS_ToInt32(ctx,&id,argv[0]))return JS_EXCEPTION;
    struct WebReply reply={0};
    if(initial_host(source,id,1,3,&reply)||reply.kind!=1||reply.number!=1)return JS_NewInt32(ctx,0);
    if(bridge_depth>=24||++bridge_operations>65536)return JS_ThrowRangeError(ctx,"Initial frame bootstrap budget exceeded");
    struct WebRealm* r=0;
    for(int i=1;i<WEB_REALM_LIMIT;i++)if(!realms[i].context){r=&realms[i];break;}
    if(!r||next_generation>0x07ffffffU)return JS_ThrowRangeError(ctx,"Iframe context limit reached");
    int generation=(int)((next_generation++<<4)|(u32)(r-realms));
    reply=(struct WebReply){0};
    if(initial_host(source,id,generation,0,&reply)||reply.kind!=4||!reply.data||reply.length!=sizeof(struct WebInitialFrame)){
        if(reply.kind==1&&reply.number<0)return JS_ThrowInternalError(ctx,"Cannot allocate initial iframe document");
        return JS_NewInt32(ctx,0);
    }
    /* Copy the host plan before any callback can reuse its scratch storage.
       This internal entry runs on the caller's private stack: no begin(),
       stack switch, CPU-budget reset, public API reentry or network fetch. */
    struct WebInitialFrame init=*(const struct WebInitialFrame*)reply.data;
    struct WebRealm* previous=active_realm;bridge_depth++;
    if(!init.host||init.id!=id||!init.base){JS_ThrowTypeError(ctx,"Invalid initial iframe plan");goto failed_plan;}
    for(unsigned i=0;i<7;i++)if(!init.source[i]||!init.length[i]||init.length[i]>1024U*1024U){JS_ThrowTypeError(ctx,"Invalid iframe support source");goto failed_plan;}
    *r=(struct WebRealm){.context=JS_NewContext(runtime),.host=init.host,.opaque=init.opaque,.id=generation};
    if(!r->context){JS_ThrowOutOfMemory(ctx);goto failed_realm;}
    active_realm=r;realm_canvases=1;
    if(bind_context(r)<0){JS_ThrowInternalError(ctx,"Cannot bind initial iframe context");goto failed_realm;}
    static const char* names[]={"CRYPTO.JS","FRAMES.JS","STREAMS.JS","NETWORK.JS","STORAGE.JS","WORKER.JS","WEB.JS"};
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++){
        JSValue value=JS_Eval(r->context,init.source[i],init.length[i],names[i],JS_EVAL_TYPE_GLOBAL);
        if(JS_IsException(value))goto failed_realm;
        JS_FreeValue(r->context,value);
    }
    static const char* tags[]={"#document","html","head","body"};
    for(unsigned i=0;i<4;i++){
        double numbers[]={init.nodes[i],i==0?0:i==1?init.nodes[0]:init.nodes[1],i==0?9:1};
        if(initial_callback(r->context,"__node",tags[i],numbers,3))goto failed_realm;
    }
    double dimensions[]={init.width,init.height},ids[]={init.id,init.parent};
    if(initial_callback(r->context,"__init","about:blank",dimensions,2)||
       initial_callback(r->context,"__frameInit",init.base,ids,2)||
       initial_callback(r->context,"__loaded","",0,0))goto failed_realm;
    reply=(struct WebReply){0};
    if(initial_host(source,id,generation,2,&reply)||reply.kind!=1||reply.number!=1){JS_ThrowInternalError(ctx,"Initial iframe was retired during bootstrap");goto failed_realm;}
    active_realm=previous;bridge_depth--;return JS_NewInt32(ctx,generation);
failed_realm: {
        /* Preserve the exception across native rollback and GC. */
        JSValue error=JS_GetException(ctx);
        if(r->context){
            r->closed=1;r->host=0;r->opaque=0;JS_SetContextOpaque(r->context,0);
            bridge_release(r);close_realm_canvases(generation);
        }else memset(r,0,sizeof(*r));
        reply=(struct WebReply){0};initial_host(source,id,generation,1,&reply);
        active_realm=previous;bridge_depth--;reap_closed();return JS_Throw(ctx,error);
    }
failed_plan: {
        JSValue error=JS_GetException(ctx);reply=(struct WebReply){0};initial_host(source,id,generation,1,&reply);
        active_realm=previous;bridge_depth--;return JS_Throw(ctx,error);
    }
}
static void worker_dispose(struct WebRealm* r) {
    JSRuntime* rt=r->worker_runtime;
    r->closed=1;r->host=0;r->opaque=0;
    if(r->context){JS_SetContextOpaque(r->context,0);bridge_release(r);JS_FreeContext(r->context);}
    if(rt)JS_FreeRuntime(rt); /* Discards only this worker's pending jobs. */
    memset(r,0,sizeof(*r));
}
static void close_web(void) {
    if(busy())return;
    operation="close";
#ifdef __SDOS__
    if(sdos_context_save(node_abort_target)) {
        abort_web();release_script_stack();node_api=0;broken=0;return;
    }
    node_abort_armed=1;
#endif
    executing=1;
    for(int i=0;i<WEB_WORKER_LIMIT;i++)if(worker_realms[i].worker_runtime)worker_dispose(&worker_realms[i]);
    for(int i=0;i<WEB_REALM_LIMIT;i++)if(realms[i].context)bridge_release(&realms[i]);
    for(int i=0;i<WEB_REALM_LIMIT;i++)if(realms[i].context){
        JS_SetContextOpaque(realms[i].context,0);realms[i].closed=1;realms[i].host=0;realms[i].opaque=0;
        JS_FreeContext(realms[i].context);
    }
    if(runtime)JS_FreeRuntime(runtime);runtime=0;
    memset(realms,0,sizeof(realms));memset(worker_realms,0,sizeof(worker_realms));active_realm=0;bridge_values=0;
    web_canvas_close();
    memset(canvas_owners,0,sizeof(canvas_owners));realm_canvases=0;
    node_heap_cleanup();release_script_stack();node_api=0;executing=broken=native_work=servicing=killed=0;
    WEB_UNGUARD();
}
static int open_web(const struct KernelApi* api,web_host_call call,void* opaque) {
    if(node_api||busy()||!api||!call)return -1;
    node_api=api;last_error[0]=0;broken=native_work=servicing=killed=0;operation="open";last_pump=0;execution_epoch=0;interrupt_limit=200000;
    WEB_GUARD(-1);
    runtime=JS_NewRuntime();if(!runtime){WEB_UNGUARD();close_web();return -1;}
    if(bridge_init()){WEB_UNGUARD();close_web();return -1;}
    JS_SetMemoryLimit(runtime,web_memory_budget(api));
    /* Leave half the private stack for native browser/kernel callbacks. */
    JS_SetMaxStackSize(runtime,WEB_PRIVATE_STACK?256U*1024U:sizeof(void*)==8?48U*1024U:24U*1024U);
    JS_SetInterruptHandler(runtime,interrupted,0);
    realms[0]=(struct WebRealm){.context=JS_NewContext(runtime),.host=call,.opaque=opaque,.id=0};
    if(!realms[0].context){WEB_UNGUARD();close_web();return -1;}
    if(bind_context(&realms[0])<0){WEB_UNGUARD();close_web();return -1;}
    WEB_UNGUARD();return 0;
}
static int begin(struct WebRealm* r,u32 budget) {
    if(!runtime||broken)return entry_error("JavaScript runtime is not open");
    if(killed)return entry_error("JavaScript stopped: the page stopped responding");
    if(busy())return entry_error("JavaScript reentry is not allowed");
    /* Each independent host entry can arrive at a different native depth.
       Never refresh this guard during a JS/native callback or rejected reentry. */
    JS_UpdateStackTop(r&&r->worker_runtime?r->worker_runtime:runtime);
    event_trust_realm=0;event_trust_kind=-1;event_trust_available=0;
    /* Page scripts: the wall-clock budget and the host watchdog govern; the
       instruction cap is only a fallback for hosts without a clock. */
    active_realm=r;execution_epoch++;executing=1;interrupts=0;interrupt_limit=r&&r->worker_runtime?1000:200000;bridge_depth=bridge_operations=0;budget_ms=budget;started=node_api->uptime_ms?node_api->uptime_ms():0;entry_wall=started;return 0;
}
static void end(void){
#ifdef SDOS_WEB_DIAGNOSTICS
    if(node_api&&node_api->uptime_ms){u32 ms=(u32)(node_api->uptime_ms()-started);
        if(ms>=50)fprintf(stderr,"WEB SLOW op=%s realm=%d ms=%u interrupts=%u\n",operation?operation:"",active_realm?active_realm->id:0,ms,interrupts);
        if(ms>=1000)diag_report();else diag_sample_count=0;}
#endif
    active_realm=0;executing=0;event_trust_realm=0;event_trust_kind=-1;event_trust_available=0;}
static int frame_open(web_host_call call,void* opaque) {
    if(!call)return entry_error("Iframe host callback is required");
    if(begin(0,10000))return -1;
    operation="frame_open";
    WEB_GUARD(-1);
    reap_closed();
    struct WebRealm* r=0;
    for(int i=1;i<WEB_REALM_LIMIT;i++)if(!realms[i].context){r=&realms[i];break;}
    if(!r||next_generation>0x07ffffffU){copy_error("Iframe context limit reached");end();WEB_UNGUARD();return -1;}
    int id=(int)((next_generation++<<4)|(u32)(r-realms));
    *r=(struct WebRealm){.context=JS_NewContext(runtime),.host=call,.opaque=opaque,.id=id};
    if(!r->context){
        memset(r,0,sizeof(*r));
        JSContext* root=realms[0].context;
        if(JS_HasException(root)){JSValue e=JS_GetException(root);JS_FreeValue(root,e);}
        copy_error("Cannot allocate iframe context");id=-1;
    }
    else if(bind_context(r)<0){
        JS_SetContextOpaque(r->context,0);JS_FreeContext(r->context);memset(r,0,sizeof(*r));JS_RunGC(runtime);id=-1;
    }
    if(id>0)realm_canvases=1;
    end();WEB_UNGUARD();return id;
}
static int frame_close(int id) {
    struct WebRealm* r=find_realm(id);
    if(r&&r->worker_runtime)return entry_error("Use worker close for a worker context");
    if(id==0)return entry_error("Use close() to close the root realm");
    if(!r)return entry_error("Unknown or closed iframe realm");
    if(begin(r,10000))return -1;
    operation="frame_close";
    WEB_GUARD(-1);
    /* Opaque is also cleared: even a finalizer retaining this context cannot
       reach a later occupant of the same realm-table slot. */
    r->closed=1;r->host=0;r->opaque=0;JS_SetContextOpaque(r->context,0);active_realm=0;
    bridge_release(r);
    close_realm_canvases(id);
    reap_closed();end();WEB_UNGUARD();return 0;
}
static int frame_eval(int,const char*,usize,const char*);
static int frame_call(int,const char*,const char*,const double*,usize,const u8*,usize);
static int frame_eval_impl(int id,const char* source,usize length,const char* name) {
    struct WebRealm* r=find_realm(id);
    /* Initial script parsing/setup is slower than a frame, especially in TCG. */
    if(!r)return entry_error("Unknown or closed iframe realm");
    if(!source||length>(r->worker_runtime?256U*1024U:4U*1024U*1024U))return entry_error("Invalid JavaScript source buffer or size");
    if(begin(r,r->worker_runtime?100:60000))return -1;
    JSContext* context=r->context;
    operation=name?name:"script";
    WEB_GUARD(-1);
    int rc=result(context,JS_Eval(context,source,length,name?name:"page",JS_EVAL_TYPE_GLOBAL));
    end();WEB_UNGUARD();return rc;
}
static int frame_call_impl(int id,const char* name,const char* text,const double* numbers,usize count,const u8* bytes,usize size) {
    struct WebRealm* r=find_realm(id);
    if(!r)return entry_error("Unknown or closed iframe realm");
    if(!name||(count&&!numbers)||(!bytes&&size)||count>8192)return entry_error("Invalid JavaScript callback arguments");
    /* Downloaded scripts can execute from a message/promise callback rather
       than the initial evaluator. Keep the same finite window budget there;
       interrupt polling still services the UI and limits instructions. */
    if(begin(r,r->worker_runtime?100:60000))return -1;
    JSContext* context=r->context;
    operation=name;
    WEB_GUARD(-1);
    int event_kind=event_entry_index(name);
    int trusted_entry=event_kind>=0&&JS_IsFunction(context,r->event_entries[event_kind]);
    /* Bind platform handlers privately during bootstrap. Replacing a public
       __message property must not turn a genuine host delivery into a forged
       trusted event with script-chosen origin/source or data. */
    JSValue g=JS_GetGlobalObject(context),fn=trusted_entry?JS_DupValue(context,r->event_entries[event_kind]):JS_GetPropertyStr(context,g,name);
    JSValue args[3]={JS_UNDEFINED,JS_UNDEFINED,JS_UNDEFINED};int rc;
    if(JS_IsException(fn))goto failed;
    args[0]=JS_NewString(context,text?text:"");args[1]=JS_NewArray(context);
    if(JS_IsException(args[0])||JS_IsException(args[1]))goto failed;
    for(usize i=0;i<count;i++)if(JS_SetPropertyUint32(context,args[1],i,JS_NewFloat64(context,numbers[i]))<0)goto failed;
    if(bytes){args[2]=JS_NewArrayBufferCopy(context,bytes,size);if(JS_IsException(args[2]))goto failed;}
    event_trust_realm=trusted_entry?r:0;event_trust_kind=event_kind;event_trust_available=trusted_entry;
    JSValue returned=JS_Call(context,fn,g,3,args);
    event_trust_available=0;event_trust_realm=0;event_trust_kind=-1;
    rc=result(context,returned);
    goto done;
failed:
    rc=result(context,JS_EXCEPTION);
done:
    for(int i=0;i<3;i++)JS_FreeValue(context,args[i]);
    JS_FreeValue(context,fn);JS_FreeValue(context,g);end();WEB_UNGUARD();return rc;
}
static int evaluate(const char* source,usize length,const char* name){return frame_eval(0,source,length,name);}
static int call_web(const char* name,const char* text,const double* numbers,usize count,const u8* bytes,usize size){return frame_call(0,name,text,numbers,count,bytes,size);}
static int jobs_impl(void) {
    if(begin(0,60000))return -1;
    operation="Promise jobs";
    WEB_GUARD(-1);
    int rc=0;JSContext* ctx;
    u32 slice_started=node_api->uptime_ms?node_api->uptime_ms():0;
    for(int i=0;i<128&&JS_IsJobPending(runtime);i++) {
        /* A failed/runaway job cannot spend another context's CPU budget.
           The independent wall-time slice still bounds the whole FIFO batch. */
        interrupts=0;started=node_api->uptime_ms?node_api->uptime_ms():0;
        ctx=0;
        if(JS_ExecutePendingJob(runtime,&ctx)<0){
            if(ctx){
                /* Closed realm errors cannot poison its siblings. Keep the
                   first live error, but service the other FIFO jobs fairly. */
                if(context_realm(ctx)&&!rc){rc=result(ctx,JS_EXCEPTION);memcpy(first_job_error,last_error,sizeof(last_error));}
                else {JSValue e=JS_GetException(ctx);JS_FreeValue(ctx,e);}
            }else{
                /* Live realms hold a context reference. QuickJS only returns
                   NULL here for a retired realm's final queued reference. */
                JSValue e=JS_GetException(realms[0].context);JS_FreeValue(realms[0].context,e);
            }
        }
        web_service_pump();
        if(node_api->uptime_ms&&(u32)(node_api->uptime_ms()-slice_started)>=16)break;
    }
    if(rc)memcpy(last_error,first_job_error,sizeof(last_error));
    reap_closed();end();WEB_UNGUARD();return rc;
}
struct WebStackCall {
    int kind,id;
    const char *name,*text;
    const double* numbers;
    const u8* bytes;
    usize count,size;
};
static int worker_jobs_impl(int id) {
    struct WebRealm* r=find_realm(id);
    if(!r||!r->worker_runtime)return entry_error("Unknown or closed worker");
    if(begin(r,20))return -1;
    operation="Worker Promise jobs";WEB_GUARD(-1);
    int rc=0;JSContext* ctx=0;
    for(unsigned i=0;i<32&&JS_IsJobPending(r->worker_runtime);i++){
        if(JS_ExecutePendingJob(r->worker_runtime,&ctx)<0){rc=result(ctx?ctx:r->context,JS_EXCEPTION);break;}
        web_service_pump();
        if(node_api->uptime_ms&&(u32)(node_api->uptime_ms()-started)>=20)break;
    }
    end();WEB_UNGUARD();return rc;
}
static int dispatch_script(void* opaque) {
    struct WebStackCall* c=opaque;
    if(c->kind==0)return frame_eval_impl(c->id,c->text,c->size,c->name);
    if(c->kind==1)return frame_call_impl(c->id,c->name,c->text,c->numbers,c->count,c->bytes,c->size);
    if(c->kind==3)return worker_jobs_impl(c->id);
    return jobs_impl();
}
static int run_script(struct WebStackCall* c) {
    if(!runtime||broken)return entry_error("JavaScript runtime is not open");
    /* Reject reentry before switching: the private stack is already in use. */
    if(busy())return entry_error("JavaScript reentry is not allowed");
#if WEB_PRIVATE_STACK
    if(!script_stack){
        script_stack=node_api->mem_alloc(WEB_STACK_BYTES);
        if(!script_stack)return entry_error("Cannot allocate JavaScript execution stack");
        memset(script_stack,0xA7,64);
    }
    int rc=web_stack_enter(dispatch_script,c,script_stack+WEB_STACK_BYTES);
    for(unsigned i=0;i<64;i++)if(script_stack[i]!=0xA7){broken=1;return entry_error("JavaScript native stack exhausted");}
    return rc;
#else
    return dispatch_script(c);
#endif
}
static int frame_eval(int id,const char* source,usize length,const char* name) {
    struct WebStackCall c={.id=id,.text=source,.size=length,.name=name};return run_script(&c);
}
static int frame_call(int id,const char* name,const char* text,const double* numbers,usize count,const u8* bytes,usize size) {
    struct WebStackCall c={.kind=1,.id=id,.name=name,.text=text,.numbers=numbers,.count=count,.bytes=bytes,.size=size};return run_script(&c);
}
static int jobs(void) {struct WebStackCall c={.kind=2};return run_script(&c);}
static int worker_open(web_host_call call,void* opaque) {
    if(!call)return entry_error("Worker host callback is required");
    if(begin(0,100))return -1;
    operation="worker_open";WEB_GUARD(-1);
    struct WebRealm* r=0;
    for(int i=0;i<WEB_WORKER_LIMIT;i++)if(!worker_realms[i].worker_runtime){r=&worker_realms[i];break;}
    if(!r||next_generation>0x07ffffffU){copy_error("Worker context limit reached");end();WEB_UNGUARD();return -1;}
    int id=(int)((next_generation++<<4)|(u32)(r-worker_realms+1));
    *r=(struct WebRealm){.worker_runtime=JS_NewRuntime(),.host=call,.opaque=opaque,.id=id};
    if(!r->worker_runtime)goto failed;
    JS_SetMemoryLimit(r->worker_runtime,8U*1024U*1024U);
    JS_SetCanBlock(r->worker_runtime,0);
    JS_SetMaxStackSize(r->worker_runtime,WEB_PRIVATE_STACK?256U*1024U:sizeof(void*)==8?48U*1024U:24U*1024U);
    JS_SetInterruptHandler(r->worker_runtime,interrupted,0);
    r->context=JS_NewContext(r->worker_runtime);
    if(!r->context||bind_context(r)<0)goto failed;
    end();WEB_UNGUARD();return id;
failed:
    worker_dispose(r);copy_error("Cannot allocate worker runtime/context");end();WEB_UNGUARD();return -1;
}
static int worker_eval(int id,const char* source,usize length,const char* name) {
    struct WebRealm* r=find_realm(id);
    if(!r||!r->worker_runtime)return entry_error("Unknown or closed worker");
    return frame_eval(id,source,length,name);
}
static int worker_call(int id,const char* name,const char* text,const double* numbers,usize count,const u8* bytes,usize size) {
    struct WebRealm* r=find_realm(id);
    if(!r||!r->worker_runtime)return entry_error("Unknown or closed worker");
    return frame_call(id,name,text,numbers,count,bytes,size);
}
static int worker_jobs(int id){struct WebStackCall c={.kind=3,.id=id};return run_script(&c);}
static int worker_close(int id) {
    struct WebRealm* r=find_realm(id);
    if(!r||!r->worker_runtime)return entry_error("Unknown or closed worker");
    if(begin(r,100))return -1;
    operation="worker_close";WEB_GUARD(-1);active_realm=0;worker_dispose(r);end();WEB_UNGUARD();return 0;
}
static const char* error_text(void){return last_error;}
static int image_upload(int id,int w,int h,const u32* data) {
    /* Lazy image preparation is allowed, but a pump cannot mutate live raster
       inputs or release the destination while a command is suspended. */
    if(servicing||!runtime||broken||id<=0)return -1;
    struct CanvasOwner* owner=canvas_owner(id,0,0);
    struct WebRealm* r=active_realm;
    if(!r){
        if(executing||native_work)return -1;
        r=owner?find_realm(owner->realm):find_realm(0);
    }
    if(!r||r->closed||(owner&&!canvas_owned(owner,r)))return -1;
    if(r->worker_runtime)return -1;
    if(!w&&!h&&!data){if(owner)canvas_owner_release(owner,0);return 0;}
    if(!data||w<1||h<1||w>2048||h>2048)return -1;
    /* New multi-realm uploads must be tied to an Image request or an active
       realm callback. A stale asynchronous completion cannot recreate an ID
       removed by frame_close, even if the parent's frame struct was recycled. */
    if(!owner&&!active_realm&&realm_canvases)return -1;
    int fresh=!owner;
    if(!owner)owner=canvas_owner(id,1,r->id);
    if(!owner)return -1;
    double dimensions[]={raster_id(owner),w,h};
    int rc=web_canvas_command("canvas-create","",dimensions,3,0,0);
    if(!rc){
        owner->materialized=1;
        rc=web_canvas_command("canvas-upload","",dimensions,1,(const u8*)data,(usize)w*h*4);
    }
    if(rc&&fresh)canvas_owner_release(owner,1);
    return rc;
}
static const struct WebApi api={3,open_web,evaluate,call_web,jobs,close_web,error_text,canvas_pixels,image_upload,frame_open,frame_eval,frame_call,frame_close};
const struct WebApi* sdweb_api(void){return &api;}
static const struct WebWorkerApi worker_api={1,worker_open,worker_eval,worker_call,worker_jobs,worker_close,error_text};
const struct WebWorkerApi* sdworker_api(void){return &worker_api;}
