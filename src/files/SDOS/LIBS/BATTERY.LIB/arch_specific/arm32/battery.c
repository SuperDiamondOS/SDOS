#include "battery.h"
u32 battery_api(void){return BATTERY_ABI;}
int battery_read(const struct KernelApi* api,u32 index,struct BatteryInfo* out,usize size) {
    (void)api;if(!out||size<sizeof(*out))return -1;
    *out=(struct BatteryInfo){.size=sizeof(*out),.index=index,.ac_online=BATTERY_UNKNOWN,
        .percentage=BATTERY_UNKNOWN,.state=BATTERY_UNKNOWN,.power_unit=BATTERY_UNKNOWN,
        .design_capacity=BATTERY_UNKNOWN,.full_capacity=BATTERY_UNKNOWN,.remaining=BATTERY_UNKNOWN,
        .rate=BATTERY_UNKNOWN,.voltage=BATTERY_UNKNOWN,.design_voltage=BATTERY_UNKNOWN,.cycles=BATTERY_UNKNOWN,
        .stage="QEMU ARM virt has no battery device or ACPI battery interface.",
        .diagnostic="No battery hardware present; no x86 EC/CMOS ports were accessed."};
    return -19;
}
