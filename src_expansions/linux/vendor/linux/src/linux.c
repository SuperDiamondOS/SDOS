/* LINUX.BIN: runs unchanged x86_64 Linux programs on SDOS.

   No virtual machine: the program runs at full speed on the processor. Its SYSCALL
   instructions come back here (KernelApi.thread_set_syscall_handler) and are carried
   out by the same code that serves programs ported to SDOS (posix.c). This file adds
   what only a real Linux program needs: loading its ELF file and dynamic linker,
   the calls the C library of SDOS never makes, unix sockets, shared memory, and a
   folder that looks like the root of a Linux system. x11.h and wayland.h are the
   display servers such programs connect to; both draw into an SDOS window. */
#define SDOS_LINUX 1
#define _GNU_SOURCE
#include <stddef.h>
struct Open; struct Saved; struct kstat;
static struct World* W;                          /* what a program shares with those it starts */
static char lx_own[512];                         /* this program: starts others */
static void lx_path(char* path);
static int lx_native(const char* path), lx_ready(struct Open* o, int write);
static struct Saved* lx_keep(struct Saved* m);
static void lx_drop(struct Open* o), lx_stat(struct Open* o, struct kstat* k), lx_service(void);
static void lx_mode(struct kstat* k);
struct CpuFault; static void lx_fault(const struct CpuFault* f);
static int lx_call(long n, long a, long b, long c, long d, long e, long f, long* result);
#define LX_PATH(p) lx_path(p)
#define LX_NATIVE(p) lx_native(p)
#define LX_LOADER(p) (lx_native(p) ? (p) : lx_own)
#define LX_SHELL 0
#define LX_KEEP(m) lx_keep(m)
#define LX_READY(o, w) do { int lx = lx_ready(o, w); if (lx >= 0) return lx; } while (0)
#define LX_DROP(o) lx_drop(o)
#define LX_STAT(o, k) lx_stat(o, k)
#define LX_MODE(k) lx_mode(k)
#define LX_FAULT(f) lx_fault(f)
#define LX_GIVE(x) ((x)->world = W)
#define LX_SERVICE() lx_service()
#define LX_CALL { long lx; if (lx_call(n, a, b, c, d, e, f, &lx)) return lx; }
#define LX_STATIC
#include "posix.c"
#include <sys/un.h>
#include <sys/timerfd.h>

/* Nothing here may use errno, stdio or other thread-local data of the C library:
   the thread pointer belongs to the Linux program. */
enum { F_MEM = 100, F_TIMER };
#define FIXED_LOW 0x400000UL                     /* unused by SDOS: programs that cannot be moved */
#define FIXED_HIGH 0x7ff000UL
static char lx_root[256] = "/LINUX"; static size_t lx_root_size = 6;
static size_t lx_fixed;                          /* bytes in use from FIXED_LOW */
static int lx_trace;

static char* put_text(char* q, const char* s) { while (*s) *q++ = *s++; *q = 0; return q; }
static char* put_number(char* q, unsigned long v) { char t[24]; int n = 0; do t[n++] = (char)('0' + v % 10); while (v /= 10); while (n) *q++ = t[--n]; *q = 0; return q; }
static char* put_hex(char* q, unsigned long v) { char t[20]; int n = 0; do t[n++] = "0123456789abcdef"[v & 15]; while (v >>= 4); while (n) *q++ = t[--n]; *q = 0; return q; }
static void say(const char* a, const char* b, const char* c) { api->print("LINUX: "); api->print(a); api->print(b); api->print(c); api->print("\n"); }

static void lx_fault(const struct CpuFault* f) {
    if (!lx_trace) return;
    char t[300], *q = put_text(t, "LINUX: fault "); q = put_number(q, f->vector); q = put_text(q, " error "); q = put_hex(q, f->error); q = put_text(q, " at "); q = put_hex(q, f->ip); q = put_text(q, " address "); q = put_hex(q, f->address);
    q = put_text(q, " stack "); q = put_hex(q, f->sp); q = put_text(q, " thread "); q = put_hex(q, (unsigned long)self()); q = put_text(q, " code");
    if (f->ip > 4096 && !(f->vector == 14 && f->address == f->ip)) for (int i = -16; i < 16; i++) { q = put_text(q, i ? " " : " > "); q = put_hex(q, ((const unsigned char*)f->ip)[i]); }
    put_text(q, "\n"); api->print(t);
    const unsigned long* b = (const unsigned long*)f->regs[8];                 /* rbp: programs with frame pointers */
    for (int i = 0; i < 40 && (unsigned long)b >= f->sp && (unsigned long)b < f->sp + 0x40000 && !((unsigned long)b & 7); i++) { q = put_text(t, "LINUX: call 0x"); q = put_hex(q, b[1]); put_text(q, "\n"); api->print(t); if (b[0] <= (unsigned long)b) break; b = (const unsigned long*)b[0]; }
}

/* ---- permissions ----------------------------------------------------------- */
/* FAT has none. Programs look whether what they set is there (Chromium with its private
   folder), so it is remembered until the program ends, by the number of the file. */
static struct { ino_t file; mode_t mode; } modes[256]; static unsigned modes_next;
static void lx_mode(struct kstat* k) { for (int i = 0; i < 256; i++) if (modes[i].file == k->st_ino) { k->st_mode = (k->st_mode & S_IFMT) | modes[i].mode; return; } }
static void set_mode(ino_t file, mode_t mode) {
    lock(); int at = -1; for (int i = 0; i < 256; i++) if (modes[i].file == file) at = i;
    if (at < 0) at = (int)(modes_next++ & 255);
    modes[at].mode = mode & 07777; modes[at].file = file; unlock();
}

/* ---- the root folder ---------------------------------------------------- */
static int there(const char* p) { return api->fs_is_file(p) || api->fs_is_dir(p); }
static int lx_native(const char* p) { return !strncasecmp(p, "/SDOS/", 6); }
/* "/etc/fstab" is /LINUX/etc/fstab if that exists, else the file of SDOS with this
   name, else (a new file) again below /LINUX if its folder is there. */
static void lx_path(char* p) {
    char t[512]; if (!strncmp(p, "/dev/", 5) || lx_native(p) || !strcmp(p, "/etc/resolv.conf")) return;
    if (!strcmp(p, "/proc/self/exe")) { strcpy(p, self_path); return; }
    if (!strncmp(p, lx_root, lx_root_size) && (!p[lx_root_size] || p[lx_root_size] == '/')) return;
    if (strlen(p) + lx_root_size >= 500) return;
    strcpy(t, lx_root); if (p[1]) strcpy(t + lx_root_size, p);
    if (!there(t)) {
        if (there(p)) return;
        char* slash = strrchr(t, '/'); *slash = 0; int folder = api->fs_is_dir(t); *slash = '/'; if (!folder) return;
    }
    strcpy(p, t);
}
static const char* lx_outside(const char* p) { return !strncmp(p, lx_root, lx_root_size) && (!p[lx_root_size] || p[lx_root_size] == '/') ? p[lx_root_size] ? p + lx_root_size : "/" : p; }

/* ---- shared memory (memfd_create) and timers ------------------------------ */
struct Mem { int refs; char *raw, *base; size_t size, room; struct Shared *by, *raw_by; };     /* by: who may free it */
/* One table for a program and all that it starts: they live in the same address space, and
   a program stays until its children are gone. */
struct World {
    volatile int lock; int trace; char root[256];
    struct { char name[100]; struct Mem* m; struct Shared* by; } shm[64];       /* /dev/shm and XDG_RUNTIME_DIR */
    struct { char name[110]; struct Open* o; struct Shared* by; } names[64];    /* sockets that others connect to */
};
static void w_lock(void) { while (__sync_lock_test_and_set(&W->lock, 1)) api->yield(); }
static void w_unlock(void) { __sync_lock_release(&W->lock); }
struct Timer { unsigned long next, every; };
static struct { char* at; size_t size; struct Mem* m; } mapped[64];
static struct Mem* mem_of(const struct Open* o) { struct Mem* m; memcpy(&m, o->path, sizeof(m)); return m; }
static void mem_drop(struct Mem* m) { if (m && !__sync_sub_and_fetch(&m->refs, 1)) { if (m->raw_by == S) api->mem_free(m->raw); if (m->by == S) api->mem_free(m); } }      /* of another program: it goes with that */
static struct Open* mem_open(void) {
    struct Open* o = open_new(F_MEM, O_RDWR); struct Mem* m = api->mem_alloc(sizeof(*m)); if (!o || !m) { api->mem_free(o); api->mem_free(m); return 0; }
    memset(m, 0, sizeof(*m)); m->refs = 1; m->by = m->raw_by = S; memcpy(o->path, &m, sizeof(m)); return o;
}
static int mem_resize(struct Mem* m, size_t size) {
    if (size > m->room) {
        size_t room = (size + 4095) & ~4095UL; char* raw = api->mem_alloc(room + 4096); if (!raw) return -ENOMEM;
        for (int i = 0; i < 64; i++) if (mapped[i].m == m) { api->mem_free(raw); return -ENOMEM; }     /* it cannot move any more */
        char* base = (char*)(((uintptr_t)raw + 4095) & ~4095UL); memset(base, 0, room); if (m->base) memcpy(base, m->base, m->size);
        if (m->raw_by == S) api->mem_free(m->raw); m->raw_by = S; m->raw = raw; m->base = base; m->room = room;
    } else if (size < m->size) memset(m->base + size, 0, m->size - size);
    m->size = size; return 0;
}
static long mem_io(struct Mem* m, char* s, size_t n, off_t* at, int write) {
    if (write) { if ((size_t)*at + n > m->size) { int rc = mem_resize(m, (size_t)*at + n); if (rc) return rc; } memcpy(m->base + *at, s, n); }
    else { if ((size_t)*at >= m->size) return 0; if (n > m->size - (size_t)*at) n = m->size - (size_t)*at; memcpy(s, m->base + *at, n); }
    *at += (off_t)n; return (long)n;
}
static long mem_map(struct Mem* m, size_t size, off_t at) {
    if ((size_t)at >= m->room) return -EINVAL;
    lock(); for (int i = 0; i < 64; i++) if (!mapped[i].m) { mapped[i].at = m->base + at; mapped[i].size = size; mapped[i].m = m; (void)__sync_fetch_and_add(&m->refs, 1); unlock(); return (long)(m->base + at); }
    unlock(); return -ENOMEM;
}
static int mem_unmap(char* at) {
    for (int i = 0; i < 64; i++) if (mapped[i].m && mapped[i].at == at) { struct Mem* m = mapped[i].m; mapped[i].m = 0; mem_drop(m); return 1; }
    return 0;
}
/* Files in memory: /dev/shm (shm_open) and the folder XDG_RUNTIME_DIR, where programs
   make the memory they share with a display server; also files without a name. */
static int shm_folder(const char* p) { return p && (!strncmp(p, "/dev/shm/", 9) || !strncmp(p, "/run/user/0/", 12)) && strlen(p) < sizeof(W->shm[0].name); }
static int shm_find(const char* p) { for (int i = 0; i < 64; i++) if (W->shm[i].m && !strcmp(W->shm[i].name, p)) return i; return -1; }
static int shm_open_locked(const char* p, int flags, struct Open** out) {
    int i = shm_find(p); if (i < 0 && !(flags & O_CREAT)) return -ENOENT;
    if (i >= 0 && (flags & O_CREAT) && (flags & O_EXCL)) return -EEXIST;
    struct Open* o = mem_open(); if (!o) return -ENOMEM;
    if (i >= 0) { struct Mem* m = mem_of(o); mem_drop(m); m = W->shm[i].m; (void)__sync_fetch_and_add(&m->refs, 1); memcpy(o->path, &m, sizeof(m)); if (flags & O_TRUNC) (void)mem_resize(m, 0); }
    else { for (i = 0; i < 64 && W->shm[i].m; i++); if (i == 64) { open_drop(o); return -ENOSPC; } strcpy(W->shm[i].name, p); W->shm[i].by = S; W->shm[i].m = mem_of(o); (void)__sync_fetch_and_add(&W->shm[i].m->refs, 1); }
    o->flags = flags & (O_ACCMODE | O_NONBLOCK | O_APPEND); *out = o; return 0;
}
static int shm_open_name(const char* p, int flags, struct Open** out) { w_lock(); int rc = shm_open_locked(p, flags, out); w_unlock(); return rc; }
static int shm_unlink_name(const char* p) { w_lock(); int i = shm_find(p); if (i >= 0) { mem_drop(W->shm[i].m); W->shm[i].m = 0; } w_unlock(); return i < 0 ? -ENOENT : 0; }
/* What a program that ends has made goes with it. */
static void world_leave(void) { w_lock(); for (int i = 0; i < 64; i++) { if (W->shm[i].m && W->shm[i].by == S) W->shm[i].m = 0; if (W->names[i].by == S) W->names[i].o = 0; } w_unlock(); }
static struct Timer* timer_of(struct Open* o) { return (struct Timer*)(void*)o->path; }
static int timer_due(struct Open* o) { struct Timer* t = timer_of(o); return t->next && now_ms() >= t->next; }
/* Text files that Linux makes up (/proc). */
static struct Open* made_up(const char* p) {
    char text[1024], *q = text; if (strncmp(p, "/proc/", 6)) return 0;
    p += 6; struct SystemUsage u; memset(&u, 0, sizeof(u)); (void)api->system_usage(&u, sizeof(u));
    if (!strcmp(p, "meminfo")) { q = put_text(q, "MemTotal: "); q = put_number(q, u.heap_total / 1024); q = put_text(q, " kB\nMemFree: "); q = put_number(q, u.heap_free / 1024); q = put_text(q, " kB\nMemAvailable: "); q = put_number(q, u.heap_free / 1024); q = put_text(q, " kB\nBuffers: 0 kB\nCached: 0 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n"); }
    else if (!strcmp(p, "uptime")) { q = put_number(q, now_ms() / 1000); q = put_text(q, ".00 0.00\n"); }
    else if (!strcmp(p, "version")) q = put_text(q, "Linux version 6.1.0-sdos (SDOS)\n");
    else if (!strcmp(p, "cpuinfo")) q = put_text(q, "processor\t: 0\nvendor_id\t: SDOS\nmodel name\t: x86_64 processor\ncpu cores\t: 1\n\n");
    else if (!strcmp(p, "mounts") || !strcmp(p, "self/mounts")) q = put_text(q, "sdos / vfat rw 0 0\n");
    else if (!strcmp(p, "filesystems")) q = put_text(q, "nodev\tproc\nnodev\ttmpfs\n\tvfat\n");
    else if (!strcmp(p, "self/status") || !strcmp(p, "self/stat") || !strcmp(p, "self/statm")) {
        unsigned long used = 0, n = 1; const char* name = strrchr(self_path, '/'); name = name ? name + 1 : self_path; char own[16]; strncpy(own, name, 15); own[15] = 0;
        lock(); for (struct Region* r = S->regions.next; r; r = r->next) used += r->size; for (struct Thread* h = threads; h; h = h->next) n++; unlock();
        if (p[9] == 'u') {
            q = put_text(q, "Name:\t"); q = put_text(q, own); q = put_text(q, "\nUmask:\t0022\nState:\tR (running)\nTgid:\t"); q = put_number(q, (unsigned long)self_pid); q = put_text(q, "\nNgid:\t0\nPid:\t"); q = put_number(q, (unsigned long)self_pid);
            q = put_text(q, "\nPPid:\t1\nTracerPid:\t0\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nFDSize:\t256\nVmPeak:\t"); q = put_number(q, used / 1024); q = put_text(q, " kB\nVmSize:\t"); q = put_number(q, used / 1024); q = put_text(q, " kB\nVmHWM:\t"); q = put_number(q, used / 1024);
            q = put_text(q, " kB\nVmRSS:\t"); q = put_number(q, used / 1024); q = put_text(q, " kB\nVmSwap:\t0 kB\nThreads:\t"); q = put_number(q, n); q = put_text(q, "\nNoNewPrivs:\t0\nSeccomp:\t0\nCpus_allowed:\t1\nCpus_allowed_list:\t0\n");
        } else if (p[9]) { q = put_number(q, used / 4096); q = put_text(q, " "); q = put_number(q, used / 4096); q = put_text(q, " 0 0 0 0 0\n"); }
        else {
            q = put_number(q, (unsigned long)self_pid); q = put_text(q, " ("); q = put_text(q, own); q = put_text(q, ") R 1 "); q = put_number(q, (unsigned long)self_pid); q = put_text(q, " "); q = put_number(q, (unsigned long)self_pid); q = put_text(q, " 0 -1 0 0 0 0 0 ");
            q = put_number(q, now_ms() / 10); q = put_text(q, " 0 0 0 20 0 "); q = put_number(q, n); q = put_text(q, " 0 1 "); q = put_number(q, used); q = put_text(q, " "); q = put_number(q, used / 4096); q = put_text(q, " 18446744073709551615 0 0 "); q = put_number(q, (unsigned long)stack_top);
            for (int i = 0; i < 24; i++) q = put_text(q, " 0"); q = put_text(q, "\n");
        }
    }
    else return 0;
    struct Open* o = mem_open(); off_t at = 0; if (o) (void)mem_io(mem_of(o), text, (size_t)(q - text), &at, 1);
    return o;
}

static int lx_ready(struct Open* o, int write) { return o->type == F_MEM ? 1 : o->type == F_TIMER ? !write && timer_due(o) : -1; }
static void unix_gone(const struct Open* o);
static void lx_drop(struct Open* o) { if (o->type == F_MEM) mem_drop(mem_of(o)); if (o->type == F_SOCKET) unix_gone(o); }
static void lx_stat(struct Open* o, struct kstat* k) {
    if (o->type == F_MEM) { k->st_mode = S_IFREG | 0600; k->st_size = (off_t)mem_of(o)->size; k->st_blocks = (k->st_size + 511) / 512; k->st_ino = (ino_t)mem_of(o); }
}
static struct Saved* lx_keep(struct Saved* m) { return lx_fixed && m != (void*)-1 ? keep(m, (char*)FIXED_LOW, lx_fixed) : m; }

/* ---- unix sockets ---------------------------------------------------------- */
/* Descriptors on their way through a socket (SCM_RIGHTS). */
static struct { struct Pipe* p; struct Open* o; } passing[64];
static int pass(struct Pipe* p, struct Open* o) {
    lock(); for (int i = 0; i < 64; i++) if (!passing[i].p) { passing[i].p = p; passing[i].o = o; (void)__sync_fetch_and_add(&o->refs, 1); unlock(); return 0; }
    unlock(); return -ETOOMANYREFS;
}
static struct Open* passed(struct Pipe* p) {       /* in the order they were sent */
    struct Open* o = 0; lock();
    for (int i = 0; i < 64; i++) if (passing[i].p == p) { o = passing[i].o; for (int k = i; k < 63; k++) passing[k] = passing[k + 1]; passing[63].p = 0; break; }
    unlock(); return o;
}
static int is_unix(const struct Open* o) { return o->type == F_SOCKET && o->path[0] == 'U'; }
#include "display.h"

static long unix_name(struct Open* o, char* to, socklen_t* size) {
    struct sockaddr_un u; memset(&u, 0, sizeof(u)); u.sun_family = AF_UNIX; strncpy(u.sun_path, o->path + 1, sizeof(u.sun_path) - 1);
    socklen_t n = (socklen_t)(o->path[1] ? 3 + strlen(u.sun_path) : 2); if (!to || !size) return -EFAULT;
    memcpy(to, &u, *size < n ? *size : n); *size = n; return 0;
}
static size_t unix_text(const struct sockaddr_un* a, socklen_t size, char* name);
static int unix_join(struct Open* o, const char* name);
static int unix_connect(struct Open* o, const struct sockaddr_un* to, socklen_t size) {
    char name[sizeof(to->sun_path) + 1]; size_t n = size > 2 ? size - 2 : 0; if (n > sizeof(to->sun_path)) n = sizeof(to->sun_path);
    memcpy(name, to->sun_path, n); name[n] = 0; const char* p = name[0] ? name : name + 1; int kind = display_kind(p);
    if (o->net->state != S_NEW) return -EISCONN;
    if (!kind) { char text[120]; (void)unix_text(to, size, text); int rc = unix_join(o, text); return rc == 1 ? name[0] ? -ENOENT : -ECONNREFUSED : rc; }
    struct Open* c = socket_new(SOCK_STREAM, 0); if (!c) return -ENOMEM;
    c->path[0] = 'U'; int rc = socket_join(o, c); if (rc) { open_drop(c); return rc; }
    strncpy(o->path + 1, p, 200); if (!display_add(kind, c)) { open_drop(c); return -ECONNREFUSED; }
    return 0;
}
static long unix_send(struct Open* o, const struct msghdr* m, int flags) {
    struct Pipe* out = o->net->out; if (!out) return -EPIPE;
    for (struct cmsghdr* h = CMSG_FIRSTHDR(m); h; h = CMSG_NXTHDR((struct msghdr*)m, h)) if (h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS)
        for (size_t i = 0; i < (h->cmsg_len - CMSG_LEN(0)) / 4; i++) { struct Open* t = at_fd(((int*)CMSG_DATA(h))[i]); if (!t) return -EBADF; int rc = pass(out, t); if (rc) return rc; }
    long all = 0; int none = (flags & MSG_DONTWAIT) || (o->flags & O_NONBLOCK);
    for (size_t i = 0; i < (size_t)m->msg_iovlen; i++) { if (!m->msg_iov[i].iov_len) continue; long r = pipe_write(out, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len, none); if (r < 0) return all ? all : r; all += r; if ((size_t)r < m->msg_iov[i].iov_len) break; }
    return all;
}
static long unix_receive(struct Open* o, struct msghdr* m, int flags) {
    long all = 0; size_t room = m->msg_controllen; m->msg_flags = 0; m->msg_namelen = 0;
    for (size_t i = 0; i < (size_t)m->msg_iovlen; i++) {
        if (!m->msg_iov[i].iov_len) continue;
        long r = socket_read(o, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len, 0, all ? flags | MSG_DONTWAIT : flags);
        if (r < 0) { if (all) break; return r; }
        all += r; if ((size_t)r < m->msg_iov[i].iov_len) break;
    }
    size_t n = 0; struct cmsghdr* h = m->msg_control;
    if (h && o->pipe) while (room >= CMSG_SPACE((n + 1) * 4)) { struct Open* t = passed(o->pipe); if (!t) break; int fd = fd_new(t, 0, !!(flags & MSG_CMSG_CLOEXEC)); if (fd < 0) break; ((int*)CMSG_DATA(h))[n++] = fd; }
    if (n) { memset(h, 0, sizeof(*h)) /* glibc: 64 bits for the length */; h->cmsg_len = CMSG_LEN(n * 4); h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; m->msg_controllen = CMSG_SPACE(n * 4); } else m->msg_controllen = 0;
    return all;
}

/* Sockets that keep messages apart: each one stands in the pipe with its length and the number of
   descriptors that came with it. */
struct Message { unsigned size, fds; };
static volatile int message_lock;
static int is_message(const struct Open* o) { return o->type == F_SOCKET && o->net && o->net->state == S_PAIR && o->net->kind == SOCK_SEQPACKET; }
static long message_send(struct Open* o, const struct msghdr* m, int flags) {
    struct Pipe* p = o->net->out; if (!p) return -EPIPE; struct Message h = {0, 0}; int none = (flags & MSG_DONTWAIT) || (o->flags & O_NONBLOCK);
    for (size_t i = 0; i < (size_t)m->msg_iovlen; i++) h.size += (unsigned)m->msg_iov[i].iov_len;
    if (h.size > PIPE_LIMIT / 2) return -EMSGSIZE;
    for (;;) {
        while (__sync_lock_test_and_set(&message_lock, 1)) api->yield();
        pipe_lock(p); int gone = p->refs == p->writers, fits = p->home == S ? p->bytes + h.size + 65536 < PIPE_LIMIT : (size_t)p->spares * sizeof(p->first->data) > h.size + sizeof(h); if (!gone && !fits && !p->want) p->want = 1; pipe_unlock(p);
        if (!gone && fits) {
            int rc = 0;
            for (struct cmsghdr* c = CMSG_FIRSTHDR(m); c && !rc; c = CMSG_NXTHDR((struct msghdr*)m, c)) if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
                for (size_t i = 0; !rc && i < (c->cmsg_len - CMSG_LEN(0)) / 4; i++) { struct Open* t = at_fd(((int*)CMSG_DATA(c))[i]); if (!t) rc = -EBADF; else if (!(rc = pass(p, t))) h.fds++; }
            if (!rc) { pipe_lock(p); (void)pipe_put(p, (char*)&h, sizeof(h)); for (size_t i = 0; i < (size_t)m->msg_iovlen; i++) if (m->msg_iov[i].iov_len) (void)pipe_put(p, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len); pipe_unlock(p); stir(); }
            __sync_lock_release(&message_lock); return rc ? rc : (long)h.size;
        }
        __sync_lock_release(&message_lock); if (gone) return -EPIPE; if (none) return -EAGAIN; if (deliver()) return -EINTR; rest();
    }
}
/* n bytes after the first skip ones, which stay there */
static void pipe_look(const struct Pipe* p, size_t skip, char* to, size_t n) {
    for (const struct Chunk* c = p->first; c && n; c = c->next) { size_t have = c->used - c->read; if (skip >= have) { skip -= have; continue; } size_t part = have - skip; if (part > n) part = n; memcpy(to, c->data + c->read + skip, part); to += part; n -= part; skip = 0; }
}
static long message_receive(struct Open* o, struct msghdr* m, int flags) {
    struct Pipe* p = o->pipe; struct Message h; char rest_of[512]; size_t room = m->msg_controllen, all = 0, n = 0; struct cmsghdr* c = m->msg_control; m->msg_flags = 0; m->msg_namelen = 0; m->msg_controllen = 0;
    for (;;) {
        if ((flags & MSG_DONTWAIT) && !ready(o, 0)) return -EAGAIN;
        int rc = await(o, 0, o->net->receive_ms); if (rc) return rc;
        pipe_lock(p); if (p->bytes) break;
        pipe_unlock(p); if (!p->writers || (p->writer && !live(p->writer))) return 0;
    }
    pipe_look(p, 0, (char*)&h, sizeof(h)); size_t left = h.size, at = sizeof(h); if (!(flags & MSG_PEEK)) (void)pipe_take(p, (char*)&h, sizeof(h));
    for (size_t i = 0; i < (size_t)m->msg_iovlen && left; i++) {
        size_t part = m->msg_iov[i].iov_len; if (part > left) part = left; if (!part) continue;
        if (flags & MSG_PEEK) pipe_look(p, at, m->msg_iov[i].iov_base, part); else (void)pipe_take(p, m->msg_iov[i].iov_base, part);
        at += part; left -= part; all += part;
    }
    if (left) m->msg_flags |= MSG_TRUNC;
    if (!(flags & MSG_PEEK)) while (left) { size_t part = left > sizeof(rest_of) ? sizeof(rest_of) : left; (void)pipe_take(p, rest_of, part); left -= part; }
    pipe_unlock(p); stir(); if (flags & MSG_PEEK) return (long)all;
    for (unsigned i = 0; i < h.fds; i++) {
        struct Open* t = passed(p); if (!t) break;
        int fd = c && room >= CMSG_SPACE((n + 1) * 4) ? fd_new(t, 0, !!(flags & MSG_CMSG_CLOEXEC)) : (open_drop(t), -1); if (fd < 0) m->msg_flags |= MSG_CTRUNC; else ((int*)CMSG_DATA(c))[n++] = fd;
    }
    if (n) { memset(c, 0, sizeof(*c)); c->cmsg_len = CMSG_LEN(n * 4); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; m->msg_controllen = CMSG_SPACE(n * 4); }
    return (long)((flags & MSG_TRUNC) ? h.size : all);
}
/* Sockets of this program that others of it connect to by name. */
static size_t unix_text(const struct sockaddr_un* a, socklen_t size, char* name) {      /* an abstract name starts with '@' here */
    size_t n = size > 2 ? size - 2 : 0; if (n > sizeof(a->sun_path)) n = sizeof(a->sun_path);
    memcpy(name, a->sun_path, n); name[n] = 0; if (n && !name[0]) name[0] = '@'; return strlen(name);
}
static int unix_find(const char* name) { for (int i = 0; i < 64; i++) if (W->names[i].o && !strcmp(W->names[i].name, name)) return i; return -1; }
static int unix_bind(struct Open* o, const struct sockaddr_un* a, socklen_t size) {
    char name[120]; if (!unix_text(a, size, name)) return 0;
    w_lock(); int free = -1, rc = 0; if (unix_find(name) >= 0) rc = -EADDRINUSE; else { for (int i = 0; i < 64; i++) if (!W->names[i].o) { free = i; break; } if (free < 0) rc = -ENOBUFS; else { strcpy(W->names[free].name, name); W->names[free].by = S; W->names[free].o = o; strcpy(o->path + 1, name); } }
    w_unlock(); return rc;
}
static void unix_gone(const struct Open* o) { for (int i = 0; i < 64; i++) if (W->names[i].o == o) W->names[i].o = 0; }
static int unix_join(struct Open* o, const char* name) {        /* 1: nobody has this name */
    w_lock(); int i = unix_find(name); struct Open* to = i < 0 ? 0 : W->names[i].o; w_unlock(); if (!to) return 1;
    if (to->net->state != S_LISTEN || to->net->waiting >= 16) return -ECONNREFUSED;
    struct Open* c = socket_new(SOCK_STREAM, 0); if (!c) return -ENOMEM; c->path[0] = 'U'; int rc = socket_join(o, c); if (rc) { open_drop(c); return rc; }
    c->net->kind = o->net->kind = to->net->kind; w_lock(); to->net->queue[to->net->waiting++] = c; w_unlock(); stir(); return 0;
}

/* ---- calls ------------------------------------------------------------------ */
static long lx_futex(int* at, int op, int value, const struct timespec* t, int bits) {
    struct timespec left; int real = op & 256; op &= 127; (void)bits;
    if (op == 10) op = 1;
    if (op == 9) {
        op = 0;
        if (t) {
            struct timespec now; (void)clock_now(real ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now); long ns = (t->tv_sec - now.tv_sec) * 1000000000L + t->tv_nsec - now.tv_nsec;
            if (ns <= 0) return *(volatile int*)at != value ? -EAGAIN : -ETIMEDOUT;
            left = (struct timespec){ns / 1000000000L, ns % 1000000000L}; t = &left;
        }
    }
    return futex(at, op, value, t);
}
static long lx_statx(int dir, const char* name, int flags, struct statx* x) {
    struct kstat k; long rc = sys(SYS_newfstatat, dir, (long)name, (long)&k, flags & AT_EMPTY_PATH, 0, 0); if (rc) return rc;
    memset(x, 0, sizeof(*x)); x->stx_mask = 0x7ff; x->stx_blksize = (uint32_t)k.st_blksize; x->stx_nlink = (uint32_t)k.st_nlink; x->stx_mode = (uint16_t)k.st_mode; x->stx_ino = k.st_ino;
    x->stx_size = (uint64_t)k.st_size; x->stx_blocks = (uint64_t)k.st_blocks; x->stx_atime.tv_sec = k.st_atime_sec; x->stx_ctime.tv_sec = k.st_ctime_sec; x->stx_mtime.tv_sec = k.st_mtime_sec;
    x->stx_rdev_major = (uint32_t)(k.st_rdev >> 8 & 255); x->stx_rdev_minor = (uint32_t)(k.st_rdev & 255); x->stx_dev_minor = 1; return 0;
}
/* The data segment: 16 MiB in one piece. A C library that wants more goes on with mmap(). */
#define BRK_SIZE (16UL << 20)
static char *brk_low, *brk_at;
static long lx_brk(char* to) {
    lock(); if (!brk_low && (brk_low = map(BRK_SIZE, 1))) brk_at = brk_low;
    if (brk_low && to >= brk_low && to <= brk_low + BRK_SIZE) { if (to < brk_at) memset(to, 0, (size_t)(brk_at - to)); brk_at = to; }
    unlock(); return (long)brk_at;
}
static int lx_call(long n, long a, long b, long c, long d, long e, long f, long* r) {
    struct Open* o; (void)f;
    switch (n) {
    case SYS_arch_prctl:
        if (a == 0x1002) { *r = api->thread_set_tls((void*)b) ? -EPERM : 0; if (!*r) lx_tls = 1; return 1; }
        *r = -EINVAL; return 1;
    case SYS_sysinfo: { if (f == (long)modes) return 0; struct sysinfo i; *r = sys(SYS_sysinfo, (long)&i, 0, 0, 0, 0, (long)modes); if (!*r) memcpy((void*)a, &i, 112); return 1; }   /* ours has room for more behind it */
    case SYS_brk: *r = lx_brk((char*)a); return 1;
    case SYS_mprotect: *r = 0; return 1;           /* everything can be read, written and run */
    case SYS_mmap:
        if (!(d & MAP_ANONYMOUS) && (o = at_fd((int)e)) && o->type == F_MEM) { *r = mem_map(mem_of(o), (size_t)b, f); return 1; }
        if ((d & MAP_FIXED) && !(d & MAP_ANONYMOUS) && (o = at_fd((int)e))) { off_t at = f; memset((void*)a, 0, ((size_t)b + 4095) & ~4095UL); *r = do_read(o, (char*)a, (size_t)b, &at) < 0 ? -EIO : a; return 1; }
        return 0;
    case SYS_munmap: lock(); int was = mem_unmap((char*)a); unlock(); *r = 0; return was;
    case SYS_rt_sigprocmask: if (!current()) return 0;      /* signals run on the first thread: the masks of the others do not matter */
        if (c) memset((void*)c, 0, 8);
        *r = 0; return 1;
    case SYS_statfs: case SYS_fstatfs: { struct { long type, block, blocks, free, avail, files, left; int id[2]; long name, fragment, flags, spare[4]; }* s = (void*)b; memset(s, 0, sizeof(*s)); s->type = 0x4d44; s->block = s->fragment = 4096; s->blocks = 1 << 20; s->free = s->avail = 1 << 18; s->files = s->left = 1 << 20; s->name = 255; *r = 0; return 1; }
    case SYS_memfd_create: *r = fd_new(mem_open(), 0, b & 1); return 1;
    case SYS_ftruncate: if (!(o = at_fd((int)a)) || o->type != F_MEM) return 0; *r = b < 0 ? -EINVAL : mem_resize(mem_of(o), (size_t)b); return 1;
    case SYS_fallocate: if (!(o = at_fd((int)a))) { *r = -EBADF; return 1; }
        if (o->type == F_FILE && !b) { struct kstat k; *r = sys(SYS_fstat, a, (long)&k, 0, 0, 0, 0); if (!*r && k.st_size < c + d) *r = sys(SYS_ftruncate, a, c + d, 0, 0, 0, 0); return 1; }
        if (o->type != F_MEM) { *r = -EOPNOTSUPP; return 1; } *r = (size_t)(c + d) > mem_of(o)->size ? mem_resize(mem_of(o), (size_t)(c + d)) : 0; return 1;
    case SYS_read: case SYS_write: case SYS_pread64: case SYS_pwrite64: {
        if (!(o = at_fd((int)a))) return 0;
        if (o->type == F_MEM) { off_t at = d; *r = mem_io(mem_of(o), (char*)b, (size_t)c, n == SYS_read || n == SYS_write ? o->at : &at, n == SYS_write || n == SYS_pwrite64); return 1; }
        if (is_message(o) && (n == SYS_read || n == SYS_write)) { struct iovec v = {(void*)b, (size_t)c}; struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1}; *r = n == SYS_write ? message_send(o, &m, 0) : message_receive(o, &m, 0); return 1; }
        if (o->type != F_TIMER) return 0;
        if (n != SYS_read || c < 8) { *r = -EINVAL; return 1; }
        if ((*r = await(o, 0, -1))) return 1;
        struct Timer* t = timer_of(o); unsigned long count = 1, now = now_ms(); if (t->every) { count += (now - t->next) / t->every; t->next += count * t->every; } else t->next = 0;
        memcpy((void*)b, &count, 8); *r = 8; return 1; }
    case SYS_lseek: if (!(o = at_fd((int)a)) || o->type != F_MEM) return 0; { off_t to = b + (c == SEEK_CUR ? *o->at : c == SEEK_END ? (off_t)mem_of(o)->size : 0); *r = to < 0 ? -EINVAL : (*o->at = to); return 1; }
    case SYS_timerfd_create: if ((o = open_new(F_TIMER, O_RDWR | (b & TFD_NONBLOCK ? O_NONBLOCK : 0)))) { o->pos = a; } *r = fd_new(o, 0, !!(b & TFD_CLOEXEC)); return 1;
    case SYS_timerfd_settime: case SYS_timerfd_gettime: {
        if (!(o = at_fd((int)a)) || o->type != F_TIMER) { *r = -EINVAL; return 1; }
        struct Timer* t = timer_of(o); struct itimerspec* old = (void*)(n == SYS_timerfd_settime ? d : b); unsigned long now = now_ms();
        if (old) { unsigned long left = t->next > now ? t->next - now : 0; old->it_interval = (struct timespec){(time_t)(t->every / 1000), (long)(t->every % 1000) * 1000000}; old->it_value = (struct timespec){(time_t)(left / 1000), (long)(left % 1000) * 1000000}; }
        if (n == SYS_timerfd_settime) {
            const struct itimerspec* s = (void*)c; unsigned long ms = (unsigned long)s->it_value.tv_sec * 1000 + (unsigned long)(s->it_value.tv_nsec + 999999) / 1000000;
            t->every = (unsigned long)s->it_interval.tv_sec * 1000 + (unsigned long)(s->it_interval.tv_nsec + 999999) / 1000000;
            if (ms && (b & TFD_TIMER_ABSTIME)) { struct timespec v; (void)clock_now((int)o->pos, &v); unsigned long at = (unsigned long)v.tv_sec * 1000 + (unsigned long)v.tv_nsec / 1000000; ms = ms > at ? ms - at : 1; }
            t->next = ms ? now + ms : 0; stir();
        }
        *r = 0; return 1; }
    case SYS_open: case SYS_openat: { const char* p = (char*)(n == SYS_open ? a : b); int flags = (int)(n == SYS_open ? b : c);
        if ((flags & O_TMPFILE) == O_TMPFILE) { *r = fd_new(mem_open(), 0, !!(flags & O_CLOEXEC)); return 1; }
        if (shm_folder(p)) { int rc = shm_open_name(p, flags, &o); *r = rc ? rc : fd_new(o, 0, !!(flags & O_CLOEXEC)); return 1; }
        if (!p || strncmp(p, "/proc/", 6) || !(o = made_up(p))) return 0; *r = fd_new(o, 0, 0); return 1; }
    case SYS_unlink: case SYS_unlinkat: { const char* p = (char*)(n == SYS_unlink ? a : b); if (!shm_folder(p)) return 0; *r = shm_unlink_name(p); return 1; }
    case SYS_mkdir: case SYS_mkdirat: case SYS_chmod: case SYS_fchmodat: case SYS_fchmod: {
        int made = n == SYS_mkdir || n == SYS_mkdirat, at = n == SYS_mkdirat || n == SYS_fchmodat; const char* p = (char*)(at ? b : a); mode_t mode = (mode_t)(at ? c : b); struct kstat k;
        if (made && f == (long)modes) return 0;         /* the call in the next line, which comes through here too */
        if (made && (*r = sys(SYS_mkdirat, at ? a : AT_FDCWD, (long)p, mode, 0, 0, (long)modes))) return 1;
        *r = n == SYS_fchmod ? sys(SYS_fstat, a, (long)&k, 0, 0, 0, 0) : sys(SYS_newfstatat, at ? a : AT_FDCWD, (long)p, (long)&k, 0, 0, 0);
        if (!*r) set_mode(k.st_ino, made ? mode & ~umask_value : mode);
        return 1; }
    case SYS_accept: case SYS_accept4: if ((o = at_fd((int)a)) && !o->net) { (void)api->thread_wait(0, 0, 20); *r = -ENOTSOCK; return 1; } return 0;     /* Steam asks on and on */
    case SYS_statx: *r = lx_statx((int)a, (char*)b, (int)c, (void*)e); return 1;
    case SYS_readlinkat: if (a != AT_FDCWD && ((char*)b)[0] != '/') { char p[512]; int bad = absolute((int)a, (char*)b, p); *r = bad ? bad : sys(SYS_readlink, (long)p, c, d, 0, 0, 0); return 1; } *r = sys(SYS_readlink, b, c, d, 0, 0, 0); return 1;
    case SYS_readlink: if (strcmp((char*)a, "/proc/self/exe")) { struct kstat k; if (sys(SYS_lstat, a, (long)&k, 0, 0, 0, 0) != -ENOENT) return 0; char p[512], t[512]; if (absolute(AT_FDCWD, (char*)a, p) || api->fs_readlink(p, t, sizeof(t)) < 0) { *r = -ENOENT; return 1; } return 0; } { const char* p = lx_outside(self_path); size_t l = strlen(p); if (l > (size_t)c) l = (size_t)c; memcpy((void*)b, p, l); *r = (long)l; return 1; }
    case SYS_getcwd: { char p[512]; if (api->cwd_get(p, sizeof(p))) { *r = -ENOENT; return 1; } const char* q = lx_outside(p); if (strlen(q) + 1 > (size_t)b) { *r = -ERANGE; return 1; } strcpy((char*)a, q); *r = (long)strlen(q) + 1; return 1; }
    case SYS_uname: { struct utsname* u = (void*)a; memset(u, 0, sizeof(*u)); strcpy(u->sysname, "Linux"); strcpy(u->nodename, "sdos"); strcpy(u->release, "6.1.0-sdos"); strcpy(u->version, "SDOS"); strcpy(u->machine, "x86_64"); *r = 0; return 1; }
    case SYS_getrlimit: if (a != RLIMIT_STACK) return 0; ((struct rlimit*)b)->rlim_cur = ((struct rlimit*)b)->rlim_max = 1UL << 20; *r = 0; return 1;     /* the size of thread stacks */
    case SYS_futex: *r = lx_futex((int*)a, (int)b, (int)c, (void*)d, (int)f); return 1;
    case SYS_fcntl: if (b < 1031 || b > 1034) return 0; *r = at_fd((int)a) ? 0 : -EBADF; return 1;       /* seals, pipe size */
    case SYS_socket: if (a != AF_UNIX) return 0;
        if ((o = socket_new(SOCK_STREAM, b & SOCK_NONBLOCK ? O_NONBLOCK : 0))) { o->path[0] = 'U'; if ((b & 15) != SOCK_STREAM) o->net->kind = SOCK_SEQPACKET; }
        *r = fd_new(o, 0, !!(b & SOCK_CLOEXEC)); return 1;
    case SYS_socketpair: if ((b & 15) != SOCK_SEQPACKET && (b & 15) != SOCK_DGRAM) return 0;
        if (!(*r = sys(SYS_socketpair, a, (b & ~15L) | SOCK_STREAM, 0, d, 0, 0))) at_fd(((int*)d)[0])->net->kind = at_fd(((int*)d)[1])->net->kind = SOCK_SEQPACKET;
        return 1;
    case SYS_listen: if (!(o = at_fd((int)a)) || !is_unix(o)) return 0; if (o->net->state != S_NEW || !o->path[1]) { *r = -EINVAL; return 1; } o->net->state = S_LISTEN; *r = 0; return 1;
    case SYS_sendto: case SYS_recvfrom: { if (!(o = at_fd((int)a)) || !is_message(o)) return 0; struct iovec v = {(void*)b, (size_t)c}; struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1}; *r = n == SYS_sendto ? message_send(o, &m, (int)d) : message_receive(o, &m, (int)d); return 1; }
    case SYS_connect: case SYS_getpeername: case SYS_getsockname: case SYS_sendmsg: case SYS_recvmsg: case SYS_bind: case SYS_getsockopt:
        if (!(o = at_fd((int)a))) return 0;
        if ((n == SYS_sendmsg || n == SYS_recvmsg) && is_message(o)) { *r = n == SYS_sendmsg ? message_send(o, (void*)b, (int)c) : message_receive(o, (void*)b, (int)c); return 1; }
        if (n == SYS_getsockopt && b == SOL_SOCKET && c == SO_TYPE && o->net && o->net->kind == SOCK_SEQPACKET) { *(int*)d = SOCK_SEQPACKET; *(socklen_t*)e = 4; *r = 0; return 1; }
        if (n == SYS_sendmsg && o->net && o->net->state == S_PAIR) { *r = unix_send(o, (void*)b, (int)c); return 1; }
        if (n == SYS_recvmsg && o->net && o->net->state == S_PAIR) { *r = unix_receive(o, (void*)b, (int)c); return 1; }
        if (!is_unix(o)) return 0;
        if (n == SYS_getsockopt) { if (b != SOL_SOCKET || c != SO_PEERCRED) return 0; int* v = (void*)d; if (*(socklen_t*)e < 12) { *r = -EINVAL; return 1; } v[0] = self_pid; v[1] = v[2] = 0; *(socklen_t*)e = 12; *r = 0; return 1; }
        *r = n == SYS_connect ? unix_connect(o, (void*)b, (socklen_t)c) : n == SYS_bind ? unix_bind(o, (void*)b, (socklen_t)c) : unix_name(o, (char*)b, (socklen_t*)c); return 1;
    case SYS_fadvise64: case SYS_prctl: case SYS_getpriority: case SYS_setpriority: case SYS_sched_getscheduler: case SYS_sched_setscheduler: case SYS_mlockall: case SYS_syncfs: case SYS_setregid: case SYS_setreuid: case SYS_capset: *r = 0; return 1;
    case SYS_sched_getparam: *(int*)b = 0; *r = 0; return 1;
    /* Watching files: allowed, but nothing is ever reported. */
    case SYS_inotify_init: case SYS_inotify_init1: *r = sys(SYS_eventfd2, 0, n == SYS_inotify_init1 ? a : 0, 0, 0, 0, 0); return 1;
    case SYS_inotify_add_watch: { static int watch; struct kstat k; if (!at_fd((int)a)) { *r = -EBADF; return 1; } *r = sys(SYS_newfstatat, AT_FDCWD, b, (long)&k, 0, 0, 0); if (!*r) *r = __sync_add_and_fetch(&watch, 1); return 1; }
    case SYS_inotify_rm_watch: *r = at_fd((int)a) ? 0 : -EBADF; return 1;
    }
    return 0;
}

/* ---- from the SYSCALL instruction and back ------------------------------------ */
struct Regs { unsigned long r15, r14, r13, r12, rbp, rbx, rax, rdi, rsi, rdx, r10, r8, r9, flags, rip, rsp; };
void lx_entry(void), lx_go(struct Regs*) __attribute__((noreturn));
__asm__(".text\n.globl lx_entry,lx_go\n"
"lx_entry: push %rbx; push %rbp; push %r12; push %r13; push %r14; push %r15; mov %rsp,%rdi; mov %rsp,%rbx\n"
" sub $512,%rsp; fxsave (%rsp); call lx_syscall; fxrstor (%rsp); mov %rbx,%rsp; jmp 1f\n"
"lx_go: mov %rdi,%rsp\n"
"1: pop %r15; pop %r14; pop %r13; pop %r12; pop %rbp; pop %rbx; pop %rax; pop %rdi; pop %rsi; pop %rdx; pop %r10; pop %r8; pop %r9; popfq; pop %rcx; pop %rsp; jmp *%rcx\n");
static int lx_child(void* p) {
    struct Regs r = *(struct Regs*)p; api->mem_free(p); (void)api->thread_set_syscall_handler(lx_entry); r.rax = 0; lx_go(&r);
}
static long lx_clone(struct Regs* r) {
    unsigned long flags = r->rdi;
    if (!(flags & 0x10000)) { long pid = do_fork(); if (!pid && r->rsi) r->rsp = r->rsi; return pid; }
    struct Regs* copy = api->mem_alloc(sizeof(*copy)); if (!copy) return -EAGAIN;
    *copy = *r; copy->rsp = r->rsi; int* own = (void*)r->r10;
    int id = __clone(lx_child, (void*)r->rsi, (int)flags, copy, (flags & 0x100000) ? (int*)r->rdx : 0, (void*)r->r8, (flags & 0x200000) ? own : 0);
    if (id < 0) api->mem_free(copy); else if ((flags & 0x1000000) && own) *own = id;
    return id;
}
__attribute__((used)) void lx_syscall(struct Regs* r) {
    long n = (long)r->rax;
    if (n == SYS_clone) { if (S->stop) park(); r->rax = (unsigned long)lx_clone(r); }
    else r->rax = (unsigned long)__sdos_syscall(n, (long)r->rdi, (long)r->rsi, (long)r->rdx, (long)r->r10, (long)r->r8, (long)r->r9);
    long rc = (long)r->rax; int failed = rc < 0 && rc > -4096, often = n == SYS_clock_gettime || (n == SYS_accept && rc == -ENOTSOCK);
    if ((lx_trace == 2 && !often) || (lx_trace && rc == -ENOSYS) || (lx_trace == 3 && !often && ((failed && rc != -EAGAIN && rc != -ENOENT && rc != -ETIMEDOUT) || n == SYS_openat || (n == SYS_mmap && !r->rdi && (int)r->r8 >= 0 && !(r->r10 & MAP_ANONYMOUS)) || n == SYS_connect || n == SYS_clone || n == SYS_execve))) {
        char t[200], *q = put_text(t, "LX "); q = put_number(q, (unsigned long)n); q = put_text(q, "("); q = put_hex(q, r->rdi); q = put_text(q, ","); q = put_hex(q, r->rsi); q = put_text(q, ","); q = put_hex(q, r->rdx);
        q = put_text(q, ") = "); if ((long)r->rax < 0 && (long)r->rax > -4096) { q = put_text(q, "-"); q = put_number(q, -r->rax); } else q = put_hex(q, r->rax);
        if (n == SYS_openat && r->rsi) { q = put_text(q, " "); strncpy(q, (char*)r->rsi, 80); q[80] = 0; q += strlen(q); }
        put_text(q, "\n"); api->print(t);
    }
}
static void lx_service(void) { if (display_on && !S->fork && !current()) display_pump(); }

/* ---- loading ------------------------------------------------------------------- */
struct Image { char* bias; unsigned long entry, headers; int count; char loader[256]; };
static int read_part(const char* path, unsigned long at, char* to, size_t n) {
    while (n) { usize got = 0, part = n > FS_IO_MAX ? FS_IO_MAX : n; if (api->fs_read_area(path, at, to, part, &got) || !got) return -1; at += got; to += got; n -= got; }
    return 0;
}
static int* fixed_owner(void) { return (int*)FIXED_HIGH; }        /* magic, process */
static int load(const char* path, struct Image* m) {
    static char head[4096]; usize got = 0; const Elf64_Ehdr* h = (void*)head; memset(head, 0, sizeof(head));
    if (api->fs_read_area(path, 0, head, sizeof(head), &got) || got < sizeof(*h) || memcmp(head, "\177ELF", 4)) { say("not a Linux program: ", path, ""); return -1; }
    if (head[4] != 2 || h->e_machine != EM_X86_64) { say(path, " is for another processor; only x86_64 programs run here", ""); return -1; }
    if ((h->e_type != ET_DYN && h->e_type != ET_EXEC) || h->e_phentsize != sizeof(Elf64_Phdr) || h->e_phoff + h->e_phnum * sizeof(Elf64_Phdr) > got) { say("damaged program: ", path, ""); return -1; }
    const Elf64_Phdr* p = (void*)(head + h->e_phoff); unsigned long low = ~0UL, high = 0; m->loader[0] = 0; m->headers = 0; m->count = h->e_phnum;
    for (int i = 0; i < h->e_phnum; i++) {
        if (p[i].p_type == PT_INTERP && p[i].p_filesz < sizeof(m->loader) && read_part(path, p[i].p_offset, m->loader, p[i].p_filesz)) return -1;
        if (p[i].p_type != PT_LOAD) continue;
        if (p[i].p_vaddr < low) low = p[i].p_vaddr;
        if (p[i].p_vaddr + p[i].p_memsz > high) high = p[i].p_vaddr + p[i].p_memsz;
    }
    if (low >= high) { say("damaged program: ", path, ""); return -1; }
    low &= ~4095UL;
    if (h->e_type == ET_EXEC) {
        int* own = fixed_owner();
        if (low < FIXED_LOW || high > FIXED_HIGH) { say(path, " only runs at its own address, and SDOS needs the memory there", ""); return -1; }
        if (own[0] == 0x4c584658 && own[1] != api->proc_getpid() && running(own[1])) { say(path, " needs the memory of another running program", ""); return -1; }
        own[0] = 0x4c584658; own[1] = api->proc_getpid(); m->bias = 0; lx_fixed = ((high + 4095) & ~4095UL) - FIXED_LOW; memset((void*)FIXED_LOW, 0, lx_fixed);
    } else { char* base = map(high - low, 1); if (!base) { say("not enough memory for ", path, ""); return -1; } m->bias = base - low; }
    for (int i = 0; i < h->e_phnum; i++) if (p[i].p_type == PT_LOAD) {
        if (read_part(path, p[i].p_offset, m->bias + p[i].p_vaddr, p[i].p_filesz)) { say("cannot read ", path, ""); return -1; }
        if (h->e_phoff >= p[i].p_offset && h->e_phoff < p[i].p_offset + p[i].p_filesz) m->headers = (unsigned long)m->bias + p[i].p_vaddr + h->e_phoff - p[i].p_offset;
    }
    m->entry = (unsigned long)m->bias + h->e_entry; return 0;
}
static int split(char* text, char** v, int room) {
    int n = 0; char* w = text;
    while (n < room) {
        while (*text == ' ' || *text == '\t') text++;
        if (!*text) break;
        v[n++] = w; char quote = 0;
        for (; *text && (quote || (*text != ' ' && *text != '\t')); text++) {
            if (quote ? *text == quote : *text == '"' || *text == '\'') quote = quote ? 0 : *text;
            else *w++ = *text;
        }
        if (*text) text++;
        *w++ = 0;
    }
    return n;
}
/* The root folder: /LINUX, or LINUX on a mounted drive. */
static int set_root(const char* p) { size_t n = strlen(p); while (n > 1 && p[n - 1] == '/') n--; if (n < 2 || n >= 200 || p[0] != '/') return -1; memcpy(lx_root, p, n); lx_root[n] = 0; lx_root_size = n; return api->fs_is_dir(lx_root) ? 0 : -1; }
static void find_root(void) {
    if (api->fs_is_dir(lx_root)) return;
    for (usize i = 0; i < api->fs_get_mount_count(); i++) {
        struct FsMountInfo m; char t[256]; memset(&m, 0, sizeof(m)); if (api->fs_get_mount_info(i, &m) < 0 || strlen(m.mount_path) > 200) continue;
        strcpy(t, m.mount_path); if (t[strlen(t) - 1] == '/') t[strlen(t) - 1] = 0;
        strcat(t, "/LINUX"); if (api->fs_is_dir(t)) { strcpy(lx_root, t); lx_root_size = strlen(t); return; }
    }
}
static int find_program(const char* name, char* out) {
    static const char* const where[] = {"", "/usr/bin/", "/bin/", "/usr/local/bin/", "/usr/sbin/", "/sbin/", "/opt/"};
    for (unsigned i = strchr(name, '/') ? 0 : 1; i < sizeof(where) / sizeof(*where); i++) {
        char t[600]; strcpy(t, where[i]); if (strlen(name) > 400) return -1;
        strcat(t, name); if (!absolute(AT_FDCWD, t, out) && api->fs_is_file(out)) return 0;
        if (strchr(name, '/')) return -1;
    }
    return absolute(AT_FDCWD, name, out) || !api->fs_is_file(out) ? -1 : 0;
}
static void lx_begin(void* p) { struct Regs r; memset(&r, 0, sizeof(r)); r.rip = *(unsigned long*)p; r.rsp = ((unsigned long*)p)[1]; r.flags = 0x202; lx_go(&r); }
void app_main(const struct KernelApi* given) {
    static char line[PROC_ARGS_MAX]; static char* words[128];
    static char* env[] = {"HOME=/root", "USER=root", "LOGNAME=root", "TMPDIR=/tmp", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin", "TERM=dumb", "SHELL=/bin/sh", "LANG=C",
                          "DISPLAY=:0", "WAYLAND_DISPLAY=wayland-0", "XDG_RUNTIME_DIR=/run/user/0", "XDG_SESSION_TYPE=x11", "GLIBC_TUNABLES=glibc.malloc.arena_max=1:glibc.pthread.rseq=0", 0};
    api = given;
    struct Shared* s = api->mem_alloc(sizeof(*s)); char* stack = api->mem_alloc(STACK_SIZE); char* helper = api->mem_alloc(65536);
    if (!s || !stack || !helper) { api->print("Not enough memory.\n"); return; }
    memset(s, 0, sizeof(*s)); S = s; s->helper_stack = helper; s->next_pid = 100000 + api->proc_getpid() * 64;
    s->tty.c_iflag = ICRNL; s->tty.c_oflag = OPOST | ONLCR; s->tty.c_cflag = CS8 | CREAD | B38400; s->tty.c_lflag = ICANON | ECHO | ECHOE | ISIG | IEXTEN;
    s->tty.c_cc[VMIN] = 1; s->tty.c_cc[VERASE] = 8; s->tty.c_cc[VEOF] = 4; s->tty.c_cc[VINTR] = 3;
    self_pid = api->proc_getpid(); parent_pid = 1; int argc; char* const* argv = words; char* const* envp = env; char path[512];
    struct ProcessInfo* pi = api->mem_alloc(sizeof(*pi)); strcpy(lx_own, "/SDOS/TERM/TOOLS/LINUX.BIN");
    for (usize i = 0; pi && api->proc_list(i, pi) > 0; i++) if (pi->pid == self_pid && pi->path[0]) { strncpy(lx_own, pi->path, sizeof(lx_own) - 1); break; }
    api->mem_free(pi); find_root();
    strncpy(line, api->get_command_line(), sizeof(line) - 1);
    if (!strncmp(line, "@sdx:", 5)) {
        uintptr_t x = 0; for (char* q = line + 5; *q; q++) x = x << 4 | (uintptr_t)(*q <= '9' ? *q - '0' : *q - 'a' + 10);
        struct Exec* given_exec = (void*)x; if (given_exec->magic != EXEC_MAGIC) return;
        s->exec = given_exec; W = given_exec->world; lx_trace = W->trace; (void)set_root(W->root); self_pid = given_exec->pid; strcpy(path, given_exec->path); argv = given_exec->argv; envp = given_exec->envp; for (argc = 0; argv[argc]; argc++);
        for (int i = 0; i < FDS; i++) if (given_exec->fd[i].from) fds[i].open = &given_exec->fd[i].open;
    } else {
        argc = split(line, words, 126); words[argc] = 0; char** first = words;
        while (argc && first[0][0] == '-') {
            if (!strcmp(first[0], "-r") && argc > 1) { if (set_root(first[1])) { say("not a folder: ", first[1], ""); return; } first++; argc--; } else if (!strcmp(first[0], "-t")) lx_trace = 1; else if (!strcmp(first[0], "-T")) lx_trace = 2; else if (!strcmp(first[0], "-f")) lx_trace = 3; else { argc = 0; break; }
            first++; argc--;
        }
        if (!argc) {
            api->print("Runs programs made for Linux (x86_64).\n  LINUX PROGRAM [ARGUMENTS]     -t: show system calls that are missing, -T: all\n                                -r FOLDER: use it in place of LINUX\nPROGRAM is a path or a name in ");
            api->print(lx_root); api->print("/usr/bin. Libraries belong into the same tree\n("); api->print(lx_root); api->print("/lib64/ld-linux-x86-64.so.2 and so on). Windows: X11 and Wayland.\n"); return;
        }
        if (!(W = api->mem_alloc(sizeof(*W)))) { api->print("Not enough memory.\n"); return; }
        memset(W, 0, sizeof(*W)); W->trace = lx_trace; strcpy(W->root, lx_root); argv = first; if (find_program(argv[0], path)) { say("not found: ", argv[0], ""); return; }
        struct Open* t = open_new(F_TTY, O_RDWR); if (!t) return;
        t->refs = 3; for (int i = 0; i < 3; i++) fds[i].open = t;
    }
    if (!api->thread_set_syscall_handler || api->thread_set_tls(0) || api->thread_set_fault_handler(__sdos_fault) || api->thread_set_syscall_handler(lx_entry)) { api->print("LINUX needs a newer SDOS kernel.\n"); return; }
    strcpy(self_path, path); static const char* const folders[] = {"/tmp", "/root", "/run", "/var", "/etc", "/usr", "/usr/bin", "/usr/share", "/usr/share/X11", "/usr/share/X11/xkb"};
    if (api->fs_is_dir(lx_root)) for (unsigned i = 0; i < sizeof(folders) / sizeof(*folders); i++) { char t[300]; strcpy(t, lx_root); strcat(t, folders[i]); if (!api->fs_is_dir(t)) (void)api->fs_mkdir(t); }
    stack_top = (char*)(((uintptr_t)stack + STACK_SIZE) & ~15UL);
    struct Image program, loader; unsigned long start_at = 0; int bad = load(path, &program);
    if (!bad) {
        start_at = program.entry; memset(&loader, 0, sizeof(loader));
        if (program.loader[0]) {
            char p[512]; if (absolute(AT_FDCWD, program.loader, p) || !api->fs_is_file(p)) { say("this program needs the Linux file ", program.loader, " below the folder LINUX"); bad = 1; }
            else if (!(bad = load(p, &loader))) start_at = loader.entry;
        }
    }
    if (bad) { S->status = 126 << 8; if (s->exec) { s->exec->status = S->status; s->exec->done = 1; } }
    else {
        /* The stack a Linux kernel hands over: argc, argv, envp, auxv. */
        int nenv = 0; while (envp[nenv]) nenv++;
        static unsigned char seed[16]; usize got = 0; (void)api->fs_read_area("/dev/urandom", 0, seed, 16, &got); unsigned a, b, c, d; __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
        long* top = (long*)stack_top - ((argc + nenv + 48) & ~1); long* q = top;
        *q++ = argc; for (int i = 0; i < argc; i++) *q++ = (long)argv[i];
        *q++ = 0; for (int i = 0; i < nenv; i++) *q++ = (long)envp[i];
        *q++ = 0;
        const long aux[] = {AT_PHDR, (long)program.headers, AT_PHENT, sizeof(Elf64_Phdr), AT_PHNUM, program.count, AT_PAGESZ, 4096, AT_BASE, (long)loader.bias, AT_FLAGS, 0, AT_ENTRY, (long)program.entry,
                            AT_UID, 0, AT_EUID, 0, AT_GID, 0, AT_EGID, 0, AT_SECURE, 0, AT_RANDOM, (long)seed, AT_EXECFN, (long)lx_outside(path), AT_PLATFORM, (long)"x86_64", AT_HWCAP, (long)d, AT_CLKTCK, 100, AT_NULL, 0};
        memcpy(q, aux, sizeof(aux)); unsigned long go[2] = {start_at, (unsigned long)top};
        if (!__sdos_save(&s->leave)) lx_begin(go);
    }
    display_close(); world_leave(); if (fixed_owner()[0] == 0x4c584658 && fixed_owner()[1] == api->proc_getpid()) fixed_owner()[0] = 0;
    if (threads || S->saver) return;               /* they still stand on this memory; the system frees it */
    s = S; for (struct Region* r = s->regions.next; r;) { struct Region* next = r->next; api->mem_free(r); r = next; }
    (void)api->thread_set_syscall_handler(0); (void)api->thread_set_tls(0); (void)api->thread_set_fault_handler(0); api->mem_free(s->hot.data); api->mem_free(s->helper_stack); api->mem_free(stack); api->mem_free(s);
}
