#include "../platform.h"
#include "bcm2835.h"
#include "terminal.h"
#include "textdisp.h"
#include "task.h"
#include "../../../../bootldr/rpi1/boot.h"
#include "../../../../files/SDOS/DRIVERS/DISK/BCMSD.LIB/sd.c"
const char *arm_board_name="Raspberry Pi 1 B+ / ARM1176",
    *arm_display_path="/SDOS/DRIVERS/DISPADAP/BCM2835.LIB",*arm_display_name="BCM2835",
    *arm_input_path="/SDOS/DRIVERS/INPUT/USBHID.LIB";
const char* arm_usb_host_path="/SDOS/DRIVERS/USB/DWC2.LIB";
static struct RpiBootInfo boot;
static void early_text(const struct TextDisplayFrame* f) {
    static u16 previous[2000];static int valid;
    if(!boot.framebuffer)return;
    const u8* font=(const u8*)boot.font;
    static const u32 colors[16]={0,0xaa,0xaa00,0xaaaa,0xaa0000,0xaa00aa,0xaa5500,0xaaaaaa,
        0x555555,0x5555ff,0x55ff55,0x55ffff,0xff5555,0xff55ff,0xffff55,0xffffff};
    for(u32 i=0;i<2000;i++) {
        u16 cell=f->cells[i];if(valid&&!f->force&&previous[i]==cell)continue;previous[i]=cell;
        for(u32 y=0;y<16;y++) {
            volatile u32* row=(volatile u32*)(usize)(boot.framebuffer+(i/80*16+y)*boot.pitch+(i%80)*32);
            for(u32 x=0;x<8;x++) {
                u32 color=colors[(font[(cell&255)*32+y]&(128>>x))?(cell>>8)&15:(cell>>12)&15];
                if(boot.pixel_order)color=(color&0xff00)|((color&255)<<16)|(color>>16);
                row[x]=color;
            }
        }
    }
    valid=1;bcm_barrier();
}
int arm_board_prepare(u32 address,struct ArmDevices* devices) {
    const struct RpiBootInfo* b=(const struct RpiBootInfo*)address;
    if(address<0x8000||address>=0x100000||b->magic!=RPI_BOOT_MAGIC||b->version!=1||b->size!=sizeof(*b))return -1;
    boot=*b;
    if(boot.ram_base||boot.ram_size<128U*1024*1024||boot.ram_size>0x20000000||
       boot.width!=640||boot.height!=480||boot.depth!=32||boot.pitch<2560||boot.pitch>8192||
       !boot.framebuffer||!boot.font)return -1;
    arm_runtime_init(0,boot.ram_size,0x04000000);
    terminal_init();terminal_set_text_backend(early_text);
    terminal_print("SDOS shared ARM32 kernel: Raspberry Pi 1 B+\nInitializing native SD-card driver...\n");
    *devices=(struct ArmDevices){.block=0x20300000,.gpu=(u32)(usize)&boot,
        .input={0x20980000},.input_count=1,.ram_size=boot.ram_size};
    int result=arm_block_init(devices->block);
    terminal_print(result?"BCM2835 SD initialization failed.\n":"SD card ready. Mounting FAT32...\n");
    return result;
}
void arm_timer_irq(void) {
    if(bcm_read(0x20003000)&2) {
        bcm_write(0x20003000,2);bcm_write(0x20003010,bcm_time()+10000);task_timer_tick();
    }
}
void arm_timer_start(void) {
    extern void arm_irq_entry(void);
    /* Loader installed absolute low vectors; replace only its IRQ target. */
    bcm_write(0x38,(u32)(usize)arm_irq_entry);
    u32 zero=0;__asm__ volatile("mcr p15,0,%0,c7,c5,0; mcr p15,0,%0,c7,c5,4"::"r"(zero):"memory");
    bcm_write(0x2000b21c,0xffffffff);bcm_write(0x2000b220,0xffffffff);bcm_write(0x2000b224,0xffffffff);
    bcm_write(0x20003000,2);bcm_write(0x20003010,bcm_time()+10000);bcm_write(0x2000b210,2);
    __asm__ volatile("cpsie i":::"memory");
}
void arm_board_idle(void){u32 zero=0;__asm__ volatile("mcr p15,0,%0,c7,c0,4"::"r"(zero):"memory");}
void arm_board_power(u32 function) {
    if(function==0x84000009U) {
        bcm_write(0x20100024,0x5a00000a);
        bcm_write(0x2010001c,0x5a000020|(bcm_read(0x2010001c)&~0x30U));
    }
}
u32 arm_board_uptime(void) {
    u32 high,low,again;
    do {high=bcm_read(0x20003008);low=bcm_time();again=bcm_read(0x20003008);}while(high!=again);
    return (u32)((((unsigned long long)high<<32)|low)/1000);
}
