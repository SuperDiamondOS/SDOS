#include "platform.h"
#include "terminal.h"
#include "fat32.h"
#include "kernel_boot.h"
#include "task.h"
#include "disk_driver.h"

volatile u32 arm_boot_stage;
static struct ArmDevices devices;
static void schedule_arm(void* context){(void)context;task_preemption_start();}
static int prepare_arm(void* context) {
    arm_boot_stage=1;
    int status=arm_board_prepare((u32)(usize)context,&devices);
    arm_boot_stage=2;
    return status;
}
static void ready_arm(void* context) {
    (void)context;
    arm_boot_stage=3;
    arm_display_init(&devices);
    disk_drivers_load(terminal_print);
    arm_memtest_if_requested();
    arm_boot_stage=4;
    terminal_print("SDOS ARM32 - ");terminal_print(arm_board_name);terminal_print("\n");
    terminal_print("TEXTDISP: DISPADAP -> ");terminal_print(arm_display_name);terminal_print(" (640x480)\n");
    terminal_print("Shared FAT32, ELF loader and app source tree.\n\n");
}
static void failed_arm(void* context) {
    (void)context;
    arm_boot_stage|=0x80000000U;
    for(;;)arm_board_idle();
}
void arm_main(u32 boot_dtb) {
    static const struct KernelBootOps ops={prepare_arm,ready_arm,schedule_arm,arm_run,
        failed_arm,terminal_print,1};
    kernel_boot((void*)(usize)boot_dtb,&ops);
}
