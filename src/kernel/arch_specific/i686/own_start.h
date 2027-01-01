#ifndef SDOS_OWN_START_H
#define SDOS_OWN_START_H
#include "kernel_ext_api.h"
/* The loader's table, or one of the kernel's own if the loader lends no functions. */
const struct KernelExtApi* own_start(const struct KernelExtApi* api);
#endif
