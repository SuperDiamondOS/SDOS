/* partition_place.h on a disk in a file, see partition_place_test.py.
   place DISK FROM HAD FIRST SECTORS [CUT]: moves the partition; the power goes after CUT written requests.
   sdfs-make DISK FIRST SECTORS SEED COUNT JOURNAL: a volume with files. sdfs-check: are they all there? */
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include "types.h"
#include "partition_place.h"

static int disk; static long long cut = -1; static unsigned writes, tables, percent; static u32 low, high, old_low, old_high;
static int get(void* c, u32 at, u32 n, void* data) { (void)c; if (!n || n > PLACE_BATCH) abort(); return pread(disk, data, n * 512U, (off_t)at * 512) == (ssize_t)(n * 512U); }
static int put(void* c, u32 at, u32 n, const void* data) {
    (void)c; if (!n || n > PLACE_BATCH) abort();
    if (!((at >= low && at + n <= high) || (at >= old_low && at + n <= old_high))) { fprintf(stderr, "written outside: %u+%u\n", at, n); abort(); }
    if (cut >= 0 && writes == cut) _exit(77);
    writes++; return pwrite(disk, data, n * 512U, (off_t)at * 512) == (ssize_t)(n * 512U);
}
static unsigned settled, settled_at;      /* the first flush: what came before it is complete */
static int settle(void* c) { (void)c; if (!settled++) settled_at = writes; return 1; }
static void* get_memory(void* c, usize n) { (void)c; return malloc(n); }
static void free_memory(void* c, void* p) { (void)c; free(p); }
static int table(void* c, u32 first, u32 sectors) { (void)c; tables++; printf("table %u %u\n", first, sectors); fflush(stdout); return 1; }
static void tell(void* c, const char* what, u32 p) { (void)c; (void)what; if (p > 100) abort(); percent = p; }

static u32 base, length; static unsigned state;
static unsigned next(void) { state = state * 1103515245U + 12345U; return state >> 8; }
static int vread(void* c, sdfs_u64 at, sdfs_u32 n, void* out) { (void)c; return at + n <= length && pread(disk, out, n * 512U, (off_t)(base + at) * 512) == (ssize_t)(n * 512U) ? 0 : -1; }
static int vwrite(void* c, sdfs_u64 at, sdfs_u32 n, const void* in) { (void)c; return at + n <= length && pwrite(disk, in, n * 512U, (off_t)(base + at) * 512) == (ssize_t)(n * 512U) ? 0 : -1; }
static int vflush(void* c) { (void)c; return 0; }
static void* valloc_(void* c, sdfs_size n) { (void)c; return malloc(n); }
static void need(int ok, const char* what, int i) { if (!ok) { fprintf(stderr, "%s %d\n", what, i); exit(1); } }
static void volume(int make, int count, int journal) {
    struct SdfsIo io = {0, length, 0, vread, vwrite, vflush, valloc_, free_memory}; struct Sdfs* f; char path[64]; sdfs_size done; static unsigned char a[300000], b[300000];
    if (make) {
        struct SdfsFormat format = {journal ? SDFS_FEATURE_JOURNAL : 0, SDFS_COMPRESSION_RLE, 0, {1, 2, 3}, "TEST"};
        need(!sdfs_format(&io, &format), "format", 0);
    }
    int r = sdfs_mount(&io, &f); need(!r, "mount", r);
    for (int i = 0; i < count; i++) {
        unsigned size = next() % (i % 7 ? 9000 : sizeof(a)), folder = next() % 20, mixed = next() & 1;
        for (unsigned k = 0; k < size; k++) a[k] = mixed ? (unsigned char)next() : (unsigned char)i;
        snprintf(path, sizeof(path), "/d%u", folder); if (make) { r = sdfs_mkdir(f, path); need(!r || r == SDFS_EXISTS, "mkdir", r); }
        snprintf(path, sizeof(path), "/d%u/file number %d", folder, i);
        if (make) { need(!sdfs_create(f, path), "create", i); need(!sdfs_write(f, path, 0, a, size, &done) && done == size, "write", i); need(!sdfs_setattr(f, path, "mark", &i, 4), "attribute", i); }
        else {
            struct SdfsStat st; sdfs_u64 had; int mark;
            need(!sdfs_stat(f, path, &st) && st.size == size, "size", i); need(!sdfs_read(f, path, 0, b, size, &done) && done == size && !memcmp(a, b, size), "contents", i);
            need(!sdfs_getattr(f, path, "mark", &mark, 4, &had) && mark == i, "attribute", i);
        }
    }
    /* Holes everywhere: what was written first lies at the front otherwise. */
    if (make) for (int i = 0; i < count; i++) { snprintf(path, sizeof(path), "/x%d", i); need(!sdfs_create(f, path), "create", i); need(!sdfs_write(f, path, 0, b, 9000, &done), "write", i); if (i % 3) need(!sdfs_delete(f, path), "delete", i); }
    struct SdfsInfo info; sdfs_info(f, &info); printf("blocks %llu free %llu\n", info.total_blocks, info.free_blocks); sdfs_unmount(f);
}
int main(int argc, char** argv) {
    need(argc >= 6, "arguments", argc); disk = open(argv[2], O_RDWR); need(disk >= 0, "open", 0);
    if (!strcmp(argv[1], "place")) {
        u32 from = strtoul(argv[3], 0, 0), had = strtoul(argv[4], 0, 0), first = strtoul(argv[5], 0, 0), sectors = strtoul(argv[6], 0, 0);
        if (argc > 7) cut = atoll(argv[7]);
        low = first; high = first + sectors; old_low = from; old_high = from + had;
        struct PlaceIo io = {0, get, put, settle, get_memory, free_memory, table, tell};
        int rc = partition_place(&io, from, had, first, sectors); printf("result %d writes %u %u\n", rc, settled_at, writes);
        if (!rc) need(percent == 100, "progress", (int)percent);
        return rc ? 1 : 0;
    }
    base = strtoul(argv[3], 0, 0); length = strtoul(argv[4], 0, 0); state = strtoul(argv[5], 0, 0);
    volume(!strcmp(argv[1], "sdfs-make"), atoi(argv[6]), argc > 7 && atoi(argv[7])); return 0;
}
