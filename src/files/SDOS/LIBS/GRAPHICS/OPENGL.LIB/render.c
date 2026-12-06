#include "sdgl.h"
static unsigned char rgb(unsigned char r,unsigned char g,unsigned char b) {
    return (unsigned char)(16+((r*5+127)/255)*36+((g*5+127)/255)*6+(b*5+127)/255);
}
static int create(struct SdGlContext* c,unsigned char* pixels,unsigned short* depth,int w,int h) {
    if(!c || !pixels || !depth || w<1 || h<1 || w>1024 || h>1024)return -1;
    unsigned char* p=(unsigned char*)c;for(unsigned i=0;i<sizeof(*c);i++)p[i]=0;
    c->pixels=pixels;c->depth=depth;c->width=w;c->height=h;c->color=231;c->clear_color=16;return 0;
}
static void clear_color(struct SdGlContext* c,unsigned char r,unsigned char g,unsigned char b){c->clear_color=rgb(r,g,b);}
static void clear(struct SdGlContext* c,unsigned mask) {
    if(c->mode){c->error=SDGL_INVALID_OPERATION;return;}
    if((c->device.capabilities&SDGL_DEVICE_GPU_TRIANGLES) && mask!=(SDGL_COLOR_BUFFER_BIT|SDGL_DEPTH_BUFFER_BIT)) {
        c->error=SDGL_INVALID_OPERATION;return;
    }
    if((mask&SDGL_COLOR_BUFFER_BIT) && c->device.version && !c->device_failed && c->device.clear(c->device.state,(unsigned)c->clear_color)) {
        c->device_failed=1;c->error=SDGL_DEVICE_LOST;
    }
    if(c->device.capabilities&SDGL_DEVICE_GPU_TRIANGLES)return;
    for(int i=0;i<c->width*c->height;i++) {
        if((mask&SDGL_COLOR_BUFFER_BIT) && !c->device.version)c->pixels[i]=(unsigned char)c->clear_color;
        if(mask&SDGL_DEPTH_BUFFER_BIT)c->depth[i]=65535;
    }
}
static void color(struct SdGlContext* c,unsigned char r,unsigned char g,unsigned char b){c->color=rgb(r,g,b);}
static void begin(struct SdGlContext* c,int mode) {
    if(c->mode){c->error=SDGL_INVALID_OPERATION;return;}
    if(mode!=SDGL_TRIANGLES){c->error=SDGL_INVALID_VALUE;return;}
    c->mode=mode;c->count=0;
}
static int edge(struct SdGlVertex a,struct SdGlVertex b,int x,int y){return (x-a.x)*(b.y-a.y)-(y-a.y)*(b.x-a.x);}
static int min(int a,int b){return a<b?a:b;}
static int max(int a,int b){return a>b?a:b;}
static void span(struct SdGlContext* c,int x,int y,int count) {
    if(count && !c->device_failed && c->device.span(c->device.state,x,y,count,(unsigned)c->color)) {
        c->device_failed=1;c->error=SDGL_DEVICE_LOST;
    }
}
static void triangle(struct SdGlContext* c) {
    if(c->device.capabilities&SDGL_DEVICE_GPU_TRIANGLES) {
        if(!c->device_failed && c->device.triangle(c->device.state,(const int*)c->vertices,(unsigned)c->color)) {
            c->device_failed=1;c->error=SDGL_DEVICE_LOST;
        }
        return;
    }
    struct SdGlVertex a=c->vertices[0],b=c->vertices[1],d=c->vertices[2];
    int area=edge(a,b,d.x,d.y);if(!area)return;
    if(area<0){struct SdGlVertex t=a;a=b;b=t;area=-area;}
    int x0=max(0,min(a.x,min(b.x,d.x))),x1=min(c->width-1,max(a.x,max(b.x,d.x)));
    int y0=max(0,min(a.y,min(b.y,d.y))),y1=min(c->height-1,max(a.y,max(b.y,d.y)));
    /* 10-bit depth and bounded 1024x1024 coordinates keep barycentric
       products within 32 bits, avoiding freestanding 64-bit division. */
    for(int y=y0;y<=y1;y++) {
        int run=-1;
        for(int x=x0;x<=x1;x++) {
            int wa=edge(b,d,x,y),wb=edge(d,a,x,y),wd=edge(a,b,x,y),visible=0;
            if(wa>=0 && wb>=0 && wd>=0) {
                unsigned z=((unsigned)wa*(unsigned)a.z+(unsigned)wb*(unsigned)b.z+(unsigned)wd*(unsigned)d.z)/(unsigned)area;
                int at=y*c->width+x;
                if(z<c->depth[at]) {
                    c->depth[at]=(unsigned short)z;visible=1;
                    if(!c->device.version)c->pixels[at]=(unsigned char)c->color;
                }
            }
            if(c->device.version) {
                if(visible && run<0)run=x;
                if(!visible && run>=0){span(c,run,y,x-run);run=-1;}
            }
        }
        if(run>=0)span(c,run,y,x1+1-run);
    }
}
static void vertex(struct SdGlContext* c,int x,int y,int z) {
    if(!c->mode){c->error=SDGL_INVALID_OPERATION;return;}
    if(x<-65536 || x>65536 || y<-65536 || y>65536 || z<-65536 || z>65536) {
        c->error=SDGL_INVALID_VALUE;c->count=-3;return;
    }
    if(c->count<0)return;
    c->vertices[c->count++]=(c->device.capabilities&SDGL_DEVICE_GPU_TRIANGLES)?
        (struct SdGlVertex){x,y,z}:
        (struct SdGlVertex){(x+65536)*(c->width-1)/131072,(65536-y)*(c->height-1)/131072,(z+65536)/128};
    if(c->count==3){triangle(c);c->count=0;}
}
static void end(struct SdGlContext* c){if(!c->mode)c->error=SDGL_INVALID_OPERATION;c->mode=0;c->count=0;}
static int error(struct SdGlContext* c){int e=c->error;c->error=0;return e;}
static int attach(struct SdGlContext* c,const struct SdGlDevice* d) {
    if(!c || c->mode || c->device.version || !d || d->version!=2 || !(d->capabilities&SDGL_DEVICE_GPU_PIXELS) || !d->clear || !d->readback || !d->close)return -1;
    if(d->capabilities&SDGL_DEVICE_GPU_TRIANGLES){if(!d->triangle)return -1;}
    else if(!d->span)return -1;
    c->device=*d;return 0;
}
static int finish(struct SdGlContext* c) {
    if(!c || c->mode)return -1;
    if(c->device_failed)return -1;
    if(c->device.version && c->device.readback(c->device.state,c->pixels,c->width)) {
        c->device_failed=1;c->error=SDGL_DEVICE_LOST;return -1;
    }
    return 0;
}
static const struct SdGlApi api={3,0,"SDOS miniGL / optional Hainan GCN shader renderer",create,clear_color,clear,color,begin,vertex,end,error,attach,finish};
const struct SdGlApi* sdgl_api(void){return &api;}
