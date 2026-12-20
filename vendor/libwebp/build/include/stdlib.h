#ifndef SDOS_WEBP_STDLIB_H
#define SDOS_WEBP_STDLIB_H
#include <stddef.h>
void* malloc(size_t size);
void* calloc(size_t count, size_t size);
void free(void* pointer);
int abs(int value);
#endif
