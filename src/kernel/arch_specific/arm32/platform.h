#ifndef SDOS_ARM_PLATFORM_H
#define SDOS_ARM_PLATFORM_H
#include "types.h"
struct ArmDevices {u32 block,gpu,input[8],input_count,rtc,ram_size,net,sound,ram_high;}; /* ram_high: size bits above 32 */
int arm_devices(const u8* dtb,struct ArmDevices* devices);
int arm_block_init(u32 address);
void arm_runtime_init(u32 base,u32 ram_size,u32 heap_start);
/* More memory for programs' large data only: devices cannot reach it. */
void arm_runtime_more(u32 base,u32 size);
int arm_board_prepare(u32 boot,struct ArmDevices* devices);
void arm_board_idle(void);
void arm_board_power(u32 function);
u32 arm_board_uptime(void);
extern const char *arm_board_name,*arm_display_path,*arm_display_name,*arm_input_path;
extern const char *arm_usb_host_path;
int arm_run(const char* path,const char* args);
void arm_display_init(const struct ArmDevices* devices);
void arm_memtest_if_requested(void);
extern volatile u32 arm_boot_stage;
#endif
