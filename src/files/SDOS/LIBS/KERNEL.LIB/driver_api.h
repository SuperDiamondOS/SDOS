#ifndef SDOS_DRIVER_API_H
#define SDOS_DRIVER_API_H
#include "types.h"
/* KernelApi.driver_control(operation, struct DriverRequest*, size): the hardware
   drivers (/SDOS/DRIVERS) the kernel has loaded. */
#define DRIVER_LIST 1U   /* index in; path, flags and status out. 1 after the last driver */
#define DRIVER_RESET 2U  /* administrators only: path in, status out */
/* Administrators only: path in, status out. The choice is kept in DRIVER_OFF_FILE,
   so it also holds after a restart. */
#define DRIVER_DISABLE 3U
#define DRIVER_ENABLE 4U
#define DRIVER_OFF_FILE "/SDOS/CONFIG/DRIVERS.OFF"
/* flags */
#define DRIVER_CAN_STOP 1U   /* exports driver_shutdown */
#define DRIVER_CAN_RESET 2U  /* and the kernel can start it again; it can be disabled too */
#define DRIVER_IS_OFF 4U     /* disabled */
enum { DRIVER_INVALID=-1, DRIVER_PERMISSION=-2, DRIVER_NOT_LOADED=-3, DRIVER_UNSUPPORTED=-4,
       DRIVER_BUSY=-5, DRIVER_NOT_STARTED=-6, DRIVER_OFF=-7 /* disabled: enable it first */, DRIVER_LIMIT=-8 };
struct DriverRequest {
    u32 size, index, flags;
    char path[128], status[96];
};
#endif
