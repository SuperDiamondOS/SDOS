#include "sdvm.h"

/* Bochs DISPI port interface, PCI 1234:1111, and linear-only VBE 2.0.
   No host GPU/ports are passed through. VRAM is backed by reserved guest RAM. */
static const u16 modes[][3]={{0x140,640,480},{0x141,800,600},{0x142,1024,768}};
static void word(u8* p,u16 x){p[0]=(u8)x;p[1]=(u8)(x>>8);}
static void dword(u8* p,u32 x){word(p,(u16)x);word(p+2,(u16)(x>>16));}
static void far_pointer(u8* p,u32 address){word(p,address&15);word(p+2,address>>4);}
void vm_video_init(struct Vm* v,int enabled) {
    vm_zero(&v->video,sizeof(v->video));
    if(!enabled||v->ram_size<16U*1024U*1024U)return;
    v->video.base=(u32)((v->ram_size-VM_VIDEO_BYTES)&~(usize)(VM_VIDEO_BYTES-1));
    v->video.command=3;
    v->video.reg[0]=0xb0c5;v->video.reg[1]=640;v->video.reg[2]=480;
    v->video.reg[3]=32;v->video.reg[6]=640;v->video.reg[10]=VM_VIDEO_BYTES/65536;
}
usize vm_usable_ram(const struct Vm* v){return v->video.base?v->video.base:v->ram_size;}
static int valid(const struct Vm* v) {
    const u16* r=v->video.reg;
    if(!v->video.base||r[3]!=32||!r[1]||!r[2]||r[1]>1920||r[2]>1080||r[6]<r[1]||r[6]>4096)return 0;
    if((u32)r[8]+r[1]>r[6])return 0;
    return ((u32)r[9]+r[2])*r[6]*4U<=VM_VIDEO_BYTES;
}
int vm_video_active(const struct Vm* v){return (v->video.reg[4]&1)&&valid(v);}
u32 vm_video_pixel(const struct Vm* v,unsigned x,unsigned y) {
    const u16* r=v->video.reg;
    if(!vm_video_active(v)||x>=r[1]||y>=r[2])return 0;
    usize at=v->video.base+(((usize)y+r[9])*r[6]+x+r[8])*4;
    const u8* p=v->ram+at;return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16);
}
u32 vm_video_port(struct Vm* v,u16 port,int input,u32 value) {
    struct VmVideo* b=&v->video;if(!b->base)return 0xffff;
    if(port==0x1ce){if(!input)b->index=(u16)value;return b->index;}
    unsigned n=b->index;u16* r=b->reg;if(n>10)return 0;
    if(input) {
        if(r[4]&2){if(n==1)return 1920;if(n==2)return 1080;if(n==3)return 32;}
        if(n==7)return r[6]?VM_VIDEO_BYTES/((u32)r[6]*4U):0;
        return r[n];
    }
    if(n==10||n==7||n==5)return 0; /* read-only capacity; no banked aperture */
    if(n==0){if(value>=0xb0c0&&value<=0xb0c5)r[0]=(u16)value;return 0;}
    if(n==4) {
        if((value&1)&&!valid(v))return 0;
        if((value&1)&&!(r[4]&1)&&!(value&0x80))vm_zero(v->ram+b->base,VM_VIDEO_BYTES);
        r[4]=(u16)value;return 0;
    }
    u16 old=r[n];r[n]=(u16)value;
    if(n==1&&!(r[4]&1))r[6]=r[1];
    if((r[4]&1)&&!valid(v))r[n]=old;
    return 0;
}
u32 vm_video_pci(struct Vm* v,unsigned reg,unsigned shift,unsigned size,int input,u32 value) {
    struct VmVideo* b=&v->video;
    u32 mask=size==4?0xffffffffU:(1U<<(size*8))-1;
    if(!b->base)return mask;
    u32 result=0;
    if(reg==0)result=0x11111234;
    if(reg==4) {
        if(!input)b->command=(u16)((b->command&~(mask<<shift))|((value&mask)<<shift));
        result=b->command;
    }
    if(reg==8)result=0x03000000; /* VGA, revision 0: DISPI via port I/O */
    if(reg==0x10) {
        if(!input&&size==4&&shift==0)b->bar_probe=value==0xffffffffU;
        /* Firmware-assigned BAR is fixed: the nested mapping is guest RAM. */
        result=b->bar_probe?~(VM_VIDEO_BYTES-1U)|8U:b->base|8U;
    }
    if(reg==0x2c)result=0x11111234;
    return (result>>shift)&mask;
}
int vm_video_bios(struct Vm* v) {
    struct VmVideo* b=&v->video;unsigned fn=v->regs.ax&255;
    v->regs.ax=0x014f;if(!b->base)return 1;
    vm_u64 at=v->es+(v->regs.di&65535);
    if(fn==0||fn==1) {
        unsigned size=fn==0?512:256;
        if(at>vm_usable_ram(v)||size>vm_usable_ram(v)-at||at>=0xa0000||size>0xa0000-at)return 1;
        u8* p=v->ram+(usize)at;
        if(fn==0) {
            vm_zero(p,size);vm_copy(p,"VESA",4);word(p+4,0x200);
            far_pointer(p+6,(u32)at+256);vm_copy(p+256,"SDVM virtual display",21);
            far_pointer(p+14,(u32)at+128);word(p+18,VM_VIDEO_BYTES/65536);
            for(unsigned i=0;i<3;i++)word(p+128+i*2,modes[i][0]);
            word(p+134,0xffff);
        }else {
            unsigned i;for(i=0;i<3;i++)if(modes[i][0]==(v->regs.cx&0x3fff))break;
            if(i==3)return 1;
            unsigned w=modes[i][1],h=modes[i][2];vm_zero(p,size);
            word(p,0xf9); /* supported, colour, graphics, linear; no VGA window */
            word(p+16,w*4);word(p+18,w);word(p+20,h);p[22]=8;p[23]=16;
            p[24]=1;p[25]=32;p[27]=6;
            p[31]=8;p[32]=16;p[33]=8;p[34]=8;p[35]=8;p[36]=0;p[37]=8;p[38]=24;
            dword(p+40,b->base);
        }
    }else if(fn==2) {
        unsigned mode=v->regs.bx&0x3fff,i;
        if(!(v->regs.bx&0x4000))return 1; /* LFB required */
        for(i=0;i<3;i++)if(modes[i][0]==mode)break;
        if(i==3)return 1;
        b->reg[4]=0;b->reg[1]=b->reg[6]=modes[i][1];b->reg[2]=modes[i][2];
        b->reg[3]=32;b->reg[8]=b->reg[9]=0;b->mode=(u16)mode;
        vm_video_port(v,0x1ce,0,4);vm_video_port(v,0x1cf,0,0x41|((v->regs.bx&0x8000)?0x80:0));
    }else if(fn==3)v->regs.bx=vm_video_active(v)?b->mode|0x4000:v->dev.video_mode;
    else if(fn==6) {
        unsigned op=v->regs.bx&255;
        if(op==0||op==2) {
            unsigned width=(unsigned)(v->regs.cx&65535);if(op==2){if(width&3)return 1;width/=4;}
            if(!width||width<b->reg[1]||width>4096||width*b->reg[2]*4U>VM_VIDEO_BYTES)return 1;
            b->reg[6]=(u16)width;b->reg[8]=b->reg[9]=0;
        }else if(op!=1)return 1;
        if(!b->reg[6])return 1;
        v->regs.bx=b->reg[6]*4;v->regs.cx=b->reg[6];v->regs.dx=VM_VIDEO_BYTES/(b->reg[6]*4U);
    }else if(fn==7) {
        unsigned op=v->regs.bx&255;
        if(op==0||op==0x80) {
            u16 x=b->reg[8],y=b->reg[9];b->reg[8]=(u16)v->regs.cx;b->reg[9]=(u16)v->regs.dx;
            if(!valid(v)){b->reg[8]=x;b->reg[9]=y;return 1;}
        }else if(op==1){v->regs.cx=b->reg[8];v->regs.dx=b->reg[9];}
        else return 1;
    }else return 1;
    v->regs.ax=0x004f;return 1;
}
