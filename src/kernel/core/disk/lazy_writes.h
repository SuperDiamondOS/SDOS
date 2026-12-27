/* Collected writes of the disk layer, included by disk.c (not in BOOT2).
   A USB stick may need a second for one sector that lies elsewhere than the last one, and
   adding a little to a file changes four places: the data, both FATs and the folder. While a
   program asks for it with disk_lazy(1), at least every LAZY_ASK_MS, disk_write_lazily() keeps
   such sectors here. They go to the drive together, in the order of their addresses (the FATs
   before the folders that refer to them):
     - LAZY_MS after the first of them, with the next use of a drive,
     - when the memory is full, when nobody asks any more, and with disk_lazy(0), which
       everything that stops or restarts the computer calls.
   All reads through the disk layer see them. Power loss or unplugging loses at most the last
   seconds of such changes; without disk_lazy(1) every write goes to the drive at once. */
enum { LAZY_MS = 5000, LAZY_LATE_MS = 8000, LAZY_ASK_MS = 10000 };
struct LazySector { u32 disk, lba, generation; };
static struct LazySector* lazy_list;
static u16* lazy_order;
static u8 *lazy_data, *lazy_run;
static u32 lazy_room, lazy_count, lazy_since, lazy_until;
static int lazy_on, lazy_busy;

void disk_lazy_start(void* memory, usize size) {
    usize run = DISK_BATCH_SECTORS * DISK_SECTOR_SIZE;
    lazy_room = 0;
    if (!memory || size < run * 2U) return;
    usize room = (size - run) / (DISK_SECTOR_SIZE + sizeof(struct LazySector) + sizeof(u16));
    if (room > 4096U) room = 4096U;
    lazy_run = memory;
    lazy_data = lazy_run + run;
    lazy_list = (struct LazySector*)(lazy_data + room * DISK_SECTOR_SIZE);
    lazy_order = (u16*)(lazy_list + room);
    lazy_count = 0;
    lazy_room = (u32)room;
}
/* The caller checked the range: lba + count does not wrap. */
static void lazy_overlay(u32 id, u32 lba, u32 count, u8* data) {
    for (u32 i = 0; i < lazy_count; i++) {
        struct LazySector* s = &lazy_list[i];
        if (s->disk == id && s->lba - lba < count && s->generation == g_disks[id].media_generation)
            memory_copy(data + (usize)(s->lba - lba) * DISK_SECTOR_SIZE, lazy_data + (usize)i * DISK_SECTOR_SIZE, DISK_SECTOR_SIZE);
    }
}
/* These sectors are being written now: what waited for them is out of date. */
static void lazy_forget(u32 id, u32 lba, u32 count) {
    if (lazy_busy) return;
    for (u32 i = 0; i < lazy_count;) {
        struct LazySector* s = &lazy_list[i];
        if (s->disk != id || s->lba - lba >= count) { i++; continue; }
        if (i != --lazy_count) {
            *s = lazy_list[lazy_count];
            memory_copy(lazy_data + (usize)i * DISK_SECTOR_SIZE, lazy_data + (usize)lazy_count * DISK_SECTOR_SIZE, DISK_SECTOR_SIZE);
        }
    }
}
static int lazy_before(const struct LazySector* a, const struct LazySector* b) {
    return a->disk != b->disk ? a->disk < b->disk : a->lba < b->lba;
}
static int lazy_flush(void) {
    DISK_IO_SCOPE;
    if (lazy_busy || !lazy_count) return 1;
    lazy_busy = 1;
    int ok = 1;
    u32 n = lazy_count, gap = 1;
    for (u32 i = 0; i < n; i++) lazy_order[i] = (u16)i;
    while (gap < n / 3U) gap = gap * 3U + 1U;
    for (; gap; gap /= 3U) for (u32 i = gap; i < n; i++) {
        u16 one = lazy_order[i];
        u32 k = i;
        for (; k >= gap && lazy_before(&lazy_list[one], &lazy_list[lazy_order[k - gap]]); k -= gap) lazy_order[k] = lazy_order[k - gap];
        lazy_order[k] = one;
    }
    for (u32 i = 0; i < n;) {
        struct LazySector first = lazy_list[lazy_order[i]];
        u32 run = 0;
        /* Never to a medium that came in place of the one they were meant for. */
        if (first.generation != g_disks[first.disk].media_generation) { ok = 0; i++; continue; }
        while (i < n && run < DISK_BATCH_SECTORS) {
            struct LazySector* s = &lazy_list[lazy_order[i]];
            if (s->disk != first.disk || s->lba != first.lba + run || s->generation != first.generation) break;
            memory_copy(lazy_run + (usize)run * DISK_SECTOR_SIZE, lazy_data + (usize)lazy_order[i] * DISK_SECTOR_SIZE, DISK_SECTOR_SIZE);
            run++; i++;
        }
        if (!disk_write_sectors(first.disk, first.lba, run, lazy_run)) ok = 0;
    }
    lazy_count = 0;
    lazy_busy = 0;
    return ok;
}
/* At the start of every use of a drive, before anything of it is in a shared buffer. */
static void lazy_check(void) {
    if (!lazy_count || lazy_busy) return;
    u32 now = io_clock();
    if (now - lazy_since >= LAZY_MS || (int)(now - lazy_until) >= 0) (void)lazy_flush();
}
int disk_write_lazily(u32 id, u32 lba, const void* data) {
    DISK_IO_SCOPE;
    lazy_check();
    if (!lazy_on || !lazy_room || lazy_busy || (int)(io_clock() - lazy_until) >= 0) return disk_write_sector(id, lba, data);
    if (!data || !media_range(id, lba, 1, 1)) return 0;
    u32 i = 0;
    while (i < lazy_count && (lazy_list[i].disk != id || lazy_list[i].lba != lba)) i++;
    if (i == lazy_room) {
        if (!lazy_flush() || !media_range(id, lba, 1, 1)) return 0;
        i = 0;
    }
    if (i == lazy_count) {
        if (!lazy_count++) lazy_since = io_clock();
        lazy_list[i].disk = id; lazy_list[i].lba = lba;
    }
    lazy_list[i].generation = g_disks[id].media_generation;
    memory_copy(lazy_data + (usize)i * DISK_SECTOR_SIZE, data, DISK_SECTOR_SIZE);
    cache_patch(id, lba, data);
    return 1;
}
int disk_lazy(int on) {
    if (on) {
        if (!lazy_room) return -1;
        lazy_on = 1;
        lazy_until = io_clock() + LAZY_ASK_MS;
        /* Usually those who write also write these out; this is for when nobody does. */
        if (!lazy_count || lazy_busy || io_depth || io_clock() - lazy_since < LAZY_LATE_MS) return 0;
    } else lazy_on = 0;
    return lazy_flush() ? 0 : -1;
}
