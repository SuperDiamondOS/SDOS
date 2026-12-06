#ifndef SDOS_DISK_RECOVERY_H
#define SDOS_DISK_RECOVERY_H
#include "disk.h"
#define DISK_RECOVERY_ABI 1U
struct DiskRecoveryInfo {
    struct DiskMedia media;
    u32 identity_size;
    u8 identity[64];
};
/* Kernel-private, pinned transport interface. No filesystem calls from these
 * callbacks. present is MMIO/cached only. probe advances one bounded reconnect
 * step and returns 1 for a safely usable read-only candidate, 0 to wait, -1
 * when ownership/DMA cannot safely recover. Never reset a shared controller.
 * read never writes media. commit enables ordinary I/O only after the kernel
 * has validated original disk identity, capacity, MBR and every required BPB.
 * probe on an already-connected transport returns cached identity/capacity. */
struct DiskRecoveryOps {
    u32 version, size;
    int (*present)(u32 location);
    int (*probe)(u32 location,struct DiskRecoveryInfo* out);
    int (*read)(u32 location,u32 lba,void* out_sector);
    int (*commit)(u32 location);
};
int disk_set_recovery(u32 disk,const struct DiskRecoveryOps* ops);
int disk_recovery_presence(u32 disk);
int disk_recovery_probe(u32 disk);
int disk_recovery_read(u32 disk,u32 lba,void* sector);
int disk_recovery_accept(u32 disk);
void disk_media_lost(u32 disk);
#endif
