#include "engine.h"
#include "../../../kernel/core/sdfs/encrypted_io.h"
#include "../../../kernel/core/sdfs/secure_random.h"

#define ERASE_PIECE 1048576U
#define WRITE_FAILED "The disk could not be written."
#define READ_FAILED "The disk could not be read."
#define DIFFERENT "The disk does not hold what was written to it."
#define LOADER_FILE "/SDOS/BOOTLDR.BIN"
enum Pass { WRITE, COMPARE };

static int fail(struct Installer* in, const char* reason) { if (!in->trouble) in->trouble = reason; return -1; }
static void clear(u8* p, usize size) { while (size--) *p++ = 0; }
static int same(const u8* a, const u8* b, u32 size) { while (size--) if (*a++ != *b++) return 0; return 1; }
static int same_path(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static void progress(struct Installer* in, const char* what, unsigned long long done, unsigned long long all) {
    u32 percent = done >= all ? 100U : 0;
    if (!percent) { while (all >> 24) { all >>= 1; done >>= 1; } percent = (u32)done * 100U / (u32)all; }     /* no 64-bit division */
    if (what == in->last && percent <= in->shown) return;
    in->last = what; in->shown = percent;
    in->progress(in->context, what, percent);
}

/* --- the disk */

int install_raw(struct Installer* in, u32 operation, unsigned long long sector, u32 count, void* data) {
    struct StorageRawRequest r = {.size = sizeof(r), .disk = in->disk, .generation = in->generation, .sector = sector, .count = count, .data = data};
    if (operation != STORAGE_DISK_READ) r.flags = STORAGE_CONFIRM_WRITE;
    return in->api->storage_control(operation, &r, sizeof(r));
}
static int erase(struct Installer* in, u32 first, u32 count) {
    u8* zeros = in->system.buffer;          /* of FAT_BUFFER bytes, and free at this time */
    clear(zeros, ERASE_PIECE);
    while (count) {
        u32 part = count < ERASE_PIECE / 512U ? count : ERASE_PIECE / 512U;
        if (install_raw(in, STORAGE_DISK_WRITE, first, part, zeros)) return fail(in, WRITE_FAILED);
        first += part; count -= part;
    }
    return 0;
}
/* Everything written before is on the disk now. 1: this disk cannot say so. */
static int settle(struct Installer* in) {
    int rc = install_raw(in, STORAGE_DISK_WRITE, 0, 0, 0);
    return rc == STORAGE_UNSUPPORTED ? 1 : rc ? fail(in, WRITE_FAILED) : 0;
}
/* A volume is the sectors from in->base on.
   Encryption writes the whole partition once, in pieces of 4.5 KiB that follow each other: they go to
   the disk together. */
static int gather_out(struct Installer* in) {
    u32 count = in->gathered; in->gathered = 0;
    return count && install_raw(in, STORAGE_DISK_WRITE, in->base + in->gather_at, count, in->system.buffer) ? SDFS_IO : SDFS_OK;
}
static int gather(struct Installer* in, unsigned long long sector, u32 count, const u8* data) {
    if (in->gathered && (sector != in->gather_at + in->gathered || in->gathered + count > FAT_BUFFER / 512U) && gather_out(in)) return SDFS_IO;
    if (count > FAT_BUFFER / 512U) return install_raw(in, STORAGE_DISK_WRITE, in->base + sector, count, (void*)data) ? SDFS_IO : SDFS_OK;
    if (!in->gathered) in->gather_at = sector;
    u8* to = in->system.buffer + in->gathered * 512U;
    for (u32 i = 0; i < count * 512U; i++) to[i] = data[i];
    in->gathered += count;
    progress(in, "Encrypting the data partition", sector, in->gather_all);
    return SDFS_OK;
}
static int part_read(void* c, sdfs_u64 sector, sdfs_u32 count, void* out) {
    struct Installer* in = c;
    if (in->gathered && gather_out(in)) return SDFS_IO;
    return install_raw(in, STORAGE_DISK_READ, in->base + sector, count, out) ? SDFS_IO : SDFS_OK;
}
static int part_write(void* c, sdfs_u64 sector, sdfs_u32 count, const void* data) {
    struct Installer* in = c;
    if (in->gather_all) return gather(in, sector, count, data);
    return install_raw(in, STORAGE_DISK_WRITE, in->base + sector, count, (void*)data) ? SDFS_IO : SDFS_OK;
}
static void* part_alloc(void* c, sdfs_size size) { return ((struct Installer*)c)->api->mem_alloc(size); }
static void part_free(void* c, void* p) { ((struct Installer*)c)->api->mem_free(p); }
static int fat_read(void* c, fat_u32 sector, fat_u32 count, void* out) { return part_read(c, sector, count, out); }
static int fat_write(void* c, fat_u32 sector, fat_u32 count, const void* data) { return part_write(c, sector, count, data); }

/* --- the files on this medium */

static int open_pak(struct Installer* in, const char* file) {
    int rc = pak_open(&in->pak, in->api, file);
    return !rc ? 0 : fail(in, rc == PAK_UNREADABLE ? "A file with SDOS in it is missing on this medium." : "A file with SDOS in it is damaged.");
}
static int pak_trouble(struct Installer* in, int rc) {
    return rc == PAK_END ? 0 : fail(in, rc == PAK_UNREADABLE ? "This medium could not be read." : "A file with SDOS in it is damaged.");
}
static int next_piece(struct Installer* in, const char* what, u32* size) {
    int rc = pak_piece(&in->pak, in->work, size);
    if (!rc) { in->done += *size; progress(in, what, in->done, in->all); }
    return rc;
}

/* The loader is in SYSTEM.PAK like every other file, so it is checked with it. */
static u8* wanted_copy(struct Installer* in, const struct PakEntry* e, u32* size) {
    if (e->kind == PAK_FILE && same_path(e->path, "/SDOS/BOOT/MBR.BIN") && e->size == 512U) { *size = 512U; return in->mbr; }
    if (e->kind == PAK_FILE && same_path(e->path, LOADER_FILE) && e->size == 512U) { *size = 512U; return in->volume_code; }
    if (e->kind == PAK_FILE && same_path(e->path, "/SDOS/BOOT/BOOT2.BIN") && e->size && e->size <= BOOT2_MOST) { *size = in->boot2_size = (u32)e->size; return in->boot2; }
    return 0;
}
static int look(struct Installer* in, const char* file, int system) {
    static const char what[] = "Checking this medium"; int rc;
    if (open_pak(in, file)) return -1;
    if (!system) in->data_least = (u32)(in->pak.bytes_total >> 19) + 64U;       /* twice the files, and some space */
    while (!(rc = pak_next(&in->pak, &in->entry))) {
        struct PakEntry* e = &in->entry; u32 size, room = 0, at = 0;
        u8* keep = system ? wanted_copy(in, e, &room) : 0;
        struct FatTimes times = {e->created, e->modified, e->accessed};
        rc = fat_add(system ? &in->system : &in->files, e->path, e->kind == PAK_FOLDER, e->attributes, &times, e->size);
        if (rc) return fail(in, rc == FAT_NO_MEMORY ? "Not enough memory." : "A file with SDOS in it has a name that FAT32 cannot have.");
        while (!(rc = next_piece(in, what, &size))) for (u32 i = 0; keep && i < size && at < room; i++) keep[at++] = in->work[i];
        if (rc != PAK_END) break;
    }
    return pak_trouble(in, rc);
}
static unsigned long long size_of(struct Installer* in, const char* file) { return pak_open(&in->pak, in->api, file) ? 0 : in->pak.bytes_total; }

int install_open(struct Installer* in, const struct KernelApi* api, void (*show)(void*, const char*, u32), void* context) {
    struct FatIo io = {in, fat_read, fat_write, part_alloc, part_free};
    clear((u8*)in, sizeof(*in));
    in->api = api; in->progress = show; in->context = context;
    in->work = api->mem_alloc(2U * PAK_PIECE); in->boot2 = api->mem_alloc(BOOT2_MOST);
    if (!in->work || !in->boot2 || fat_open(&in->system, &io, "SDOS_SYS") || fat_open(&in->files, &io, "SDOS_DATA")) return fail(in, "Not enough memory.");
    clear(in->boot2, BOOT2_MOST);
    in->all = size_of(in, INSTALL_FOLDER "SYSTEM.PAK") + size_of(in, INSTALL_FOLDER "DATA.PAK");
    if (look(in, INSTALL_FOLDER "SYSTEM.PAK", 1) || look(in, INSTALL_FOLDER "DATA.PAK", 0)) return -1;
    if (!in->boot2_size || in->mbr[510] != 0x55U || in->mbr[511] != 0xaaU || !same(in->volume_code + 504, (const u8*)"SDV1", 4)) return fail(in, "There is no boot loader on this medium.");
    in->system_least = fat_mib_needed(&in->system) + 32U;
    if (in->system_least < 64U) in->system_least = 64U;
    in->system_usual = in->system_least * 2U < 512U ? 512U : in->system_least * 2U;
    return 0;
}
void install_close(struct Installer* in) {
    fat_close(&in->system); fat_close(&in->files); pak_close(&in->pak);
    if (in->work) in->api->mem_free(in->work);
    if (in->boot2) in->api->mem_free(in->boot2);
    in->work = in->boot2 = 0;
}

/* --- which disk, and where on it */

/* An MBR counts sectors with 32 bits. */
static u32 usable(const struct StorageDiskInfo* d) { return d->sectors > 0xffffffffULL ? 0xffffffffU : (u32)d->sectors; }
u32 install_system_most(const struct Installer* in, const struct StorageDiskInfo* d) {
    u32 all = usable(d) / MIB, taken = in->data_least + 2U;         /* the MiB before the first partition and the last one */
    return all > taken ? all - taken : 0;
}
const char* install_refused(const struct Installer* in, const struct StorageDiskInfo* d) {
    if (d->flags & STORAGE_PROTECTED) return "the installer itself";
    if (d->flags & STORAGE_NO_MEDIA) return "empty";
    if (d->medium >= STORAGE_MEDIUM_CDROM && d->medium <= STORAGE_MEDIUM_BLURAY) return "CD or DVD";
    if (d->flags & STORAGE_READ_ONLY) return "read-only";
    if (!(d->flags & STORAGE_CAPACITY_KNOWN) || d->native_sector_bytes != 512U) return "not supported";
    return install_system_most(in, d) < in->system_least ? "too small" : 0;
}
const char* install_no_encryption(void) {
    u8 sample[16]; int rc = sdfs_secure_random(0, sample, sizeof(sample));
    sdfs_crypto_wipe(sample, sizeof(sample));
    return rc ? "This processor has no random numbers for keys (RDRAND)." : 0;
}
static u32 length_of(const char* text) { u32 n = 0; while (text[n]) n++; return n; }
const char* install_bad_password(const char* password) {
    u32 n = length_of(password);
    for (u32 i = 0; i < n; i++) if (password[i] < ' ' || password[i] > '~') return "Only letters, digits and signs of an English keyboard.";
    return n < INSTALL_PASSWORD_LEAST ? "At least 8 characters." : n > INSTALL_PASSWORD_MOST ? "At most 127 characters." :
           same_path(password, "KRNL_DEFAULTPASS") ? "Everybody knows this password." : 0;
}

/* --- a FAT32 partition: SDOS_SYS, or SDOS_DATA if that is wanted */

static int fat_trouble(struct Installer* in, const struct FatVolume* v, int rc) {
    return fail(in, rc == FAT_DIFFERENT ? DIFFERENT : rc == FAT_NO_SPACE ? "A partition has the wrong size." :
                v->mode == FAT_COMPARE ? READ_FAILED : WRITE_FAILED);
}
static int fat_pass(struct Installer* in, struct FatVolume* v, const char* file, enum Pass pass, const char* what) {
    u32 size;
    if (open_pak(in, file)) return -1;
    in->done = 0; in->all = in->pak.bytes_total;
    progress(in, what, 0, 1);
    int rc = fat_begin(v, pass == WRITE ? FAT_WRITE : FAT_COMPARE); if (rc) return fat_trouble(in, v, rc);
    while (!(rc = pak_next(&in->pak, &in->entry))) {
        while (!(rc = next_piece(in, what, &size))) {
            /* The same as the first sector of the volume, so that GRUB can load it as a file. */
            if (v->code && same_path(in->entry.path, LOADER_FILE)) fat_boot_sector(v, in->work);
            rc = fat_data(v, in->work, size); if (rc) return fat_trouble(in, v, rc); }
        if (rc != PAK_END) break;
    }
    if (pak_trouble(in, rc)) return -1;
    rc = fat_end(v);
    if (rc) return fat_trouble(in, v, rc);
    progress(in, what, 1, 1);
    return 0;
}
static int system_pass(struct Installer* in, enum Pass pass) {
    return fat_pass(in, &in->system, INSTALL_FOLDER "SYSTEM.PAK", pass, pass == WRITE ? "Copying SDOS" : "Checking SDOS");
}
static const char* start_folders(enum Pass pass) { return pass == WRITE ? "Copying the start folders" : "Checking the start folders"; }

/* --- SDOS_DATA as SDFS */

/* Nothing counts before the boot sector is there, so the order on the disk does not matter until then. */
static int no_flush(void* c) { return gather_out(c); }
static int make_entry(struct Installer* in, struct Sdfs* fs) {
    struct PakEntry* e = &in->entry; struct PakProperty property; u8 flags[4]; int rc;
    table_put32(flags, e->attributes);
    struct SdfsAttr list[4] = {{"sdos.attributes", flags, 4}, {"ctime", e->created, 8}, {"atime", e->accessed, 8}, {"mtime", e->modified, 8}};
    int timed = (e->created[0] || e->created[1]) && (e->accessed[0] || e->accessed[1]) && (e->modified[0] || e->modified[1]);
    if (sdfs_create_attrs(fs, e->path, e->kind == PAK_FOLDER, list, timed ? 4U : 1U)) return fail(in, "A file or folder could not be made on the disk.");
    while (!(rc = pak_property(e, &property)))
        if (sdfs_setattr(fs, e->path, property.name, property.value, property.size)) return fail(in, "The properties of a file could not be written.");
    return pak_trouble(in, rc);
}
static int check_entry(struct Installer* in, struct Sdfs* fs) {
    struct PakEntry* e = &in->entry; struct SdfsStat st;
    if (sdfs_stat(fs, e->path, &st)) return fail(in, DIFFERENT);
    return (st.type == SDFS_DIRECTORY) == (e->kind == PAK_FOLDER) && (e->kind == PAK_FOLDER || st.size == e->size) ? 0 : fail(in, DIFFERENT);
}
static int data_pass(struct Installer* in, enum Pass pass, struct Sdfs* fs, int journal) {
    const char* what = start_folders(pass); u32 size, held = 0; int rc;
    if (open_pak(in, INSTALL_FOLDER "DATA.PAK")) return -1;
    in->done = 0; in->all = in->pak.bytes_total;
    while (!(rc = pak_next(&in->pak, &in->entry))) {
        sdfs_u64 at = 0; sdfs_size count = 0; u8* other = in->work + PAK_PIECE;
        if (pass == WRITE ? make_entry(in, fs) : check_entry(in, fs)) return -1;
        for (; !(rc = next_piece(in, what, &size)); at += size, held += size) {
            if (pass == WRITE) { if (sdfs_write(fs, in->entry.path, at, in->work, size, &count) || count != size) return fail(in, WRITE_FAILED); }
            else {
                if (sdfs_read(fs, in->entry.path, at, other, size, &count) || count != size) return fail(in, READ_FAILED);
                if (!same(in->work, other, size)) return fail(in, DIFFERENT);
            }
        }
        if (rc != PAK_END) break;
        if (pass == WRITE && journal && held > 4U * 1048576U) { held = 0; if (sdfs_hold(fs, 1)) return fail(in, WRITE_FAILED); }
    }
    if (pak_trouble(in, rc)) return -1;
    progress(in, what, 1, 1);
    return 0;
}
static int data_make(struct Installer* in, u32 sectors, const struct InstallData* data, int journal, const u8 uuid[16]) {
    struct SdfsIo io = {.context = in, .sector_count = sectors, .read = part_read, .write = part_write, .flush = no_flush, .alloc = part_alloc, .free = part_free};
    struct SdfsFormat format = {.features = journal ? SDFS_FEATURE_JOURNAL : 0, .label = "SDOS_DATA",
                                .compression = data->compress ? SDFS_COMPRESSION_RLE : SDFS_COMPRESSION_NONE};
    struct Sdfs* fs = 0; struct SdfsEncrypted* locked = 0;
    for (u32 i = 0; i < 16U; i++) format.uuid[i] = uuid[i];
    if (data->encrypt) {
        struct SdfsEncryptedFormat outer = {.label = format.label}; struct SdfsEncryptedHooks hooks = {.random = sdfs_secure_random};
        for (u32 i = 0; i < 16U; i++) outer.uuid[i] = uuid[i];
        progress(in, "Encrypting the data partition", 0, 1);
        in->gathered = 0; in->gather_all = sectors;
        int rc = sdfs_encrypted_format(&io, &outer, data->password, length_of(data->password), &hooks, &locked);
        if (!rc) rc = gather_out(in);
        in->gathered = in->gather_all = 0;
        if (rc) { sdfs_encrypted_close(locked); return fail(in, "The data partition could not be encrypted."); }
        io = *sdfs_encrypted_io(locked);
    }
    progress(in, "Preparing the data partition", 0, 1);
    if (sdfs_format(&io, &format) || sdfs_mount(&io, &fs)) { sdfs_encrypted_close(locked); return fail(in, "The data partition could not be made."); }
    if (journal) (void)sdfs_hold(fs, 1);    /* only for speed */
    int rc = data_pass(in, WRITE, fs, journal);
    if (!rc && ((journal && sdfs_hold(fs, 0)) || sdfs_sync(fs))) rc = fail(in, WRITE_FAILED);
    sdfs_unmount(fs); sdfs_encrypted_close(locked);
    return rc;
}
static int data_check(struct Installer* in, u32 sectors, const struct InstallData* data) {
    struct SdfsIo io = {.context = in, .sector_count = sectors, .flags = SDFS_IO_READ_ONLY, .read = part_read, .alloc = part_alloc, .free = part_free};
    struct Sdfs* fs = 0; struct SdfsEncrypted* locked = 0;
    if (data->encrypt) {
        if (sdfs_encrypted_open(&io, data->password, length_of(data->password), 0, &locked)) return fail(in, "The new data partition cannot be unlocked.");
        io = *sdfs_encrypted_io(locked);
    }
    if (sdfs_mount(&io, &fs)) { sdfs_encrypted_close(locked); return fail(in, "The new data partition could not be read."); }
    int rc = data_pass(in, COMPARE, fs, 0);
    sdfs_unmount(fs); sdfs_encrypted_close(locked); return rc;
}

/* --- everything in order */

/* Partitions that the person wants to have empty. */
static int empty_volumes(struct Installer* in, struct Layout* l) {
    struct FatIo io = {in, fat_read, fat_write, part_alloc, part_free}; struct FatVolume v; struct LayoutRow r; u8 serial[4]; usize got;
    for (u32 i = 0; layout_row(l, i, &r); i++) {
        if (!r.number || !l->format[r.number] || r.number == l->system || r.number == l->data) continue;
        progress(in, "Formatting the other partitions", 0, 1); in->base = r.first;
        if (in->api->fs_read_area("/dev/urandom", 0, serial, 4, &got) || got != 4U || fat_open(&v, &io, "NO NAME")) return fail(in, "Not enough memory.");
        int rc = fat_plan(&v, r.sectors, r.first, table_get32(serial));
        for (int mode = FAT_WRITE; mode <= FAT_COMPARE && !rc; mode++) { rc = fat_begin(&v, mode); if (!rc) rc = fat_end(&v); }
        if (!rc) rc = fat_boot(&v);
        if (rc) fat_trouble(in, &v, rc);
        fat_close(&v); if (rc) return -1;
    }
    return 0;
}
int install_run(struct Installer* in, struct InstallPlan* plan) {
    u8 random[24]; const struct InstallData* data = &plan->data; struct Layout* l = plan->layout; struct LayoutRow s, d; usize got = 0;
    u32 loader = (in->boot2_size + 511U) / 512U; const char* no = layout_trouble(in, l);
    in->trouble = 0; in->touched = 0; in->gathered = in->gather_all = 0; in->last = 0; in->disk = l->disk.id; in->generation = l->generation;
    if (no) return fail(in, no);
    (void)layout_find(l, l->system, &s); (void)layout_find(l, l->data, &d);
    if (in->api->fs_read_area("/dev/urandom", 0, random, sizeof(random), &got) || got != sizeof(random)) return fail(in, "No random numbers for the new disk.");
    random[0] |= 1U;
    fat_loader(&in->system, in->volume_code, in->boot2, loader);
    if (fat_plan(&in->system, s.sectors, s.first, table_get32(random + 16))) return fail(in, "The system partition has the wrong size.");
    if (data->fat32 && fat_plan(&in->files, d.sectors, d.first, table_get32(random + 20))) return fail(in, "The data partition has the wrong size for FAT32.");
    if (data->encrypt && !data->fat32) {
        no = install_no_encryption(); if (!no) no = install_bad_password(data->password);
        if (no) return fail(in, no);
    }
    int rc = install_raw(in, STORAGE_DISK_CLEAR, 0, 0, 0);
    if (rc) return fail(in, rc == STORAGE_MEDIA_READ_ONLY ? "The disk is read-only." : rc == STORAGE_UNSUPPORTED ?
                        "No access to the disk: is this an installer medium?" : "The disk is in use.");
    /* First of all what must not start before it is finished: the whole disk, or the two partitions. */
    in->touched = 1; layout_types(l, data->fat32);
    if (l->fresh ? erase(in, 0, MIB) || erase(in, usable(&l->disk) - MIB, MIB) : erase(in, s.first, MIB) || erase(in, d.first, MIB)) return -1;
    rc = settle(in); if (rc < 0) return -1;
    int journal = !rc && data->journal;     /* a journal needs a disk that can say when it has written */
    if (!l->fresh && layout_write(in, l)) return fail(in, "The partition table could not be written.");
    if (empty_volumes(in, l)) return -1;
    in->base = s.first; if (system_pass(in, WRITE)) return -1;
    in->base = d.first;
    if (data->fat32 ? fat_pass(in, &in->files, INSTALL_FOLDER "DATA.PAK", WRITE, start_folders(WRITE)) :
                      data_make(in, d.sectors, data, journal, random)) return -1;
    if (settle(in) < 0) return -1;
    in->base = s.first; if (system_pass(in, COMPARE)) return -1;
    in->base = d.first;
    if (data->fat32) {
        if (fat_pass(in, &in->files, INSTALL_FOLDER "DATA.PAK", COMPARE, start_folders(COMPARE))) return -1;
        rc = fat_boot(&in->files); if (rc) return fat_trouble(in, &in->files, rc);
    } else if (data_check(in, d.sectors, data)) return -1;
    in->base = s.first; rc = fat_boot(&in->system);
    if (rc) return fat_trouble(in, &in->system, rc);
    if (settle(in) < 0) return -1;
    if ((l->fresh || plan->loader == LOADER_SDOS) &&
        (layout_loader(in, l, in->mbr, s.first + FAT_LOADER) || layout_write(in, l))) return fail(in, "The partition table could not be written.");
    if (settle(in) < 0) return -1;
    if (plan->loader != LOADER_SDOS) { no = grub_add(in, &plan->grub); if (no) { in->trouble = no; return 1; } }
    return 0;
}
