#include "driver_pci.h"
#include "boot_video.h"
#ifdef INTEL_FRAMEBUFFER_ONLY
#include "panel_driver.h"
#endif
static u32 fb_colors[256];
int fb_api(void) {return 1;}
int fb_backend(void) {return 3;}
int fb_probe(void) {
    if(!boot_video_valid()) return 0;
#ifdef INTEL_FRAMEBUFFER_ONLY
    struct DriverPci d={0};d.slot=2;
    if(drv_pci_read(&d,0)!=0x04168086U) return 0;
#endif
    return 1;
}
void fb_palette(u8 i,u8 r,u8 g,u8 b) {fb_colors[i]=boot_video_rgb(r,g,b);}
int fb_mode(int width,int height) {
#ifdef INTEL_FRAMEBUFFER_ONLY
    if(!fb_probe() || panel_set_mode(width,height)) return -1;
#else
    if(!fb_probe() || width!=(int)boot_video()->width || height!=(int)boot_video()->height) return -1;
#endif
    static const u8 base[16][3]={
        {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
        {128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
    static const u8 step[6]={0,95,135,175,215,255};
    for(u32 i=0;i<16;i++) fb_palette((u8)i,base[i][0],base[i][1],base[i][2]);
    for(u32 i=16;i<232;i++) {u32 n=i-16;fb_palette((u8)i,step[n/36],step[(n/6)%6],step[n%6]);}
    for(u32 i=232;i<256;i++) {u8 c=(u8)(8+(i-232)*10);fb_palette((u8)i,c,c,c);}
    boot_video()->text_mode=0;
    return 0;
}
/* deep (or 0) has the size and stride of source: pixels with 255 in the top byte are
   0xffRRGGBB and shown exactly, all others use the palette index in source. */
void fb_present32(const u8* source,const u32* deep,int stride,int x,int y,int w,int h) {
    if(!source || !boot_video_valid() || w<=0 || h<=0) return;
    volatile struct BootVideo* v=boot_video();
    if(stride<(int)v->width || x>=(int)v->width || y>=(int)v->height) return;
    long long right=(long long)x+w,bottom=(long long)y+h;
    if(right<=0||bottom<=0)return;
    if(x<0)x=0;if(y<0)y=0;
    if(right>(int)v->width)right=(int)v->width;
    if(bottom>(int)v->height)bottom=(int)v->height;
    int plain=v->red_shift==16U&&v->green_shift==8U&&!v->blue_shift;
    for(int row=y;row<bottom;row++) {
        volatile u32* out=(volatile u32*)(usize)(v->address+(u32)row*v->pitch);
        const u8* in=source+(usize)row*(usize)stride;
        if(!deep){for(int col=x;col<right;col++) out[col]=fb_colors[in[col]];continue;}
        const u32* exact=deep+(usize)row*(usize)stride;
        for(int col=x;col<right;col++) {
            u32 p=exact[col];
            if(p>>24!=255U)out[col]=fb_colors[in[col]];
            else if(plain)out[col]=p&0xffffffU;
            else out[col]=boot_video_rgb((u8)(p>>16),(u8)(p>>8),(u8)p);
        }
    }
}
void fb_present(const u8* source,int stride,int x,int y,int w,int h) {
    fb_present32(source,0,stride,x,y,w,h);
}
