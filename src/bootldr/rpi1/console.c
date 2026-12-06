#include "boot.h"
#include "bcm2835.h"
extern const u8 rpi_font[];
static struct RpiBootInfo* screen;
static u32 x,y;
void rpi_console_init(struct RpiBootInfo* boot) {
    screen=boot;boot->font=(u32)(usize)rpi_font;
    /* PL011 on GPIO14/15, 115200 8N1. Also useful with a damaged HDMI screen. */
    bcm_write(0x20201030,0);
    u32 gpio=bcm_read(0x20200004);gpio&=~((7U<<12)|(7U<<15));gpio|=(4U<<12)|(4U<<15);
    bcm_write(0x20200004,gpio);bcm_write(0x20200094,0);bcm_delay(5);
    bcm_write(0x20200098,(1U<<14)|(1U<<15));bcm_delay(5);bcm_write(0x20200098,0);
    u32 clock=bcm_clock(2);if(!clock)clock=3000000;
    u32 divisor=(clock*4U+57600)/115200;
    bcm_write(0x20201024,divisor/64);bcm_write(0x20201028,divisor%64);
    bcm_write(0x2020102c,0x70);bcm_write(0x20201044,0x7ff);bcm_write(0x20201038,0);
    bcm_write(0x20201030,0x301);
    volatile u32 memory[8] __attribute__((aligned(16)))={32,0,0x10005,8,0,0,0,0};
    if(!bcm_mailbox(memory)){boot->ram_base=memory[5];boot->ram_size=memory[6];}
    volatile u32 revision[7] __attribute__((aligned(16)))={28,0,0x10002,4,0,0,0};
    if(!bcm_mailbox(revision))boot->board_revision=revision[5];
    volatile u32 fb[] __attribute__((aligned(16)))={
        140,0,0x48003,8,8,640,480,0x48004,8,8,640,480,
        0x48005,4,4,32,0x48006,4,4,0,0x48009,8,8,0,0,
        0x40001,8,8,4096,0,0x40008,4,0,0,0};
    if(!bcm_mailbox(fb)&&fb[5]==640&&fb[6]==480&&fb[15]==32&&fb[33]>=2560&&
       fb[29]>=fb[33]*480&&fb[28]) {
        boot->framebuffer=fb[28]&0x3fffffff;boot->width=640;boot->height=480;
        boot->pitch=fb[33];boot->depth=32;boot->pixel_order=fb[19];
        for(u32 row=0;row<480;row++)for(u32 col=0;col<640;col++)
            ((volatile u32*)(usize)(boot->framebuffer+row*boot->pitch))[col]=0x000020;
    }
}
static void character(char c) {
    u32 start=bcm_time();
    while(bcm_read(0x20201018)&0x20)if((u32)(bcm_time()-start)>100000)break;
    bcm_write(0x20201000,(u8)c);
    if(!screen||!screen->framebuffer)return;
    if(c=='\r'){x=0;return;}if(c=='\n'){x=0;y++;return;}
    if(x>=80){x=0;y++;}if(y>=30)y=0;
    for(u32 row=0;row<16;row++) {
        volatile u32* p=(volatile u32*)(usize)(screen->framebuffer+(y*16+row)*screen->pitch+x*32);
        u8 bits=rpi_font[(u8)c*32+row];
        for(u32 col=0;col<8;col++)p[col]=bits&(128>>col)?0xffffff:0x000020;
    }
    x++;
}
void rpi_print(const char* text){while(*text)character(*text++);}
void rpi_hex(u32 value){char text[11]="0x00000000";for(u32 i=0;i<8;i++)text[2+i]="0123456789ABCDEF"[(value>>(28-i*4))&15];rpi_print(text);}
void rpi_halt(void){for(;;){u32 zero=0;__asm__ volatile("mcr p15,0,%0,c7,c0,4"::"r"(zero):"memory");}}
