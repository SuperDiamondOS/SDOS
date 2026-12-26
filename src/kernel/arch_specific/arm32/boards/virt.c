#include "../platform.h"
const char* arm_usb_host_path=0;
#include "virtio_mmio.h"
#include "terminal.h"
#include "task.h"
const char *arm_board_name="QEMU virt / Cortex-A15",
    *arm_display_path="/SDOS/DRIVERS/DISPADAP/VIRTIO.LIB",*arm_display_name="VIRTIO",
    *arm_input_path="/SDOS/DRIVERS/INPUT/VIRTIO.LIB";
static volatile u32* const gicd=(volatile u32*)0x08000000;
static volatile u32* const gicc=(volatile u32*)0x08010000;
void arm_timer_irq(void) {
    u32 irq=gicc[3];
    if((irq&1023)==30) {
        u32 interval=virt_frequency()/100;
        __asm__ volatile("mcr p15,0,%0,c14,c2,0"::"r"(interval):"memory");
    }
    if((irq&1023)<1020)gicc[4]=irq;
    if((irq&1023)==30)task_timer_tick();
}
void arm_timer_start(void) {
    extern u8 arm_vectors[];
    u32 base=(u32)(usize)arm_vectors,control;
    __asm__ volatile("mcr p15,0,%0,c12,c0,0; mrc p15,0,%1,c1,c0,0":"+r"(base),"=r"(control)::"memory");
    control&=~(1U<<13);
    __asm__ volatile("mcr p15,0,%0,c1,c0,0; isb"::"r"(control):"memory");
    ((volatile u8*)gicd)[0x400+30]=0x80;
    gicd[0x100/4]=1U<<30;gicd[0]=1;gicc[1]=255;gicc[2]=0;gicc[0]=1;
    u32 interval=virt_frequency()/100,enabled=1;
    __asm__ volatile("mcr p15,0,%0,c14,c2,0; mcr p15,0,%1,c14,c2,1; isb; cpsie i"::"r"(interval),"r"(enabled):"memory");
}
/* RAM above 4 GiB appears where this board's unused PCI devices would be. Only
   the large page tables (LPAE, ARM's PAE) can lead there: one entry per GiB, all
   addresses the same as without them, and 2 MiB entries for the first GiB. */
#define WINDOW 0x10000000U
#define WINDOW_END 0x3e000000U
#define PAGE_LARGE 0x200000U
static unsigned long long pages_giga[4] __attribute__((aligned(32)));
static unsigned long long pages_first[512] __attribute__((aligned(4096)));
static u32 map_high_ram(unsigned long long physical,unsigned long long size) {
    /* block, usable from both modes, shared, accessed; memory or device */
    const unsigned long long ram=0x741|4,device=0x741|(1ULL<<54);
    u32 features,mair=0xff04,control=0x80003500U,table=(u32)(usize)pages_giga,zero=0,sctlr;
    __asm__ volatile("mrc p15,0,%0,c0,c1,4":"=r"(features));
    if((features&15)<5)return 0;
    if(size>WINDOW_END-WINDOW)size=WINDOW_END-WINDOW;
    u32 bytes=(u32)size&~(PAGE_LARGE-1);
    for(u32 i=0;i<512;i++) {
        u32 at=i*PAGE_LARGE;
        pages_first[i]=at>=WINDOW&&at-WINDOW<bytes?(physical+(at-WINDOW))|ram:at|device;
    }
    pages_giga[0]=(u32)(usize)pages_first|3U;
    for(u32 i=1;i<4;i++)pages_giga[i]=((unsigned long long)i<<30)|ram;
    __asm__ volatile("dsb; mcr p15,0,%1,c10,c2,0; mcr p15,0,%2,c2,c0,2; mcrr p15,0,%3,%4,c2; isb;"
        "mcr p15,0,%4,c8,c7,0; mcr p15,0,%4,c7,c5,0; mcr p15,0,%4,c7,c5,6; dsb; isb;"
        "mrc p15,0,%0,c1,c0,0; orr %0,%0,#0x1000; orr %0,%0,#5; mcr p15,0,%0,c1,c0,0; isb"
        :"=&r"(sctlr):"r"(mair),"r"(control),"r"(table),"r"(zero):"memory");
    return bytes;
}
int arm_board_prepare(u32 boot,struct ArmDevices* devices) {
    const u8* dtb=(const u8*)(usize)0x40000000U;
    if(boot>=0x40000000U&&boot<0x40100000U)dtb=(const u8*)(usize)boot;
    if(arm_devices(dtb,devices)||(!devices->ram_high&&devices->ram_size<128U*1024*1024))return -1;
    /* RAM starts at 1 GiB, so 3 GiB of it have ordinary addresses. */
    unsigned long long ram=((unsigned long long)devices->ram_high<<32)|devices->ram_size,low=0xc0000000U;
    arm_runtime_init(0x40000000U,ram>=low?0xbff00000U:(u32)ram,0x42000000U);
    u32 more=ram>low?map_high_ram(1ULL<<32,ram-low):0;
    if(more)arm_runtime_more(WINDOW,more);
    terminal_init();return arm_block_init(devices->block);
}
void arm_board_idle(void){__asm__ volatile("wfi");}
void arm_board_power(u32 function) {
    register u32 r0 __asm__("r0")=function;
    __asm__ volatile("hvc #0":"+r"(r0)::"r1","r2","r3","memory");
}
u32 arm_board_uptime(void) {
    u32 low,high;__asm__ volatile("mrrc p15,0,%0,%1,c14":"=r"(low),"=r"(high));
    unsigned long long value=((unsigned long long)high<<32)|low;
    u32 divisor=virt_frequency()/1000U;
    return divisor?(u32)(value/divisor):0;
}
