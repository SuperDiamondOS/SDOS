/* ACPI power off (S5), as Linux and Windows do it: \_PTS(5), then the sleep type
   from \_S5 goes into the PM1 control registers with "sleep enable".
   uACPI is built here without the event and PM1 code (UACPI_REDUCED_HARDWARE),
   so this file drives those registers itself. */
#include "platform.h"
#include "driver_pci.h"
#include <uacpi/acpi.h>
#include <uacpi/sleep.h>
#include <uacpi/tables.h>
#include <uacpi/utilities.h>

#define SCI_ENABLED 1U
#define SLEEP_BITS 0x3c00U                                 /* type and enable */
#define SLEEP_ENABLE 0x2000U
#define INTEL 0x8086U

static u16 in16(u32 port){u16 n;__asm__ volatile("inw %1,%0":"=a"(n):"Nd"((u16)port));return n;}
static void out16(u32 port,u16 n){__asm__ volatile("outw %0,%1"::"a"(n),"Nd"((u16)port));}
static int fail(char* why,usize size,const char* text){battery_copy(why,size,text);return -1;}

/* \_S5 is a package with the values for PM1a and PM1b, or one with both bytes. */
static int sleep_types(u32* a,u32* b) {
    uacpi_object* obj=0;uacpi_object_array list;uacpi_u64 first=0,second=0;int ok=0;
    if(!uacpi_eval_simple_package(uacpi_namespace_root(),"_S5",&obj)&&!uacpi_object_get_package(obj,&list)&&list.count&&
       !uacpi_object_get_integer(list.objects[0],&first)) {
        if(list.count==1){second=first>>8;ok=1;}
        else ok=!uacpi_object_get_integer(list.objects[1],&second);
    }
    if(obj)uacpi_object_unref(obj);
    *a=(u32)first&7U;*b=(u32)second&7U;return ok;
}
/* The xHCI of Intel's 8 series wakes the computer up again right after it went
   off, unless its ports went back to the EHCI and it is in D3 (Linux: the quirks
   XHCI_SPURIOUS_REBOOT and XHCI_SPURIOUS_WAKEUP). Disks on USB are gone after it. */
static void quiet_usb(void) {
    for(u32 slot=0;slot<32U;slot++)for(u32 f=0;f<8U;f++) {
        struct DriverPci d={0,(u8)slot,(u8)f,0,0};
        u32 id=drv_pci_read(&d,0);
        if((id&0xffffU)==0xffffU){if(!f)break;continue;}
        if((id&0xffffU)==INTEL&&drv_pci_read(&d,8)>>8==0x0c0330U&&((id>>24)==0x8cU||(id>>24)==0x9cU)) {
            u32 bar=drv_pci_read(&d,4)&2U?drv_pci_bar(&d,0x10):0;u8 pm=drv_pci_cap(&d,1);
            drv_pci_write(&d,0xd8,0);drv_pci_write(&d,0xd0,0);
            if(bar) {
                volatile u32* op=(volatile u32*)(usize)(bar+*(volatile u8*)(usize)bar);
                op[0]&=~1U;for(u32 i=0;i<200U&&!(op[1]&1U);i++)uacpi_kernel_stall(100);
                op[0]|=2U;for(u32 i=0;i<2000U&&(op[0]&2U);i++)uacpi_kernel_stall(100);
            }
            if(pm)drv_pci_write16(&d,(u8)(pm+4),(u16)((drv_pci_read(&d,(u8)(pm+4))&~0x103U)|3U));
        }
        if(!f&&!(drv_pci_read(&d,12)&0x800000U))break;
    }
}
/* All enable bits off, all status bits cleared: nothing pending may wake it. */
static void quiet_events(u32 block,u32 length) {
    if(!block||block>0xffffU)return;
    for(u32 i=0;i<length/2U;i++)battery_out8((u16)(block+length/2U+i),0);
    for(u32 i=0;i<length/2U;i++)battery_out8((u16)(block+i),0xff);
}
static void sleep_now(u32 pm1a,u32 pm1b,u32 a,u32 b) {
    u16 first=(u16)((in16(pm1a)&~SLEEP_BITS)|(a<<10)),second=pm1b?(u16)((in16(pm1b)&~SLEEP_BITS)|(b<<10)):0;
    out16(pm1a,first);if(pm1b)out16(pm1b,second);          /* type first, some firmware needs that */
    out16(pm1a,(u16)(first|SLEEP_ENABLE));if(pm1b)out16(pm1b,(u16)(second|SLEEP_ENABLE));
}

int acpi_power_off(const struct KernelApi* api,char* why,usize size) {
    struct acpi_fadt* fadt;u32 a,b;
    if(!api||!why||!size)return -1;
    if(!battery_platform_init(api))return fail(why,size,battery_log);
    if(uacpi_initialize(UACPI_FLAG_NO_ACPI_MODE|UACPI_FLAG_BAD_CSUM_FATAL))return fail(why,size,"no ACPI tables found");
    if(uacpi_table_fadt(&fadt))return fail(why,size,"no FADT");
    if(uacpi_namespace_load())return fail(why,size,"the ACPI namespace could not be loaded");
    u32 pm1a=fadt->pm1a_cnt_blk,pm1b=fadt->pm1b_cnt_blk;
    if((fadt->flags&(1U<<20))||!pm1a||pm1a>0xffffU||pm1b>0xffffU)return fail(why,size,"no PM1 control register");
    /* Hand power management over from the firmware (SMM). */
    if(!(in16(pm1a)&SCI_ENABLED)&&fadt->smi_cmd&&fadt->acpi_enable) {
        battery_out8((u16)fadt->smi_cmd,fadt->acpi_enable);
        for(u32 i=0;i<30000U&&!(in16(pm1a)&SCI_ENABLED);i++)uacpi_kernel_stall(100);
        if(!(in16(pm1a)&SCI_ENABLED))return fail(why,size,"the firmware does not switch to ACPI mode");
    }
    battery_connect_ec();
    (void)uacpi_namespace_initialize();
    if(!sleep_types(&a,&b))return fail(why,size,"the firmware has no \\_S5");
    /* An error in \_PTS is no reason to stay on: Linux goes on as well. */
    (void)uacpi_prepare_for_sleep_state(UACPI_SLEEP_STATE_S5);
    quiet_usb();
    __asm__ volatile("cli");
    if(fadt->pm1_evt_len>=4U){quiet_events(fadt->pm1a_evt_blk,fadt->pm1_evt_len);quiet_events(fadt->pm1b_evt_blk,fadt->pm1_evt_len);}
    quiet_events(fadt->gpe0_blk,fadt->gpe0_blk_len);quiet_events(fadt->gpe1_blk,fadt->gpe1_blk_len);
    sleep_now(pm1a,pm1b,a,b);uacpi_kernel_sleep(2000);
    sleep_now(pm1a,pm1b,a,b);uacpi_kernel_sleep(2000);
    return fail(why,size,"the chipset did not switch the power off");
}
