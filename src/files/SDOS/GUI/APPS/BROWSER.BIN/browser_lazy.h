/* Compressed assets not yet used by a Canvas stay compressed. This is a
   page-local, bounded cache, never a cross-user or persistent HTTP cache. */
#define JS_LAZY_LIMIT (256U*1024U*1024U)
struct JsLazyImage {int id;u8* data;usize size;};
static struct JsLazyImage* js_lazy;
static usize js_lazy_bytes;
#ifdef SDOS_BROWSER_SVC
/* i686: the probes live in BROWSVC.LIB; 0 keeps eager decoding. */
static int js_lazy_dimensions(const u8* p,usize size,u32* w,u32* h) {
    return g_svc?g_svc->image_dimensions(p,size,w,h):0;
}
#else
#include "browser_image_probe.h"
#endif
static void js_lazy_clear(void) {
    if(!js_lazy)return;
    for(unsigned i=0;i<160;i++){if(js_lazy[i].data&&js_kernel)js_kernel->mem_free(js_lazy[i].data);js_lazy[i]=(struct JsLazyImage){0};}
    js_kernel->mem_free(js_lazy);js_lazy=0;
    js_lazy_bytes=0;
}
static void js_lazy_clear_range(int low,int high) {
    if(!js_lazy)return;
    for(unsigned i=0;i<160;i++)if(js_lazy[i].data&&js_lazy[i].id>=low&&js_lazy[i].id<high){
        js_lazy_bytes-=js_lazy[i].size*2;js_kernel->mem_free(js_lazy[i].data);js_lazy[i]=(struct JsLazyImage){0};
    }
}
static int js_lazy_store(int id,struct HttpResponse* response,double* dimensions) {
    u32 w,h;
    if(!js||js->version<2||!js->image_upload||!js_lazy_dimensions((u8*)response->body,response->body_length,&w,&h))return 0;
    /* Responses grow geometrically. Charge twice their size for spare capacity. */
    if(response->body_length>(JS_LAZY_LIMIT-js_lazy_bytes)/2)return 0;
    if(js_kernel->system_usage){struct SystemUsage usage;
        if(!js_kernel->system_usage(&usage,sizeof(usage))&&usage.heap_free<64U*1024U*1024U)return 0;}
    if(!js_lazy){
        js_lazy=js_kernel->mem_alloc(sizeof(*js_lazy)*160);if(!js_lazy)return 0;
        for(unsigned i=0;i<160;i++)js_lazy[i]=(struct JsLazyImage){0};
    }
    int slot=-1;
    for(unsigned i=0;i<160;i++){if(js_lazy[i].data&&js_lazy[i].id==id){slot=(int)i;break;}if(!js_lazy[i].data&&slot<0)slot=(int)i;}
    if(slot>=0){unsigned i=(unsigned)slot;
        js->image_upload(id,0,0,0);
        if(js_lazy[i].data){js_lazy_bytes-=js_lazy[i].size*2;js_kernel->mem_free(js_lazy[i].data);}
        js_lazy[i]=(struct JsLazyImage){id,(u8*)response->body,response->body_length};
        js_lazy_bytes+=response->body_length*2;response->body=0;response->body_length=0;
        dimensions[1]=w;dimensions[2]=h;return 1;
    }
    return 0;
}
static void js_lazy_yield(void) {js_network_poll_io();browser_cursor_service();if(js_kernel->yield)js_kernel->yield();}
static int js_lazy_prepare(int id) {
    for(unsigned i=0;js_lazy&&i<160;i++)if(js_lazy[i].data&&js_lazy[i].id==id){
        struct JsLazyImage image=js_lazy[i];js_lazy[i]=(struct JsLazyImage){0};js_lazy_bytes-=image.size*2;
        if(!js_image_pins_tried){js_image_pins_tried=1;
            js_image_pins[0]=js_kernel->lib_open("/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB");
            js_image_pins[1]=js_kernel->lib_open("/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB");}
        struct KernelApi decode_api=*js_kernel;decode_api.yield=js_lazy_yield;
        struct BrowserBitmap bitmap={0};
        int rc=decode_image_with_library(&decode_api,image.data,image.size,512,512,&bitmap);
        js_kernel->mem_free(image.data);
        if(!rc){
            usize size=(usize)bitmap.width*bitmap.height;u32* pixels=js_kernel->mem_alloc(size*4);
            if(!pixels)rc=-1;
            else {
                for(usize j=0;j<size;j++){
                    unsigned p=bitmap.pixels[j],rgb;
                    if(p>=232){unsigned v=8+(p-232)*10;rgb=v*0x10101;}
                    else if(p>=16){p-=16;rgb=((p/36)*51<<16)|(((p/6)%6)*51<<8)|((p%6)*51);}
                    else rgb=p?0xffffff:0;
                    pixels[j]=rgb|((u32)(bitmap.alpha?bitmap.alpha[j]:255)<<24);
                }
                rc=js->image_upload(id,(int)bitmap.width,(int)bitmap.height,pixels);js_kernel->mem_free(pixels);
            }
            browser_bitmap_destroy(js_kernel,&bitmap);
        }
        if(rc)browser_debug_log(2,"Deferred image decode failed; image could not be drawn.");
        return rc;
    }
    int w,h;return js&&js->canvas(id,&w,&h)?0:-1;
}
