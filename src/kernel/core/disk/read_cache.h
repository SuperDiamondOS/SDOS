/* Read cache of the disk layer, included by disk.c (not in BOOT2).
   Finding a file means reading its folders again for every call, so small reads
   fetch CACHE_SECTORS at once and keep them. Writes go to the disk as before and
   only drop what they touch: reading back after a write still asks the drive.
   Without disk_cache_start() every read goes to the drive. */
#define CACHE_SECTORS 32U
#define CACHE_BYTES (CACHE_SECTORS * DISK_SECTOR_SIZE)
#define CACHE_WAYS 4U
struct CacheLine { u32 disk, first, generation, used; };     /* used 0: empty */
static struct CacheLine* cache_lines;
static u8* cache_data;
static u32 cache_sets, cache_clock;

void disk_cache_start(void* memory, usize size) {
    u32 sets = 1;
    cache_lines = 0;
    if (!memory || size < CACHE_WAYS * (CACHE_BYTES + sizeof(struct CacheLine))) return;
    while ((usize)sets * 2U * CACHE_WAYS * (CACHE_BYTES + sizeof(struct CacheLine)) <= size) sets *= 2U;
    cache_data = memory;
    cache_sets = sets;
    cache_clock = 0;
    struct CacheLine* lines = (struct CacheLine*)(cache_data + (usize)sets * CACHE_WAYS * CACHE_BYTES);
    for (u32 i = 0; i < sets * CACHE_WAYS; i++) lines[i].used = 0;
    cache_lines = lines;
}
static void lazy_overlay(u32 id, u32 lba, u32 count, u8* data);
static struct CacheLine* cache_set(u32 id, u32 first) {
    return cache_lines + ((first / CACHE_SECTORS + id * 7919U) & (cache_sets - 1U)) * CACHE_WAYS;
}
static void cache_forget(u32 id) {
    if (cache_lines) for (u32 i = 0; i < cache_sets * CACHE_WAYS; i++) if (cache_lines[i].disk == id) cache_lines[i].used = 0;
}
/* The caller checked the range: lba + count does not wrap. */
static void cache_drop(u32 id, u32 lba, u32 count) {
    if (!cache_lines) return;
    for (u32 first = lba & ~(CACHE_SECTORS - 1U), left = (lba - first + count + CACHE_SECTORS - 1U) / CACHE_SECTORS; left; left--, first += CACHE_SECTORS) {
        struct CacheLine* set = cache_set(id, first);
        for (u32 i = 0; i < CACHE_WAYS; i++) if (set[i].disk == id && set[i].first == first) set[i].used = 0;
    }
}
/* A sector that was not written yet: lazy_writes.h. */
static void cache_patch(u32 id, u32 lba, const void* data) {
    if (!cache_lines) return;
    u32 first = lba & ~(CACHE_SECTORS - 1U);
    struct CacheLine* set = cache_set(id, first);
    for (u32 i = 0; i < CACHE_WAYS; i++) if (set[i].used && set[i].disk == id && set[i].first == first)
        memory_copy(cache_data + (usize)(&set[i] - cache_lines) * CACHE_BYTES + (usize)(lba - first) * DISK_SECTOR_SIZE, data, DISK_SECTOR_SIZE);
}
/* The sector at lba and those behind it up to the next multiple of
   CACHE_SECTORS, or 0: the caller reads the drive itself, with its retries.
   Call after media_range(). */
static const u8* cache_read(u32 id, u32 lba) {
    struct DiskDevice* d = &g_disks[id];
    u32 first = lba & ~(CACHE_SECTORS - 1U);
    if (!cache_lines || !d->read_many || !(d->media.flags & STORAGE_CAPACITY_KNOWN) ||
        (unsigned long long)first + CACHE_SECTORS > d->media.sectors) return 0;
    struct CacheLine *set = cache_set(id, first), *line = set;
    if (!++cache_clock) {                       /* wrapped: ages mean nothing now */
        for (u32 i = 0; i < cache_sets * CACHE_WAYS; i++) cache_lines[i].used = 0;
        cache_clock = 1;
    }
    for (u32 i = 0; i < CACHE_WAYS; i++) {
        if (set[i].used && set[i].disk == id && set[i].first == first && set[i].generation == d->media_generation) { line = &set[i]; goto found; }
        if (set[i].used < line->used) line = &set[i];
    }
    u32 generation = d->media_generation;
    line->used = 0;
    if (!d->read_many(d->context, first, CACHE_SECTORS, g_bulk_bounce) || d->media_generation != generation) return 0;
    memory_copy(cache_data + (usize)(line - cache_lines) * CACHE_BYTES, g_bulk_bounce, CACHE_BYTES);
    lazy_overlay(id, first, CACHE_SECTORS, cache_data + (usize)(line - cache_lines) * CACHE_BYTES);
    line->disk = id; line->first = first; line->generation = generation;
found:
    line->used = cache_clock;
    return cache_data + (usize)(line - cache_lines) * CACHE_BYTES + (lba - first) * DISK_SECTOR_SIZE;
}
