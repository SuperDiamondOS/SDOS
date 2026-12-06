#ifndef SDOS_BOOT_HW_H
#define SDOS_BOOT_HW_H
#include "kernel_ext_api.h"
u8 boot_cmos_read(u8 reg);
void boot_reboot_after_enter(const struct KernelExtApi* api);
#endif
