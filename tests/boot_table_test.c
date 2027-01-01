/* What BOOT2 and the kernel see of a disk (boot_table.h), with tables that partition_table.h made. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "../src/kernel/core/disk/partition_table.h"
#include "../src/kernel/core/disk/boot_table.h"
#define DISK 100000U
static u8 image[DISK * 512U];
static u32 broken = ~0U;
static int get(void* c, u32 at, u32 n, void* out) { (void)c; assert(at + n <= DISK); memcpy(out, image + at * 512U, n * 512U); return 1; }
static int set(void* c, u32 at, u32 n, const void* in) { (void)c; assert(at + n <= DISK); memcpy(image + at * 512U, in, n * 512U); return 1; }
static int boot_read(u32 disk, u32 at, void* out) { assert(disk == 7); if (at >= DISK || at == broken) return 0; memcpy(out, image + at * 512U, 512); return 1; }
int main(void) {
    static struct Table t; struct TableIo io = {0, DISK, get, set, 0}; struct BootPart p[BOOT_PARTS]; u8 sector[512], random[16]; u32 n;
    for (u32 i = 0; i < 16; i++) random[i] = (u8)(i * 17U + 3U);
    assert(boot_table(boot_read, 7, sector, p) == -1);
    assert(!table_new(&t, TABLE_MBR, DISK, random) && !table_add(&t, 2048, 4096, PART_LINUX, 0, random, &n) &&
           !table_add(&t, 8192, 4096, PART_FAT32, 0, random, &n) && !table_add(&t, 20480, 100, PART_SDFS, 0, random, &n) && !table_write(&io, &t));
    assert(boot_table(boot_read, 7, sector, p) == 2 && p[0].type == BOOT_PART_FAT && p[0].first == 8192 && p[0].sectors == 4096 &&
           p[1].type == BOOT_PART_SDFS && p[1].first == 20480 && p[1].sectors == 100 && p[0].id == table_get32(random) && p[1].id == p[0].id);
    memset(image, 0, sizeof(image));
    assert(!table_new(&t, TABLE_GPT, DISK, random));
    for (u32 i = 0; i < 20; i++) { random[0] = (u8)i; assert(!table_add(&t, 2048 + i * 2048, 2048, i == 19 || i == 1 ? PART_SDFS : i == 2 ? PART_EFI : i < 8 ? PART_LINUX : PART_FAT32, "x", random, &n)); }
    assert(!table_write(&io, &t));
    for (u32 way = 0; way < 4; way++) {     /* whole, first copy damaged, unreadable, both damaged */
        if (way == 1) image[512 + 60] ^= 1;
        broken = way == 2 ? 1U : ~0U;
        if (way == 3) image[(DISK - 1U) * 512U + 60] ^= 1;
        int count = boot_table(boot_read, 7, sector, p);
        if (way == 3) { assert(count == -1); break; }
        assert(count == 14 && p[0].type == BOOT_PART_SDFS && p[0].first == 4096 && p[0].id == (0x36251400U | 1U) && p[1].type == BOOT_PART_FAT && p[1].first == 6144 &&
               p[13].type == BOOT_PART_SDFS && p[13].sectors == 2048);
    }
    puts("PASS partitions for BOOT2 and the kernel: MBR, GPT, second copy of a GPT");
    return 0;
}
