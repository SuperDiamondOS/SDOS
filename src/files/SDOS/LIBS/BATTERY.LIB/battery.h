#ifndef SDOS_BATTERY_H
#define SDOS_BATTERY_H
#include "user_api.h"
#define BATTERY_ABI 1U
#define BATTERY_UNKNOWN 0xFFFFFFFFU
/* Values are unknown unless their ACPI method returned valid data.
   Capacity/rate units: power_unit 0=mWh/mW, 1=mAh/mA. Voltage is mV. */
struct BatteryInfo {
    u32 size, count, index, present, ac_online, percentage, state;
    u32 power_unit, design_capacity, full_capacity, remaining, rate, voltage;
    u32 design_voltage, cycles, ec_count, method_error;
    char path[96], model[48], serial[48], chemistry[32], manufacturer[48];
    char stage[128], diagnostic[512];
};
typedef u32 (*battery_api_fn)(void);
typedef int (*battery_read_fn)(const struct KernelApi*,u32,struct BatteryInfo*,usize);
u32 battery_api(void);
int battery_read(const struct KernelApi*,u32,struct BatteryInfo*,usize);
/* Switches the computer off (ACPI S5). Returns only when that failed, with the
   reason in why. For the kernel: disks must be flushed and all other work stopped. */
typedef int (*acpi_power_off_fn)(const struct KernelApi*,char* why,usize size);
int acpi_power_off(const struct KernelApi*,char*,usize);
#endif
