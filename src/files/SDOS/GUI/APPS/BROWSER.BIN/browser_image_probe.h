#ifndef SDOS_BROWSER_IMAGE_PROBE_H
#define SDOS_BROWSER_IMAGE_PROBE_H
/* Bounded PNG/baseline-JPEG header probes for lazily decoded Canvas images.
   Shared by browser_lazy.h and, on i686, BROWSVC.LIB (browser_svc.h). */
#include "user_api.h"
static u32 js_png_u32(const u8* p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static int js_lazy_png_dimensions(const u8* p,usize size,u32* w,u32* h) {
    static const u8 signature[]={137,80,78,71,13,10,26,10};
    if(!p||size<45)return 0;
    for(int i=0;i<8;i++)if(p[i]!=signature[i])return 0;
    if(js_png_u32(p+8)!=13||p[12]!='I'||p[13]!='H'||p[14]!='D'||p[15]!='R'||
       p[24]!=8||p[26]||p[27]||p[28])return 0;
    *w=js_png_u32(p+16);*h=js_png_u32(p+20);
    unsigned channels=p[25]==0||p[25]==3?1:p[25]==2?3:p[25]==4?2:p[25]==6?4:0;
    if(!*w||!*h||*w>4096||*h>8192||*h>4194304U/ *w||!channels||
       ((usize)*w*channels+1)* *h>12U*1024U*1024U)return 0;
    usize at=8,idat=0;int ended=0,palette=0;
    while(at+12<=size){
        u32 length=js_png_u32(p+at);if(length>size-at-12)return 0;
        const u8* type=p+at+4;
        if(type[0]=='I'&&type[1]=='D'&&type[2]=='A'&&type[3]=='T'){
            if(length>4U*1024U*1024U-idat)return 0;idat+=length;
        }
        if(type[0]=='P'&&type[1]=='L'&&type[2]=='T'&&type[3]=='E')palette=length>=3;
        if(type[0]=='I'&&type[1]=='E'&&type[2]=='N'&&type[3]=='D'){ended=length==0;break;}
        at+=(usize)length+12;
    }
    if(!ended||!idat||(p[25]==3&&!palette))return 0;
    if(*w>512){*h=(*h*512)/ *w;if(!*h)*h=1;*w=512;}
    if(*h>512){*w=(*w*512)/ *h;if(!*w)*w=1;*h=512;}
    return 1;
}
static int js_lazy_jpeg_dimensions(const u8* p,usize size,u32* w,u32* h) {
    if(!p||size<16||p[0]!=255||p[1]!=216||p[size-2]!=255||p[size-1]!=217)return 0;
    usize at=2;unsigned components=0;
    /* Probe only bounded metadata. The existing decoder validates tables and
       entropy on first use; unsupported formats retain eager decoding. */
    for(unsigned markers=0;markers<1024&&at<262144&&at<size;markers++) {
        if(p[at++]!=255)return 0;
        while(at<size&&at<262144&&p[at]==255)at++;
        if(at>=size||at>=262144)return 0;
        unsigned marker=p[at++];
        if(marker==1)continue;
        if(marker==0||marker==216||marker==217||(marker>=208&&marker<=215))return 0;
        if(size-at<2)return 0;
        usize length=((usize)p[at]<<8)|p[at+1];
        if(length<2||length>size-at)return 0;
        const u8* q=p+at+2;
        if(marker==192) {
            if(components||length<8||q[0]!=8)return 0;
            components=q[5];
            if((components!=1&&components!=3)||length!=8+3*components)return 0;
            *h=((u32)q[1]<<8)|q[2];*w=((u32)q[3]<<8)|q[4];
            if(!*w||!*h||*w>4096||*h>4096||*h>4194304U/ *w)return 0;
            for(unsigned i=0;i<components;i++) {
                unsigned sampling=q[7+3*i];
                if(!(sampling>>4)||(sampling>>4)>4||!(sampling&15)||(sampling&15)>4||q[8+3*i]>=4)return 0;
            }
        }else if(marker>=193&&marker<=207&&marker!=196&&marker!=200&&marker!=204)return 0;
        else if(marker==218) {
            if(!components||length!=6+2*components||q[0]!=components||q[1+2*components]||
               q[2+2*components]!=63||q[3+2*components]||at+length>=size-2)return 0;
            if(*w>512){*h=(*h*512)/ *w;if(!*h)*h=1;*w=512;}
            if(*h>512){*w=(*w*512)/ *h;if(!*w)*w=1;*h=512;}
            return 1;
        }
        at+=length;
    }
    return 0;
}
static int js_lazy_dimensions(const u8* p,usize size,u32* w,u32* h) {
    return js_lazy_png_dimensions(p,size,w,h)||js_lazy_jpeg_dimensions(p,size,w,h);
}
#endif
