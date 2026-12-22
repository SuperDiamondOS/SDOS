#ifndef SDOS_KERNEL_SOFT_RESTART_H
#define SDOS_KERNEL_SOFT_RESTART_H
#include "types.h"
/* Reads and checks everything the next boot needs. Changes nothing but the
   unused memory at SOFT_IMAGE_ADDRESS, so a failure leaves SDOS running:
   prints why and returns -1. any_build: do not compare kernel and modules. */
int soft_restart_prepare(int any_build,void (*print)(const char*));
/* Point of no return, only after a successful prepare. */
void soft_restart_run(void) __attribute__((noreturn));
#endif
