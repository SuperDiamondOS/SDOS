#ifndef SDOS_DRIVER_MANAGER_H
#define SDOS_DRIVER_MANAGER_H
#include "driver_api.h"
/* A driver library may export int driver_shutdown(void): stop the device
   completely (no DMA, no interrupts, commands finished) so that this or another
   driver can start it from the beginning. 0, or negative if it did not stop.
   It runs with interrupts off and other tasks stopped, so every wait must have a
   limit and nothing may be printed or allocated. */
typedef int (*driver_shutdown_fn)(void);
/* Every loaded driver, before a restart or before switching off. */
void driver_shutdown_all(void);
int driver_control(u32 operation,void* request,usize size);
/* DRIVER DISABLE. Sound asks before it starts a driver; network drivers are
   stopped by driver_apply_disabled() after the boot scan. */
int driver_is_disabled(const char* path);
void driver_apply_disabled(void);
#endif
