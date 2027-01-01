#include "engine.h"

#define BLOCK_MOST 4096U
#define CONFIG_MOST 1048576U                /* bytes of a grub.cfg */
#define PARTS_MOST 32U
/* An ext2, ext3 or ext4 volume. */
struct Ext {
    struct Installer* in;
    u32 first, sectors, per_block, block, inodes, per_group, inode_size, desc_size, first_block, groups;
    u8 super[1024], inode[256];
    u8 *data, *map;                         /* a block each */
    u32 in_map;                             /* which block is in "map" */
};
static const char comment[] =
    "# This file provides an easy way to add custom menu entries.  Simply type the\n"
    "# menu entries you want to add after this comment.  Be careful not to change\n"
    "# the 'exec tail' line above.\n";
static const char entry[] =
    "menuentry SDOS {\ninsmod part_gpt;insmod part_msdos;insmod fat\nf=/SDOS/BOOTLDR.BIN\nsearch --set=root -f $f\n"
#ifdef __x86_64__
    "if [ $grub_platform = efi ];then f=/EFI/BOOT/BOOTX64.EFI;fi\n"
#else
    "if [ $grub_platform = efi ];then f=/EFI/BOOT/BOOTIA32.EFI;fi\n"
#endif
    "chainloader $f\n}\n";
typedef char entry_fits[sizeof(entry) <= sizeof(comment) ? 1 : -1];

static u32 get16(const u8* p) { return (u32)p[0] | (u32)p[1] << 8; }
static int sectors_read(struct Installer* in, u32 first, u32 count, void* out) { return install_raw(in, STORAGE_DISK_READ, first, count, out); }

/* --- reading ext2, ext3, ext4 */

static int block_read(struct Ext* e, u32 block, u8* out) {
    if (block >= e->sectors / e->per_block) return -1;
    return sectors_read(e->in, e->first + block * e->per_block, e->per_block, out);
}
static int ext_open(struct Ext* e, struct Installer* in, u32 first, u32 sectors) {
    const u8* s = e->super;
    e->in = in; e->first = first; e->sectors = sectors; e->in_map = 0;
    if (sectors < 2048U || sectors_read(in, first + 2U, 2, e->super) || get16(s + 56) != 0xef53U) return -1;
    u32 shift = table_get32(s + 24), blocks = table_get32(s + 4), incompatible = table_get32(s + 96);
    if (shift > 2U || (incompatible & 8U)) return -1;
    e->block = 1024U << shift; e->per_block = e->block / 512U; e->first_block = table_get32(s + 20);
    e->inodes = table_get32(s); e->per_group = table_get32(s + 40);
    e->inode_size = table_get32(s + 76) ? get16(s + 88) : 128U; e->desc_size = incompatible & 0x80U ? get16(s + 254) : 32U;
    u32 group_blocks = table_get32(s + 32);
    if (!blocks || blocks > sectors / e->per_block || !group_blocks || !e->per_group || e->inode_size < 128U || e->inode_size > e->block ||
        (e->inode_size & (e->inode_size - 1U)) || e->desc_size < 32U || e->desc_size > e->block || (e->desc_size & (e->desc_size - 1U))) return -1;
    e->groups = (blocks - e->first_block + group_blocks - 1U) / group_blocks;
    return 0;
}
/* Whether the files of this volume can be changed in place: what is in the journal would come over it. */
static int ext_clean(const struct Ext* e) {
    const u8* s = e->super; u32 incompatible = table_get32(s + 96);
    /* 2 file types, 0x10 meta groups, 0x40 extents, 0x80 64 bits, 0x200 flexible groups, 0x2000 checksum seed,
       0x4000 large folders, 0x10000 and 0x20000: folders with encryption or without upper case. Not 4: a journal to recover. */
    return !(incompatible & ~0x362d2U) && !(incompatible & 4U) && (get16(s + 58) & 3U) == 1U;
}
static int ext_inode(struct Ext* e, u32 number) {
    if (!number || number > e->inodes) return -1;
    u32 group = (number - 1U) / e->per_group, at = (number - 1U) % e->per_group, place = group * (e->desc_size / 32U) * 32U, block;
    if (group >= e->groups) return -1;
    if (table_get32(e->super + 96) & 0x10U) {       /* META_BG: the descriptors are spread over the volume */
        u32 each = e->block / e->desc_size, meta = group / each;
        if (meta >= table_get32(e->super + 260)) {
            u32 start = meta * each * table_get32(e->super + 32) + e->first_block, has = meta * each, power;
            int super = has <= 1U || !(table_get32(e->super + 100) & 1U);
            for (u32 base = 3; base <= 7U && !super; base += 2U) { for (power = base; power < has; power *= base) { } if (power == has) super = 1; }
            block = start + (u32)super; place = (group % each) * e->desc_size;
        } else { block = e->first_block + 1U + place / e->block; place %= e->block; }
    } else { block = e->first_block + 1U + place / e->block; place %= e->block; }
    if (block_read(e, block, e->data)) return -1;
    if (e->desc_size >= 64U && table_get32(e->data + place + 40)) return -1;
    block = table_get32(e->data + place + 8);
    if (block_read(e, block + at / (e->block / e->inode_size), e->data)) return -1;
    for (u32 i = 0, from = at % (e->block / e->inode_size) * e->inode_size; i < 128U; i++) e->inode[i] = e->data[from + i];
    /* 0x800 encrypted, 0x10000000 inside the inode, 4 compressed */
    return get16(e->inode + 26) && !(table_get32(e->inode + 32) & 0x10000804U) ? 0 : -1;
}
static int map_read(struct Ext* e, u32 block) {
    if (e->in_map == block && block) return 0;
    e->in_map = 0; if (!block || block_read(e, block, e->map)) return -1;
    e->in_map = block; return 0;
}
/* Where block "index" of the file in e->inode is; 0: nowhere, or not readable. */
static u32 ext_map(struct Ext* e, u32 index) {
    const u8* i = e->inode + 40;
    if (table_get32(e->inode + 32) & 0x80000U) {
        for (u32 level = 0; level < 6U; level++) {
            u32 count = get16(i + 2), depth = get16(i + 6), most = level ? e->block / 12U - 1U : 4U, found = 0, n;
            if (get16(i) != 0xf30aU || count > most) return 0;
            for (n = 0; n < count && table_get32(i + 12U + n * 12U) <= index; n++) found = n + 1U;
            if (!found) return 0;
            const u8* x = i + found * 12U;
            if (!depth) {
                u32 length = get16(x + 4), from = index - table_get32(x);
                return length > 32768U || from >= length || get16(x + 6) ? 0 : table_get32(x + 8) + from;     /* longer: reserved, not written */
            }
            if (get16(x + 8) || map_read(e, table_get32(x + 4))) return 0;
            i = e->map;
        }
        return 0;
    }
    u32 each = e->block / 4U, at = index, block;
    if (at < 12U) return table_get32(i + at * 4U);
    at -= 12U;
    for (u32 level = 1, covers = each; level <= 2U; level++, covers *= each) {
        if (at >= covers) { at -= covers; continue; }
        block = table_get32(i + (11U + level) * 4U);
        for (u32 left = covers / each;; left /= each) {
            if (map_read(e, block)) return 0;
            block = table_get32(e->map + at / left * 4U); at %= left;
            if (left == 1U) return block;
        }
    }
    return 0;
}
/* The number of a name in the folder "number", or 0. */
static u32 ext_look(struct Ext* e, u32 number, const char* name, u32 length) {
    if (ext_inode(e, number) || (get16(e->inode) & 0xf000U) != 0x4000U) return 0;
    u32 size = table_get32(e->inode + 4);
    for (u32 k = 0; k < size / e->block && k < 65536U; k++) {
        u32 block = ext_map(e, k);
        if (!block || block_read(e, block, e->data)) return 0;
        for (u32 at = 0; at + 8U <= e->block;) {
            const u8* d = e->data + at; u32 step = get16(d + 4), i = 0;
            if (step < 8U || (step & 3U) || step > e->block - at) break;
            if (table_get32(d) && d[6] == length && length + 8U <= step) { while (i < length && d[8U + i] == (u8)name[i]) i++; if (i == length) return table_get32(d); }
            at += step;
        }
    }
    return 0;
}
/* Makes e->inode the file at this path; its size, or 0. */
static u32 ext_file(struct Ext* e, const char* path) {
    u32 number = 2;
    while (*path && number) {
        u32 n = 0; while (path[n] && path[n] != '/') n++;
        number = ext_look(e, number, path, n); path += n; if (*path) path++;
    }
    if (!number || ext_inode(e, number) || (get16(e->inode) & 0xf000U) != 0x8000U || table_get32(e->inode + 108)) return 0;
    return table_get32(e->inode + 4);
}

/* --- the partitions of a disk, also the logical ones in an MBR */

struct Part { u32 first, sectors; };
static u32 parts_of(struct Installer* in, struct Layout* l, struct Part* out) {
    struct LayoutRow r; u32 count = 0; u8 s[512];
    for (u32 i = 0; layout_row(l, i, &r) && count < PARTS_MOST; i++) {
        if (!r.number) continue;
        if (r.type != 5U && r.type != 15U && r.type != 0x85U) { out[count++] = (struct Part){r.first, r.sectors}; continue; }
        for (u32 at = r.first, k = 0; k < PARTS_MOST && count < PARTS_MOST; k++) {
            if (sectors_read(in, at, 1, s) || s[510] != 0x55U || s[511] != 0xaaU) break;
            if (s[450] && table_get32(s + 458)) out[count++] = (struct Part){at + table_get32(s + 454), table_get32(s + 458)};
            u32 next = table_get32(s + 470);
            if (!s[466] || !next || next >= r.sectors) break;
            at = r.first + next;
        }
    }
    return count;
}

/* --- GRUB */

static const char* const configs[] = {"boot/grub/grub.cfg", "boot/grub2/grub.cfg", "grub/grub.cfg", "grub2/grub.cfg"};
#define CUSTOM "etc/grub.d/40_custom"
#define CONFIGS (sizeof(configs) / sizeof(configs[0]))

/* The config of GRUB becomes the file in e->inode; its size, or 0. */
static u32 config_file(struct Ext* e) { u32 size = 0; for (u32 i = 0; i < CONFIGS && !size; i++) size = ext_file(e, configs[i]); return size; }
#define NOWHERE 0xffffffffU
#define HAS_ENTRY 0xfffffffeU
/* Where the comment is in the file in e->inode, or HAS_ENTRY if SDOS is there already, or NOWHERE. "whole" has room for CONFIG_MOST + BLOCK_MOST. */
static u32 comment_at(struct Ext* e, u32 size, u8* whole) {
    u32 length = sizeof(comment) - 1U;
    if (size < length || size > CONFIG_MOST) return NOWHERE;
    for (u32 at = 0; at < size; at += e->block) { u32 block = ext_map(e, at / e->block); if (!block || block_read(e, block, whole + at)) return NOWHERE; }
    for (u32 at = 0; at <= size - length; at++) if (whole[at] == '#' && table_same(whole + at, (const u8*)comment, length)) return at;
    for (u32 at = 0; at + sizeof(entry) - 1U <= size; at++) if (whole[at] == 'm' && table_same(whole + at, (const u8*)entry, sizeof(entry) - 1U)) return HAS_ENTRY;
    return NOWHERE;
}
static int write_entry(struct Ext* e, u32 at) {
    u32 length = sizeof(comment) - 1U;
    for (u32 done = 0; done < length;) {
        u32 place = at + done, block = ext_map(e, place / e->block), from = place % e->block, part = e->block - from;
        if (part > length - done) part = length - done;
        if (!block || block_read(e, block, e->data)) return -1;
        for (u32 i = 0; i < part; i++) { u32 k = done + i; e->data[from + i] = k < sizeof(entry) - 1U ? (u8)entry[k] : '\n'; }
        /* Only the sectors with the text. */
        u32 low = from / 512U, count = (from + part + 511U) / 512U - low;
        if (install_raw(e->in, STORAGE_DISK_WRITE, e->first + block * e->per_block + low, count, e->data + low * 512U)) return -1;
        done += part;
    }
    return 0;
}
static int entry_there(struct Ext* e, u32 at) {
    u32 size = table_get32(e->inode + 4), length = sizeof(entry) - 1U, done = 0;
    while (done < length && at + done < size) {
        u32 place = at + done, block = ext_map(e, place / e->block), from = place % e->block, part = e->block - from;
        if (part > length - done) part = length - done;
        if (!block || block_read(e, block, e->data) || !table_same(e->data + from, (const u8*)entry + done, part)) return 0;
        done += part;
    }
    return done == length;
}
struct Work { struct Ext e; struct Layout l; struct Part parts[PARTS_MOST]; u8 whole[CONFIG_MOST + BLOCK_MOST]; };
static struct Work* work_open(struct Installer* in, u32 disk, u32 generation) {
    struct Work* w = in->api->mem_alloc(sizeof(*w) + 2U * BLOCK_MOST);
    if (w) { w->e.data = (u8*)(w + 1); w->e.map = w->e.data + BLOCK_MOST; in->disk = disk; in->generation = generation; }
    return w;
}
static int boot_code(struct Installer* in) {
    u8 s[512];
    if (sectors_read(in, 0, 1, s)) return 0;
    for (u32 i = 0; i + 4U <= 440U; i++) if (table_same(s + i, (const u8*)"GRUB", 4)) return 1;
    return 0;
}
/* GRUB for UEFI: /EFI/NAME/grub*.efi on a FAT32 volume of the disk. */
static int efi_program(struct Installer* in, u32 disk) {
    char path[300]; struct FsDirEntry d; const char* name = d.name;
    for (u32 i = 0; i < 256U; i++) {
        struct StorageRequest r = {.size = sizeof(r), .index = i};
        if (in->api->storage_control(STORAGE_VOLUMES, &r, sizeof(r))) return 0;
        if (r.info.volume.disk_id != disk || !r.info.volume.mount_path[0]) continue;
        u32 base = 0, n; while (base < 31U && r.info.volume.mount_path[base]) { path[base] = r.info.volume.mount_path[base]; base++; }
        for (n = 0; n < 4U; n++) path[base++] = "/EFI"[n];
        path[base] = 0;
        for (usize k = 0; k < 64U && in->api->fs_list_dir(path, k, &d); k++) {
            if (!d.is_directory || name[0] == '.') continue;
            u32 end = base; path[end++] = '/'; for (n = 0; name[n] && end < 290U; n++) path[end++] = name[n];
            path[end] = 0;
            for (usize m = 0; m < 64U && in->api->fs_list_dir(path, m, &d); m++)
                if (!d.is_directory && (name[0] | 32) == 'g' && (name[1] | 32) == 'r' && (name[2] | 32) == 'u' && (name[3] | 32) == 'b') return 1;
            path[base] = 0;
        }
    }
    return 0;
}
int grub_find(struct Installer* in, u32 disk, u32 generation, struct Grub* out) {
    struct Work* w = 0; struct StorageRequest r; int there;
    *out = (struct Grub){.disk = disk, .generation = generation};
    for (u32 i = 0;; i++) {
        r = (struct StorageRequest){.size = sizeof(r), .index = i};
        if (in->api->storage_control(STORAGE_DISKS, &r, sizeof(r))) return 0;
        if (r.info.disk.id == disk) break;
    }
    if (!(r.info.disk.flags & STORAGE_CAPACITY_KNOWN) || r.info.disk.sectors < 4096U || !(w = work_open(in, disk, generation))) return 0;
    there = boot_code(in) || efi_program(in, disk);
    if (!layout_read(in, &w->l, &r.info.disk, generation)) {
        u32 count = parts_of(in, &w->l, w->parts);
        for (u32 i = 0; i < count; i++) {
            if (ext_open(&w->e, in, w->parts[i].first, w->parts[i].sectors)) continue;
            u32 size = config_file(&w->e);
            if (size && !out->first) {
                there = 1; out->first = w->parts[i].first;
                if (!ext_clean(&w->e)) out->no = "Linux was not shut down completely.";
                else if (comment_at(&w->e, size, w->whole) == NOWHERE) out->no = "Its menu was changed by hand.";
            }
            if (!out->custom_first && ext_file(&w->e, CUSTOM)) out->custom_first = w->parts[i].first;
        }
    }
    if (there && !out->first) out->no = "Its menu is not on ext2, ext3 or ext4.";
    in->api->mem_free(w);
    return there;
}
/* Nothing that the person wants to have erased. */
static int stays(struct Layout* l, u32 sector) {
    struct LayoutRow r;
    for (u32 i = 0; layout_row(l, i, &r); i++)
        if (r.number && sector >= r.first && sector - r.first < r.sectors) return r.number != l->system && r.number != l->data && !l->format[r.number];
    return 0;
}
u32 grub_list(struct Installer* in, struct Layout* l, struct Grub* out, u32 most) {
    u32 count = 0;
    for (u32 pass = 0; pass < 2U; pass++) for (u32 i = 0; count < most; i++) {
        struct StorageRequest r = {.size = sizeof(r), .index = i};
        if (in->api->storage_control(STORAGE_DISKS, &r, sizeof(r))) break;
        int here = r.info.disk.id == l->disk.id;
        if (here == (int)pass || (here && l->fresh) || (r.info.disk.flags & (STORAGE_PROTECTED | STORAGE_NO_MEDIA | STORAGE_READ_ONLY))) continue;
        if (grub_find(in, r.info.disk.id, r.flags, &out[count]) && (!here || !out[count].first || stays(l, out[count].first))) count++;
    }
    return count;
}
static const char* add_to(struct Work* w, struct Installer* in, u32 first, int custom) {
    u32 count = parts_of(in, &w->l, w->parts), size = 0, at;
    for (u32 i = 0; i < count && !size; i++) if (w->parts[i].first == first && !ext_open(&w->e, in, first, w->parts[i].sectors) && ext_clean(&w->e))
        size = custom ? ext_file(&w->e, CUSTOM) : config_file(&w->e);
    if (!size || (at = comment_at(&w->e, size, w->whole)) == NOWHERE) return "The menu of GRUB cannot be changed.";
    if (at == HAS_ENTRY) return 0;
    return write_entry(&w->e, at) || !entry_there(&w->e, at) ? "The menu of GRUB could not be written." : 0;
}
const char* grub_add(struct Installer* in, const struct Grub* g) {
    struct StorageRequest r; struct Work* w; const char* no;
    if (g->no) return g->no;
    for (u32 i = 0;; i++) {
        r = (struct StorageRequest){.size = sizeof(r), .index = i};
        if (in->api->storage_control(STORAGE_DISKS, &r, sizeof(r))) return "The disk with GRUB is gone.";
        if (r.info.disk.id == g->disk) break;
    }
    if (!(w = work_open(in, g->disk, g->generation))) return "Not enough memory.";
    if (install_raw(in, STORAGE_DISK_CLEAR, 0, 0, 0)) no = "The disk with GRUB is in use.";
    else {
        no = layout_read(in, &w->l, &r.info.disk, g->generation);
        if (!no) no = add_to(w, in, g->first, 0);
        /* For the next update-grub; the menu of now works without it. */
        if (!no && g->custom_first) (void)add_to(w, in, g->custom_first, 1);
        int rc = install_raw(in, STORAGE_DISK_WRITE, 0, 0, 0); if (rc && rc != STORAGE_UNSUPPORTED && !no) no = "The menu of GRUB could not be written.";
    }
    in->api->mem_free(w);
    return no;
}
