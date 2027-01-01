/* Which partitions of a disk SDOS can start from or keep its data on, for BOOT2 and the kernel: FAT32
   and SDFS partitions of an MBR, or of a GPT as far as 32-bit sector numbers reach. Reading only and
   small; partition_table.h is for changing a table. */
#ifndef SDOS_BOOT_TABLE_H
#define SDOS_BOOT_TABLE_H

#define BOOT_PARTS 16U
#define BOOT_PART_FAT 0x0cU
#define BOOT_PART_SDFS 0x7fU
/* "id" with "first" says which partition is meant, also from the loader to the kernel: on an MBR the
   disk's signature, on a GPT the first four bytes of the partition's own GUID. */
struct BootPart { u32 type, first, sectors, id; };
typedef int (*BootRead)(u32 disk, u32 sector, void* out);

static u32 boot_get32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
/* A whole GPT header whose own place is "at": the sector of its entries, or 0. */
static u32 boot_gpt_head(const u8* h, u32 at) {
    u32 crc = ~0U;
    if (boot_get32(h) != 0x20494645U || boot_get32(h + 4) != 0x54524150U || boot_get32(h + 12) != 92U || boot_get32(h + 24) != at ||
        boot_get32(h + 76) || boot_get32(h + 80) > 128U || boot_get32(h + 84) != 128U) return 0;
    for (u32 i = 0; i < 92U; i++) {
        crc ^= i >= 16U && i < 20U ? 0U : h[i];
        for (u32 k = 0; k < 8U; k++) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc == boot_get32(h + 16) ? boot_get32(h + 72) : 0;
}
/* The number of partitions in "out", which has room for BOOT_PARTS; -1 if there is no table. "sector"
   is 512 bytes to work with. */
static int boot_table(BootRead read, u32 disk, u8* sector, struct BootPart* out) {
    u32 count = 0, id, entries, last = 0;
    if (!read(disk, 0, sector) || sector[510] != 0x55U || sector[511] != 0xaaU) return -1;
    id = boot_get32(sector + 440);
    for (u32 i = 0; i < 4U; i++) {
        const u8* e = sector + 446U + i * 16U;
        if (e[4] == 0xeeU) { last = boot_get32(e + 8) + boot_get32(e + 12) - 1U; break; }
        if ((e[4] != 0x0bU && e[4] != 0x0cU && e[4] != 0x7fU) || !boot_get32(e + 8) || !boot_get32(e + 12)) continue;
        out[count++] = (struct BootPart){e[4] == 0x7fU ? BOOT_PART_SDFS : BOOT_PART_FAT, boot_get32(e + 8), boot_get32(e + 12), id};
    }
    if (!last) return (int)count;
    /* The second copy counts if the first one is damaged. */
    entries = read(disk, 1, sector) ? boot_gpt_head(sector, 1) : 0;
    if (!entries && read(disk, last, sector)) entries = boot_gpt_head(sector, last);
    if (!entries) return -1;
    u32 all = boot_get32(sector + 80); count = 0;
    for (u32 i = 0; i < all && count < BOOT_PARTS; i++) {
        const u8* e = sector + (i % 4U) * 128U;
        if (!(i % 4U) && !read(disk, entries + i / 4U, sector)) return -1;
        u32 type = boot_get32(e);
        /* Basic data, EFI system, and SDFS (partition_table.h has the whole numbers). */
        if (type == 0xebd0a0a2U || type == 0xc12a7328U) type = BOOT_PART_FAT; else if (type == 0x5d053f5aU) type = BOOT_PART_SDFS; else continue;
        u32 first = boot_get32(e + 32), end = boot_get32(e + 40);
        if (!first || end < first || boot_get32(e + 36) || boot_get32(e + 44)) continue;
        out[count++] = (struct BootPart){type, first, end - first + 1U, boot_get32(e + 16)};
    }
    return (int)count;
}
#endif
