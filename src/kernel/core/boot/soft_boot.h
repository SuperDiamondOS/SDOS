#ifndef SDOS_SOFT_RESTART_H
#define SDOS_SOFT_RESTART_H
#include "types.h"
/* SEMIREBOOT: restart from the boot sector without a hardware reset.
   Shared by the kernel (soft_restart.c), the MBR and BOOT2.

   The kernel reads the boot sector, BOOT2, the kernel and the boot drivers with
   its own disk drivers into one image, clears the remaining RAM and jumps to
   0000:7C00 in real mode. MBR and BOOT2 see SOFT_RESTART_MAGIC and take every
   file from the image: firmware usually cannot read a USB disk any more once
   an operating system has driven its controller. */
#define SOFT_STATE_ADDRESS 0x504U          /* u32: who started this boot */
#define SOFT_RESUMED_ADDRESS 0x508U        /* u32: BOOT2 was started by a SEMIREBOOT */
#define SOFT_RESTART_MAGIC 0x494D4553U     /* "SEMI": set just before the jump */
#define SOFT_BIOS_MAGIC 0x534F4942U        /* "BIOS": this boot came through MBR and BOOT2 */

/* Boot sector bytes 432-439: this tag, then BOOT2's length in sectors (u16).
   BOOT2 starts at LBA 1. Both are also in /SDOS/BOOT, which SEMIREBOOT prefers. */
#define SOFT_TAG_OFFSET 432U
#define SOFT_TAG 0x31524453U               /* "SDR1" */
/* Both boot sectors have the place of BOOT2 as an absolute sector (u32), which the installer changes:
   in the MBR at 428, in the boot sector of the system volume (/SDOS/BOOTLDR.BIN) at 500. The latter
   has this tag at 504 instead, and no partition table. */
#define BOOT_MBR_PLACE 428U
#define BOOT_VOLUME_PLACE 500U
#define BOOT_VOLUME_TAG_OFFSET 504U
#define BOOT_VOLUME_TAG 0x31564453U        /* "SDV1" */
/* The boot sector of a CD has the same form with this tag, and the place counts sectors of 2048 bytes.
   BOOT2 then copies the CD into memory (KERNEL_MEMORY_RAM_DISK). */
#define BOOT_CD_TAG 0x31434453U            /* "SDC1" */

/* Physical 32-64 MiB: above everything BOOT2 loads, below the kernel heap. */
#define SOFT_IMAGE_ADDRESS 0x02000000U
#define SOFT_IMAGE_MAX 0x02000000U
#define SOFT_IMAGE_FILES 12U
struct SoftFile { char path[48]; u32 offset, size; };
struct SoftImage {
    u32 magic, size, count, checksum;      /* checksum: all bytes after this header */
    struct SoftFile files[SOFT_IMAGE_FILES];
};
static inline u32 soft_checksum(const struct SoftImage* image) {
    const u8* p = (const u8*)image + 16; u32 h = 0x811c9dc5U;
    for (u32 n = image->size - 16U; n; n--) h = (h ^ *p++) * 0x01000193U;
    return h;
}
#endif
