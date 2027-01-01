/* partition_table.h on a disk in memory: MBR and GPT, changes, a power cut after every write, and
   tables with single wrong bytes. With a file name as argument it leaves disks for sfdisk. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "partition_table.h"
#include "partition_driver.h"

#define SECTORS 204800U
extern const struct PartitionDriver* gpt_driver(void);
extern const struct PartitionDriver* mbr_driver(void);
static u8 disk[SECTORS * 512U], saved[SECTORS * 512U];
static int writes_left = -1, writes;
static u8 random_bytes[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static int get(void* c, u32 at, u32 count, void* data) { (void)c; if (at >= SECTORS || count > SECTORS - at) return 0; memcpy(data, disk + at * 512U, count * 512U); return 1; }
/* The power goes in the middle of a write too: sector by sector. */
static int put(void* c, u32 at, u32 count, const void* data) {
    (void)c; assert(at < SECTORS && count <= SECTORS - at);
    for (u32 i = 0; i < count; i++) { if (!writes_left) return 0; if (writes_left > 0) writes_left--; writes++; memcpy(disk + (at + i) * 512U, (const u8*)data + i * 512U, 512); }
    return 1;
}
static const struct TableIo io = {0, SECTORS, get, put, 0};
static int probe_read(u32 id, u32 lba, void* out) { (void)id; return get(0, lba, 1, out); }
static struct PartitionResult result;
static int seen(const struct PartitionDriver* d) {
    struct PartitionProbe p = {sizeof(p), 0, SECTORS, probe_read};
    memset(&result, 0, sizeof(result)); result.size = sizeof(result); return d->probe(&p, &result);
}
static u32 add(struct Table* t, unsigned long long first, unsigned long long n, u8 type, const char* name) {
    u32 number = 0; random_bytes[0]++; assert(!table_add(t, first, n, type, name, random_bytes, &number)); return number;
}
static void leave(const char* folder, const char* name) {
    char path[300]; if (!folder) return;
    snprintf(path, sizeof(path), "%s/%s", folder, name); FILE* f = fopen(path, "wb"); assert(f && fwrite(disk, sizeof(disk), 1, f) == 1 && !fclose(f));
}

static void gpt(const char* folder) {
    static struct Table t, again; struct TablePart p; u32 n = 0;
    memset(disk, 0, sizeof(disk));
    assert(!table_read(&io, &t) && t.kind == TABLE_NONE);
    assert(!table_new(&t, TABLE_GPT, SECTORS, random_bytes));
    assert(add(&t, 2048, 20480, PART_EFI, "SDOS_SYS") == 1 && add(&t, 40960, 100000, PART_SDFS, "SDOS_DATA") == 2 && add(&t, 22528, 2048, PART_FAT32, 0) == 3);
    assert(table_add(&t, 24000, 10, PART_LINUX, 0, random_bytes, &n) == TABLE_TAKEN);
    assert(table_add(&t, 33, 10, PART_LINUX, 0, random_bytes, &n) == TABLE_TAKEN);
    assert(table_add(&t, SECTORS - 40, 8, PART_LINUX, 0, random_bytes, &n) == TABLE_TAKEN);      /* the copy at the end */
    assert(table_add(&t, 30000, 10, 0x42, 0, random_bytes, &n) == TABLE_UNSUPPORTED);
    assert(add(&t, SECTORS - 41, 8, PART_LINUX, "last") == 4);
    assert(!table_write(&io, &t)); leave(folder, "gpt.img");
    assert(!seen(gpt_driver()) && result.count == 4 && !result.flags);
    assert(result.entries[1].first_sector == 40960 && result.entries[1].sectors == 100000 && !strcmp(result.entries[1].label, "SDOS_DATA"));
    assert(!strcmp(result.entries[1].type, "5d053f5a-7c1e-4d8b-9e52-53444f534446") || !strcmp(result.entries[1].type, "5D053F5A-7C1E-4D8B-9E52-53444F534446"));
    assert(seen(mbr_driver()) != 0);
    assert(!table_read(&io, &again) && again.kind == TABLE_GPT && !again.second && !memcmp(again.entries, t.entries, sizeof(t.entries)));
    /* Every place where the power can go: the table before or the one after, never none. */
    table_remove(&again, 3); assert(!table_place(&again, 2, 30720, 120000)); assert(table_place(&again, 2, 30720, 180000) == TABLE_TAKEN);
    memcpy(saved, disk, sizeof(disk)); writes = 0; assert(!table_write(&io, &again)); int all = writes; int before = 0, after = 0;
    for (int cut = 0; cut <= all; cut++) {
        static struct Table other, found; other = again;
        memcpy(disk, saved, sizeof(disk)); writes_left = cut; int rc = table_write(&io, &other); writes_left = -1;
        assert((rc == 0) == (cut == all)); assert(!table_read(&io, &found) && found.kind == TABLE_GPT);
        int old = !memcmp(found.entries, t.entries, sizeof(t.entries)); assert(old || !memcmp(found.entries, again.entries, sizeof(again.entries)));
        if (old) before++; else after++;
        assert(!seen(gpt_driver()) && result.count == (old ? 4U : 3U));
        /* The next change repairs both copies. */
        assert(!table_write(&io, &found) && !table_read(&io, &other) && !other.second && !seen(gpt_driver()) && !result.flags);
    }
    assert(before && after); leave(folder, "gpt2.img");
    assert(table_part(&again, 2, &p) && p.first == 30720 && p.sectors == 120000 && p.type == PART_SDFS && !p.active && !table_part(&again, 3, &p));
    /* One wrong byte in the first copy: the second one is used. In both: refused. */
    for (u32 at = 512; at < 1024U + 512U; at += 7U) {
        if (at >= 512U + 92U && at < 1024U) continue;
        disk[at] ^= 0x10; assert(!table_read(&io, &t) && t.second); disk[at] ^= 0x10;
    }
    disk[512 + 40] ^= 1; disk[(SECTORS - 1U) * 512U + 40] ^= 1; assert(table_read(&io, &t) == TABLE_BAD && t.kind == TABLE_NONE);
}
static void mbr(const char* folder) {
    static struct Table t; struct TablePart p; u32 n = 0;
    memset(disk, 0, sizeof(disk)); assert(!table_new(&t, TABLE_MBR, SECTORS, random_bytes));
    for (u32 i = 0; i < 440U; i++) t.mbr[i] = (u8)(i * 3U + 1U);            /* a boot loader stays */
    assert(add(&t, 2048, 20480, PART_FAT32, 0) == 1 && add(&t, 22528, 2048, PART_LINUX, 0) == 2 && add(&t, 40960, SECTORS - 40960, PART_SDFS, 0) == 3);
    assert(table_add(&t, 0, 10, PART_LINUX, 0, random_bytes, &n) == TABLE_TAKEN && table_add(&t, SECTORS - 1U, 2, PART_LINUX, 0, random_bytes, &n) == TABLE_TAKEN);
    table_remove(&t, 2); assert(add(&t, 30000, 5, PART_LINUX, 0) == 2 && add(&t, 30005, 5, PART_LINUX, 0) == 4);
    assert(table_add(&t, 31000, 5, PART_LINUX, 0, random_bytes, &n) == TABLE_FULL);
    assert(!table_write(&io, &t)); leave(folder, "mbr.img");
    assert(!seen(mbr_driver()) && result.count == 4 && disk[100] == (u8)301);
    assert(!table_read(&io, &t) && t.kind == TABLE_MBR && table_part(&t, 3, &p) && p.type == PART_SDFS && p.first == 40960);
    table_put32(disk + 446 + 8, 22000); assert(table_read(&io, &t) == TABLE_BAD);       /* two partitions in one place */
}
static void others(void) {
    static struct Table t;
    memset(disk, 0, sizeof(disk)); disk[0] = 0xeb; disk[1] = 0x58; disk[12] = 2; disk[16] = 2; disk[510] = 0x55; disk[511] = 0xaa;
    assert(table_read(&io, &t) == TABLE_UNSUPPORTED);                       /* a FAT volume without a table */
    memset(disk, 7, 512); assert(table_read(&io, &t) == TABLE_UNSUPPORTED);
    struct TableIo large = io; large.sectors = 0x100000001ULL; assert(table_new(&t, TABLE_GPT, large.sectors, random_bytes) == TABLE_UNSUPPORTED);
    assert(!table_new(&t, TABLE_MBR, large.sectors, random_bytes) && t.sectors == 0x100000000ULL);
    /* Whatever is there: an answer, and nothing outside of the table. */
    srand(7);
    for (int round = 0; round < 3000; round++) {
        struct TablePart p; assert(!table_new(&t, round & 1 ? TABLE_GPT : TABLE_MBR, SECTORS, random_bytes)); add(&t, 2048, 100, PART_FAT32, 0);
        writes_left = -1; assert(!table_write(&io, &t));
        for (int k = 0; k < 6; k++) disk[(rand() % 3) * 512 + rand() % 512] = (u8)rand();
        for (u32 i = 0; i < 512U; i++) if (rand() % 64 == 0) disk[(SECTORS - 1U) * 512U + i] ^= 1;
        if (!table_read(&io, &t)) for (u32 i = 0; i < 300U; i++) if (table_part(&t, i, &p)) assert(p.first + p.sectors <= SECTORS);
    }
}
int main(int argc, char** argv) {
    gpt(argc > 1 ? argv[1] : 0); mbr(argc > 1 ? argv[1] : 0); others(); puts("partition tables: passed"); return 0;
}
