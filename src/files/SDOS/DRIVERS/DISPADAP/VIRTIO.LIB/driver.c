#include "display_surface.h"
#include "virtio_mmio.h"
static struct VirtQueue control;
static u32 pixels[640*480] __attribute__((aligned(4096)));
static struct DisplaySurface surface={pixels,640,480,640*4};
struct Header {u32 type,flags,fence_low,fence_high,context,padding;};
static u32 request[32] __attribute__((aligned(16)));
static u32 response[128] __attribute__((aligned(16)));
static u32 fence;static int ready;
u32 display_surface_api(void){return DISPLAY_SURFACE_ABI;}
static int command(u32 type,u32 size) {
    struct Header* h=(struct Header*)request;
    *h=(struct Header){type,1,++fence,0,0,0};
    for(u32 i=0;i<128;i++)response[i]=0;
    virt_desc(&control,0,request,size,1,1);
    virt_desc(&control,1,response,sizeof(response),2,0);
    virt_offer(&control,0);virt_notify(&control);
    u32 length=0;
    if(virt_wait(&control,&length)||length<24||response[0]!=(type==0x100?0x1101U:0x1100U)||
       !(response[1]&1U)||response[2]!=fence){ready=0;return -1;}
    return 0;
}
int display_present(u32 x,u32 y,u32 width,u32 height) {
    if(!ready||x>=640||y>=480||!width||!height||width>640-x||height>480-y)return -1;
    request[6]=x;request[7]=y;request[8]=width;request[9]=height;
    request[10]=(y*640+x)*4;request[11]=0;request[12]=1;request[13]=0;
    if(command(0x105,56))return -1;
    request[10]=1;request[11]=0;return command(0x104,48);
}
int display_init(u32 mmio) {
    if(ready)return 0;
    if(virt_begin(mmio,16)||virt_queue(&control,mmio,0))return -1;
    control.regs[0x70/4]=15;
    if(command(0x100,24))return -1;
    if(!response[10])return -1; /* Scanout zero must be connected. */
    request[6]=1;request[7]=2;request[8]=640;request[9]=480; /* B8G8R8X8_UNORM */
    if(command(0x101,40))return -1;
    request[6]=1;request[7]=1;request[8]=(u32)(usize)pixels;
    request[9]=0;request[10]=sizeof(pixels);request[11]=0;
    if(command(0x106,48))return -1;
    request[6]=0;request[7]=0;request[8]=640;request[9]=480;request[10]=0;request[11]=1;
    if(command(0x103,48))return -1;
    ready=1;return display_present(0,0,640,480);
}
const struct DisplaySurface* display_surface(void){return ready?&surface:0;}
