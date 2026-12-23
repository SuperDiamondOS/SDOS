#ifndef SDOS_BATTERY_PLATFORM_H
#define SDOS_BATTERY_PLATFORM_H
#include "battery.h"
#include <uacpi/uacpi.h>
extern const struct KernelApi* battery_kernel;
extern char battery_log[512];
int battery_platform_init(const struct KernelApi*);
void battery_connect_ec(void);                    /* namespace loaded, not initialized */
void battery_copy(char*,usize,const char*);
u8 battery_in8(u16);
void battery_out8(u16,u8);
#endif
