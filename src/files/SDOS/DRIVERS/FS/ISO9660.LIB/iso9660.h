#ifndef SDOS_ISO9660_H
#define SDOS_ISO9660_H
#include "types.h"
#define ISO9660_ABI 1U
#define ISO9660_BLOCK_SIZE 2048U
#define ISO9660_NAME_MAX 128U
typedef int (*iso9660_read_fn)(void* context,u32 sector,u32 count,void* out);
struct Iso9660Node { u32 extent,size,is_directory; char name[ISO9660_NAME_MAX]; };
struct Iso9660Volume {
    u32 abi,first_sector,sector_count,blocks;
    iso9660_read_fn read;
    void* context;
    struct Iso9660Node root;
    char label[33];
    u8 scratch[ISO9660_BLOCK_SIZE];
};
/* Each callback returns 1 for success/continue, 0 for failure/stop. A directory
   callback stop is a successful early list completion. Serialize calls on one
   volume: its caller-owned scratch buffer is not reentrant. Read offsets/counts
   are bytes, disk callback addresses are 512-byte sectors. No write operations. */
typedef int (*iso9660_list_fn)(void* context,const struct Iso9660Node* entry);
struct Iso9660Driver {
    u32 abi,context_size;
    const char* name;
    int (*mount)(struct Iso9660Volume*,iso9660_read_fn,void*,u32,u32);
    int (*stat)(struct Iso9660Volume*,const char*,struct Iso9660Node*);
    int (*list)(struct Iso9660Volume*,const char*,iso9660_list_fn,void*);
    int (*read_area)(struct Iso9660Volume*,const char*,u32,void*,u32,u32*);
};
const struct Iso9660Driver* iso9660_driver(void);
#endif
