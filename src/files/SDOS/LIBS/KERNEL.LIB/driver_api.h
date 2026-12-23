#ifndef SDOS_DRIVER_API_H
#define SDOS_DRIVER_API_H
#include "types.h"
/* KernelApi.driver_control(operation, struct DriverRequest*, size): the hardware
   drivers (/SDOS/DRIVERS) the kernel has loaded. */
#define DRIVER_LIST 1U   /* index in; path, flags and status out. 1 after the last driver */
#define DRIVER_RESET 2U  /* administrators only: path in, status out */
/* flags */
#define DRIVER_CAN_STOP 1U   /* exports driver_shutdown */
#define DRIVER_CAN_RESET 2U  /* and the kernel can start it again */
enum { DRIVER_INVALID=-1, DRIVER_PERMISSION=-2, DRIVER_NOT_LOADED=-3, DRIVER_UNSUPPORTED=-4,
       DRIVER_BUSY=-5, DRIVER_NOT_STARTED=-6 };
struct DriverRequest {
    u32 size, index, flags;
    char path[128], status[96];
};
#endif
