#include "fat_volume.h"

#define SECTOR 512U
#define LAST_CLUSTER 0x0fffffffU
struct FatItem {
    struct FatItem *next, *parent, *child, *last_child, *sibling;
    fat_u64 size;
    fat_u32 hash, first, clusters, attributes, aliases;
    fat_u8 created[8], modified[8], accessed[8];
    fat_u32 path, name;                     /* lengths: of the whole path, and where its last part begins */
    char text[1];
};

static int is_file(const struct FatItem* item) { return (item->attributes & 16U) == 0; }
static void copy(void* to, const void* from, fat_u32 size) { for (fat_u32 i = 0; i < size; i++) ((fat_u8*)to)[i] = ((const fat_u8*)from)[i]; }
static void zero(void* to, fat_u32 size) { for (fat_u32 i = 0; i < size; i++) ((fat_u8*)to)[i] = 0; }
static void put(fat_u8* p, fat_u32 value, fat_u32 bytes) { for (fat_u32 i = 0; i < bytes; i++) p[i] = (fat_u8)(value >> (i * 8U)); }
static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static fat_u32 hash(const char* s, fat_u32 size) { fat_u32 h = 2166136261U; while (size--) h = (h ^ (fat_u8)upper(*s++)) * 16777619U; return h; }
static int same(const char* a, const char* b, fat_u32 size) { while (size--) if (upper(*a++) != upper(*b++)) return 0; return 1; }

/* --- names */

static int plain(char c) {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return 1;
    for (const char* p = "!#$%&'()-@^_`{}~"; *p; p++) if (*p == c) return 1;
    return 0;
}
/* Whether a name fits into the 8+3 characters of a FAT entry just as it is. */
static int short_name(const char* name, fat_u8 out[11]) {
    fat_u32 at = 0, end = 8;
    for (fat_u32 i = 0; i < 11U; i++) out[i] = ' ';
    for (; *name; name++) {
        if (*name == '.') { if (end == 11U || !at || !name[1]) return 0; at = 8; end = 11; continue; }
        if (at == end || !plain(*name)) return 0;
        out[at++] = (fat_u8)*name;
    }
    return at != 0;
}
/* The next character of UTF-8 text, or 0 at its end; 0xffffffff if it is not UTF-8. */
static fat_u32 character(const char** text) {
    const fat_u8* p = (const fat_u8*)*text; fat_u32 c = *p, more = c < 0x80U ? 0 : c >= 0xf0U ? 3U : c >= 0xe0U ? 2U : 1U;
    if (!c) return 0;
    if (c >= 0xf8U || (c >= 0x80U && c < 0xc2U)) return 0xffffffffU;
    if (more) c &= 0x3fU >> more;
    for (fat_u32 i = 1; i <= more; i++) { if ((p[i] & 0xc0U) != 0x80U) return 0xffffffffU; c = c << 6 | (p[i] & 0x3fU); }
    *text += more + 1U;
    return c;
}
/* UTF-16; the number of units, or 0 if FAT cannot have this name. */
static fat_u32 wide(const char* name, unsigned short out[256]) {
    fat_u32 n = 0, c;
    while ((c = character(&name)) != 0) {
        if (c < 32U || c > 0x10ffffU || (c >= 0xd800U && c < 0xe000U) || n > 253U) return 0;
        for (const char* p = "\\/:*?\"<>|"; *p; p++) if (c == (fat_u8)*p) return 0;
        if (c >= 0x10000U) { c -= 0x10000U; out[n++] = (unsigned short)(0xd800U | c >> 10); c = 0xdc00U | (c & 0x3ffU); }
        out[n++] = (unsigned short)c;
    }
    return n && out[n - 1U] != ' ' && out[n - 1U] != '.' ? n : 0;
}
/* How many 32-byte entries an item has in its folder. */
static fat_u32 entries(const struct FatItem* item) {
    fat_u8 name[11]; unsigned short text[256];
    if (short_name(item->text + item->name, name)) return 1;
    fat_u32 n = wide(item->text + item->name, text);
    return n ? 1U + (n + 12U) / 13U : 0;
}

/* --- what the volume holds */

static struct FatItem* item_new(struct FatVolume* v, const char* path, fat_u32 length) {
    struct FatItem* item = v->io.alloc(v->io.context, sizeof(*item) + length);
    if (!item) return 0;
    zero(item, sizeof(*item)); copy(item->text, path, length); item->text[length] = 0;
    item->path = length; item->hash = hash(path, length);
    if (v->last) v->last->next = item; else v->items = item;
    v->last = item;
    return item;
}
int fat_open(struct FatVolume* v, const struct FatIo* io, const char* label) {
    zero(v, sizeof(*v)); v->io = *io;
    for (fat_u32 i = 0; i < 11U; i++) v->label[i] = *label ? (fat_u8)upper(*label++) : ' ';
    v->buffer = io->alloc(io->context, FAT_BUFFER); v->other = io->alloc(io->context, FAT_BUFFER);
    struct FatItem* root = v->buffer && v->other ? item_new(v, "", 0) : 0;
    if (!root) { fat_close(v); return FAT_NO_MEMORY; }
    root->attributes = 16;
    return FAT_OK;
}
void fat_close(struct FatVolume* v) {
    while (v->items) { struct FatItem* next = v->items->next; v->io.free(v->io.context, v->items); v->items = next; }
    if (v->buffer) v->io.free(v->io.context, v->buffer);
    if (v->other) v->io.free(v->io.context, v->other);
    v->buffer = v->other = 0; v->last = 0;
}
int fat_add(struct FatVolume* v, const char* path, int folder, fat_u32 attributes, const struct FatTimes* times, fat_u64 size) {
    fat_u32 length = 0, name = 0, where;
    for (; path[length]; length++) if (path[length] == '/') name = length + 1U;
    if (*path != '/' || name == length || size > 0xffffffffULL) return FAT_BAD_NAME;
    where = name - 1U;                      /* the folder it is in: everything before the last / */
    struct FatItem* parent = v->items; fat_u32 wanted = hash(path, where);
    while (parent && !((parent->attributes & 16U) && parent->hash == wanted && parent->path == where && same(parent->text, path, where))) parent = parent->next;
    if (!parent) return FAT_BAD_NAME;
    struct FatItem* item = item_new(v, path, length);
    if (!item) return FAT_NO_MEMORY;
    item->name = name; item->parent = parent; item->size = folder ? 0 : size;
    item->attributes = (attributes & 0x27U) | (folder ? 16U : 0);
    copy(item->created, times->created, 8); copy(item->modified, times->modified, 8); copy(item->accessed, times->accessed, 8);
    if (!entries(item)) return FAT_BAD_NAME;
    if (parent->last_child) parent->last_child->sibling = item; else parent->child = item;
    parent->last_child = item;
    if (folder) v->folders++; else v->files++;
    return FAT_OK;
}
static fat_u32 folder_size(const struct FatItem* folder) {
    fat_u32 n = folder->parent ? 2U : 1U;   /* . and .., or the name of the volume */
    for (const struct FatItem* i = folder->child; i; i = i->sibling) n += entries(i);
    return n * 32U;
}
static fat_u32 in_clusters(fat_u64 size, fat_u32 cluster) { return (fat_u32)((size + cluster - 1U) / cluster); }

fat_u32 fat_mib_needed(const struct FatVolume* v) {
    fat_u64 blocks = 0;
    for (const struct FatItem* i = v->items; i; i = i->next) blocks += in_clusters(i->attributes & 16U ? folder_size(i) : i->size, 4096U);
    return (fat_u32)(blocks / 256U) + 3U;   /* with the tables, which are far smaller than 1/256 each */
}
void fat_loader(struct FatVolume* v, const fat_u8 code[512], const fat_u8* loader, fat_u32 sectors) {
    v->code = code; v->loader = loader; v->loader_sectors = sectors;
}
int fat_plan(struct FatVolume* v, fat_u32 sectors, fat_u32 hidden, fat_u32 serial) {
    fat_u32 front = FAT_LOADER + v->loader_sectors;
    /* The sizes that the kernel uses when it formats a partition (fat32_format.h). */
    fat_u32 cluster = sectors <= 532480U ? 1U : sectors <= 16777216U ? 8U : sectors <= 33554432U ? 16U : sectors <= 67108864U ? 32U : 64U;
    if (sectors < 66000U) return FAT_NO_SPACE;
    fat_u32 fat = (sectors - front - 1U) / (128U * cluster + 2U) + 1U, data = (front + 2U * fat + 7U) & ~7U;
    fat_u32 clusters = (sectors - data) / cluster;
    while ((clusters + 2U + 127U) / 128U > fat) { fat++; data = (front + 2U * fat + 7U) & ~7U; clusters = (sectors - data) / cluster; }
    if (clusters < 65525U || clusters > 0x0ffffff4U) return FAT_NO_SPACE;       /* fewer would be a FAT16 */
    v->sectors = sectors; v->hidden = hidden; v->serial = serial; v->per_cluster = cluster; v->fat = fat; v->reserved = data - 2U * fat; v->clusters = clusters;
    /* All folders, then all files, each in one piece. */
    fat_u32 next = 2;
    for (int files = 0; files < 2; files++) for (struct FatItem* i = v->items; i; i = i->next) {
        if (is_file(i) != files) continue;
        i->clusters = in_clusters(files ? i->size : folder_size(i), cluster * SECTOR);
        i->first = i->clusters ? next : 0;
        if (i->clusters > clusters || next - 2U > clusters - i->clusters) return FAT_NO_SPACE;
        next += i->clusters;
    }
    v->used = next - 2U;
    return FAT_OK;
}

/* --- writing and comparing */

static int flush(struct FatVolume* v) {
    fat_u32 count = v->filled / SECTOR;
    if (!count) return FAT_OK;
    if (v->mode == FAT_WRITE) { if (v->io.write(v->io.context, v->at, count, v->buffer)) return FAT_IO_FAILED; }
    else {
        if (v->io.read(v->io.context, v->at, count, v->other)) return FAT_IO_FAILED;
        for (fat_u32 i = 0; i < v->filled; i++) if (v->buffer[i] != v->other[i]) return FAT_DIFFERENT;
    }
    v->at += count; v->filled = 0;
    return FAT_OK;
}
/* data: 0 for zeros */
static int emit(struct FatVolume* v, const void* data, fat_u64 size) {
    const fat_u8* from = data;
    while (size) {
        fat_u32 part = FAT_BUFFER - v->filled < size ? FAT_BUFFER - v->filled : (fat_u32)size;
        if (from) { copy(v->buffer + v->filled, from, part); from += part; } else zero(v->buffer + v->filled, part);
        v->filled += part; size -= part;
        if (v->filled == FAT_BUFFER) { int rc = flush(v); if (rc) return rc; }
    }
    return FAT_OK;
}
static fat_u32 day_of(const fat_u8* t) {
    fat_u32 year = (fat_u32)t[0] | (fat_u32)t[1] << 8;
    return year < 1980U || year > 2107U ? 0x21U : (year - 1980U) << 9 | (fat_u32)t[2] << 5 | t[3];
}
static fat_u32 time_of(const fat_u8* t) { return !t[0] && !t[1] ? 0 : (fat_u32)t[4] << 11 | (fat_u32)t[5] << 5 | t[6] / 2U; }

static int emit_entry(struct FatVolume* v, const fat_u8 name[11], const struct FatItem* about, fat_u32 attributes, fat_u32 first, fat_u32 size) {
    fat_u8 e[32]; zero(e, 32); copy(e, name, 11);
    e[11] = (fat_u8)attributes; e[13] = (fat_u8)(about->created[7] % 100U + (about->created[6] & 1U) * 100U);
    put(e + 14, time_of(about->created), 2); put(e + 16, day_of(about->created), 2); put(e + 18, day_of(about->accessed), 2);
    put(e + 20, first >> 16, 2); put(e + 22, time_of(about->modified), 2); put(e + 24, day_of(about->modified), 2);
    put(e + 26, first & 0xffffU, 2); put(e + 28, size, 4);
    return emit(v, e, 32);
}
/* A name of 8+3 characters for an item with a long name: what fits of it, ~ and a number. */
static void alias(struct FatItem* folder, const char* name, fat_u8 out[11]) {
    for (;;) {
        char digits[8]; fat_u32 n = ++folder->aliases, count = 0, at = 0, dot = 0;
        do { digits[count++] = (char)('0' + n % 10U); n /= 10U; } while (n && count < 7U);
        for (fat_u32 i = 1; name[i]; i++) if (name[i] == '.') dot = i;
        for (fat_u32 i = 0; i < 11U; i++) out[i] = ' ';
        for (fat_u32 i = 0; name[i] && (!dot || i < dot) && at < 7U - count; i++) if (plain(upper(name[i]))) out[at++] = (fat_u8)upper(name[i]);
        if (!at) out[at++] = '_';
        out[at++] = '~'; while (count) out[at++] = (fat_u8)digits[--count];
        at = 8;
        if (dot) for (fat_u32 i = dot + 1U; name[i] && at < 11U; i++) if (plain(upper(name[i]))) out[at++] = (fat_u8)upper(name[i]);
        int taken = 0;
        for (const struct FatItem* i = folder->child; i && !taken; i = i->sibling) {
            fat_u8 other[11]; if (!short_name(i->text + i->name, other)) continue;
            taken = 1; for (fat_u32 k = 0; k < 11U; k++) if (other[k] != out[k]) taken = 0;
        }
        if (!taken) return;
    }
}
static int emit_item(struct FatVolume* v, struct FatItem* folder, const struct FatItem* item) {
    static const fat_u8 places[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    const char* name = item->text + item->name; fat_u8 small[11];
    if (!short_name(name, small)) {
        unsigned short text[256]; fat_u32 n = wide(name, text); fat_u8 sum = 0;
        alias(folder, name, small);
        for (fat_u32 i = 0; i < 11U; i++) sum = (fat_u8)((sum >> 1 | sum << 7) + small[i]);
        for (fat_u32 part = (n + 12U) / 13U, last = 0x40U; part; part--, last = 0) {
            fat_u8 e[32]; zero(e, 32); e[0] = (fat_u8)(part | last); e[11] = 15; e[13] = sum;
            for (fat_u32 i = 0; i < 13U; i++) {
                fat_u32 at = (part - 1U) * 13U + i;
                put(e + places[i], at < n ? text[at] : at == n ? 0 : 0xffffU, 2);
            }
            int rc = emit(v, e, 32); if (rc) return rc;
        }
    }
    return emit_entry(v, small, item, item->attributes, item->first, (fat_u32)item->size);
}
static int emit_folder(struct FatVolume* v, struct FatItem* folder) {
    fat_u32 size = folder_size(folder); int rc;
    folder->aliases = 0;
    if (folder->parent) {
        rc = emit_entry(v, (const fat_u8*)".          ", folder, 16, folder->first, 0);
        if (!rc) rc = emit_entry(v, (const fat_u8*)"..         ", folder, 16, folder->parent->parent ? folder->parent->first : 0, 0);
    } else rc = emit_entry(v, v->label, folder, 8, 0, 0);
    for (struct FatItem* i = folder->child; i && !rc; i = i->sibling) rc = emit_item(v, folder, i);
    return rc ? rc : emit(v, 0, (fat_u64)folder->clusters * v->per_cluster * SECTOR - size);
}
static int emit_table(struct FatVolume* v) {
    fat_u8 e[8]; put(e, 0x0ffffff8U, 4); put(e + 4, LAST_CLUSTER, 4);
    int rc = emit(v, e, 8);
    for (int files = 0; files < 2; files++) for (const struct FatItem* i = v->items; i && !rc; i = i->next) {
        if (is_file(i) != files) continue;
        for (fat_u32 k = 1; k <= i->clusters && !rc; k++) { put(e, k == i->clusters ? LAST_CLUSTER : i->first + k, 4); rc = emit(v, e, 4); }
    }
    return rc ? rc : emit(v, 0, (fat_u64)v->fat * SECTOR - ((fat_u64)v->used + 2U) * 4U);
}
void fat_boot_sector(const struct FatVolume* v, fat_u8 b[512]) {
    zero(b, SECTOR);
    if (v->code) { copy(b, v->code, SECTOR); zero(b + 11, 79); put(b + 500, v->hidden + FAT_LOADER, 4); }
    else { b[0] = 0xeb; b[1] = 0x58; b[2] = 0x90; }
    copy(b + 3, "SDOS    ", 8);
    put(b + 11, SECTOR, 2); b[13] = (fat_u8)v->per_cluster; put(b + 14, v->reserved, 2); b[16] = 2; b[21] = 0xf8;
    put(b + 24, 63, 2); put(b + 26, 255, 2); put(b + 28, v->hidden, 4); put(b + 32, v->sectors, 4);
    put(b + 36, v->fat, 4); put(b + 44, 2, 4); put(b + 48, 1, 2); put(b + 50, 6, 2);
    b[64] = 0x80; b[66] = 0x29; put(b + 67, v->serial, 4); copy(b + 71, v->label, 11); copy(b + 82, "FAT32   ", 8);
    b[510] = 0x55; b[511] = 0xaa;
}
static void next_file(struct FatVolume* v) {
    do v->file = v->file->next; while (v->file && ((v->file->attributes & 16U) || !v->file->size));
    v->left = v->file ? (fat_u32)v->file->size : 0;
}
int fat_begin(struct FatVolume* v, enum FatMode mode) {
    fat_u8 info[SECTOR]; zero(info, SECTOR);
    v->mode = mode; v->filled = 0; v->at = mode == FAT_WRITE ? 0 : 1;      /* fat_boot has the first sector and its copy */
    put(info, 0x41615252U, 4); put(info + 484, 0x61417272U, 4); put(info + 488, v->clusters - v->used, 4);
    put(info + 492, v->used + 2U, 4); put(info + 508, 0xaa550000U, 4);
    int rc = mode == FAT_WRITE ? emit(v, 0, SECTOR) : FAT_OK;
    if (!rc) rc = emit(v, info, SECTOR);
    if (!rc) rc = emit(v, 0, 5U * SECTOR);
    if (!rc) rc = emit(v, info, SECTOR);
    if (!rc) rc = emit(v, 0, (fat_u64)(FAT_LOADER - 8U) * SECTOR);
    if (!rc && v->loader_sectors) rc = emit(v, v->loader, (fat_u64)v->loader_sectors * SECTOR);
    if (!rc) rc = emit(v, 0, (fat_u64)(v->reserved - FAT_LOADER - v->loader_sectors) * SECTOR);
    for (int i = 0; i < 2 && !rc; i++) rc = emit_table(v);
    for (struct FatItem* i = v->items; i && !rc; i = i->next) if (i->attributes & 16U) rc = emit_folder(v, i);
    v->file = v->items; next_file(v);
    return rc;
}
int fat_data(struct FatVolume* v, const void* data, fat_u32 size) {
    const fat_u8* from = data;
    while (size) {
        if (!v->file) return FAT_NO_SPACE;
        fat_u32 part = size < v->left ? size : v->left;
        int rc = emit(v, from, part); if (rc) return rc;
        from += part; size -= part; v->left -= part;
        if (!v->left) {
            rc = emit(v, 0, (fat_u64)v->file->clusters * v->per_cluster * SECTOR - v->file->size); if (rc) return rc;
            next_file(v);
        }
    }
    return FAT_OK;
}
int fat_end(struct FatVolume* v) { return v->file ? FAT_NO_SPACE : flush(v); }
int fat_boot(struct FatVolume* v) {
    fat_u8 sector[SECTOR], check[SECTOR]; fat_boot_sector(v, sector);
    for (fat_u32 i = 0, at = 6; i < 2U; i++, at = 0) {
        zero(check, SECTOR);
        if (v->io.write(v->io.context, at, 1, sector) || v->io.read(v->io.context, at, 1, check)) return FAT_IO_FAILED;
        for (fat_u32 k = 0; k < SECTOR; k++) if (check[k] != sector[k]) return FAT_DIFFERENT;
    }
    return FAT_OK;
}
