#ifndef SDOS_STORAGE_SPACE_H
#define SDOS_STORAGE_SPACE_H

#include "storage_api.h"

#define STORAGE_VOLUME_SPACE 20U
#define STORAGE_SPACE_SCAN_SECTORS 64U

/* Fixed 64-byte ABI on 32/64-bit targets. Set size and the exact mounted root
   (not a file, child directory or alias). flags is output, using STORAGE_*
   media flags. No administrator privilege is required; read access is checked.

   STORAGE_OK: all byte counts are valid and total == used + free. FAT totals
   describe data-cluster capacity, excluding reserved sectors/FAT tables; used
   includes allocated directories, metadata and unavailable/bad clusters.
   STORAGE_BUSY: accounting is incomplete; retry on a later UI tick, never in
   a tight loop. Each call scans at most 64 FAT sectors (8192 entries), in
   at most eight batches of up to eight contiguous sectors. FSInfo hints are
   not treated as verified counts, even when their clean-shutdown bit is set.
   STORAGE_UNSUPPORTED: filesystem has no allocation accounting implementation.
   STORAGE_IO: unavailable/stale medium or read failure. STORAGE_DENIED: no
   read access. STORAGE_INVALID: malformed request or not a mounted root.
   All counts are zero on non-OK results. Read-only does NOT mean full.
   Queries neither allocate disk clusters nor write/flush filesystem data. */
struct StorageSpaceRequest {
    unsigned int size, flags;
    char mount_path[32];
    unsigned long long total_bytes, used_bytes, free_bytes;
};

#endif
