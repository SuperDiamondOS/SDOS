#ifndef SDOS_SDFS_READ_CACHE_H
#define SDOS_SDFS_READ_CACHE_H
#include "sdfs.h"
struct SdfsReadCache;
/* Write-through, read-only cache. The guard checks removable-media identity. */
int sdfs_read_cache_open(const struct SdfsIo*, int (*guard)(void*), void*,
                         struct SdfsReadCache**, struct SdfsIo*);
void sdfs_read_cache_close(struct SdfsReadCache*);
#endif
