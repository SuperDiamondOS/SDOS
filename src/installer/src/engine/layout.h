/* The partitions of the disk as the person wants them. All changes happen in memory; install_run
   writes them. */
#ifndef SDOS_INSTALLER_LAYOUT_H
#define SDOS_INSTALLER_LAYOUT_H
#include "user_api.h"
#include "storage_api.h"
#include "../../../kernel/core/disk/partition_table.h"

#define LAYOUT_NAMES 32U
struct Installer;
struct Layout {
    struct Table table;
    struct StorageDiskInfo disk; u32 generation;
    int fresh;                              /* a new table: nothing of the old contents stays */
    int removed;                            /* partitions of the old table that are gone */
    int changed;                            /* the table here is not the one on the disk */
    u32 system, data;                       /* numbers in the table, 0: not chosen */
    u8 format[TABLE_ENTRIES + 1U];          /* 1: gets an empty FAT32 volume */
    struct { u32 first; char text[44]; } names[LAYOUT_NAMES]; u32 named;    /* what is on the disk now */
};
/* A partition, or free space for one (number 0). In the order of the disk. */
struct LayoutRow { u32 number, first, sectors; u8 type; const char* text; };

/* These return why it is not possible, or 0. layout_read: the table of the disk as it is; a disk
   without one needs layout_new first. */
const char* layout_read(struct Installer* in, struct Layout* l, const struct StorageDiskInfo* disk, u32 generation);
const char* layout_new(struct Installer* in, struct Layout* l, enum TableKind kind);
const char* layout_add(struct Installer* in, struct Layout* l, u32 first, u32 mib, u32* number);
void layout_remove(struct Layout* l, u32 number);
/* Moving a partition and changing its size is the only change that happens at once: the kernel does
   it with the volume in it, and a power cut can destroy that. in->progress says how far it is.
   layout_no_place: why not now. layout_room: where it can be, in sectors. */
const char* layout_no_place(const struct Layout* l, const struct LayoutRow* row);
void layout_room(struct Layout* l, const struct LayoutRow* row, unsigned long long* from, unsigned long long* to);
const char* layout_place(struct Installer* in, struct Layout* l, const struct LayoutRow* row, unsigned long long first, unsigned long long sectors);
/* The whole disk for SDOS: a new table with SYSTEM and DATA. */
const char* layout_whole(struct Installer* in, struct Layout* l, enum TableKind kind, u32 system_mib);
/* What a partition can be used for. */
const char* layout_no_system(const struct Installer* in, const struct LayoutRow* row);
const char* layout_no_data(const struct Installer* in, const struct LayoutRow* row);
const char* layout_no_format(const struct LayoutRow* row);
int layout_row(struct Layout* l, u32 index, struct LayoutRow* row);         /* 0: there is no such row */
int layout_find(struct Layout* l, u32 number, struct LayoutRow* row);
/* Why SDOS cannot be installed like this. */
const char* layout_trouble(struct Installer* in, struct Layout* l);
/* For the engine. layout_types: what SYSTEM and DATA are in the table. layout_loader: the code of
   "mbr" goes to the first sector; it loads BOOT2 from sector "place". */
void layout_types(struct Layout* l, int data_is_fat);
int layout_loader(struct Installer* in, struct Layout* l, const u8 mbr[512], u32 place);
int layout_write(struct Installer* in, struct Layout* l);
#endif
