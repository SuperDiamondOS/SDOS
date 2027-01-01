/* The SDOS installer: erases one disk and puts SDOS on it. It runs instead of EZBOOT on the
   medium that package_installer.sh makes; README.md describes its two files. */
#include "user_api.h"
#include "storage_api.h"
#include "../../../../kernel/core/sdfs/sdfs.h"

#define SYSTEM_FILE "/INSTALL/SYSTEM.PAK"
#define DATA_FILE "/INSTALL/DATA.PAK"
#define CHUNK 65536U                /* the most in one piece of DATA.PAK */
#define EXTENT 1048576U             /* the most in one piece of SYSTEM.PAK */
#define MIB 2048U                   /* sectors */
#define SHOWN 16U

static const struct KernelApi* api;
static const char* trouble;         /* why it stopped */
static int touched;                 /* something was written to the disk */
static u8* work;                    /* EXTENT bytes */
static u32 disk, generation;

static void say(const char* text) { api->print(text); }
static void say_number(u32 n) {
    char text[12]; u32 at = sizeof(text) - 1U;
    text[at] = 0;
    do { text[--at] = (char)('0' + n % 10U); n /= 10U; } while (n);
    say(text + at);
}
/* Names from a disk: only what the screen can show. */
static void say_name(const char* text, u32 size) {
    for (u32 i = 0; i < size && text[i]; i++) api->put_char(text[i] >= ' ' && text[i] <= '~' ? text[i] : '?');
}
static void say_size(unsigned long long sectors) {
    u32 mib = (u32)(sectors >> 11);
    if (mib >= 10240U) { say_number(mib / 1024U); say(" GiB"); }
    else { say_number(mib); say(" MiB"); }
}
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int fail(const char* reason) { if (!trouble) trouble = reason; return -1; }
static u32 get32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static void put32(u8* p, u32 v) { for (u32 i = 0; i < 4U; i++) p[i] = (u8)(v >> (i * 8U)); }
static void clear(u8* p, u32 size) { while (size--) *p++ = 0; }

/* One line from the keyboard. */
static void ask(char* line, u32 size) {
    u32 n = 0;
    for (;;) {
        char c = api->read_char();
        if (c == '\n' || c == '\r') break;
        if (c == '\b' || c == 127) { if (n) { n--; say("\b \b"); } continue; }
        if (c < ' ' || c > '~' || n + 1U >= size) continue;
        line[n++] = c; api->put_char(c);
    }
    line[n] = 0; say("\n");
}

static void progress(const char* what, u32 done, u32 all) {
    static u32 shown = 1000U; static const char* last;
    u32 percent = done >= all ? 100U : all >= 100U ? done / (all / 100U) : 0;      /* no product that does not fit */
    if (percent > 100U) percent = 100U;
    if (what == last && percent == shown) return;
    if (what != last && last) say("\n");
    last = what; shown = percent;
    say("\r  "); say(what); say(" "); say_number(percent); say("%   ");
}

/* --- the disk */

static int raw(u32 operation, unsigned long long sector, u32 count, void* data) {
    struct StorageRawRequest r = {.size = sizeof(r), .disk = disk, .generation = generation, .sector = sector, .count = count, .data = data};
    if (operation != STORAGE_DISK_READ) r.flags = STORAGE_CONFIRM_WRITE;
    return api->storage_control(operation, &r, sizeof(r));
}
static int erase(u32 first, u32 count) {
    clear(work, EXTENT);
    while (count) {
        u32 part = count < EXTENT / 512U ? count : EXTENT / 512U;
        if (raw(STORAGE_DISK_WRITE, first, part, work)) return fail("The disk could not be written.");
        first += part; count -= part;
    }
    return 0;
}

/* --- the files on this medium, read from beginning to end */

struct File { const char* path; usize at, size, have, used; u8 bytes[CHUNK]; };
static struct File file;
static int take(void* out, usize size) {
    u8* to = out;
    while (size) {
        if (file.used == file.have) {
            usize want = file.size - file.at < CHUNK ? file.size - file.at : CHUNK, got = 0;
            if (!want || api->fs_read_area(file.path, file.at, file.bytes, want, &got) || got != want) return fail("This medium could not be read.");
            file.at += got; file.have = got; file.used = 0;
        }
        usize part = file.have - file.used < size ? file.have - file.used : size;
        for (usize i = 0; i < part; i++) to[i] = file.bytes[file.used + i];
        file.used += part; to += part; size -= part;
    }
    return 0;
}
static int take32(u32* out) { u8 b[4]; if (take(b, 4)) return -1; *out = get32(b); return 0; }
static int open_file(const char* path, const char* magic) {
    u8 head[8];
    file.path = path; file.at = file.have = file.used = 0;
    if (api->fs_get_file_size(path, &file.size)) return fail("A file with SDOS in it is missing on this medium.");
    if (take(head, 8)) return -1;
    for (u32 i = 0; i < 8U; i++) if (head[i] != (u8)magic[i]) return fail("A file with SDOS in it has the wrong format.");
    return 0;
}

/* --- the system volume: SYSTEM.PAK holds the used parts of its image */

#define DAMAGED_SYSTEM "SYSTEM.PAK on this medium is damaged."
#define DAMAGED_DATA "DATA.PAK on this medium is damaged."
enum Pass { LOOK, WRITE, COMPARE };         /* only read the medium; write the disk; compare the disk */
struct System { u32 extents, start, sectors, used, data_mib; u8 boot[512]; };
static struct System sys;
static int system_head(void) {
    u32 crc;
    if (open_file(SYSTEM_FILE, "SDOSSYS1") || take32(&sys.extents) || take32(&sys.start) || take32(&sys.sectors) ||
        take32(&sys.used) || take32(&sys.data_mib) || take(sys.boot, 512) || take32(&crc)) return -1;
    return crc == sdfs_crc32(sys.boot, 512) && sys.start == MIB && sys.sectors && sys.sectors < 0x40000000U ? 0 : fail(DAMAGED_SYSTEM);
}
static int system_pass(enum Pass pass, const char* what) {
    u32 done = 0;
    if (system_head()) return -1;
    for (u32 i = 0; i < sys.extents; i++) {
        u32 first, count, crc, end = sys.start + sys.sectors;
        if (take32(&first) || take32(&count) || take32(&crc)) return -1;
        if (!first || !count || count > EXTENT / 512U || first >= end || count > end - first) return fail(DAMAGED_SYSTEM);
        if (take(work, count * 512U)) return -1;
        if (sdfs_crc32(work, count * 512U) != crc) return fail(DAMAGED_SYSTEM);
        if (pass == WRITE && raw(STORAGE_DISK_WRITE, first, count, work)) return fail("The disk could not be written.");
        if (pass == COMPARE) {
            clear(work, count * 512U);
            if (raw(STORAGE_DISK_READ, first, count, work)) return fail("The disk could not be read.");
            if (sdfs_crc32(work, count * 512U) != crc) return fail("The disk does not hold what was written to it.");
        }
        done += count; progress(what, done, sys.used);
    }
    return 0;
}

/* --- the data volume: DATA.PAK holds its folders, files and attributes */

static unsigned long long data_start;
static int data_read(void* c, sdfs_u64 sector, sdfs_u32 count, void* out) {
    (void)c; return raw(STORAGE_DISK_READ, data_start + sector, count, out) ? SDFS_IO : SDFS_OK;
}
static int data_write(void* c, sdfs_u64 sector, sdfs_u32 count, const void* in) {
    (void)c; return raw(STORAGE_DISK_WRITE, data_start + sector, count, (void*)in) ? SDFS_IO : SDFS_OK;
}
/* Nothing counts before the boot sector is there, so the order on the disk does not matter until then. */
static int data_flush(void* c) { (void)c; return SDFS_OK; }
static void* data_alloc(void* c, sdfs_size size) { (void)c; return api->mem_alloc(size); }
static void data_free(void* c, void* p) { (void)c; api->mem_free(p); }

static char path[1024], name[256];
static int take_text(char* out, u32 size) {
    u32 n;
    if (take32(&n)) return -1;
    if (!n || n >= size) return fail(DAMAGED_DATA);
    if (take(out, n)) return -1;
    out[n] = 0; return 0;
}
static int take_piece(u32* size) {
    u32 crc;
    if (take32(size) || take32(&crc)) return -1;
    if (!*size || *size > CHUNK) return fail(DAMAGED_DATA);
    if (take(work, *size)) return -1;
    return sdfs_crc32(work, *size) == crc ? 0 : fail(DAMAGED_DATA);
}
static int one_piece(enum Pass pass, struct Sdfs* fs, sdfs_u64 at, u32 size) {
    sdfs_size count = 0;
    if (pass == WRITE && (sdfs_write(fs, path, at, work, size, &count) || count != size)) return fail("A file could not be written to the disk.");
    if (pass == COMPARE) {
        u32 crc = sdfs_crc32(work, size);
        clear(work, size);
        if (sdfs_read(fs, path, at, work, size, &count) || count != size) return fail("The disk could not be read.");
        if (sdfs_crc32(work, size) != crc) return fail("The disk does not hold what was written to it.");
    }
    return 0;
}
static int data_pass(enum Pass pass, struct Sdfs* fs, int journal, const char* what) {
    u32 records, kib, done = 0, held = 0;
    if (open_file(DATA_FILE, "SDOSDAT1") || take32(&records) || take32(&kib)) return -1;
    for (u32 i = 0; i < records; i++) {
        u8 kind; u32 size;
        if (take(&kind, 1) || take_text(path, sizeof(path))) return -1;
        if (kind == 1U) {
            if (pass == WRITE && sdfs_mkdir(fs, path)) return fail("A folder could not be made on the disk.");
        } else if (kind == 2U) {
            u32 pieces; sdfs_u64 at = 0;
            if (take32(&pieces)) return -1;
            if (pass == WRITE && sdfs_create(fs, path)) return fail("A file could not be made on the disk.");
            for (; pieces; pieces--, at += size) {
                if (take_piece(&size) || one_piece(pass, fs, at, size)) return -1;
                done += (size + 1023U) / 1024U; held += size;
                progress(what, done, kib);
            }
        } else if (kind == 3U) {
            if (take_text(name, sizeof(name)) || take32(&size)) return -1;
            if (size > CHUNK) return fail(DAMAGED_DATA);
            if (take(work, size)) return -1;
            if (pass == WRITE && sdfs_setattr(fs, path, name, work, size)) return fail("The rights of a file could not be written.");
        } else return fail(DAMAGED_DATA);
        if (pass == WRITE && journal && held > 4U * 1048576U) {
            held = 0;
            if (sdfs_hold(fs, 1)) return fail("The disk could not be written.");
        }
    }
    progress(what, 1, 1);
    return 0;
}
static int data_volume(u32 sectors, int journal, const u8 uuid[16]) {
    struct SdfsIo io = {.sector_count = sectors, .read = data_read, .write = data_write, .flush = data_flush, .alloc = data_alloc, .free = data_free};
    struct SdfsFormat format = {.features = journal ? SDFS_FEATURE_JOURNAL : 0, .label = "SDOS_DATA"};
    struct Sdfs* fs = 0;
    for (u32 i = 0; i < 16U; i++) format.uuid[i] = uuid[i];
    say("\n  Preparing the data volume...");
    if (sdfs_format(&io, &format) || sdfs_mount(&io, &fs)) return fail("The data volume could not be made.");
    if (journal) (void)sdfs_hold(fs, 1);        /* only for speed */
    int rc = data_pass(WRITE, fs, journal, "Copying the start folders");
    if (!rc && ((journal && sdfs_hold(fs, 0)) || sdfs_sync(fs))) rc = fail("The disk could not be written.");
    sdfs_unmount(fs);
    return rc;
}
static int data_check(u32 sectors) {
    struct SdfsIo io = {.sector_count = sectors, .flags = SDFS_IO_READ_ONLY, .read = data_read, .alloc = data_alloc, .free = data_free};
    struct Sdfs* fs = 0;
    if (sdfs_mount(&io, &fs)) return fail("The new data volume could not be read.");
    int rc = data_pass(COMPARE, fs, 0, "Checking the start folders");
    sdfs_unmount(fs); return rc;
}

/* --- everything in order */

static int boot_sector(u32 data, u32 sectors, const u8 signature[4]) {
    u8* m = sys.boot;
    clear(m + 440, 70);
    for (u32 i = 0; i < 4U; i++) m[440U + i] = signature[i];
    m[446] = 0x80; m[450] = 0x0c; put32(m + 454, sys.start); put32(m + 458, sys.sectors);
    m[466] = 0x7f; put32(m + 470, data); put32(m + 474, sectors);
    for (u32 i = 0; i < 2U; i++) { u8* e = m + 446U + i * 16U; e[1] = e[5] = 0xfe; e[2] = e[3] = e[6] = e[7] = 0xff; }
    m[510] = 0x55; m[511] = 0xaa;
    if (raw(STORAGE_DISK_WRITE, 0, 1, m)) return fail("The boot sector could not be written.");
    clear(work, 512);
    if (raw(STORAGE_DISK_READ, 0, 1, work)) return fail("The boot sector could not be read.");
    for (u32 i = 0; i < 512U; i++) if (work[i] != m[i]) return fail("The boot sector is not what was written.");
    return 0;
}
static int install(const struct StorageDiskInfo* info) {
    u8 random[20]; usize got = 0;
    /* An MBR counts sectors with 32 bits. A MiB at the end stays free: old partition tables have a copy there. */
    u32 all = info->sectors > 0xffffffffULL ? 0xffffffffU : (u32)info->sectors;
    u32 first = sys.start + sys.sectors, data = (all - MIB - first) / MIB * MIB;
    data_start = first;
    if (api->fs_read_area("/dev/urandom", 0, random, sizeof(random), &got) || got != sizeof(random)) return fail("No random numbers for the new disk.");
    random[0] |= 1U; random[16] |= 1U;
    int rc = raw(STORAGE_DISK_CLEAR, 0, 0, 0);
    if (rc) return fail(rc == STORAGE_MEDIA_READ_ONLY ? "The disk is read-only." : rc == STORAGE_UNSUPPORTED ?
                        "No access to the disk: is this an installer medium?" : "The disk is in use.");
    /* First of all the boot sector and the partition table: what is not finished must not start. */
    touched = 1;
    if (erase(0, MIB) || erase(all - MIB, MIB)) return -1;
    rc = raw(STORAGE_DISK_WRITE, 0, 0, 0);
    if (rc && rc != STORAGE_UNSUPPORTED) return fail("The disk could not be written.");
    int journal = !rc;                          /* a journal needs a disk that can say when it has written */
    if (system_pass(WRITE, "Copying SDOS") || data_volume(data, journal, random)) return -1;
    if (journal && raw(STORAGE_DISK_WRITE, 0, 0, 0)) return fail("The disk could not be written.");
    if (system_pass(COMPARE, "Checking SDOS") || data_check(data) || boot_sector(first, data, random + 16)) return -1;
    return journal && raw(STORAGE_DISK_WRITE, 0, 0, 0) ? fail("The boot sector could not be written.") : 0;
}

static struct StorageRequest disks[SHOWN];
static const char* why_not(const struct StorageDiskInfo* d) {
    if (d->flags & STORAGE_PROTECTED) return "the installer itself";
    if (d->flags & STORAGE_NO_MEDIA) return "empty";
    if (d->medium >= STORAGE_MEDIUM_CDROM && d->medium <= STORAGE_MEDIUM_BLURAY) return "CD or DVD";
    if (d->flags & STORAGE_READ_ONLY) return "read-only";
    if (!(d->flags & STORAGE_CAPACITY_KNOWN) || d->native_sector_bytes != 512U) return "not supported";
    if ((d->sectors >> 11) < sys.sectors / MIB + sys.data_mib + 2U) return "too small";
    return 0;
}
static u32 show_disks(void) {
    u32 count = 0;
    say("\nDisks in this computer:\n\n");
    for (; count < SHOWN; count++) {
        struct StorageRequest* r = &disks[count]; u32 parts = 0;
        *r = (struct StorageRequest){.size = sizeof(*r), .index = count};
        if (api->storage_control(STORAGE_DISKS, r, sizeof(*r))) break;
        const struct StorageDiskInfo* d = &r->info.disk; const char* no = why_not(d);
        say("  "); say_number(count + 1U); say(")  "); say_name(d->name, sizeof(d->name)); say(", "); say_size(d->sectors);
        if (no) { say("   - not possible: "); say(no); say("\n"); continue; }
        for (u32 i = 0; i < 256U; i++) {
            struct StorageRequest p = {.size = sizeof(p), .index = i};
            if (api->storage_control(STORAGE_PARTITIONS, &p, sizeof(p))) break;
            if (p.info.partition.disk_id == d->id) parts++;
        }
        say("\n      now: ");
        if (!parts) say("no partitions");
        else { say_number(parts); say(parts == 1U ? " partition" : " partitions"); }
        for (u32 i = 0; i < 64U; i++) {
            struct StorageRequest v = {.size = sizeof(v), .index = i};
            if (api->storage_control(STORAGE_VOLUMES, &v, sizeof(v))) break;
            if (v.info.volume.disk_id != d->id) continue;
            say(", "); say_name(v.info.volume.filesystem, sizeof(v.info.volume.filesystem));
            say(" \""); say_name(v.info.volume.label, 24); say("\"");
        }
        say("\n");
    }
    return count;
}

static void not_installed(const char* then) { say("\n\nNOT INSTALLED: "); say(trouble); say("\n"); say(then); say("\n"); }
void app_main(const struct KernelApi* table) {
    char line[16];
    api = table; work = api->mem_alloc(EXTENT);
    api->clear();
    say("SDOS INSTALLER\n==============\n\nThis puts SDOS on a disk of this computer and ERASES everything on it.\n");
    if (!work) { say("Not enough memory.\n"); return; }
    if (system_head()) { say("\n"); say(trouble); say("\nThis is not a usable installer medium.\n"); return; }
    for (;;) {
        u32 count = show_disks(), choice = 0;
        say("\nNumber of the disk for SDOS, R to look again, or Q to switch off: ");
        ask(line, sizeof(line));
        if (same(line, "q") || same(line, "Q")) { api->power_shutdown(); continue; }
        for (u32 i = 0; line[i]; i++) choice = line[i] >= '0' && line[i] <= '9' && choice < 100U ? choice * 10U + (u32)(line[i] - '0') : 1000U;
        if (!choice || choice > count) continue;
        const struct StorageDiskInfo info = disks[choice - 1U].info.disk;
        const char* no = why_not(&info);
        if (no) { say("SDOS cannot be installed there: "); say(no); say(".\n"); continue; }
        disk = info.id; generation = disks[choice - 1U].flags;
        say("\nEverything on disk "); say_number(choice); say(" ("); say_name(info.name, sizeof(info.name)); say(", "); say_size(info.sectors);
        say(") will be lost, other systems too.\nType ERASE in capital letters to go on, anything else to go back: ");
        ask(line, sizeof(line));
        if (!same(line, "ERASE")) { say("Nothing was changed.\n"); continue; }
        say("\n"); trouble = 0; touched = 0;
        if (system_pass(LOOK, "Checking this medium") || data_pass(LOOK, 0, 0, "Checking the start folders on it") || install(&info)) {
            not_installed(touched ? "The disk is erased and cannot start. You can try again." : "Nothing was changed on the disk.");
            continue;
        }
        say("\n\nSDOS is installed.\n\nTake the installer medium out and press Enter to restart: ");
        ask(line, sizeof(line));
        api->power_reboot();
        return;
    }
}
