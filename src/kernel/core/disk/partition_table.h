/* The partition table of a disk, MBR or GPT: read it, change it in memory, write it back. The kernel
   and the installer use the same code, so it knows only sectors of 512 bytes and the functions in
   struct TableIo. Entries that nobody changes keep every byte.

   A GPT is on the disk twice. The copy that was not read is written first, so a power cut leaves
   one that is whole. The disks of SDOS have 32-bit sector numbers, so a GPT needs a disk of at most
   2 TiB: the second copy is at its end. */
#ifndef SDOS_PARTITION_TABLE_H
#define SDOS_PARTITION_TABLE_H

enum TableKind { TABLE_NONE, TABLE_MBR, TABLE_GPT };
enum { TABLE_OK = 0, TABLE_IO = -1, TABLE_BAD = -2, TABLE_FULL = -3, TABLE_TAKEN = -4, TABLE_UNSUPPORTED = -5 };
/* Kinds of partitions: the numbers of the MBR, also for a GPT. 0: something else. */
#define PART_FAT32 0x0cU
#define PART_SDFS 0x7fU
#define PART_LINUX 0x83U
#define PART_EFI 0xefU
#define TABLE_ENTRIES 128U              /* of a GPT: 32 sectors */
#define TABLE_ALIGN 2048U               /* new partitions start at a whole MiB */

struct TableIo {
    void* context;
    unsigned long long sectors;
    int (*read)(void* context, u32 sector, u32 count, void* data);              /* 1: done */
    int (*write)(void* context, u32 sector, u32 count, const void* data);
    int (*flush)(void* context);                                               /* may be 0 */
};
struct TablePart { u32 number; u8 type, active; unsigned long long first, sectors; };
struct Table {
    enum TableKind kind;
    unsigned long long sectors;         /* of the disk, as far as the table can reach */
    u32 second;                         /* GPT: 1 if this came from the copy at the end */
    u8 mbr[512], head[512], entries[TABLE_ENTRIES * 128U];
};

static u32 table_get32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static void table_put32(u8* p, u32 v) { for (u32 i = 0; i < 4U; i++) p[i] = (u8)(v >> (i * 8U)); }
static void table_put64(u8* p, unsigned long long v) { table_put32(p, (u32)v); table_put32(p + 4, (u32)(v >> 32)); }
static int table_same(const u8* a, const u8* b, u32 n) { while (n--) if (*a++ != *b++) return 0; return 1; }
static int table_empty(const u8* p, u32 n) { while (n--) if (*p++) return 0; return 1; }
static void table_fill(u8* p, u8 v, u32 n) { while (n--) *p++ = v; }
static void table_copy(u8* to, const u8* from, u32 n) { while (n--) *to++ = *from++; }
static u32 table_crc(const u8* p, u32 n) {
    u32 crc = ~0U;
    while (n--) { crc ^= *p++; for (u32 i = 0; i < 8U; i++) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U))); }
    return ~crc;
}
static const struct { u8 type, guid[16]; } table_kinds[] = {
    {PART_FAT32, {0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44, 0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7}},   /* basic data */
    {PART_EFI, {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b}},
    {PART_LINUX, {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4}},
    /* SDFS has its own: 5D053F5A-7C1E-4D8B-9E52-53444F534446. */
    {PART_SDFS, {0x5a, 0x3f, 0x05, 0x5d, 0x1e, 0x7c, 0x8b, 0x4d, 0x9e, 0x52, 0x53, 0x44, 0x4f, 0x53, 0x44, 0x46}},
};
#define TABLE_KINDS (sizeof(table_kinds) / sizeof(table_kinds[0]))

static u32 table_slots(const struct Table* t) { return t->kind == TABLE_GPT ? TABLE_ENTRIES : t->kind == TABLE_MBR ? 4U : 0; }
static u8* table_entry(struct Table* t, u32 number) { return t->kind == TABLE_GPT ? t->entries + (number - 1U) * 128U : t->mbr + 446U + (number - 1U) * 16U; }
/* 1: this number is a partition. Logical partitions of an MBR have none: they are inside their container. */
static int table_part(struct Table* t, u32 number, struct TablePart* out) {
    if (!number || number > table_slots(t)) return 0;
    const u8* e = table_entry(t, number);
    *out = (struct TablePart){.number = number};
    if (t->kind == TABLE_MBR) {
        if (!e[4]) return 0;
        out->type = e[4] == 0x0bU ? PART_FAT32 : e[4]; out->active = e[0] == 0x80U;
        out->first = table_get32(e + 8); out->sectors = table_get32(e + 12);
        return 1;
    }
    if (table_empty(e, 16)) return 0;
    for (u32 i = 0; i < TABLE_KINDS; i++) if (table_same(e, table_kinds[i].guid, 16)) out->type = table_kinds[i].type;
    out->active = (e[48] >> 2) & 1U;
    out->first = table_get32(e + 32) | (unsigned long long)table_get32(e + 36) << 32;
    out->sectors = (table_get32(e + 40) | (unsigned long long)table_get32(e + 44) << 32) - out->first + 1U;
    return 1;
}
/* The sectors that partitions can have: from *first on, *end is behind the last one. */
static void table_room(const struct Table* t, unsigned long long* first, unsigned long long* end) {
    *first = t->kind == TABLE_GPT ? table_get32(t->head + 40) : 1U;
    *end = t->kind == TABLE_GPT ? (unsigned long long)table_get32(t->head + 48) + 1U : t->sectors;
}
/* 1: nothing else is there; "except" is the number of a partition that does not count, or 0. */
static int table_free(struct Table* t, unsigned long long first, unsigned long long sectors, u32 except) {
    unsigned long long from, end; struct TablePart p;
    table_room(t, &from, &end);
    if (!sectors || first < from || first >= end || sectors > end - first || (t->kind == TABLE_MBR && sectors > 0xffffffffULL)) return 0;
    for (u32 n = 1; n <= table_slots(t); n++)
        if (n != except && table_part(t, n, &p) && first < p.first + p.sectors && p.first < first + sectors) return 0;
    return 1;
}
static int table_sound(struct Table* t) {
    struct TablePart p;
    for (u32 n = 1; n <= table_slots(t); n++)
        if (table_part(t, n, &p) && (p.first > 0xffffffffULL || p.sectors > 0x100000000ULL || !table_free(t, p.first, p.sectors, n))) return 0;
    return 1;
}
static int table_read_gpt(const struct TableIo* io, struct Table* t, u32 at) {
    u8* h = t->head; u8 crc[4]; u32 end = (u32)(t->sectors - 1U), array, last;
    if (!io->read(io->context, at, 1, h)) return TABLE_IO;
    if (!table_same(h, (const u8*)"EFI PART", 8)) return TABLE_BAD;
    table_copy(crc, h + 16, 4); table_fill(h + 16, 0, 4);
    if (table_get32(h + 8) != 0x10000U || table_get32(h + 12) != 92U || table_crc(h, 92) != table_get32(crc)) return TABLE_BAD;
    for (u32 i = 24; i < 56U; i += 8U) if (table_get32(h + i + 4U)) return TABLE_BAD;
    if (table_get32(h + 80) != TABLE_ENTRIES || table_get32(h + 84) != 128U || table_get32(h + 76)) return TABLE_UNSUPPORTED;
    array = table_get32(h + 72); last = table_get32(h + 48);
    if (table_get32(h + 24) != at || table_get32(h + 32) != (at == 1U ? end : 1U) || table_get32(h + 40) < 34U || table_get32(h + 40) > last ||
        last > end - 33U || (at == 1U ? array != 2U : array <= last || array > end - 32U)) return TABLE_BAD;
    if (!io->read(io->context, array, 32, t->entries)) return TABLE_IO;
    if (table_crc(t->entries, sizeof(t->entries)) != table_get32(h + 88)) return TABLE_BAD;
    t->kind = TABLE_GPT; t->second = at != 1U;
    return table_sound(t) ? TABLE_OK : TABLE_BAD;
}
static int table_read(const struct TableIo* io, struct Table* t) {
    u8* m = t->mbr; int protective = 0, used = 0, rc;
    t->kind = TABLE_NONE; t->second = 0; t->sectors = io->sectors > 0x100000000ULL ? 0x100000000ULL : io->sectors;
    if (t->sectors < 128U) return TABLE_UNSUPPORTED;
    if (!io->read(io->context, 0, 1, m) || !io->read(io->context, 1, 1, t->head)) return TABLE_IO;
    int marked = m[510] == 0x55U && m[511] == 0xaaU;
    for (u32 i = 0; i < 4U; i++) { const u8* e = m + 446U + i * 16U; if (marked && e[4] == 0xeeU) protective = 1; if (e[4]) used = 1; if (marked && e[0] & 0x7fU) used = 2; }
    if (protective || table_same(t->head, (const u8*)"EFI PART", 8)) {
        if (io->sectors > 0x100000000ULL) return TABLE_UNSUPPORTED;
        rc = table_read_gpt(io, t, 1);
        if (rc == TABLE_BAD) rc = table_read_gpt(io, t, (u32)(t->sectors - 1U));
        if (rc) t->kind = TABLE_NONE;
        return rc;
    }
    if (!marked) return table_empty(m, 512) ? TABLE_OK : TABLE_UNSUPPORTED;
    /* The boot sector of a filesystem without partitions has the same mark at its end. */
    if (used == 2 || ((m[0] == 0xebU || m[0] == 0xe9U) && !m[11] && (m[12] == 2U || m[12] == 4U || m[12] == 8U || m[12] == 16U) && m[16])) return TABLE_UNSUPPORTED;
    t->kind = TABLE_MBR;
    if (table_sound(t)) return TABLE_OK;
    t->kind = TABLE_NONE; return TABLE_BAD;
}
/* An empty table. "random" has 16 bytes. */
static int table_new(struct Table* t, enum TableKind kind, unsigned long long sectors, const u8* random) {
    if (sectors < 4096U || (kind == TABLE_GPT && sectors > 0x100000000ULL)) return TABLE_UNSUPPORTED;
    table_fill((u8*)t, 0, sizeof(*t));
    t->kind = kind; t->sectors = sectors > 0x100000000ULL ? 0x100000000ULL : sectors;
    t->mbr[510] = 0x55; t->mbr[511] = 0xaa;
    if (kind == TABLE_MBR) { table_copy(t->mbr + 440, random, 4); return TABLE_OK; }
    u8 *e = t->mbr + 446, *h = t->head; u32 end = (u32)(t->sectors - 1U);
    e[2] = 2; e[4] = 0xee; e[5] = e[6] = e[7] = 0xff; table_put32(e + 8, 1); table_put32(e + 12, end);
    table_copy(h, (const u8*)"EFI PART", 8); table_put32(h + 8, 0x10000U); table_put32(h + 12, 92);
    table_put32(h + 24, 1); table_put32(h + 32, end); table_put32(h + 40, 34); table_put32(h + 48, end - 33U);
    table_copy(h + 56, random, 16); h[63] = (u8)((h[63] & 15U) | 0x40U); h[64] = (u8)((h[64] & 63U) | 0x80U);
    table_put32(h + 72, 2); table_put32(h + 80, TABLE_ENTRIES); table_put32(h + 84, 128);
    return TABLE_OK;
}
/* Where a partition is. Its contents are not touched. */
static int table_place(struct Table* t, u32 number, unsigned long long first, unsigned long long sectors) {
    u8* e = table_entry(t, number);
    if (!table_free(t, first, sectors, number)) return TABLE_TAKEN;
    if (t->kind == TABLE_GPT) { table_put64(e + 32, first); table_put64(e + 40, first + sectors - 1U); return TABLE_OK; }
    /* Cylinders, heads and sectors: nothing that SDOS starts on uses them. */
    e[1] = e[5] = 0xfe; e[2] = e[3] = e[6] = e[7] = 0xff; table_put32(e + 8, (u32)first); table_put32(e + 12, (u32)sectors);
    return TABLE_OK;
}
/* "random" has 16 bytes; *number is the new one. A name is only in a GPT. */
static int table_add(struct Table* t, unsigned long long first, unsigned long long sectors, u8 type, const char* name, const u8* random, u32* number) {
    struct TablePart p; u32 n = 1, kind = 0;
    while (n <= table_slots(t) && table_part(t, n, &p)) n++;
    if (n > table_slots(t)) return TABLE_FULL;
    if (!table_free(t, first, sectors, 0)) return TABLE_TAKEN;
    while (kind < TABLE_KINDS && table_kinds[kind].type != type) kind++;
    if (kind == TABLE_KINDS) return TABLE_UNSUPPORTED;
    u8* e = table_entry(t, n);
    table_fill(e, 0, t->kind == TABLE_GPT ? 128U : 16U);
    if (t->kind == TABLE_GPT) {
        table_copy(e, table_kinds[kind].guid, 16); table_copy(e + 16, random, 16); e[23] = (u8)((e[23] & 15U) | 0x40U); e[24] = (u8)((e[24] & 63U) | 0x80U);
        for (u32 i = 0; name && name[i] && i < 35U; i++) e[56U + i * 2U] = (u8)name[i];
    } else e[4] = type;
    (void)table_place(t, n, first, sectors);
    *number = n; return TABLE_OK;
}
/* What an existing partition is for. */
static inline int table_kind(struct Table* t, u32 number, u8 type) {
    u8* e = table_entry(t, number); u32 kind = 0;
    while (kind < TABLE_KINDS && table_kinds[kind].type != type) kind++;
    if (kind == TABLE_KINDS) return TABLE_UNSUPPORTED;
    if (t->kind == TABLE_GPT) { table_copy(e, table_kinds[kind].guid, 16); table_fill(e + 48, 0, 8); } else e[4] = type;
    return TABLE_OK;
}
static void table_remove(struct Table* t, u32 number) { table_fill(table_entry(t, number), 0, t->kind == TABLE_GPT ? 128U : 16U); }

static int table_store(const struct TableIo* io, u32 at, u32 count, const u8* data) {
    u8 check[512];
    if (!io->write(io->context, at, count, data)) return TABLE_IO;
    for (u32 i = 0; i < count; i++) if (!io->read(io->context, at + i, 1, check) || !table_same(check, data + i * 512U, 512)) return TABLE_IO;
    return TABLE_OK;
}
static int table_store_gpt(const struct TableIo* io, struct Table* t, int second) {
    u32 end = (u32)(t->sectors - 1U), at = second ? end : 1U, array = second ? end - 32U : 2U; u8* h = t->head;
    table_put32(h + 24, at); table_put32(h + 32, second ? 1U : end); table_put32(h + 72, array);
    table_put32(h + 88, table_crc(t->entries, sizeof(t->entries)));
    table_put32(h + 16, 0); table_put32(h + 16, table_crc(h, 92));
    int rc = table_store(io, array, 32, t->entries);
    if (!rc) rc = table_store(io, at, 1, h);
    if (!rc && io->flush && !io->flush(io->context)) rc = TABLE_IO;
    table_put32(h + 16, 0);
    return rc;
}
static int table_write(const struct TableIo* io, struct Table* t) {
    if (t->kind == TABLE_NONE) return TABLE_UNSUPPORTED;
    if (t->kind == TABLE_GPT) {
        int rc = table_store_gpt(io, t, !t->second); if (!rc) rc = table_store_gpt(io, t, (int)t->second);
        if (rc) return rc;
    }
    int rc = table_store(io, 0, 1, t->mbr);
    return rc ? rc : io->flush && !io->flush(io->context) ? TABLE_IO : TABLE_OK;
}
#endif
