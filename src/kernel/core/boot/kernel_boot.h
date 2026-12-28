#ifndef SDOS_KERNEL_BOOT_H
#define SDOS_KERNEL_BOOT_H
#include "types.h"
#define KERNEL_TERMINAL_PATH "/SDOS/TERM/CORE/TERMINAL.BIN"
#define KERNEL_STARTUP_PATH "/SDOS/EZBOOT/EZBOOT.BIN"
#define KERNEL_ENV_PATH "/SDOS/TERM/TOOLS/ENV.BIN"
/* Platform code brings up hardware; filesystem/startup policy is shared. */
struct KernelBootOps {
    int (*prepare)(void* context);
    void (*devices_ready)(void* context);
    void (*start_scheduler)(void* context);
    int (*run)(const char* path,const char* args);
    void (*failure)(void* context);
    void (*print)(const char* text);
    int restart_terminal;
};
void kernel_boot(void* context,const struct KernelBootOps* ops);
#endif
