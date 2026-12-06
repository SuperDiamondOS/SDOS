#include "sdvm.h"
static u16 get16(const u8* p){return p[0]|((u16)p[1]<<8);}
static u32 get32(const u8* p){return get16(p)|((u32)get16(p+2)<<16);}
static vm_u64 get64(const u8* p){return get32(p)|((vm_u64)get32(p+4)<<32);}
static void put16(u8* p,u16 n){p[0]=(u8)n;p[1]=(u8)(n>>8);}
static void put32(u8* p,u32 n){put16(p,(u16)n);put16(p+2,(u16)(n>>16));}
static void put64(u8* p,vm_u64 n){put32(p,(u32)n);put32(p+4,(u32)(n>>32));}
static u8* area(struct Vm* v,vm_u64 at,vm_u64 size) {
    if(at>v->ram_size||size>v->ram_size-at)return 0;
    return v->ram+(usize)at;
}
static int carry(struct Vm* v,int set) {
    u8* f=area(v,v->ss+(u16)v->rsp+4,2);
    if(!f)return 0;
    put16(f,(get16(f)&~1U)|(set?1:0));return 1;
}
static void status(struct Vm* v,u8 ah,int failed) {
    v->regs.ax=(v->regs.ax&~0xff00ULL)|((vm_u64)ah<<8);
    if(!carry(v,failed)){v->failure="BIOS return stack outside guest RAM.";v->stopped=1;}
}
static void text_scroll(struct Vm* v,unsigned top,unsigned left,unsigned bottom,unsigned right,unsigned lines,u8 attr,int down){
    if(top>bottom||left>right||bottom>=25||right>=80)return;
    unsigned height=bottom-top+1;if(!lines||lines>height)lines=height;
    u16* cells=(u16*)(v->ram+0xb8000);
    for(unsigned n=0;n<height;n++){
        unsigned row=down?bottom-n:top+n;
        for(unsigned col=left;col<=right;col++)cells[row*80+col]=n+lines<height?cells[(down?row-lines:row+lines)*80+col]:((u16)attr<<8)|32;
    }
}
static void text_char(struct Vm* v,u8 c){
    unsigned cursor=v->dev.cursor;if(cursor>=2000)cursor=1999;
    if(c=='\r')cursor-=cursor%80;
    else if(c=='\n')cursor+=80;
    else if(c==8){if(cursor%80)cursor--;}
    else if(c>=32)((u16*)(v->ram+0xb8000))[cursor++]=0x0700|c;
    if(cursor>=2000){text_scroll(v,0,0,24,79,1,7,0);cursor-=80;}
    v->dev.cursor=cursor;put16(v->ram+0x450,(cursor/80<<8)|cursor%80);
    if(!v->display)v->api->put_char((char)c);
}
static void disk_io(struct Vm* v,vm_u64 lba,usize count,vm_u64 buffer,int write) {
    if(v->cdrom_size&&(v->regs.dx&255)==0xe0) {
        if(lba>v->cdrom_size/2048||count>v->cdrom_size/2048-lba){status(v,4,1);return;}
        usize length=count*2048;u8* target=area(v,buffer,length);
        if(write){status(v,3,1);return;}
        if(!count||count>127||!target||(buffer<0x100000&&buffer+length>0xf0000)||!vm_cd_read(v,lba*2048,target,length)){status(v,4,1);return;}
        status(v,0,0);return;
    }
    if(!count||count>127||lba>v->disk_size/512||count>v->disk_size/512-lba) {status(v,4,1);return;}
    usize length=count*512;u8* target=area(v,buffer,length);
    if(!target||(!write&&buffer<0x100000&&buffer+length>0xf0000)){status(v,9,1);return;}
    if(write){vm_copy(v->disk+(usize)lba*512,target,length);v->dirty=1;}
    else vm_copy(target,v->disk+(usize)lba*512,length);
    status(v,0,0);
}
int vm_bios(struct Vm* v,unsigned vector) {
    unsigned ah=(v->regs.ax>>8)&255;
    if(vector==0x10) {
        if(ah==0x0e){text_char(v,(u8)v->regs.ax);return 1;}
        if(ah==0x0f){v->regs.ax=0x5000|v->dev.video_mode;v->regs.bx&=255;return 1;}
        if(ah==0&&((v->regs.ax&127)==3||(v->regs.ax&127)==0x13)){
            v->video.reg[4]=0;
            v->dev.video_mode=v->regs.ax&127;v->ram[0x449]=v->dev.video_mode;v->dev.cursor=0;
            if(!(v->regs.ax&128)){if(v->dev.video_mode==3)text_scroll(v,0,0,24,79,0,7,0);else vm_zero(v->ram+0xa0000,64000);}return 1;
        }
        if(ah==0x03){v->regs.cx=0x0607;v->regs.dx=(v->dev.cursor/80<<8)|(v->dev.cursor%80);return 1;}
        if(ah==0x02){unsigned row=(v->regs.dx>>8)&255,col=v->regs.dx&255;v->dev.cursor=(row<25?row:24)*80+(col<80?col:79);put16(v->ram+0x450,(v->dev.cursor/80<<8)|v->dev.cursor%80);return 1;}
        if(ah==0x08){v->regs.ax=((u16*)(v->ram+0xb8000))[v->dev.cursor%2000];return 1;}
        if(ah==0x09||ah==0x0a){u16* cells=(u16*)(v->ram+0xb8000);for(unsigned i=0;i<(v->regs.cx&65535)&&i+v->dev.cursor<2000;i++){unsigned at=i+v->dev.cursor;cells[at]=(ah==9?((v->regs.bx&255)<<8):cells[at]&0xff00)|(v->regs.ax&255);}return 1;}
        if(ah==0x13){usize count=v->regs.cx&65535;u8* text=area(v,v->es+(v->regs.bp&65535),count*((v->regs.ax&2)?2:1));if(text)for(usize i=0;i<count;i++)v->api->put_char(text[i*((v->regs.ax&2)?2:1)]);return 1;}
        if(ah==0x06||ah==0x07){text_scroll(v,(v->regs.cx>>8)&255,v->regs.cx&255,(v->regs.dx>>8)&255,v->regs.dx&255,v->regs.ax&255,(v->regs.bx>>8)&255,ah==7);return 1;}
        if(ah==0x01||ah==0x10||ah==0x11)return 1;
        if(ah==0x12){v->regs.bx=0x10;return 1;}
        if(ah==0x1a){v->regs.ax=0x1a;v->regs.bx=8;return 1;}
        if(ah==0x4f)return vm_video_bios(v);
        status(v,0x86,1);return 1;
    }
    if(vector==0x13) {
        if((v->regs.dx&255)!=(v->cdrom_size?0xe0:0x80)){status(v,1,1);return 1;}
        if(ah==0x4b&&v->cdrom_size) {
            u8* p=area(v,v->ds+(u16)v->regs.si,19);if(!p){status(v,1,1);return 1;}
            vm_zero(p,19);p[0]=19;p[2]=0xe0;put32(p+4,v->cd_boot_lba);put16(p+12,0x7c0);put16(p+14,4);status(v,0,0);return 1;
        }
        if(ah==0){status(v,0,0);return 1;}
        if(ah==0x41) {
            if((u16)v->regs.bx!=0x55aa){status(v,1,1);return 1;}
            v->regs.bx=0xaa55;v->regs.cx=5;status(v,0x30,0);return 1;
        }
        if(ah==0x42||ah==0x43) {
            u8* dap=area(v,v->ds+(u16)v->regs.si,16);
            if(!dap||dap[0]<16||dap[1]){status(v,1,1);return 1;}
            disk_io(v,get64(dap+8),get16(dap+2),(vm_u64)get16(dap+6)*16+get16(dap+4),ah==0x43);
            return 1;
        }
        if(ah==2||ah==3) {
            unsigned sector=v->regs.cx&63,head=(v->regs.dx>>8)&255;
            unsigned cylinder=((v->regs.cx>>8)&255)|((v->regs.cx&0xc0)<<2);
            if(!sector||head>=16){status(v,4,1);return 1;}
            disk_io(v,((vm_u64)cylinder*16+head)*63+sector-1,v->regs.ax&255,v->es+(u16)v->regs.bx,ah==3);
            return 1;
        }
        if(ah==8) {
            usize cylinders=v->disk_size/(512*16*63);if(!cylinders)cylinders=1;if(cylinders>1024)cylinders=1024;
            cylinders--;v->regs.cx=((cylinders&255)<<8)|((cylinders>>2)&0xc0)|63;
            v->regs.dx=0x0f01;status(v,0,0);return 1;
        }
        if(ah==0x48) {
            u8* p=area(v,v->ds+(u16)v->regs.si,26);
            if(!p||get16(p)<26){status(v,1,1);return 1;}
            vm_zero(p,26);put16(p,26);put16(p+2,2);put32(p+4,(u32)(v->disk_size/(512*16*63)));
            put32(p+8,16);put32(p+12,63);put64(p+16,v->cdrom_size?v->cdrom_size/2048:v->disk_size/512);put16(p+24,v->cdrom_size?2048:512);status(v,0,0);return 1;
        }
        status(v,1,1);return 1;
    }
    if(vector==0x12){v->regs.ax=640;return 1;}
    if(vector==0x11){v->regs.ax=0x22;return 1;}
    if(vector==0x15) {
        if((u32)v->regs.ax==0xe820&&(u32)v->regs.dx==0x534d4150&&v->regs.cx>=20&&v->regs.bx<(v->video.base?3U:2U)) {
            u8* p=area(v,v->es+(u16)v->regs.di,20);
            if(!p){status(v,0x86,1);return 1;}
            unsigned n=(unsigned)v->regs.bx;
            usize base=n==2?vm_usable_ram(v):n?0x100000:0;
            usize size=n==2?v->ram_size-base:n?vm_usable_ram(v)-0x100000:0xa0000;
            put64(p,base);put64(p+8,size);put32(p+16,n==2?2:1);v->regs.ax=0x534d4150;
            v->regs.cx=20;v->regs.bx=n+1<(v->video.base?3U:2U)?n+1:0;carry(v,0);return 1;
        }
        if(ah==0x88){v->regs.ax=(vm_usable_ram(v)-0x100000)/1024;carry(v,0);return 1;}
        if((u16)v->regs.ax==0xe801){v->regs.ax=v->regs.cx=15360;v->regs.bx=v->regs.dx=vm_usable_ram(v)>16*1048576?(vm_usable_ram(v)-16*1048576)/65536:0;carry(v,0);return 1;}
        if((u16)v->regs.ax==0x2401||ah==0x86){status(v,0,0);return 1;}
        status(v,0x86,1);return 1;
    }
    if(vector==0x1a&&ah==0) {
        u32 ticks=(u32)(v->dev.clock_us*182/10000000);
        v->regs.cx=ticks>>16;v->regs.dx=ticks&65535;v->regs.ax=0;carry(v,0);return 1;
    }
    if(vector==0x16) {
        int pending=v->dev.key_head!=v->dev.key_tail;
        if(ah==1||ah==0x11) {u8* f=area(v,v->ss+(u16)v->rsp+4,2);if(f)put16(f,(get16(f)&~0x40U)|(pending?0:0x40));if(pending)v->regs.ax=v->dev.keys[v->dev.key_tail];return !!f;}
        if(v->pc&&(ah==0||ah==0x10)){if(!pending){v->instruction_length=0;return 1;}u8 key=v->dev.keys[v->dev.key_tail];v->dev.key_tail=(v->dev.key_tail+1)%64;v->regs.ax=key=='\n'||key=='\r'?0x1c0d:key;return 1;}
        if(ah==2||ah==3||ah==0x12){v->regs.ax=0;return 1;}
        v->failure="Blocking BIOS keyboard is not implemented; guest stopped.";return 0;
    }
    if(vector==0x18||vector==0x19){v->stopped=1;return 1;}
    status(v,0x86,1);return 1;
}
void vm_boot(struct Vm* v) {
    v->cs=v->ds=v->es=v->ss=0;v->cr0=v->cr2=v->cr3=v->cr4=v->efer=0;v->halted=0;v->event=0;
    for(unsigned i=0;i<256;i++) {
        put16(v->ram+i*4,(u16)(i*16));put16(v->ram+i*4+2,0xf000);
        u8* stub=v->ram+0xf0000+i*16;stub[0]=0xe6;stub[1]=0xe0;stub[2]=0xcf;
    }
    put16(v->ram+0x413,640);put16(v->ram+0x44a,80);v->ram[0x449]=3;
    put16(v->ram+0x400,0x3f8);put16(v->ram+0x410,0x22);v->ram[0x484]=24;put16(v->ram+0x485,16);
    /* BIOS IRQ0 must invoke the user timer hook: ISOLINUX's jiffies and
       countdown use INT 1Ch, not just the clock in the BIOS data area. */
    static const u8 irq[]={0x50,0xcd,0x1c,0xb0,0x20,0xe6,0x20,0x58,0xcf};vm_copy(v->ram+0xf0080,irq,sizeof(irq));
    v->ram[0xf01c0]=0xcf; /* Default INT 1Ch is a no-op IRET, safe to chain. */
    vm_copy(v->ram+0x7c00,v->disk,512);
    v->regs.dx=0x80;v->rip=0x7c00;v->rsp=0x7c00;v->flags=2;
}
void vm_demo_disk(u8* disk) {
    /* Real 16-bit instructions: BIOS text, CHS disk write to sector two, HLT. */
    static const u8 code[]={0x31,0xc0,0x8e,0xd8,0x8e,0xc0,0xbe,0x40,0x7c,
        0xac,0x84,0xc0,0x74,0x09,0xb4,0x0e,0xbb,0x07,0x00,0xcd,0x10,0xeb,0xf2,
        0xbb,0x00,0x7c,0xb8,0x01,0x03,0xb9,0x02,0x00,0xba,0x80,0x00,0xcd,0x13,0xf4};
    static const char text[]="SDVM hardware guest: Hello World!\r\n";
    vm_copy(disk,code,sizeof(code));vm_copy(disk+0x40,text,sizeof(text));disk[510]=0x55;disk[511]=0xaa;
}
