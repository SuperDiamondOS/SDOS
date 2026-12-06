#ifndef SDOS_FS_DRIVER_H
#define SDOS_FS_DRIVER_H
#include "user_api.h"
#include "partition_driver.h"
#define STORAGE_FS_ABI 1U
/* Filesystem modules retain no pointer to these stack arguments. A successful
   probe owns context until close. Paths passed to callbacks are volume-local. */
struct StorageFsVolume {
    void* context;
    u32 flags;
    char label[80], uuid[40];
};
struct StorageFsDriver {
    u32 version;
    const char* name;
    int (*probe)(const struct PartitionProbe*,unsigned long long first,
                 unsigned long long sectors,struct StorageFsVolume*);
    void (*close)(void*);
    int (*stat)(void*,const char*,usize* bytes,int* directory);
    int (*list)(void*,const char*,usize,struct FsDirEntry*);
    int (*read)(void*,const char*,usize offset,void*,usize length,usize* read);
};
/* Version 1 is read-only. A future ABI must explicitly negotiate mutations. */
#endif
