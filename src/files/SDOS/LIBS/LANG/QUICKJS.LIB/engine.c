#include "node_host.h"
#include "quickjs.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define FILE_LIMIT (16U*1024U*1024U)
struct Rejection {JSValue promise,reason;};
struct RunState {
    int exit_requested,exit_code,cancelled;
    JSRuntime* rt;JSContext* ctx;
    unsigned rejection_count;
    struct Rejection rejections[64];
    int rejection_overflow;
};
static struct RunState state;
static void rejected(JSContext* ctx,JSValueConst promise,JSValueConst reason,JS_BOOL handled,void* opaque) {
    (void)opaque;
    for(unsigned i=0;i<state.rejection_count;i++) {
        if(JS_VALUE_GET_PTR(state.rejections[i].promise)==JS_VALUE_GET_PTR(promise)) {
            if(handled) {
                JS_FreeValue(ctx,state.rejections[i].promise);JS_FreeValue(ctx,state.rejections[i].reason);
                state.rejections[i]=state.rejections[--state.rejection_count];
            }
            return;
        }
    }
    if(handled)return;
    if(state.rejection_count==64){state.rejection_overflow=1;return;}
    struct Rejection* r=&state.rejections[state.rejection_count++];
    r->promise=JS_DupValue(ctx,promise);r->reason=JS_DupValue(ctx,reason);
}
static JSValue error(JSContext* ctx,const char* code,const char* message) {
    JSValue e=JS_NewError(ctx);if(JS_IsException(e))return e;
    JS_SetPropertyStr(ctx,e,"code",JS_NewString(ctx,code));JS_SetPropertyStr(ctx,e,"message",JS_NewString(ctx,message));return JS_Throw(ctx,e);
}
static char* read_file(const char* path,unsigned* size) {
    usize length,got;
    if(!node_api->fs_get_file_size || node_api->fs_get_file_size(path,&length) || length>FILE_LIMIT)return 0;
    char* data=malloc(length+1);if(!data)return 0;
    for(unsigned offset=0;offset<length;) {
        unsigned n=length-offset;if(n>16384)n=16384;
        if(node_api->fs_read_area(path,offset,data+offset,n,&got) || !got || got>n){free(data);return 0;}
        offset+=got;
    }
    data[length]=0;*size=length;return data;
}
static const char* path_argument(JSContext* ctx,JSValueConst v) {
    size_t length;const char* path=JS_ToCStringLen(ctx,&length,v);
    if(!path)return 0;
    if(!length || length>1023 || strlen(path)!=length){JS_FreeCString(ctx,path);error(ctx,"EINVAL","Invalid SDOS path");return 0;}
    return path;
}
enum {N_PRINT,N_READ,N_WRITE,N_STAT,N_LIST,N_MKDIR,N_RMDIR,N_UNLINK,N_RENAME,N_ENCODE,N_DECODE,N_NOW,N_POLL,N_EXIT};
static int interrupt(JSRuntime* rt,void* opaque) {
    (void)rt;(void)opaque;
    if(state.exit_requested || state.cancelled)return 1;
    if(node_api->read_char_nonblock && node_api->read_char_nonblock()==27)state.cancelled=1;
    return state.cancelled;
}
static JSValue native(JSContext* ctx,JSValueConst self,int argc,JSValueConst* argv,int op) {
    (void)self;
    JSValueConst first=argc?argv[0]:JS_UNDEFINED;
    if(op==N_NOW){unsigned ms=node_milliseconds();if(ms==0xffffffffU)return error(ctx,"EIO","RTC clock unavailable");return JS_NewFloat64(ctx,ms);}
    if(op==N_POLL) {
        if(interrupt(0,0))return error(ctx,"EINTR","Script interrupted");
        if(node_api->net_poll)node_api->net_poll();
        if(node_api->yield)node_api->yield();
        sdos_cpu_relax();return JS_UNDEFINED;
    }
    if(op==N_EXIT) {int32_t code=0;if(argc && JS_ToInt32(ctx,&code,first))return JS_EXCEPTION;state.exit_requested=1;state.exit_code=code;return error(ctx,"SDOS_EXIT","process.exit");}
    if(op==N_PRINT || op==N_ENCODE) {
        size_t n;const char* s=JS_ToCStringLen(ctx,&n,first);if(!s)return JS_EXCEPTION;
        JSValue result=JS_UNDEFINED;
        if(op==N_ENCODE)result=JS_NewArrayBufferCopy(ctx,(const uint8_t*)s,n);
        else for(size_t i=0;i<n;i++)node_api->put_char(s[i]);
        JS_FreeCString(ctx,s);return result;
    }
    if(op==N_WRITE || op==N_DECODE) {
        int base=op==N_WRITE?1:0;
        if(argc<base+3)return JS_ThrowTypeError(ctx,"Expected buffer, offset and length");
        size_t size;uint8_t* bytes=JS_GetArrayBuffer(ctx,&size,argv[base]);
        if(!bytes && JS_HasException(ctx))return JS_EXCEPTION;
        uint64_t offset,length;
        if(JS_ToIndex(ctx,&offset,argv[base+1]) || JS_ToIndex(ctx,&length,argv[base+2]))return JS_EXCEPTION;
        if(offset>size || length>size-offset || length>FILE_LIMIT)return JS_ThrowRangeError(ctx,"Buffer range out of bounds");
        if(op==N_DECODE)return JS_NewStringLen(ctx,bytes?(const char*)bytes+(size_t)offset:"",(size_t)length);
        const char* path=path_argument(ctx,first);if(!path)return JS_EXCEPTION;
        int append=argc>4?JS_ToBool(ctx,argv[4]):0;
        int rc=append?node_api->fs_append_file(path,bytes?bytes+(size_t)offset:0,(usize)length):node_api->fs_write_file(path,bytes?bytes+(size_t)offset:0,(usize)length);
        JS_FreeCString(ctx,path);return rc?error(ctx,"EIO","File write failed"):JS_UNDEFINED;
    }
    const char* path=path_argument(ctx,first);if(!path)return JS_EXCEPTION;
    JSValue result=JS_UNDEFINED;
    if(op==N_READ) {
        unsigned size=0;char* bytes=read_file(path,&size);
        if(!bytes)result=error(ctx,node_api->fs_is_file(path)?"EIO":"ENOENT","Cannot read file (16 MiB per-file limit)");
        else {result=JS_NewArrayBufferCopy(ctx,(const uint8_t*)bytes,size);free(bytes);}
    } else if(op==N_STAT) {
        int dir=node_api->fs_is_dir(path),file=node_api->fs_is_file(path);usize size=0;
        if(!dir && !file)result=JS_NULL;
        else {
            if(file)node_api->fs_get_file_size(path,&size);
            result=JS_NewObject(ctx);JS_SetPropertyStr(ctx,result,"directory",JS_NewBool(ctx,dir));JS_SetPropertyStr(ctx,result,"size",JS_NewUint32(ctx,size));
        }
    } else if(op==N_LIST) {
        if(!node_api->fs_is_dir(path))result=error(ctx,"ENOTDIR","Not a directory");
        else {
            result=JS_NewArray(ctx);
            for(unsigned i=0;i<65536;i++) {
                struct FsDirEntry e;if(!node_api->fs_list_dir(path,i,&e))break;
                if(JS_SetPropertyUint32(ctx,result,i,JS_NewString(ctx,e.name))<0)break;
            }
        }
    } else {
        int rc=-1;
        if(op==N_MKDIR)rc=node_api->fs_mkdir(path);
        else if(op==N_RMDIR)rc=node_api->fs_rmdir(path);
        else if(op==N_UNLINK)rc=node_api->fs_delete_file(path);
        else if(op==N_RENAME && argc>1) {
            const char* to=path_argument(ctx,argv[1]);if(to){rc=node_api->fs_rename(path,to);JS_FreeCString(ctx,to);}else result=JS_EXCEPTION;
        }
        if(rc && !JS_IsException(result))result=error(ctx,"EIO","Filesystem operation failed");
    }
    JS_FreeCString(ctx,path);return result;
}
static void report_exception(JSContext* ctx) {
    JSValue e=JS_GetException(ctx),stack=JS_IsObject(e)?JS_GetPropertyStr(ctx,e,"stack"):JS_UNDEFINED;
    const char* s=JS_ToCString(ctx,e);if(s){node_api->print(s);node_api->print("\n");JS_FreeCString(ctx,s);}
    if(!JS_IsUndefined(stack)) {s=JS_ToCString(ctx,stack);if(s){node_api->print(s);node_api->print("\n");JS_FreeCString(ctx,s);}}
    JS_FreeValue(ctx,stack);JS_FreeValue(ctx,e);
}
static int evaluate(JSContext* ctx,const char* code,size_t length,const char* name) {
    JSValue v=JS_Eval(ctx,code,length,name,JS_EVAL_TYPE_GLOBAL);int failed=JS_IsException(v);
    if(failed && !state.exit_requested)report_exception(ctx);
    JS_FreeValue(ctx,v);return failed?-1:0;
}
static void set_string(JSContext* ctx,JSValue object,const char* name,const char* text){JS_SetPropertyStr(ctx,object,name,JS_NewString(ctx,text));}
static int execute(const char* filename,const char* source,const char* arguments) {
    state.rt=JS_NewRuntime();if(!state.rt)return -1;
    JS_SetMemoryLimit(state.rt,32U*1024U*1024U);JS_SetMaxStackSize(state.rt,sizeof(void*)==8?64U*1024U:24U*1024U);
    JS_SetHostPromiseRejectionTracker(state.rt,rejected,0);
    JS_SetInterruptHandler(state.rt,interrupt,0);state.ctx=JS_NewContext(state.rt);if(!state.ctx)return -1;
    JSContext* ctx=state.ctx;JSValue global=JS_GetGlobalObject(ctx),host=JS_NewObject(ctx);
    static const char* names[]={"print","read","write","stat","list","mkdir","rmdir","unlink","rename","encode","decode","now","poll","exit"};
    for(unsigned i=0;i<sizeof(names)/sizeof(names[0]);i++)JS_SetPropertyStr(ctx,host,names[i],JS_NewCFunctionMagic(ctx,native,names[i],1,JS_CFUNC_generic_magic,(int)i));
    set_string(ctx,host,"filename",filename);set_string(ctx,host,"arguments",arguments?arguments:"");
    set_string(ctx,host,"arch",sizeof(void*)==8?"x64":"ia32");
    JS_SetPropertyStr(ctx,host,"evalSource",source?JS_NewString(ctx,source):JS_NULL);
    JS_SetPropertyStr(ctx,global,"__sdos",host);JS_FreeValue(ctx,global);
    unsigned size;char* bootstrap=read_file("/SDOS/PROGRAMS/SDNODE/NODE.JS",&size);
    if(!bootstrap){node_api->print("NODE: missing /SDOS/PROGRAMS/SDNODE/NODE.JS\n");return -1;}
    int rc=evaluate(ctx,bootstrap,size,"/SDOS/PROGRAMS/SDNODE/NODE.JS");free(bootstrap);if(rc)return rc;
    for(;;) {
        if(interrupt(0,0))return -1;
        JSContext* job_ctx=0;
        while(JS_IsJobPending(state.rt)) {
            if(JS_ExecutePendingJob(state.rt,&job_ctx)<0){if(!state.exit_requested)report_exception(job_ctx);return -1;}
            if(interrupt(0,0))return -1;
        }
        JSValue g=JS_GetGlobalObject(ctx),tick=JS_GetPropertyStr(ctx,g,"__sdos_tick");
        JSValue result=JS_Call(ctx,tick,g,0,0);JS_FreeValue(ctx,tick);JS_FreeValue(ctx,g);
        if(JS_IsException(result)){if(!state.exit_requested)report_exception(ctx);return -1;}
        int pending=JS_ToBool(ctx,result);JS_FreeValue(ctx,result);
        if(!pending && !JS_IsJobPending(state.rt))break;
    }
    if(state.rejection_count || state.rejection_overflow) {
        node_api->print("NODE: unhandled Promise rejection.\n");
        if(state.rejection_count){JS_Throw(ctx,JS_DupValue(ctx,state.rejections[0].reason));report_exception(ctx);}
        return -1;
    }
    JSValue g=JS_GetGlobalObject(ctx),process=JS_GetPropertyStr(ctx,g,"process");
    JSValue exit_code=JS_GetPropertyStr(ctx,process,"exitCode");int32_t code=0;
    int rc_exit=JS_ToInt32(ctx,&code,exit_code);
    JS_FreeValue(ctx,exit_code);JS_FreeValue(ctx,process);JS_FreeValue(ctx,g);
    return rc_exit?-1:code;
}
int sdnode_run(const struct KernelApi* api,const char* filename,const char* source,const char* arguments) {
    if(node_api || !api || !filename)return -1;
#if defined(__SDOS__) && defined(__x86_64__)
    unsigned char fpu[512] __attribute__((aligned(16)));unsigned mxcsr=0x1f80;
    __asm__ volatile("fxsave %0; fninit; ldmxcsr %1":"=m"(fpu):"m"(mxcsr):"memory");
#elif defined(__SDOS__) && defined(__i386__)
    unsigned cr0;unsigned char fpu[108] __attribute__((aligned(16)));unsigned short cw=0x027f;
    __asm__ volatile("mov %%cr0,%0":"=r"(cr0));unsigned enabled=(cr0&~12U)|2U;
    __asm__ volatile("mov %0,%%cr0"::"r"(enabled):"memory");
    __asm__ volatile("fnsave %0; fninit; fldcw %1":"=m"(fpu):"m"(cw):"memory");
#endif
    node_api=api;memset(&state,0,sizeof(state));node_clock_reset();node_abort_armed=1;
    volatile int result=-1;
    if(!sdos_context_save(node_abort_target)) {
        result=execute(filename,source,arguments);
        for(unsigned i=0;i<state.rejection_count;i++) {
            JS_FreeValue(state.ctx,state.rejections[i].promise);JS_FreeValue(state.ctx,state.rejections[i].reason);
        }
        state.rejection_count=0;
        if(state.ctx)JS_FreeContext(state.ctx);
        state.ctx=0;
        if(state.rt)JS_FreeRuntime(state.rt);
        state.rt=0;
    } else api->print("NODE: JavaScript engine aborted; allocations released.\n");
    node_abort_armed=0;
    if(state.cancelled)api->print("NODE: interrupted (Escape).\n");
    if(state.exit_requested)result=state.exit_code;
    node_heap_cleanup();node_api=0;
#if defined(__SDOS__) && defined(__x86_64__)
    __asm__ volatile("fxrstor %0"::"m"(fpu):"memory");
#elif defined(__SDOS__) && defined(__i386__)
    __asm__ volatile("frstor %0"::"m"(fpu):"memory");
    __asm__ volatile("mov %0,%%cr0"::"r"(cr0):"memory");
#endif
    return result;
}
