#ifndef SDOS_PARTITION_DRIVER_H
#define SDOS_PARTITION_DRIVER_H
#include "disk.h"
#include "storage_api.h"
#define PARTITION_DRIVER_ABI 1U
#define PARTITION_MAX_ENTRIES 256U
struct PartitionProbe {
    u32 size, disk_id;
    unsigned long long sectors; /* zero means capacity unknown */
    int (*read)(u32 disk,u32 lba,void* sector);
};
struct PartitionResult {
    u32 size, count, flags;
    char disk_uuid[40];
    struct StoragePartitionInfo entries[PARTITION_MAX_ENTRIES];
};
/* probe: 0 recognized+valid, 1 not this table, negative malformed/unsupported.
   A result is published only after the entire table validates. */
struct PartitionDriver {
    u32 version;
    const char* name;
    int (*probe)(const struct PartitionProbe*,struct PartitionResult*);
};
#endif
