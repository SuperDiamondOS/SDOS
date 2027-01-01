/* Moves a partition and changes its size, with the volume in it: FAT32 and SDFS. Nothing of it may be
   mounted. It knows only sectors of 512 bytes and the functions in struct PlaceIo, so the tests run
   it on files.

   Everything is checked before the first write: a damaged volume, or one that does not fit, stays as
   it is. A volume gets smaller before its partition does, and a partition larger before its volume.
   If the old and the new place do not overlap, the old one counts until the copy is complete. In all
   other cases A POWER CUT IN BETWEEN CAN DESTROY THE VOLUME. */
#ifndef SDOS_PARTITION_PLACE_H
#define SDOS_PARTITION_PLACE_H
#include "../sdfs/sdfs.h"

enum { PLACE_OK = 0, PLACE_IO = -1, PLACE_UNKNOWN = -2, PLACE_SMALL = -3, PLACE_DAMAGED = -4, PLACE_MEMORY = -5, PLACE_LOCKED = -6 };
#define PLACE_BATCH 64U
struct PlaceIo {
    void* context;
    int (*read)(void* context, u32 sector, u32 count, void* data);              /* 1: done; at most PLACE_BATCH */
    int (*write)(void* context, u32 sector, u32 count, const void* data);
    int (*flush)(void* context);
    void* (*alloc)(void* context, usize size);
    void (*free)(void* context, void* data);
    int (*table)(void* context, u32 first, u32 sectors);                        /* 1: the partition is there now */
    void (*progress)(void* context, const char* what, u32 percent);
};
enum PlaceKind { PLACE_NOTHING, PLACE_FAT, PLACE_SDFS, PLACE_SEALED };
#define PLACE_SLOTS 64U
#define PLACE_PAGE 1024U                    /* entries of a FAT: 8 sectors */
struct Place {
    const struct PlaceIo* io;
    u32 first, sectors;
    enum PlaceKind kind;
    u8 *data, *used;                        /* PLACE_BATCH sectors; a bit for each cluster or page */
    u32 front, unit, units, taken;          /* sectors before the first unit, sectors of a unit, how many, in use */
    u32 reserved, fats, fat, root, backup, info;                                /* FAT32 */
    u32 *pages, slot[PLACE_SLOTS]; u8 dirty[PLACE_SLOTS];
    u32 *list, listed, room;                /* folders to look at: first cluster, and that of the parent */
    const char* what; u32 done;
};

static u32 place_get(const u8* p, u32 n) { u32 v = 0; while (n--) v = v << 8 | p[n]; return v; }
static void place_put(u8* p, u32 v) { for (u32 i = 0; i < 4U; i++) p[i] = (u8)(v >> (i * 8U)); }
static int place_read(struct Place* p, u32 at, u32 count, void* data) { return p->io->read(p->io->context, p->first + at, count, data) ? 0 : PLACE_IO; }
static int place_write(struct Place* p, u32 at, u32 count, const void* data) { return p->io->write(p->io->context, p->first + at, count, data) ? 0 : PLACE_IO; }
static int place_flush(struct Place* p) { return p->io->flush(p->io->context) ? 0 : PLACE_IO; }
static void place_tell(struct Place* p, unsigned long long done, unsigned long long all) {
    while (all > 0xffffffU) { all >>= 1; done >>= 1; }
    if (p->io->progress) p->io->progress(p->io->context, p->what, all ? (u32)done * 100U / (u32)all : 100U);
}
static int place_bit(const struct Place* p, u32 n) { return p->used[n >> 3] >> (n & 7U) & 1; }
static void place_mark(struct Place* p, u32 n, int on) { if (on) p->used[n >> 3] |= (u8)(1U << (n & 7U)); else p->used[n >> 3] &= (u8)~(1U << (n & 7U)); }

/* --- FAT32: the table, a few pages of it in memory */

static int fat_keep(struct Place* p) {
    for (u32 s = 0; s < PLACE_SLOTS; s++) {
        if (!p->dirty[s]) continue;
        u32 page = p->slot[s] - 1U, count = p->fat - page * 8U < 8U ? p->fat - page * 8U : 8U;
        for (u32 f = 0; f < p->fats; f++) if (place_write(p, p->reserved + f * p->fat + page * 8U, count, p->pages + s * PLACE_PAGE)) return PLACE_IO;
        p->dirty[s] = 0;
    }
    return 0;
}
static int fat_slot(struct Place* p, u32 cluster, u32** entry) {
    u32 page = cluster / PLACE_PAGE, s = page % PLACE_SLOTS, count = p->fat - page * 8U < 8U ? p->fat - page * 8U : 8U;
    if (p->slot[s] != page + 1U) {
        if (p->dirty[s] && fat_keep(p)) return PLACE_IO;
        p->slot[s] = 0;
        if (place_read(p, p->reserved + page * 8U, count, p->pages + s * PLACE_PAGE)) return PLACE_IO;
        p->slot[s] = page + 1U;
    }
    *entry = p->pages + s * PLACE_PAGE + cluster % PLACE_PAGE;
    return 0;
}
static int fat_get(struct Place* p, u32 cluster, u32* value) {
    u32* e; if (fat_slot(p, cluster, &e)) return PLACE_IO;
    *value = place_get((const u8*)e, 4) & 0x0fffffffU; return 0;
}
static int fat_set(struct Place* p, u32 cluster, u32 value) {
    u32* e; if (fat_slot(p, cluster, &e)) return PLACE_IO;
    place_put((u8*)e, (place_get((const u8*)e, 4) & 0xf0000000U) | value); p->dirty[cluster / PLACE_PAGE % PLACE_SLOTS] = 1; return 0;
}
static u32 fat_sector(const struct Place* p, u32 cluster) { return p->front + (cluster - 2U) * p->unit; }
static int fat_is(const struct Place* p, u32 cluster) { return cluster >= 2U && cluster - 2U < p->units; }
static int fat_list(struct Place* p, u32 cluster, u32 parent) {
    if (p->listed + 2U > p->room) {
        u32 room = p->room ? p->room * 2U : 1024U; u32* list = p->io->alloc(p->io->context, (usize)room * 4U);
        if (!list) return PLACE_MEMORY;
        for (u32 i = 0; i < p->listed; i++) list[i] = p->list[i];
        if (p->list) p->io->free(p->io->context, p->list);
        p->list = list; p->room = room;
    }
    p->list[p->listed++] = cluster; p->list[p->listed++] = parent; return 0;
}

/* --- FAT32: is everything in order, and which clusters are in use */

static int fat_chain(struct Place* p, u32 cluster) {
    for (u32 next; ; cluster = next) {
        if (!fat_is(p, cluster) || place_bit(p, cluster - 2U)) return PLACE_DAMAGED;
        place_mark(p, cluster - 2U, 1); p->taken++;
        if (fat_get(p, cluster, &next)) return PLACE_IO;
        if (next >= 0x0ffffff8U) return 0;
    }
}
/* The entries of a folder, one piece of it after the other. "visit" says 1 if it changed the entry. */
static int fat_folder(struct Place* p, u32 cluster, u32 parent, int (*visit)(struct Place*, u8* entry, u32 folder, u32 parent)) {
    u32 folder = cluster; u8* piece = p->io->alloc(p->io->context, PLACE_BATCH * 512U); int rc = 0, end = 0;
    if (!piece) return PLACE_MEMORY;
    while (!rc && !end) {
        for (u32 at = 0; at < p->unit && !rc && !end; at += PLACE_BATCH) {
            u32 count = p->unit - at < PLACE_BATCH ? p->unit - at : PLACE_BATCH; int changed = 0;
            rc = place_read(p, fat_sector(p, cluster) + at, count, piece);
            for (u32 i = 0; i < count * 512U && !rc; i += 32U) {
                u8* e = piece + i;
                if (!e[0]) { end = 1; break; }
                if (e[0] == 0xe5U || (e[11] & 0x08U)) continue;                 /* deleted, a long name, the label */
                int v = visit(p, e, folder, parent); if (v < 0) rc = v; else if (v) changed = 1;
            }
            if (!rc && changed) rc = place_write(p, fat_sector(p, cluster) + at, count, piece);
        }
        if (!rc && !end) { rc = fat_get(p, cluster, &cluster); if (cluster >= 0x0ffffff8U) end = 1; }
    }
    p->io->free(p->io->context, piece); return rc;
}
static u32 fat_first(const u8* e) { return place_get(e + 20, 2) << 16 | place_get(e + 26, 2); }
static void fat_first_is(u8* e, u32 cluster) { e[20] = (u8)(cluster >> 16); e[21] = (u8)(cluster >> 24); e[26] = (u8)cluster; e[27] = (u8)(cluster >> 8); }
static int fat_look(struct Place* p, u8* e, u32 folder, u32 parent) {
    u32 first = fat_first(e); (void)parent;
    if (e[0] == '.') return 0;
    if (!first) return e[11] & 0x10U || place_get(e + 28, 4) ? PLACE_DAMAGED : 0;
    int rc = fat_chain(p, first); if (rc) return rc;
    return e[11] & 0x10U ? fat_list(p, first, folder) : 0;
}
static int fat_scan(struct Place* p) {
    int rc = fat_chain(p, p->root); p->listed = 0; p->what = "Checking the files";
    if (!rc) rc = fat_list(p, p->root, 0);
    while (!rc && p->listed) { p->listed -= 2U; rc = fat_folder(p, p->list[p->listed], p->list[p->listed + 1U], fat_look); }
    for (u32 c = 2; c - 2U < p->units && !rc; c++) {
        u32 value; rc = fat_get(p, c, &value);
        if (!rc && (value != 0) != place_bit(p, c - 2U)) rc = PLACE_DAMAGED;    /* lost clusters, or bad ones */
        if (!(c & 0xffffU)) place_tell(p, c, p->units);
    }
    return rc;
}
static int fat_open_volume(struct Place* p) {
    const u8* b = p->data; u32 total = place_get(b + 32, 4);
    p->unit = b[13]; p->reserved = place_get(b + 14, 2); p->fats = b[16]; p->fat = place_get(b + 36, 4); p->root = place_get(b + 44, 4);
    p->info = place_get(b + 48, 2); p->backup = place_get(b + 50, 2);
    if (place_get(b + 11, 2) != 512U || !p->unit || p->unit & (p->unit - 1U) || !p->reserved || !p->fats || p->fats > 2U || place_get(b + 17, 2) || place_get(b + 19, 2) ||
        place_get(b + 22, 2) || !p->fat || place_get(b + 40, 2) & 0x8fU || place_get(b + 42, 2)) return PLACE_UNKNOWN;
    unsigned long long front = p->reserved + (unsigned long long)p->fats * p->fat;
    if (total > p->sectors || front + p->unit > total || p->info >= p->reserved || p->backup >= p->reserved) return PLACE_DAMAGED;
    p->front = (u32)front; p->units = (total - p->front) / p->unit;
    if (p->units < 65525U) return PLACE_UNKNOWN;
    if (p->units > 0x0ffffff4U || (unsigned long long)p->fat * 128U < (unsigned long long)p->units + 2U || !fat_is(p, p->root)) return PLACE_DAMAGED;
    p->used = p->io->alloc(p->io->context, p->units / 8U + 1U); p->pages = p->io->alloc(p->io->context, PLACE_SLOTS * PLACE_PAGE * 4U);
    if (!p->used || !p->pages) return PLACE_MEMORY;
    for (u32 i = 0; i <= p->units / 8U; i++) p->used[i] = 0;
    return fat_scan(p);
}
/* Both copies of the boot sector, and how much is free. */
static int fat_describe(struct Place* p, u32 sectors) {
    for (u32 i = 0; i < 2U; i++) {
        u32 at = i ? p->backup : 0; if (i && !at) break;
        if (place_read(p, at, 1, p->data)) return PLACE_IO;
        if (p->data[510] == 0x55U && p->data[511] == 0xaaU) {
            place_put(p->data + 28, p->first); place_put(p->data + 32, sectors); place_put(p->data + 36, p->fat); place_put(p->data + 44, p->root);
            if (place_write(p, at, 1, p->data)) return PLACE_IO;
        }
        if (!p->info || at + p->info >= p->reserved) continue;
        if (place_read(p, at + p->info, 1, p->data)) return PLACE_IO;
        if (place_get(p->data, 4) != 0x41615252U || place_get(p->data + 484, 4) != 0x61417272U) continue;
        place_put(p->data + 488, p->units - p->taken); place_put(p->data + 492, 0xffffffffU);
        if (place_write(p, at + p->info, 1, p->data)) return PLACE_IO;
    }
    return place_flush(p);
}

/* --- FAT32: smaller. Clusters behind the new end go to free ones before it. */

struct FatMove { u32 units, next; };
static struct FatMove fat_move;             /* one partition at a time */
static int fat_bring(struct Place* p, u32* first) {
    u32 before = 0, cluster = *first, next, told = p->done & ~255U;
    for (;;) {
        if (fat_get(p, cluster, &next)) return PLACE_IO;
        if (cluster - 2U >= fat_move.units) {
            u32 to = fat_move.next; while (to < fat_move.units && place_bit(p, to)) to++;
            if (to >= fat_move.units) return PLACE_SMALL;
            /* Neighbours go together: one by one takes very long on slow disks. */
            u32 run = 1;
            while ((run + 1U) * p->unit <= PLACE_BATCH && next == cluster + run && to + run < fat_move.units && !place_bit(p, to + run)) { if (fat_get(p, next, &next)) return PLACE_IO; run++; }
            fat_move.next = to + run; to += 2U;
            for (u32 at = 0, all = run * p->unit; at < all; at += PLACE_BATCH) {
                u32 count = all - at < PLACE_BATCH ? all - at : PLACE_BATCH;
                if (place_read(p, fat_sector(p, cluster) + at, count, p->data) || place_write(p, fat_sector(p, to) + at, count, p->data)) return PLACE_IO;
            }
            if (before && fat_set(p, before, to)) return PLACE_IO;
            for (u32 i = 0; i < run; i++) {
                if (fat_set(p, to + i, i + 1U < run ? to + i + 1U : next) || fat_set(p, cluster + i, 0)) return PLACE_IO;
                place_mark(p, to + i - 2U, 1); place_mark(p, cluster + i - 2U, 0);
            }
            if (!before) *first = to;
            cluster = to + run - 1U; p->done += run - 1U;
        }
        if (++p->done - told >= 256U) { told = p->done; place_tell(p, p->done, p->taken); }
        if (next >= 0x0ffffff8U) return 0;
        before = cluster; cluster = next;
    }
}
static int fat_shift(struct Place* p, u8* e, u32 folder, u32 parent) {
    u32 first = fat_first(e), was = first;
    if (e[0] == '.') { u32 should = e[1] == '.' ? parent : folder; if (first == should) return 0; fat_first_is(e, should); return 1; }
    if (!first) return 0;
    int rc = fat_bring(p, &first); if (rc) return rc;
    if (e[11] & 0x10U && (rc = fat_list(p, first, folder == p->root ? 0 : folder)) != 0) return rc;
    if (first == was) return 0;
    fat_first_is(e, first); return 1;
}
static int fat_smaller(struct Place* p, u32 sectors) {
    if (sectors < p->front || (sectors - p->front) / p->unit < 65525U) return PLACE_SMALL;
    u32 units = (sectors - p->front) / p->unit; int rc;
    if (units > p->units) units = p->units;
    if (p->taken > units) return PLACE_SMALL;
    fat_move = (struct FatMove){units, 0}; p->listed = p->done = 0; p->what = "Moving files to the front";
    rc = fat_bring(p, &p->root); if (!rc) rc = fat_list(p, p->root, 0);
    while (!rc && p->listed) { p->listed -= 2U; rc = fat_folder(p, p->list[p->listed], p->list[p->listed + 1U], fat_shift); }
    if (rc) return rc;
    if (fat_keep(p)) return PLACE_IO;
    p->units = units; return fat_describe(p, sectors);
}

/* --- copying, and FAT32 larger */

static int place_needed(const struct Place* p, u32 at, u32 count) {
    if (!p->used || at < p->front) return 1;
    for (u32 n = (at - p->front) / p->unit; n <= (at + count - 1U - p->front) / p->unit && n < p->units; n++) if (place_bit(p, n)) return 1;
    return 0;
}
/* Sectors from "start" to "end" of the partition go to "target" on the disk; what is not in use stays behind. */
static int place_copy(struct Place* p, u32 start, u32 end, u32 target) {
    int up = target > p->first + start;     /* then from the end, so that nothing is overwritten before it was read */
    for (u32 done = 0, count; done < end - start; done += count) {
        count = end - start - done < PLACE_BATCH ? end - start - done : PLACE_BATCH;
        u32 at = up ? end - done - count : start + done;
        if (place_needed(p, at, count) && (place_read(p, at, count, p->data) || !p->io->write(p->io->context, target + (at - start), count, p->data))) return PLACE_IO;
        if (!(done & 0x1fffU)) place_tell(p, done, end - start);
    }
    return place_flush(p);
}
static int fat_larger(struct Place* p, u32 sectors) {
    u32 fat = p->fat, old = p->fat, units;
    for (;;) {                              /* a larger table takes space from the clusters */
        units = (sectors - p->reserved - p->fats * fat) / p->unit; if (units > 0x0ffffff4U) units = 0x0ffffff4U;
        if ((unsigned long long)fat * 128U >= (unsigned long long)units + 2U) break;
        fat += 32U;
    }
    if (units < p->units) return PLACE_SMALL;
    if (fat != old) {
        u32 front = p->reserved + p->fats * fat, had = p->units; u8* d = p->data;
        p->what = "Making room for a larger table";
        if (place_copy(p, p->front, p->front + had * p->unit, p->first + front)) return PLACE_IO;
        /* The first table stays where it is and gets longer; the second one is made from it. */
        for (u32 f = 0; f < p->fats; f++) for (u32 at = f ? 0 : old, count; at < fat; at += count) {
            count = at < old && old - at < PLACE_BATCH ? old - at : fat - at < PLACE_BATCH ? fat - at : PLACE_BATCH;
            if (at < old) { if (place_read(p, p->reserved + at, count, d)) return PLACE_IO; }
            else for (u32 i = 0; i < count * 512U; i++) d[i] = 0;
            if (place_write(p, p->reserved + f * fat + at, count, d)) return PLACE_IO;
        }
        p->fat = fat; p->front = front;
        for (u32 s = 0; s < PLACE_SLOTS; s++) p->slot[s] = 0;
    }
    p->units = units; return fat_describe(p, sectors);
}

/* --- SDFS */

struct PlaceVolume { struct Place* p; u32 sectors; };
static int vol_read(void* c, sdfs_u64 at, sdfs_u32 count, void* out) {
    struct PlaceVolume* v = c;
    if (at >= v->sectors || count > v->sectors - at) return -1;
    for (u32 part; count; at += part, count -= part, out = (u8*)out + part * 512U) { part = count < PLACE_BATCH ? count : PLACE_BATCH; if (place_read(v->p, (u32)at, part, out)) return -1; }
    return 0;
}
static int vol_write(void* c, sdfs_u64 at, sdfs_u32 count, const void* in) {
    struct PlaceVolume* v = c;
    if (at >= v->sectors || count > v->sectors - at) return -1;
    for (u32 part; count; at += part, count -= part, in = (const u8*)in + part * 512U) { part = count < PLACE_BATCH ? count : PLACE_BATCH; if (place_write(v->p, (u32)at, part, in)) return -1; }
    return 0;
}
static int vol_flush(void* c) { struct PlaceVolume* v = c; return place_flush(v->p); }
static void* vol_alloc(void* c, sdfs_size n) { struct PlaceVolume* v = c; return v->p->io->alloc(v->p->io->context, n); }
static void vol_free(void* c, void* data) { struct PlaceVolume* v = c; v->p->io->free(v->p->io->context, data); }
static struct SdfsIo vol_io(struct PlaceVolume* v) { return (struct SdfsIo){v, v->sectors, 0, vol_read, vol_write, vol_flush, vol_alloc, vol_free}; }
static int vol_result(int r) { return !r ? PLACE_OK : r == SDFS_IO ? PLACE_IO : r == SDFS_NO_SPACE ? PLACE_SMALL : r == SDFS_NO_MEMORY ? PLACE_MEMORY : r == SDFS_UNSUPPORTED || r == SDFS_INVALID ? PLACE_UNKNOWN : PLACE_DAMAGED; }
static int vol_open(struct Place* p) {
    struct PlaceVolume v = {p, p->sectors}; struct SdfsIo io = vol_io(&v); sdfs_u64 pages;
    p->what = "Checking the files"; place_tell(p, 0, 1);
    p->used = p->io->alloc(p->io->context, p->sectors / 64U + 1U); if (!p->used) return PLACE_MEMORY;
    for (u32 i = 0; i <= p->sectors / 64U; i++) p->used[i] = 0;
    int r = sdfs_used_pages(&io, p->used, &pages); if (r) return vol_result(r);
    p->unit = 8; p->units = (u32)pages; p->front = 0;
    return place_bit(p, 0) ? 0 : PLACE_DAMAGED;     /* the first page is always in use */
}
static void vol_progress(void* c, sdfs_u64 done, sdfs_u64 all) { place_tell(c, done, all); }
static int vol_size(struct Place* p, u32 sectors) {
    struct PlaceVolume v = {p, sectors > p->sectors ? sectors : p->sectors}; struct SdfsIo io = vol_io(&v);
    p->what = "Arranging the files"; return vol_result(sdfs_set_size(&io, sectors, p, vol_progress));
}

/* --- everything in order */

static int place_sealed(const u8* sector) {                                     /* SDFS with a password */
    const char* magic = "SDFSE1\r\n"; for (u32 i = 0; i < 8U; i++) if (sector[i] != (u8)magic[i]) return 0;
    return 1;
}
static int place_open(struct Place* p) {
    const char* sdfs = SDFS_MAGIC; int same = 1;
    if (place_read(p, 0, 1, p->data)) return PLACE_IO;
    for (u32 i = 0; i < 8U; i++) if (p->data[i] != (u8)sdfs[i]) same = 0;
    if (same) { p->kind = PLACE_SDFS; return vol_open(p); }
    if (place_sealed(p->data)) { p->kind = PLACE_SEALED; return 0; }
    if (p->data[510] != 0x55U || p->data[511] != 0xaaU) return PLACE_UNKNOWN;
    p->kind = PLACE_FAT; return fat_open_volume(p);
}
static int place_size(struct Place* p, u32 sectors) {
    if (p->kind == PLACE_SEALED) return PLACE_LOCKED;
    if (p->kind == PLACE_SDFS) return vol_size(p, sectors);
    return sectors < p->sectors ? fat_smaller(p, sectors) : fat_larger(p, sectors);
}
static int place_run(struct Place* p, u32 first, u32 sectors) {
    u32 common = sectors < p->sectors ? sectors : p->sectors; int rc = place_open(p);
    if (!rc && p->kind == PLACE_SEALED && sectors != p->sectors) rc = PLACE_LOCKED;
    if (rc) return rc;
    if (common < p->sectors) {
        rc = place_size(p, common); if (rc) return rc;
        if (!p->io->table(p->io->context, p->first, common)) return PLACE_IO;
        p->sectors = common;
        if (p->kind == PLACE_SDFS && first != p->first) { p->io->free(p->io->context, p->used); p->used = 0; rc = vol_open(p); if (rc) return rc; }
    }
    if (first != p->first) {
        p->what = "Moving the partition";
        if (place_copy(p, 0, common, first)) return PLACE_IO;
        p->first = first;
        if (p->kind == PLACE_FAT && fat_describe(p, p->front + p->units * p->unit)) return PLACE_IO;
        if (!p->io->table(p->io->context, first, common)) return PLACE_IO;
    }
    if (sectors > common) {
        if (!p->io->table(p->io->context, first, sectors)) return PLACE_IO;
        rc = place_size(p, sectors); if (rc) return rc;
    }
    place_tell(p, 1, 1); return 0;
}
/* The volume in "from" goes to a partition at "first" with so many sectors. */
static int partition_place(const struct PlaceIo* io, u32 from, u32 had, u32 first, u32 sectors) {
    struct Place* p = io->alloc(io->context, sizeof(*p)); int rc = PLACE_MEMORY;
    if (!p) return rc;
    for (usize i = 0; i < sizeof(*p); i++) ((u8*)p)[i] = 0;
    p->io = io; p->first = from; p->sectors = had; p->what = "";
    p->data = io->alloc(io->context, PLACE_BATCH * 512U);
    if (p->data) rc = place_run(p, first, sectors);
    void* all[] = {p->data, p->used, p->pages, p->list, p};
    for (u32 i = 0; i < 5U; i++) if (all[i]) io->free(io->context, all[i]);
    return rc;
}
#endif
