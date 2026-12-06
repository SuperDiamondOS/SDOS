#ifndef SDOS_SDFS_SECURE_RANDOM_H
#define SDOS_SDFS_SECURE_RANDOM_H
#include <stddef.h>
/* No deterministic or clock-based fallback. Zero means all bytes supplied. */
int sdfs_secure_random(void* context, void* out, size_t length);
#endif
