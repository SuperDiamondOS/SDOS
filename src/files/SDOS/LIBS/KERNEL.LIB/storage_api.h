#ifndef SDOS_STORAGE_API_H
#define SDOS_STORAGE_API_H
/* All sector addresses use 512-byte logical sectors. No narrowing of 64-bit
   capacity/partition fields is permitted before checking the disk ABI limit. */
#define STORAGE_DISKS 1U
#define STORAGE_PARTITIONS 2U
#define STORAGE_VOLUMES 3U
#define STORAGE_MOUNT 4U
#define STORAGE_UNMOUNT 5U
#define STORAGE_RESCAN 6U
/* Append-only operations. StorageRequest and all existing layouts are unchanged. */
#define STORAGE_PARTITION_CREATE 22U
#define STORAGE_VOLUME_RENAME 23U
/* Required exact request flag for both persistent mutation operations.
   DISKS returns the media generation in request.flags (not disk.flags).
   CREATE: id=disk ID (zero valid), index=that generation,
   partition.first_sector/start + sectors/count,
   partition.type="0C". Creates an unformatted primary entry of an MBR, or an
   entry "basic data" of a GPT; a disk without a table gets an MBR.
   RENAME: id=volume ID, volume.label=NUL-terminated FAT32 label.
   DELETE, FORMAT: id=partition ID, index=its disk's generation; FORMAT also
   partition.label=FAT32 label, for type 0B/0C only, and mounts the new volume.
   All require superadmin. The range or volume must not be mounted, and the
   system, data and any bootable partition are always refused; other partitions
   of the system disk are not. In a GPT, EFI system partitions count as bootable.
   DISK_TABLE: id=disk ID, index=its generation, disk.table="MBR" or "GPT": an
   empty partition table. Everything on the disk is lost, so nothing on it may be
   mounted, and it is never done to the disk with the system or its data. */
#define STORAGE_PARTITION_DELETE 31U
#define STORAGE_PARTITION_FORMAT 32U
#define STORAGE_DISK_TABLE 36U
/* Moves a partition and changes its size, with the volume in it: FAT32, or SDFS without a password
   (with one it can only be moved). id=partition ID, index=its disk's generation,
   partition.first_sector and sectors=the new place, where nothing else may be. Superadmins only, and
   not mounted; what computers start from is refused, but an installer may change its size. The
   volume is mounted again afterwards.
   The call returns when everything is done, which can take hours. Other programs run meanwhile, so
   call it from a thread. A POWER CUT CAN DESTROY THE VOLUME; SDOS refuses to switch off or restart.
   PLACE_PROGRESS: STORAGE_END if nothing is moved, otherwise id=partition ID, index=percent and
   partition.label=what happens now. */
#define STORAGE_PARTITION_PLACE 37U
#define STORAGE_PLACE_PROGRESS 38U
/* For an installer: whole disks, sector by sector (struct StorageRawRequest). Only if SDOS was
   started from a medium with INSTALLER=1 in its KERNEL.INI, only for superadmins, and never for
   the disks with the running system and its data. CLEAR comes first: it unmounts all volumes of
   the disk and forgets its partitions, and writes nothing. WRITE with count 0 makes everything
   written before permanent (STORAGE_UNSUPPORTED: this disk cannot do that). CLEAR and WRITE need flags=STORAGE_CONFIRM_WRITE. */
#define STORAGE_DISK_CLEAR 33U
#define STORAGE_DISK_READ 34U
#define STORAGE_DISK_WRITE 35U
#define STORAGE_CONFIRM_WRITE 0x80000000U
#define STORAGE_BLOCK 1U
#define STORAGE_REMOVABLE 2U
#define STORAGE_MEDIUM_UNKNOWN 0U
#define STORAGE_MEDIUM_CDROM 1U
#define STORAGE_MEDIUM_DVD 2U
#define STORAGE_MEDIUM_BLURAY 3U
#define STORAGE_MEDIUM_SD 4U
#define STORAGE_MEDIUM_USB 5U
#define STORAGE_READ_ONLY 1U
#define STORAGE_NO_MEDIA 2U
#define STORAGE_CAPACITY_KNOWN 4U
#define STORAGE_UNSUPPORTED_LBA 8U
#define STORAGE_PROTECTED 16U
#define STORAGE_BACKUP_TABLE 32U
#define STORAGE_IN_USE 64U
#define STORAGE_OK 0
#define STORAGE_END 1
#define STORAGE_INVALID -1
#define STORAGE_DENIED -2
#define STORAGE_IO -3
#define STORAGE_BUSY -4
#define STORAGE_UNSUPPORTED -5
#define STORAGE_LIMIT -6
/* File writes, appends, mkdir and rename preserve this distinct failure. */
#define STORAGE_NO_SPACE -7
#define STORAGE_EXISTS -8
#define STORAGE_MEDIA_READ_ONLY -9
/* The volume has errors. PARTITION_PLACE has changed nothing then. */
#define STORAGE_DAMAGED -10
struct StorageRawRequest {
    unsigned int size, disk, generation, flags;     /* generation: from STORAGE_DISKS */
    unsigned long long sector;
    unsigned int count, reserved;
    void* data;                                     /* count * 512 bytes */
};
struct StorageDiskInfo {
    unsigned int id, disk_class, medium, flags, native_sector_bytes, bus, location;
    unsigned long long sectors;
    char name[24], driver[32], table[16];
    int table_status;
};
struct StoragePartitionInfo {
    unsigned int id, disk_id, number, flags;
    unsigned long long first_sector, sectors;
    char table[16], uuid[40], type[40], label[80];
};
struct StorageVolumeInfo {
    unsigned int id, disk_id, partition_id, flags, owner_uid;
    unsigned long long first_sector, sectors;
    char filesystem[16], label[80], uuid[40], mount_path[32];
};
struct StorageRequest {
    unsigned int size, index, id, flags;
    char path[32];
    union {
        struct StorageDiskInfo disk;
        struct StoragePartitionInfo partition;
        struct StorageVolumeInfo volume;
    } info;
};
#endif
