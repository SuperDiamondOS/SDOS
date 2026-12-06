#include "display_surface.h"
#include "bcm2835.h"
#include "../../../../../bootldr/rpi1/boot.h"
static u32 pixels[640*480];
static struct DisplaySurface surface={pixels,640,480,640*4};
static u32 address,pitch,order;
u32 display_surface_api(void){return DISPLAY_SURFACE_ABI;}
int display_init(u32 argument) {
    const struct RpiBootInfo* b=(const struct RpiBootInfo*)(usize)argument;
    if(!b||b->magic!=RPI_BOOT_MAGIC||b->depth!=32||b->width!=640||b->height!=480||b->pitch<2560||b->pitch>8192||!b->framebuffer)return -1;
    address=b->framebuffer;pitch=b->pitch;order=b->pixel_order;return 0;
}
struct DisplaySurface* display_surface(void){return address?&surface:0;}
int display_present(u32 x,u32 y,u32 width,u32 height) {
    if(!address||x>=640||y>=480||width>640-x||height>480-y)return -1;
    for(u32 row=y;row<y+height;row++) {
        volatile u32* dest=(volatile u32*)(usize)(address+row*pitch);
        for(u32 col=x;col<x+width;col++) {
            u32 c=pixels[row*640+col];
            dest[col]=order?((c&0xff00)|((c&255)<<16)|(c>>16)):c;
        }
    }
    bcm_barrier();return 0;
}
