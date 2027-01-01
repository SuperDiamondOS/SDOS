/* Makes a FAT32 volume that already holds its folders and files. All of them are known before the
   first sector is written, so the volume is written once from its beginning to its end, and compared
   the same way: fat_open, fat_add for every folder (before what is in it) and file, fat_plan, and then
   for FAT_WRITE and again for FAT_COMPARE: fat_begin, fat_data for the files in the same order, fat_end.
   fat_boot comes last; without it the volume is not one. No kernel, no libc: tests/fat_volume_test.c. */
#ifndef SDOS_INSTALLER_FAT_VOLUME_H
#define SDOS_INSTALLER_FAT_VOLUME_H

typedef unsigned char fat_u8;
typedef unsigned int fat_u32;
typedef unsigned long long fat_u64;
typedef __SIZE_TYPE__ fat_size;

#define FAT_BUFFER 1048576U
enum FatResult { FAT_OK = 0, FAT_IO_FAILED = -1, FAT_NO_SPACE = -2, FAT_NO_MEMORY = -3, FAT_BAD_NAME = -4, FAT_DIFFERENT = -5 };
enum FatMode { FAT_WRITE, FAT_COMPARE };

/* Sectors count from the start of the volume. Zero is success. */
struct FatIo {
    void* context;
    int (*read)(void*, fat_u32 sector, fat_u32 count, void* out);
    int (*write)(void*, fat_u32 sector, fat_u32 count, const void* in);
    void* (*alloc)(void*, fat_size);
    void (*free)(void*, void*);
};
struct FatItem;
struct FatVolume {
    struct FatIo io;
    struct FatItem *items, *last;           /* the root first, then in the order of fat_add */
    fat_u32 folders, files;
    fat_u32 sectors, hidden, per_cluster, reserved, fat, clusters, used;
    fat_u32 serial;
    fat_u8 label[11];
    const fat_u8 *code, *loader;            /* fat_loader */
    fat_u32 loader_sectors;
    /* while it is written or compared */
    enum FatMode mode;
    fat_u8 *buffer, *other;
    fat_u32 at, filled, left;               /* sector of the buffer, bytes in it, bytes left of the current file */
    struct FatItem* file;
};
struct FatTimes { const fat_u8 *created, *modified, *accessed; };   /* 8 bytes each, as in SDFS */

int fat_open(struct FatVolume* v, const struct FatIo* io, const char* label);
void fat_close(struct FatVolume* v);
/* path begins with /. attributes as on FAT; 16 is added for a folder. */
int fat_add(struct FatVolume* v, const char* path, int folder, fat_u32 attributes, const struct FatTimes* times, fat_u64 size);
/* The volume can start a computer: a boot loader lies between the boot sector and the tables, from
   FAT_LOADER on, and "code" is a boot sector that loads it (soft_boot.h: BOOT_VOLUME_PLACE). Before fat_plan. */
#define FAT_LOADER 32U
void fat_loader(struct FatVolume* v, const fat_u8 code[512], const fat_u8* loader, fat_u32 sectors);
/* Places everything in a volume of this size that begins at sector "hidden" of its disk. Can be called
   again with other sizes. */
int fat_plan(struct FatVolume* v, fat_u32 sectors, fat_u32 hidden, fat_u32 serial);
void fat_boot_sector(const struct FatVolume* v, fat_u8 out[512]);       /* after fat_plan */
fat_u32 fat_mib_needed(const struct FatVolume* v);          /* roughly, and never too little */
int fat_begin(struct FatVolume* v, enum FatMode mode);      /* writes zeros where fat_boot writes */
int fat_data(struct FatVolume* v, const void* data, fat_u32 size);
int fat_end(struct FatVolume* v);
int fat_boot(struct FatVolume* v);                          /* writes the boot sector and reads it again */
#endif
