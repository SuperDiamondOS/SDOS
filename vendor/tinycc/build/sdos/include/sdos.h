#ifndef _SDOS_SDOS_H
#define _SDOS_SDOS_H
/* The KernelApi of the running program (set by _start in lib/sdcrt.c).
   Everything SDOS offers (files, windows, network, USB, threads) is a
   function pointer in struct KernelApi: see user_api.h. */
#include "user_api.h"
extern const struct KernelApi* sdos_api;
#endif