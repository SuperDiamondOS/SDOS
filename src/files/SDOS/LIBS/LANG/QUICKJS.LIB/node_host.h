#ifndef SDOS_NODE_HOST_H
#define SDOS_NODE_HOST_H
#include "user_api.h"
#include <stddef.h>
extern const struct KernelApi* node_api;
extern void* node_abort_target[16];
extern int node_abort_armed;
void node_heap_cleanup(void);
unsigned node_milliseconds(void);
void node_clock_reset(void);
int sdnode_run(const struct KernelApi*,const char* filename,const char* source,const char* arguments);
#endif
