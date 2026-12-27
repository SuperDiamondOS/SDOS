/* Host test of vendor/musl/build/sdos/filecache.h: threads work on files of their own and of all, on a slow pretend drive. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "user_api.h"
#include "fs_metadata.h"
enum { F_FREE, F_TTY, F_FILE, F_DIR };
struct Hot { int late; }; static struct { struct Hot hot; void* fork; } shared, *S = &shared;
struct Disk { char name[64]; char* d; size_t n; int there; }; static struct Disk disk[64]; static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER; static long calls, writes, wrong_append; static size_t room_left = 1UL << 40;
static void slow(size_t n) { calls++; usleep((useconds_t)(300 + n / 200)); }
static struct Disk* look(const char* p, int make) { struct Disk* f = 0; for (int i = 0; i < 64; i++) { if (disk[i].there && !strcasecmp(disk[i].name, p)) return &disk[i]; if (!disk[i].there && !f) f = &disk[i]; } if (!make) return 0; strcpy(f->name, p); f->d = 0; f->n = 0; f->there = 1; return f; }
#define G pthread_mutex_lock(&gate)
#define U pthread_mutex_unlock(&gate)
static int is_dir(const char* p) { return !strcmp(p, "/d"); }
static int is_file(const char* p) { G; slow(0); int r = look(p, 0) != 0; U; return r; }
static int get_size(const char* p, usize* n) { G; slow(0); struct Disk* f = look(p, 0); if (f) *n = f->n; U; return f ? 0 : -1; }
static long refusals; static int refuse(void) { static int n = -1; static unsigned r = 1; if (n < 0) n = getenv("REFUSE") ? atoi(getenv("REFUSE")) : 0; if (!n || rand_r(&r) % (unsigned)n) return 0; refusals++; return 1 + rand_r(&r) % 2; }
static int write_area(const char* p, usize at, const void* s, usize n) { G; writes++; slow(n); struct Disk* f = look(p, 0); int bad = !f || at + n > f->n || !n; int no = !bad && refuse(); if (!bad && !no) memcpy(f->d + at, s, n); U; if (bad) { printf("bad write_area %s %zu %zu\n", p, (size_t)at, (size_t)n); wrong_append++; } return bad || no ? -1 : 0; }
static int append(const char* p, const void* s, usize n) { G; writes++; slow(n); struct Disk* f = look(p, 0); int bad = !f || !n || n > room_left; int no = bad ? 0 : refuse(); if (!bad && no != 1) { f->d = realloc(f->d, f->n + n); memcpy(f->d + f->n, s, n); f->n += n; room_left -= n; } U; return bad || no ? -1 : 0; }
static int read_area(const char* p, usize at, void* s, usize n, usize* got) { if (n > FS_IO_MAX) return -1; G; slow(n); struct Disk* f = look(p, 0); int bad = !f || at >= f->n; if (!bad) { *got = n < f->n - at ? n : f->n - at; memcpy(s, f->d + at, *got); } U; return bad ? -1 : 0; }
static int control(u32 op, void* q, usize n) { (void)n; struct FsMetadataRequest* m = q; if (op != STORAGE_FS_METADATA_GET) return -1; G; slow(0); struct Disk* f = look(m->path, 0); memset(&m->info, 0, sizeof(m->info)); if (f) m->info.byte_size = (u32)f->n; U; return f ? 0 : -1; }
static void* get_mem(usize n) { return malloc(n); } static void* re_mem(void* p, usize n) { return realloc(p, n); } static void free_mem(void* p) { free(p); } static void yield_(void) { sched_yield(); }
static int nap_(const volatile void* a, u32 v, u32 ms) { (void)a; (void)v; usleep(ms * 1000); return 1; } static int usage(struct SystemUsage* u, usize n) { (void)n; u->heap_free = (usize)atoi(getenv("BLOCKS")) * 8 * 65536; return 0; }
static struct KernelApi k_; static const struct KernelApi* api = &k_;
static unsigned long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned long)t.tv_sec * 1000 + (unsigned long)t.tv_nsec / 1000000; }
static int clock_now(int id, struct timespec* t) { return clock_gettime(id, t); } static long stamp(const struct FsTimestamp* t) { (void)t; return 0; }
#include "filecache.h"
static volatile int stop; static int bad; static long ops;
static void fail(const char* what, const char* p, long a, long b) { printf("WRONG %s %s %ld %ld\n", what, p, a, b); __sync_fetch_and_add(&bad, 1); }
static void* saver(void* u) { (void)u; for (int i = 0; !stop; i++) { usleep(20000); c_sync_all(0); if (!(i % 25)) c_shrink(); } return 0; }
static void new_file(const char* p) { c_drop(p, 0); G; struct Disk* f = look(p, 0); if (!f) f = look(p, 1); f->n = 0; U; c_changed(p); }
static pthread_mutex_t all_ = PTHREAD_MUTEX_INITIALIZER; static char* shared_want;
static void* worker(void* q) {
    unsigned r = (unsigned)(size_t)q * 7919 + 1; char p[64], p2[64]; int id = (int)(size_t)q; size_t max = 700000, n = 0; char *want = calloc(1, max), *got = malloc(max); sprintf(p, "/d/file%d", id); sprintf(p2, "/d/new%d", id); new_file(p); unsigned long end = now_ms() + (unsigned long)atoi(getenv("MS"));
    while (now_ms() < end) {
        int what = rand_r(&r) % 1000; __sync_fetch_and_add(&ops, 1); off_t at = 0; long rc;
        if (what < 450) { size_t len = (size_t)(rand_r(&r) % (what < 20 ? 200000 : what < 200 ? 9000 : 12) + 1), a = what < 60 ? n : what < 90 ? n + (size_t)(rand_r(&r) % 90000) : n ? (size_t)rand_r(&r) % n : 0; if (a + len > max) continue; if (what >= 20 && what < 60) a = n; for (size_t i = 0; i < len; i++) got[i] = (char)rand_r(&r); at = (off_t)a; int app = a == n && what & 1; if (app) at = 5; rc = c_write(p, got, len, &at, app); if (rc != (long)len || at != (off_t)(a + len)) fail("write", p, rc, (long)len); memcpy(want + a, got, len); if (a + len > n) n = a + len; }
        else if (what < 960) { size_t a = (size_t)rand_r(&r) % (n + 10), len = (size_t)rand_r(&r) % (what < 500 ? 300000 : 5000) + 1; at = (off_t)a; rc = c_read(p, got, len < max ? len : max, &at); long w = a >= n ? 0 : n - a < len ? (long)(n - a) : (long)len; if (rc != w) fail("read length", p, rc, w); else if (memcmp(got, want + a, (size_t)w)) { long i = 0; while (got[i] == want[a + (size_t)i]) i++; fail("read", p, (long)a + i, (long)n); } }
        else if (what < 970) { long s = c_size(p); struct CInfo i; int t = c_stat(p, &i); if (s != (long)n || t != F_FILE || i.size != (off_t)n) fail("size", p, s, (long)n); }
        else if (what < 975) { c_sync(p); G; struct Disk* f = look(p, 0); if (!f || f->n != n || memcmp(f->d, want, n)) fail("drive after sync", p, f ? (long)f->n : -1, (long)n); U; }
        else if (what < 980) { c_drop(p, 1); c_drop(p2, 0); G; struct Disk *f = look(p, 0), *o = look(p2, 0); if (f->n != n || memcmp(f->d, want, n)) fail("drive at rename", p, (long)f->n, (long)n); if (o) o->there = 0; strcpy(f->name, p2); U; c_changed(p); c_changed(p2); struct CInfo i; if (c_stat(p, &i)) fail("still there", p, 0, 0); char t[64]; strcpy(t, p); strcpy(p, p2); strcpy(p2, t); }
        else if (what < 982) { new_file(p); memset(want, 0, n); n = 0; }
        else { size_t a = (size_t)id * 1000 + (size_t)rand_r(&r) % 900; char b[100]; memset(b, rand_r(&r), 100); at = (off_t)a; if (c_write("/d/all", b, 100, &at, 0) != 100) fail("write all", "", 0, 0); pthread_mutex_lock(&all_); memcpy(shared_want + a, b, 100); pthread_mutex_unlock(&all_); at = (off_t)a; if (c_read("/D/ALL", got, 100, &at) != 100 || memcmp(got, b, 100)) fail("read all", "", (long)a, 0); }
    }
    c_drop(p, 1); G; struct Disk* f = look(p, 0); if (!f || f->n != n || memcmp(f->d, want, n)) fail("drive at the end", p, f ? (long)f->n : -1, (long)n); U; free(want); free(got); return 0;
}
int main(void) {
    k_.fs_is_dir = is_dir; k_.fs_is_file = is_file; k_.fs_get_file_size = get_size; k_.fs_write_area = write_area; k_.fs_append_file = append; k_.fs_read_area = read_area; k_.storage_control = control; k_.mem_alloc = get_mem; k_.mem_realloc = re_mem; k_.mem_free = free_mem; k_.yield = yield_; k_.thread_wait = nap_; k_.system_usage = usage;
    c_start(); if (!K) return 2; new_file("/d/all"); shared_want = calloc(1, 20000); off_t at = 0; if (c_write("/d/all", shared_want, 20000, &at, 0) != 20000) return 3;
    /* a full drive: said, and the rest still works */
    pthread_t s, t[8]; pthread_create(&s, 0, saver, 0); for (size_t i = 0; i < 8; i++) pthread_create(&t[i], 0, worker, (void*)i); for (int i = 0; i < 8; i++) pthread_join(t[i], 0);
    c_sync_all(1); G; struct Disk* f = look("/d/all", 0); if (f->n != 20000 || memcmp(f->d, shared_want, 20000)) fail("shared file", "", (long)f->n, 0); U; if (K->dirty) fail("changes left", "", K->dirty, 0); if (S->hot.late) fail("late", "", S->hot.late, 0);
    int kept = 0, mark = 0; for (int h = 0; h < 128; h++) for (struct CFile* q = K->file[h]; q; q = q->next) { mark += q->dirty; if (q->users || q->writing) fail("still in use", q->path, q->users, q->writing); for (size_t i = 0; i < q->room; i++) kept += q->b[i] != 0; } if (kept != K->blocks || mark) fail("count", "", kept, K->blocks);
    long c0 = calls, w0 = writes; new_file("/d/full"); room_left = 5000; char big[9000] = {1}; at = 0; (void)c_write("/d/full", big, 4000, &at, 0); c_sync("/d/full"); if (S->hot.late) fail("late too early", "", 0, 0); (void)c_write("/d/full", big, 9000, &at, 0); c_sync("/d/full"); if (S->hot.late != -ENOSPC || c_size("/d/full") != 4000) fail("full drive", "", S->hot.late, c_size("/d/full"));
    stop = 1; pthread_join(s, 0); c_drop("", 0); if (K->blocks || K->files) fail("not empty", "", K->blocks, K->files); free(K);
    printf("%ld operations, %ld calls to the drive, %ld of them write, %ld refused; wrong %d, bad calls %ld\n", ops, c0, w0, refusals, bad, wrong_append); return bad || wrong_append || (getenv("REFUSE") && !refusals);
}