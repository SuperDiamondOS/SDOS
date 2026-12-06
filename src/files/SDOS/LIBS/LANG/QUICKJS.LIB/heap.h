#ifndef SDOS_QUICKJS_HEAP_H
#define SDOS_QUICKJS_HEAP_H
#include <stddef.h>
void* node_malloc(size_t size);
void node_free(void* pointer);
void* node_realloc(void* pointer,size_t size);
size_t node_usable_size(void* pointer);
void node_heap_cleanup(void);
#endif
