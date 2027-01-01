/* Finds the GRUB of a Linux on a disk, and gives it an entry for SDOS.

   GRUB keeps its menu on ext2, ext3 or ext4. This code only reads those, with one exception: the
   comment "This file provides an easy way to add custom menu entries..." in /etc/grub.d/40_custom,
   and its copy in grub.cfg, become an entry of exactly the same length. So no size, no block and
   nothing in the journal changes. Without that comment, or on another filesystem, nothing is
   written, and the person gets the lines to add themself (GRUB_MANUAL). */
#ifndef SDOS_INSTALLER_GRUB_H
#define SDOS_INSTALLER_GRUB_H
#include "user_api.h"
#include "layout.h"

#define GRUB_MANUAL "/SDOS/BOOT/GRUB.TXT"   /* on the system partition */
struct Installer;
struct Grub {
    u32 disk, generation;
    const char* no;                         /* why it cannot get an entry by itself, or 0 */
    u32 first;                              /* the partition with grub.cfg */
    u32 custom_first;                       /* and the one with 40_custom, or 0 */
};
/* 1: there is a GRUB on this disk. Reads only. */
int grub_find(struct Installer* in, u32 disk, u32 generation, struct Grub* out);
/* Every GRUB that is still there when "l" is written: how many, at most "most". One on the disk of "l"
   comes first. */
u32 grub_list(struct Installer* in, struct Layout* l, struct Grub* out, u32 most);
/* 0, or why there is no entry. Nothing on the disk may be mounted (STORAGE_DISK_CLEAR). */
const char* grub_add(struct Installer* in, const struct Grub* grub);
#endif
