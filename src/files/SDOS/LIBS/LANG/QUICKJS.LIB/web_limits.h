#ifndef SDOS_WEB_LIMITS_H
#define SDOS_WEB_LIMITS_H
#include "user_api.h"
/* A limit is not a reservation. Leave three quarters of the currently free
   kernel heap for other processes, native DOM/media buffers and workers. */
static usize web_memory_budget(const struct KernelApi* api) {
    const usize mib=1024U*1024U;
    struct SystemUsage usage;
    if(!api||!api->system_usage||api->system_usage(&usage,sizeof(usage)))return 64U*mib;
    usize limit=usage.heap_free/4U;
    if(limit>256U*mib)limit=256U*mib;
    return limit;
}
#endif
