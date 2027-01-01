#include "engine.h"
#include "storage_view.h"

static int disk_read(void* c, u32 at, u32 count, void* data) { return !install_raw(c, STORAGE_DISK_READ, at, count, data); }
static int disk_write(void* c, u32 at, u32 count, const void* data) { return !install_raw(c, STORAGE_DISK_WRITE, at, count, (void*)data); }
static int disk_flush(void* c) { int rc = install_raw(c, STORAGE_DISK_WRITE, 0, 0, 0); return !rc || rc == STORAGE_UNSUPPORTED; }
static struct TableIo table_io(struct Installer* in, const struct Layout* l) { return (struct TableIo){in, l->disk.sectors, disk_read, disk_write, disk_flush}; }
static void add_text(char* to, u32 room, const char* text) {
    u32 n = 0; while (to[n]) n++;
    while (*text && n + 1U < room) { to[n++] = *text >= ' ' && *text <= '~' ? *text : '?'; text++; }
    to[n] = 0;
}

const char* layout_read(struct Installer* in, struct Layout* l, const struct StorageDiskInfo* disk, u32 generation) {
    table_fill((u8*)l, 0, sizeof(*l));
    l->disk = *disk; l->generation = generation; in->disk = disk->id; in->generation = generation;
    for (u32 i = 0; i < 256U && l->named < LAYOUT_NAMES; i++) {
        struct StorageRequest r = {.size = sizeof(r), .index = i}; const struct StorageVolumeInfo* v = &r.info.volume;
        if (in->api->storage_control(STORAGE_VOLUMES, &r, sizeof(r))) break;
        if (v->disk_id != disk->id || v->first_sector > 0xffffffffULL) continue;
        l->names[l->named].first = (u32)v->first_sector;
        char* text = l->names[l->named++].text;
        add_text(text, 44, v->filesystem); if (v->label[0]) { add_text(text, 44, " "); add_text(text, 44, v->label); }
    }
    struct TableIo io = table_io(in, l); int rc = table_read(&io, &l->table);
    return !rc ? 0 : rc == TABLE_IO ? "The partition table could not be read." : rc == TABLE_BAD ? "The partition table is damaged." :
           "This disk has contents without a partition table that SDOS knows.";
}
static const char* random_bytes(struct Installer* in, u8* out, u32 size) {
    usize got = 0;
    return in->api->fs_read_area("/dev/urandom", 0, out, size, &got) || got != size ? "No random numbers for the partition table." : 0;
}
const char* layout_new(struct Installer* in, struct Layout* l, enum TableKind kind) {
    u8 random[16]; const char* no = random_bytes(in, random, sizeof(random));
    if (no) return no;
    random[0] |= 1U;
    if (table_new(&l->table, kind, l->disk.sectors, random)) return kind == TABLE_GPT ? "GPT is possible only on disks up to 2 TiB." : "This disk is too small.";
    l->fresh = l->changed = 1; l->system = l->data = 0; table_fill(l->format, 0, sizeof(l->format));
    return 0;
}
const char* layout_add(struct Installer* in, struct Layout* l, u32 first, u32 mib, u32* number) {
    u8 random[16]; const char* no = random_bytes(in, random, sizeof(random)); int rc;
    if (no) return no;
    random[0] |= 1U; l->changed = 1;
    rc = table_add(&l->table, first, (unsigned long long)mib * MIB, PART_FAT32, "", random, number);
    return !rc ? 0 : rc == TABLE_FULL ? "An MBR has room for 4 partitions only. Delete one, or use GPT." : "There is not enough space.";
}
void layout_remove(struct Layout* l, u32 number) {
    table_remove(&l->table, number); l->changed = 1;
    if (l->system == number) l->system = 0;
    if (l->data == number) l->data = 0;
    l->format[number] = 0; if (!l->fresh) l->removed++;
}
const char* layout_whole(struct Installer* in, struct Layout* l, enum TableKind kind, u32 system_mib) {
    struct LayoutRow free; const char* no = layout_new(in, l, kind);
    if (!no && (!layout_row(l, 0, &free) || free.sectors / MIB <= system_mib)) no = "This disk is too small.";
    if (!no) no = layout_add(in, l, free.first, system_mib, &l->system);
    if (!no) no = layout_add(in, l, free.first + system_mib * MIB, free.sectors / MIB - system_mib, &l->data);
    return no;
}

int layout_row(struct Layout* l, u32 index, struct LayoutRow* row) {
    unsigned long long at, end, most = l->disk.sectors - MIB;
    if (l->table.kind == TABLE_NONE) return 0;
    table_room(&l->table, &at, &end);
    /* The last MiB stays free: old tables have a copy there. */
    if (most > 0xffffffffULL) most = 0xffffffffULL;
    if (end > most) end = most;
    for (;;) {
        struct TablePart p, next = {0}; unsigned long long first = (at + MIB - 1U) / MIB * MIB, stop;
        for (u32 n = 1; n <= table_slots(&l->table); n++)
            if (table_part(&l->table, n, &p) && p.first >= at && (!next.number || p.first < next.first)) next = p;
        stop = (next.number && next.first < end ? next.first : end) / MIB * MIB;
        if (stop > first && !index--) { *row = (struct LayoutRow){.first = (u32)first, .sectors = (u32)(stop - first), .text = "Free space"}; return 1; }
        if (!next.number) return 0;
        if (!index--) {
            *row = (struct LayoutRow){next.number, (u32)next.first, (u32)next.sectors, next.type, 0};
            for (u32 i = 0; !l->fresh && i < l->named; i++) if (l->names[i].first == row->first) row->text = l->names[i].text;
            if (!row->text) row->text = next.type == PART_LINUX ? "Linux" : next.type == PART_EFI ? "EFI system" : next.type == PART_SDFS ? "SDFS" :
                                        next.type == PART_FAT32 ? "No volume that SDOS knows" : next.type == 5U || next.type == 15U ? "Logical partitions" : "Another system";
            return 1;
        }
        at = next.first + next.sectors;
    }
}
int layout_find(struct Layout* l, u32 number, struct LayoutRow* row) {
    for (u32 i = 0; number && layout_row(l, i, row); i++) if (row->number == number) return 1;
    return 0;
}
static int container(const struct LayoutRow* r) { return r->type == 5U || r->type == 15U || r->type == 0x85U; }
const char* layout_no_system(const struct Installer* in, const struct LayoutRow* r) {
    return !r->number ? "Make a partition there first." : container(r) ? "There are other partitions in it." : r->sectors / MIB < in->system_least ? "Too small for SYSTEM." : 0;
}
const char* layout_no_data(const struct Installer* in, const struct LayoutRow* r) {
    return !r->number ? "Make a partition there first." : container(r) ? "There are other partitions in it." : r->sectors / MIB < in->data_least ? "Too small for DATA." : 0;
}
const char* layout_no_format(const struct LayoutRow* r) {
    return !r->number ? "Make a partition there first." : container(r) ? "There are other partitions in it." : r->sectors / MIB < 33U ? "FAT32 needs at least 33 MiB." : 0;
}
const char* layout_no_place(const struct Layout* l, const struct LayoutRow* r) {
    return !r->number ? "Make a partition there first." : container(r) ? "There are other partitions in it." :
           l->changed ? "Not together with other changes. Choose the disk again to drop those." : 0;
}
void layout_room(struct Layout* l, const struct LayoutRow* row, unsigned long long* from, unsigned long long* to) {
    struct LayoutRow r;
    *from = row->first; *to = (unsigned long long)row->first + row->sectors;
    for (u32 i = 0; layout_row(l, i, &r); i++) {
        if (r.number) continue;
        /* Free space counts in whole MiB, and a partition of another system can end between two of them. */
        if (r.first < row->first && row->first - (r.first + r.sectors) < MIB) *from = r.first;
        if (r.first > row->first && r.first - *to < MIB) { *to = (unsigned long long)r.first + r.sectors; break; }
    }
}
const char* layout_place(struct Installer* in, struct Layout* l, const struct LayoutRow* row, unsigned long long first, unsigned long long sectors) {
    static struct DiskuiPlace job; static char what[2][80]; static struct Layout before; u32 now = 0, id = 0, volumes[8], count = 0; struct StorageRequest r;
    for (int again = 0; !id && again < 2; again++) {
        /* An installation that failed has made SDOS forget the partitions. */
        if (again && diskui_change(in->api, STORAGE_RESCAN, 0, 0, 0)) break;
        for (u32 i = 0; i < 256U && !diskui_query(in->api, STORAGE_PARTITIONS, i, &r); i++)
            if (r.info.partition.disk_id == l->disk.id && r.info.partition.first_sector == row->first) id = r.info.partition.id;
    }
    if (!id) return "SDOS does not know this partition.";
    for (u32 i = 0; i < 256U && count < 8U && !diskui_query(in->api, STORAGE_VOLUMES, i, &r); i++)
        if (r.info.volume.partition_id == id && r.info.volume.mount_path[0]) volumes[count++] = r.info.volume.id;
    while (count) (void)diskui_change(in->api, STORAGE_UNMOUNT, volumes[--count], 0, 0);
    what[0][0] = what[1][0] = 0;
    diskui_place_start(&job, in->api, id, l->generation, first, sectors);
    while (diskui_place_running(&job)) {
        const char* text = job.now.info.partition.label;
        if (*text && !diskui_equal(text, what[now])) { now ^= 1U; diskui_copy(what[now], text, sizeof(what[now])); }
        if (*text) in->progress(in->context, what[now], job.now.index);
        if (in->api->thread_wait) (void)in->api->thread_wait(0, 0, 50); else in->api->yield();
    }
    /* The table as it is now; what the partitions are for stays. */
    before = *l; const char* no = layout_read(in, l, &before.disk, before.generation);
    if (!no) { l->system = before.system; l->data = before.data; table_copy(l->format, before.format, sizeof(l->format)); }
    return job.result ? diskui_place_error(job.result) : no;
}
const char* layout_trouble(struct Installer* in, struct Layout* l) {
    struct LayoutRow r; const char* no;
    if (l->table.kind == TABLE_NONE) return "This disk needs a new partition table: GPT or MBR.";
    if (!layout_find(l, l->system, &r)) return "Choose a partition for SYSTEM.";
    if ((no = layout_no_system(in, &r)) != 0) return no;
    if (!layout_find(l, l->data, &r)) return "Choose a partition for DATA.";
    if ((no = layout_no_data(in, &r)) != 0) return no;
    if (l->system == l->data) return "SYSTEM and DATA need two partitions.";
    /* SDOS finds its data by this: there can be only one on a disk. */
    for (u32 i = 0; layout_row(l, i, &r); i++)
        if (r.number && r.type == PART_SDFS && r.number != l->data && r.number != l->system && !l->format[r.number]) return "Another SDFS partition is on this disk. Use it as DATA or delete it.";
    return 0;
}

void layout_types(struct Layout* l, int data_is_fat) {
    struct LayoutRow r;
    /* Computers with UEFI start from an EFI system partition; for an MBR they take FAT32 too, and old
       ones know only that. */
    (void)table_kind(&l->table, l->system, l->table.kind == TABLE_GPT ? PART_EFI : PART_FAT32);
    (void)table_kind(&l->table, l->data, data_is_fat ? PART_FAT32 : PART_SDFS);
    for (u32 i = 0; layout_row(l, i, &r); i++) if (r.number && l->format[r.number] && r.type != PART_EFI) (void)table_kind(&l->table, r.number, PART_FAT32);
}
int layout_loader(struct Installer* in, struct Layout* l, const u8 mbr[512], u32 place) {
    u8* m = l->table.mbr, random[4];
    table_copy(m, mbr, 440); table_put32(m + 428, place);
    if (l->table.kind == TABLE_MBR) {
        if (!table_get32(m + 440)) { if (random_bytes(in, random, 4)) return -1; random[0] |= 1U; table_copy(m + 440, random, 4); }
        for (u32 n = 1; n <= 4U; n++) *table_entry(&l->table, n) = n == l->system ? 0x80 : 0;
    }
    return 0;
}
int layout_write(struct Installer* in, struct Layout* l) { struct TableIo io = table_io(in, l); return table_write(&io, &l->table); }
