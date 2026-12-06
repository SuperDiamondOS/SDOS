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
int arm_board_prepare(u32 boot,struct ArmDevices* devices) {
    const u8* dtb=(const u8*)(usize)0x40000000U;
    if(boot>=0x40000000U&&boot<0x40100000U)dtb=(const u8*)(usize)boot;
    if(arm_devices(dtb,devices)||devices->ram_size<128U*1024*1024)return -1;
    arm_runtime_init(0x40000000U,devices->ram_size>0x40000000U?0x40000000U:devices->ram_size,0x42000000U);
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
