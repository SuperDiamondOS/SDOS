/* musl on SDOS: every system call of the C library arrives in __sdos_syscall()
   and is carried out with KernelApi. x86_64, ring 3.

   fork: SDOS programs share one address space, so a copy of a running program
   cannot exist beside it. fork() saves the program's memory, the child runs in
   place until it exits or starts another program, then the memory is put back
   and fork() returns in the parent. Children therefore run one after another,
   and pipes are buffers that grow instead of making the writer wait. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <ucontext.h>
#include <elf.h>
#include "user_api.h"
#include "fs_metadata.h"
#include "pty_api.h"
#include "env_api.h"
#include "kstat.h"
#include "transport.h"

#ifdef SDOS_LINUX
#define FDS 1024
#else
#define FDS 256
#endif
#define EXEC_FDS 256                 /* a program that is started gets the first of them: struct Exec never changes */
#define PIPE_LIMIT (64UL << 20)
#define STACK_SIZE (8UL << 20)
#define THREAD_STACK (2UL << 20)
#define EXEC_MAGIC 0x31584f5053534f44UL
#define BASH_PATH "/SDOS/TERM/TOOLS/BASH.BIN"

/* src_expansions/linux includes this file to run unchanged Linux programs, and
   defines these before; for programs built on this library they are nothing. */
#ifndef SDOS_LINUX
#define LX_PATH(p) (void)0
#define LX_FROM(p) (void)0                 /* the folder that a relative name starts from */
#define LX_DEVICE(p) ((void)(p), 1)                    /* the number of the volume it is on */
#define LX_APART(a, b) 0                  /* on different volumes */
#define LX_NATIVE(p) 1
#define LX_LOADER(p) (p)
#define LX_SHELL 1
#define LX_KEEP(m) (m)
#define LX_BACK(shared) 0UL            /* before what LX_KEEP kept is put back */
#define LX_DONE(shared, note) (void)(note)   /* and after it */
#define LX_LEAVE(status) (void)0
#define LX_READY(o, w)
#define LX_DROP(o)
#define LX_SHARE(p) (p)                /* memory that other programs may still use when this one is gone */
#define LX_HOMELESS(p) 0
#define LX_STAT(o, k)
#define LX_SERVICE()
#define LX_CALL
#define LX_OWN() (void)0               /* signals to this thread alone */
#define LX_SEAT(at) (void)0            /* where it sleeps, for who sends one */
#define LX_BORN(t) (void)0
#define LX_GOES(t) (void)0
#define LX_STATIC _Thread_local
#define LX_MODE(k) (void)0
#define LX_FAULT(f) (void)0
#define LX_GIVE(x) (void)0
#define LX_READ(o, s, n, at) (void)0
#define LX_WROTE(o, s, n, at) (void)0
#define LX_CUT(p, size) (void)0
#define LX_GONE(p) (void)0
#define LX_MOVED(from, to) (void)0
#endif
static const struct KernelApi* api;
/* Keeps .tdata in every program: posix64.ld takes the start and the alignment of
   the thread-local data from it. */
static _Thread_local long tls_anchor __attribute__((used, aligned(64))) = 1;
extern char __data_start[], __bss_end[], __tls_start[], __tls_data_end[], __tls_end[];

/* For native modules of ported programs. */
const struct KernelApi* __sdos_kernel(void) { return api; }

/* ---- state that fork() does not roll back ----------------------------- */
enum { F_FREE, F_TTY, F_FILE, F_DIR, F_PIPE, F_NULL, F_ZERO, F_RANDOM, F_SOCKET, F_EVENT, F_EPOLL };
enum { S_NEW, S_CONNECTING, S_LISTEN, S_NET, S_PAIR, S_DEAD };
struct Chunk { struct Chunk* next; size_t used, read; char data[16384 - 24]; };
/* Memory belongs to the program that allocates it, so only the one that made a
   pipe (home) adds chunks; others ask for them (want) and wait. */
struct Pipe {
    struct Pipe* next; struct Shared* home; volatile int lock, want; int refs, writers, spares;
    struct Open *reader, *writer; struct Chunk *first, *last, *spare; size_t bytes;
};
/* frozen: references of programs that stand still until a fork()ed child ends. */
struct Open { int type, refs, frozen, flags; off_t pos, *at; struct Pipe* pipe; char path[512]; struct Socket* net; };
/* TCP and UDP through KernelApi. Connections to 127.x.x.x stay inside this
   program and are, like socketpair(), two pipes (Open.pipe is the one read). */
struct Socket {
    int kind, state, error, ended, finished, waiting; u32 handle, receive_ms, send_ms; struct Pipe* out;
    struct sockaddr_in here, there, from; struct Open* queue[16];
    char* data; size_t at, have; int full;
};
struct Region { struct Region *next, *prev; char* base; size_t size; int depth, dead; };
struct Saved { struct Saved* next; char* at; size_t size; char data[]; };
struct Context { unsigned long rbx, rbp, r12, r13, r14, r15, rsp, rip; };
struct Fork { struct Fork* up; struct Context back; struct Saved* memory; int pid, shared; struct Child* child; char cwd[SDOS_CWD_MAX]; };
/* Handed to a program of this C library by address: both live in the same
   address space, and the parent stays until its children are gone. */
struct Exec {
    unsigned long magic; volatile int done; int status, pid; char **argv, **envp, path[512];
    struct { struct Open open, *from; } fd[EXEC_FDS];
    void* world;                                 /* of LINUX.BIN; last, so that older programs do not mind */
};
/* The file written last, kept in memory for a moment: SDOS can append to a file or
   write all of it, each time as one transaction on the disk. data holds the bytes
   from base on: only new ones at the end, or (base 0) everything. */
#define HOT_MAX (32UL << 20)
struct Hot { volatile int on, lock; int rewrite, late; char path[512]; char* data; size_t room; off_t base, disk, size; unsigned long since; };
/* A child: run is set while its program runs, depth tells whose child it is (-1: nobody waits). */
struct Child { struct Child* next; int pid, depth, status, real, signal, busy; struct Exec* run; };
struct Shared {
    struct Region regions; struct Fork* fork; int depth, next_pid, status;
    struct termios tty; unsigned char keys[256]; unsigned key_in, key_out;
    char line[1024]; unsigned line_length, line_read; int escape;
    struct Exec* exec; struct Context leave; char* helper_stack; volatile int lock;
    u32 last_ms; unsigned long wraps; long epoch;
    struct Child *children, *started; struct Pipe* pipes; unsigned ticks;
    struct Hot hot; volatile int saver; int guards;
    volatile unsigned stirred; volatile int listeners;      /* see doze() */
    void* volatile stop; volatile int parked, ending; char rest_stack[4096] __attribute__((aligned(16)));
};
static struct Shared* S;

/* ---- state every process has of its own (saved by fork) --------------- */
static struct { struct Open* open; int cloexec; } fds[FDS];
static struct { void (*handler)(int); unsigned long flags; void (*restorer)(void); unsigned long mask; } actions[65];
static unsigned long blocked, pending;
static char self_path[512]; static int self_pid, parent_pid; static unsigned umask_value = 022;

int __sdos_save(struct Context*) __attribute__((returns_twice));
void __sdos_resume(struct Context*, int) __attribute__((noreturn));
void __sdos_on_stack(void* top, void (*call)(void*), void* arg);
__asm__(".text\n.globl __sdos_save,__sdos_resume,__sdos_on_stack\n"
"__sdos_save: mov %rbx,(%rdi); mov %rbp,8(%rdi); mov %r12,16(%rdi); mov %r13,24(%rdi); mov %r14,32(%rdi); mov %r15,40(%rdi)\n"
" lea 8(%rsp),%rax; mov %rax,48(%rdi); mov (%rsp),%rax; mov %rax,56(%rdi); xor %eax,%eax; ret\n"
"__sdos_resume: mov %esi,%eax; mov (%rdi),%rbx; mov 8(%rdi),%rbp; mov 16(%rdi),%r12; mov 24(%rdi),%r13; mov 32(%rdi),%r14; mov 40(%rdi),%r15\n"
" mov 48(%rdi),%rsp; jmp *56(%rdi)\n"
"__sdos_on_stack: push %rbp; mov %rsp,%rbp; mov %rdi,%rsp; and $-16,%rsp; mov %rsi,%rax; mov %rdx,%rdi; call *%rax; leave; ret\n");

/* How many processors there are; the kernel lets threads use all of them. */
static int processors(void) {
    static int count; struct SystemUsage u; memset(&u, 0, sizeof(u));
    if (!count) count = api->system_usage && !api->system_usage(&u, sizeof(u)) && u.processors > 1 && u.processors < 64 ? (int)u.processors : 1;
    return count;
}
static long sys(long n, long a, long b, long c, long d, long e, long f);
static void leave(int status) __attribute__((noreturn));

/* ---- time ------------------------------------------------------------- */
static unsigned long now_ms(void) {
    u32 t = api->uptime_ms();
    if (t < S->last_ms && S->last_ms - t > 0x80000000U) S->wraps += 1UL << 32;
    S->last_ms = t; return S->wraps + t;
}
static long days(int y, int m, int d) {
    y -= m <= 2; long era = y / 400; int yoe = y - (int)era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static long stamp(const struct FsTimestamp* t) {
    return t->year ? days(t->year, t->month, t->day) * 86400 + t->hour * 3600 + t->minute * 60 + t->second : 0;
}
static int clock_now(int id, struct timespec* t) {
    unsigned long ms = now_ms(); if (!t) return 0;
    if (id == CLOCK_REALTIME || id == CLOCK_REALTIME_COARSE) {
        if (!S->epoch) {
            struct RtcDateTime r = {0}; if (api->rtc_get_time(&r)) return -EINVAL;
            S->epoch = (days(2000 + r.year, r.month, r.day) * 86400 + r.hour * 3600L + r.minute * 60 + r.second) * 1000 - (long)ms;
        }
        ms += (unsigned long)S->epoch;
    }
    t->tv_sec = (time_t)(ms / 1000); t->tv_nsec = (long)(ms % 1000) * 1000000; return 0;
}

/* ---- memory ----------------------------------------------------------- */
static void* map(size_t size, int clear) {
    size = (size + 4095) & ~4095UL; if (!size) return 0;
    char* raw = api->mem_alloc(size + 4096 + sizeof(struct Region)); if (!raw) return 0;
    struct Region* r = (void*)raw; char* base = (char*)(((uintptr_t)raw + sizeof(*r) + 4095) & ~4095UL);
    *r = (struct Region){S->regions.next, &S->regions, base, size, S->depth, 0};
    if (r->next) r->next->prev = r;
    S->regions.next = r; if (clear) memset(base, 0, size); return base;
}
static void region_free(struct Region* r) { r->prev->next = r->next; if (r->next) r->next->prev = r->prev; api->mem_free(r); }
static struct Region* region(void* p) { for (struct Region* r = S->regions.next; r; r = r->next) if (r->base == p && !r->dead) return r; return 0; }
static void unmap(void* p, size_t size) {
    struct Region* r = region(p); if (!r || size < r->size) return;
    if (r->depth < S->depth) r->dead = 1;      /* still the parent's memory */
    else region_free(r);
}

/* ---- pipes and open files --------------------------------------------- */
static void lock(void); static void unlock(void); static void rest(void); static int deliver(void); static struct Thread* current(void);
/* Most locks are free again after a turn or two. If not, their owner waits for something, perhaps the
   drive: dozens of threads that only keep asking would take the processor from those that work. */
static void lock_on(volatile int* l) { for (int n = 0; __sync_lock_test_and_set(l, 1); n++) if (n < 8) api->yield(); else (void)api->thread_wait(0, 0, 1); }
static void pipe_lock(struct Pipe* p) { lock_on(&p->lock); }
static void pipe_unlock(struct Pipe* p) { __sync_lock_release(&p->lock); }
static void stir(void); static void linger(unsigned* tries, unsigned long ms);
static int live(const struct Open* o) { return o && o->refs > o->frozen; }
static void chunks_free(struct Chunk* c) { while (c) { struct Chunk* n = c->next; api->mem_free(c); c = n; } }
static void pipe_drop(struct Pipe* p) {          /* with lock() */
    int mine = p->home == S;                     /* another program's: that one sees refs == 0 in service() */
    if (__sync_sub_and_fetch(&p->refs, 1) || (!mine && !LX_HOMELESS(p))) return;
    for (struct Pipe** q = &S->pipes; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; }
    chunks_free(p->first); chunks_free(p->spare); api->mem_free(p);
}
static int pipe_grow(struct Pipe* p) {
    struct Chunk* c = LX_SHARE(api->mem_alloc(sizeof(*c))); if (!c) return 0;
    c->used = c->read = 0; c->next = p->spare; p->spare = c; p->spares++; return 1;
}
/* What fits now: 0 when the writer has to wait. */
static long pipe_put(struct Pipe* p, const char* s, size_t n) {
    size_t done = 0; if (p->refs == p->writers) return -EPIPE;
    while (done < n) {
        struct Chunk* c = p->last;
        if (!c || c->used == sizeof(c->data)) {
            int mine = p->home == S;
            if (!p->spare && !(mine && p->bytes < PIPE_LIMIT && pipe_grow(p))) {
                if (!done && (mine ? !live(p->reader) : p->want == 2)) return -EPIPE;
                break;
            }
            c = p->spare; p->spare = c->next; p->spares--; c->next = 0;
            if (p->last) p->last->next = c; else p->first = c;
            p->last = c;
        }
        size_t part = sizeof(c->data) - c->used; if (part > n - done) part = n - done;
        memcpy(c->data + c->used, s + done, part); c->used += part; done += part; p->bytes += part;
    }
    return (long)done;
}
static long pipe_write(struct Pipe* p, const char* s, size_t n, int none) {
    size_t done = 0;
    for (;;) {
        pipe_lock(p); long r = pipe_put(p, s + done, n - done); if (r >= 0 && done + (size_t)r < n && !p->want) p->want = 1; pipe_unlock(p); if (r > 0) stir();
        if (r < 0) return done ? (long)done : r;
        if ((done += (size_t)r) == n) return (long)n;
        if (none) return done ? (long)done : -EAGAIN;
        if (deliver()) return done ? (long)done : -EINTR;
        rest();
    }
}
static size_t pipe_take(struct Pipe* p, char* s, size_t n) {       /* with pipe_lock() */
    size_t done = 0;
    while (done < n && p->first) {
        struct Chunk* c = p->first; size_t part = c->used - c->read; if (part > n - done) part = n - done;
        memcpy(s + done, c->data + c->read, part); c->read += part; done += part; p->bytes -= part;
        if (c->read < c->used) break;
        if (!c->next) { c->used = c->read = 0; break; }
        p->first = c->next;
        if (p->home == S && p->spares > 8) api->mem_free(c); else { c->used = c->read = 0; c->next = p->spare; p->spare = c; p->spares++; }
    }
    return done;
}
static long pipe_read(struct Pipe* p, char* s, size_t n) { pipe_lock(p); size_t done = pipe_take(p, s, n); pipe_unlock(p); if (done) stir(); return (long)done; }
static struct Pipe* pipe_new(void) {
    struct Pipe* p = LX_SHARE(api->mem_alloc(sizeof(*p))); if (!p) return 0;
    memset(p, 0, sizeof(*p)); p->refs = 2; p->writers = 1; p->home = S; lock(); p->next = S->pipes; S->pipes = p; unlock(); return p;
}
/* Nothing to wait for once every writer is closed or stands still (see do_fork). */
static int pipe_ready(struct Pipe* p, int write) {
    pipe_lock(p);
    int r = write ? p->home == S || p->spare || p->refs == p->writers || (p->last && p->last->used < sizeof(p->last->data))
                  : p->bytes || !p->writers || (p->writer && !live(p->writer));
    pipe_unlock(p); return r;
}
static struct Open* open_new(int type, int flags) {
    struct Open* o = LX_SHARE(api->mem_alloc(sizeof(*o))); if (!o) return 0;
    memset(o, 0, sizeof(*o)); o->type = type; o->flags = flags; o->refs = 1; o->at = &o->pos; return o;
}
static void socket_drop(struct Open* o);
/* What epoll_ctl() asked for. Kept in Open.path: programs of different builds pass each other struct Open. */
struct Watch { int fd; struct Open* open; struct epoll_event event; };
struct Watches { struct Shared* home; int count, room; struct Watch* list; };
static struct Watches* watches(struct Open* o) { struct Watches* w; memcpy(&w, o->path, sizeof(w)); return w; }
static void open_drop(struct Open* o) {
    if (__sync_sub_and_fetch(&o->refs, 1)) return;
    LX_DROP(o);
    if (o->type == F_EPOLL && watches(o)->home == S) { struct Watches* w = watches(o); api->mem_free(w->list); api->mem_free(w); }
    if (o->net) socket_drop(o);
    if (o->pipe) {
        lock(); pipe_lock(o->pipe); if (o->type == F_PIPE && (o->flags & O_ACCMODE) == O_WRONLY) o->pipe->writers--;
        if (o->pipe->writer == o) o->pipe->writer = 0; else if (o->pipe->reader == o) o->pipe->reader = 0;
        pipe_unlock(o->pipe); pipe_drop(o->pipe); unlock();
    }
    api->mem_free(o);
}
static struct Open* at_fd(int fd) { return fd >= 0 && fd < FDS ? fds[fd].open : 0; }
static int fd_new(struct Open* o, int from, int cloexec) {
    if (!o) return -ENOMEM;
    lock(); for (int i = from; i < FDS; i++) if (!fds[i].open) { fds[i].open = o; fds[i].cloexec = cloexec; unlock(); return i; }
    unlock(); open_drop(o); return -EMFILE;
}
static int fd_close(int fd) {
    struct Open* o = at_fd(fd); if (!o) return -EBADF;
    fds[fd].open = 0; open_drop(o); return 0;
}

/* ---- terminal --------------------------------------------------------- */
static void tty_write(const char* s, size_t n) {
    char out[256]; size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        /* The console has no escape sequences: leave them out. */
        if (S->escape == 1) { S->escape = c == '[' ? 2 : c == ']' ? 3 : 0; continue; }
        if (S->escape == 2) { if (c >= 0x40 && c <= 0x7e) S->escape = 0; continue; }
        if (S->escape == 3) { if (c == 7) S->escape = 0; else if (c == 27) S->escape = 1; continue; }
        if (c == 27) { S->escape = 1; continue; }
        if (!c || c == 7) continue;
        out[k++] = (char)c; if (k == sizeof(out) - 1) { out[k] = 0; api->print(out); k = 0; }
    }
    out[k] = 0; if (k) api->print(out);
}
static void key_put(int c) { if (S->key_in - S->key_out < 256) S->keys[S->key_in++ & 255] = (unsigned char)c; }
static int key_poll(void) {
    unsigned char c = (unsigned char)api->read_char_nonblock();
    if (c >= KEY_UP && c <= KEY_RIGHT) { key_put(27); key_put('['); key_put("ABDC"[c - 1]); }
    else if (c) key_put(c);
    return S->key_in != S->key_out;
}
static int deliver(void);
static long tty_read(char* s, size_t n, int nonblock) {
    unsigned tries = 0; if (!n) return 0;
    if (S->tty.c_lflag & ICANON) {
        while (!S->line_length) {
            unsigned k = 0;
            for (;;) {
                while (!key_poll()) { if (nonblock && !k) return -EAGAIN; if (deliver()) return -EINTR; linger(&tries, 10); }
                int c = S->keys[S->key_out++ & 255];
                if (c == '\r') c = '\n';
                if (c == 4) { if (!k) return 0; break; }
                if (c == 8 || c == 127) { if (k) { k--; if (S->tty.c_lflag & ECHO) api->print("\b \b"); } continue; }
                if (k < sizeof(S->line) - 1 || c == '\n') S->line[k++] = (char)c;
                if (S->tty.c_lflag & ECHO) api->put_char((char)c);
                if (c == '\n') break;
            }
            S->line_length = k; S->line_read = 0;
        }
        size_t part = S->line_length - S->line_read; if (part > n) part = n;
        memcpy(s, S->line + S->line_read, part); S->line_read += part;
        if (S->line_read == S->line_length) S->line_length = 0;
        return (long)part;
    }
    unsigned long start = now_ms(); int least = S->tty.c_cc[VMIN]; unsigned wait = S->tty.c_cc[VTIME] * 100U;
    while (!key_poll()) {
        if (nonblock) return -EAGAIN;
        if (!least && now_ms() - start >= wait) return 0;
        if (deliver()) return -EINTR;
        linger(&tries, 10);
    }
    size_t k = 0;
    while (k < n && key_poll()) { int c = S->keys[S->key_out++ & 255]; s[k++] = (char)(c == '\r' && (S->tty.c_iflag & ICRNL) ? '\n' : c); }
    return (long)k;
}

/* ---- paths ------------------------------------------------------------ */
static int absolute(int dir, const char* path, char* out) {
    char whole[1024]; size_t n = 0;
    if (!path || !*path) return -ENOENT;
    if (*path != '/') {
        if (dir == AT_FDCWD) { if (api->cwd_get(whole, 512)) return -ENOENT; }
        else { struct Open* o = at_fd(dir); if (!o) return -EBADF; if (o->type != F_DIR) return -ENOTDIR; strcpy(whole, o->path); }
        LX_FROM(whole); n = strlen(whole); whole[n++] = '/';
    }
    if (n + strlen(path) >= sizeof(whole)) return -ENAMETOOLONG;
    strcpy(whole + n, path);
    size_t k = 0;
    for (char* p = whole; *p;) {
        while (*p == '/') p++;
        char* e = p; while (*e && *e != '/') e++;
        size_t l = (size_t)(e - p);
        if (!l || (l == 1 && *p == '.')) { p = e; continue; }
        if (l == 2 && p[0] == '.' && p[1] == '.') { while (k && out[--k] != '/'); p = e; continue; }
        if (k + l + 2 >= 500) return -ENAMETOOLONG;
        out[k++] = '/'; memcpy(out + k, p, l); k += l; p = e;
    }
    if (!k) out[k++] = '/';
    out[k] = 0;
    if (LX_SHELL && (!strcmp(out, "/bin/sh") || !strcmp(out, "/bin/bash"))) strcpy(out, BASH_PATH);
    LX_PATH(out);
    return 0;
}
/* SDOS commands are found by their Unix-style name: "dir" is DIR.BIN. */
static void add_bin(char* path) {
    size_t n = strlen(path); const char* name = strrchr(path, '/');
    if (n > 490 || strncasecmp(path, "/SDOS/", 6) || !name || strchr(name, '.') || api->fs_is_file(path) || api->fs_is_dir(path)) return;
    strcpy(path + n, ".BIN"); if (!api->fs_is_file(path)) path[n] = 0;
}
static int device(const char* p) {
    return !strcmp(p, "/dev/null") ? F_NULL : !strcmp(p, "/dev/tty") || !strcmp(p, "/dev/console") ? F_TTY :
           !strcmp(p, "/dev/zero") ? F_ZERO : !strcmp(p, "/dev/urandom") || !strcmp(p, "/dev/random") ? F_RANDOM : 0;
}
static void stat_fill(struct kstat* k, int type, const char* path, off_t size) {
    memset(k, 0, sizeof(*k)); unsigned long h = 1469598103934665603UL; const char* whole = path;
    for (; *path; path++) h = (h ^ (unsigned char)(*path >= 'a' && *path <= 'z' ? *path - 32 : *path)) * 1099511628211UL;
    k->st_ino = h | 1; k->st_dev = LX_DEVICE(whole); k->st_nlink = 1; k->st_blksize = 4096; k->st_size = size; k->st_blocks = (size + 511) / 512;
    k->st_mode = type == F_DIR ? S_IFDIR | 0755 : type == F_FILE ? S_IFREG | 0755 : type == F_PIPE ? S_IFIFO | 0600 : type == F_SOCKET ? S_IFSOCK | 0600 : S_IFCHR | 0666;
    if (type == F_TTY || type == F_NULL) { k->st_rdev = (unsigned)type + 1024; k->st_ino = (unsigned)type; }
    k->st_uid = k->st_gid = 0; LX_MODE(k);
}
#include "filecache.h"
static int stat_path(char* path, struct kstat* k) {
    int d = device(path); if (d) { stat_fill(k, d, path, 0); return 0; }
    if (c_on()) {
        struct CInfo i; size_t n = strlen(path); int type = c_stat(path, &i); if (!type) { add_bin(path); if (path[n]) type = c_stat(path, &i); } if (!type) return -ENOENT;
        stat_fill(k, type, path, i.size); k->st_mtime_sec = k->st_ctime_sec = k->st_atime_sec = i.mtime; return 0;
    }
    add_bin(path);
    int dir = api->fs_is_dir(path); if (!dir && !api->fs_is_file(path)) return -ENOENT;
    usize size = 0; if (!dir) (void)api->fs_get_file_size(path, &size);
    stat_fill(k, dir ? F_DIR : F_FILE, path, (off_t)size);
    struct FsMetadataRequest m = {.size = sizeof(m)}; strcpy(m.path, path);
    if (!api->storage_control(STORAGE_FS_METADATA_GET, &m, sizeof(m)) && (m.info.valid & FS_META_MODIFIED))
        k->st_mtime_sec = k->st_ctime_sec = k->st_atime_sec = stamp(&m.info.modified);
    return 0;
}
static long do_open(int dir, const char* given, int flags) {
    char path[512]; int rc = absolute(dir, given, path); if (rc) return rc;
    if (!strncmp(path, "/dev/fd/", 8)) { int n = 0; for (char* p = path + 8; *p; p++) n = n * 10 + *p - '0'; return sys(SYS_dup, n, 0, 0, 0, 0, 0); }
    if (!strcmp(path, "/etc/resolv.conf") || !strcmp(path, "/etc/hosts")) {     /* made up from the system's settings */
        char text[128] = "127.0.0.1 localhost sdos\n";
        if (path[5] == 'r') {
            struct NetTransportRequest r = {.version = NET_TRANSPORT_VERSION}; if (!api->net_transport || api->net_transport(NET_DNS_GET, &r, sizeof(r))) return -ENOENT;
            char* q = text; memcpy(q, "nameserver ", 11); q += 11;
            for (int i = 0; i < 4; i++) { int v = r.address[i]; if (v > 99) *q++ = (char)('0' + v / 100); if (v > 9) *q++ = (char)('0' + v / 10 % 10); *q++ = (char)('0' + v % 10); *q++ = i < 3 ? '.' : '\n'; }
            *q = 0;
        }
        struct Open* o = open_new(F_PIPE, O_RDONLY); struct Pipe* p = pipe_new(); if (!o || !p) return -ENOMEM;
        o->pipe = p; (void)pipe_write(p, text, strlen(text), 1); p->refs = 1; p->writers = 0; return fd_new(o, 0, !!(flags & O_CLOEXEC));
    }
    int type = device(path), write = (flags & O_ACCMODE) != O_RDONLY;
    if (!type) {
        struct CInfo known; int cached = c_on(), is = cached ? c_stat(path, &known) : 0;
        if (cached ? is == F_DIR : api->fs_is_dir(path)) { if (write) return -EISDIR; type = F_DIR; }
        else {
            int there = cached ? is == F_FILE : api->fs_is_file(path); if (flags & O_DIRECTORY) return there ? -ENOTDIR : -ENOENT;
            if (there && (flags & O_CREAT) && (flags & O_EXCL)) return -EEXIST;
            if (!there && !(flags & O_CREAT)) return -ENOENT;
            if (!there || ((flags & O_TRUNC) && write)) {
                int bad = 0; c_hold(path, 0);
                /* Another thread may have made it since. */
                if (cached && !there && c_stat_by(path, &known, 1) == F_FILE) { there = 1; if (flags & O_EXCL) { c_release(path, 0); return -EEXIST; } }
                if (!there || ((flags & O_TRUNC) && write)) { c_drop(path, 0); bad = api->fs_write_file(path, "", 0); }
                c_release(path, 0); if (bad) { char* slash = strrchr(path, '/'); if (slash && slash != path) { *slash = 0; if (!api->fs_is_dir(path)) return -ENOENT; } return -EACCES; }
            } else if (cached) c_look(path, &known);
            type = F_FILE;
        }
    }
    struct Open* o = open_new(type, flags); if (!o) return -ENOMEM;
    strcpy(o->path, type == F_RANDOM ? "/dev/urandom" : path); return fd_new(o, 0, !!(flags & O_CLOEXEC));   /* the kernel knows only this name */
}
static int await(struct Open* o, int write, long ms);
static long socket_read(struct Open* o, char* s, size_t n, struct sockaddr_in* from, int flags);
static long socket_write(struct Open* o, const char* s, size_t n, const struct sockaddr_in* to, int flags);
static void hot_lock(void) { lock_on(&S->hot.lock); }
static void hot_unlock(void) { __sync_lock_release(&S->hot.lock); }
static int hot_is(const struct Open* o) { return S->hot.on && o->type == F_FILE && !strcmp(S->hot.path, o->path); }
static void hot_save(void) {                     /* with hot_lock() */
    struct Hot* h = &S->hot; if (!h->on) return;
    if (h->rewrite ? api->fs_write_file(h->path, h->data, (usize)h->size) : h->size > h->disk && api->fs_append_file(h->path, h->data + (h->disk - h->base), (usize)(h->size - h->disk)))
        h->late = h->rewrite ? -EIO : -ENOSPC;
    h->on = 0; if (h->room > 4UL << 20) { api->mem_free(h->data); h->data = 0; h->room = 0; }
}
static void flush(void) { c_sync_all(1); if (S->hot.on) { hot_lock(); hot_save(); hot_unlock(); } }
static int late(void) { int e = S->hot.late; S->hot.late = 0; return e; }
/* In programs with threads one of their own saves, so that no other waits for the disk. */
/* A stick can take a second for each small write. After a slow round the next one waits four times as
   long as that took (15 s at most), so that reading gets its turn; fsync() and the end do not wait. */
static void saver(void* unused) { (void)unused; unsigned long rest = 250; for (;;) { (void)api->thread_wait(0, 0, (unsigned)rest); unsigned long begin = now_ms(); if (!S->stop) c_sync_all(0);
    rest = (now_ms() - begin) * 4; if (rest < 250) rest = 250; if (rest > 15000) rest = 15000; if (S->hot.on && now_ms() - S->hot.since > (S->hot.rewrite ? 5000 : 1000)) flush(); } }
static void hot_tick(void) { if (!S->saver && S->hot.on && now_ms() - S->hot.since > (S->hot.rewrite ? 5000 : 1000)) flush(); }
static int hot_grow(size_t n) {
    struct Hot* h = &S->hot; if (n <= h->room) return 1;
    size_t room = h->room ? h->room : 65536; while (room < n) room *= 2;
    char* p = api->mem_realloc(h->data, room); if (!p) return 0;
    h->data = p; h->room = room; return 1;
}
static int hot_load(void) {
    struct Hot* h = &S->hot; if (!h->base) return 1;
    if (h->size > (off_t)HOT_MAX || !hot_grow((size_t)h->size)) return 0;
    memmove(h->data + h->base, h->data, (size_t)(h->size - h->base));
    for (off_t at = 0; at < h->base;) { usize got = 0, part = h->base - at > FS_IO_MAX ? FS_IO_MAX : (usize)(h->base - at); if (api->fs_read_area(h->path, (usize)at, h->data + at, part, &got) || !got) { memmove(h->data, h->data + h->base, (size_t)(h->size - h->base)); return 0; } at += (off_t)got; }
    h->base = 0; return 1;
}
/* 0: too large, write it directly. */
static long hot_write(struct Open* o, const char* s, size_t n, off_t* pos) {
    struct Hot* h = &S->hot; long done = 0; hot_lock();
    if (!hot_is(o)) {
        hot_save(); usize size = 0; if (api->fs_get_file_size(o->path, &size)) { hot_unlock(); return -EIO; }
        strcpy(h->path, o->path); h->base = h->disk = h->size = (off_t)size; h->rewrite = 0; h->since = now_ms(); h->on = 1;
    }
    if (o->flags & O_APPEND) *pos = h->size;
    off_t at = *pos, end = at + (off_t)n; long before = 0;
    if (at < h->disk && !h->rewrite && api->fs_write_area) {   /* inside the file: only that part, at once */
        size_t part = end > h->disk ? (size_t)(h->disk - at) : n;
        if (!api->fs_write_area(h->path, (usize)at, s, part)) {
            off_t skip = at < h->base ? h->base - at : 0;      /* what of it is in memory too */
            if (skip < (off_t)part) memcpy(h->data + (at + skip - h->base), s + skip, part - (size_t)skip);
            *pos += (off_t)part; if (part == n) { hot_unlock(); return (long)n; }
            before = (long)part; s += part; n -= part; at = *pos;
        }
    }
    if (n < 1UL << 20 && (at >= h->base || hot_load()) && end - h->base <= (off_t)HOT_MAX && hot_grow((size_t)(end - h->base))) {
        if (at > h->size) memset(h->data + (h->size - h->base), 0, (size_t)(at - h->size));
        memcpy(h->data + (at - h->base), s, n); if (at < h->disk) h->rewrite = 1;
        if (end > h->size) h->size = end;
        *pos = end; done = before + (long)n;
        if (!h->rewrite && h->size - h->disk >= 1L << 20) hot_save();
    } else { hot_save(); done = before; }
    hot_unlock(); return done;
}
/* -1: read it from the disk. */
static long hot_read(struct Open* o, char* s, size_t n, off_t* pos) {
    struct Hot* h = &S->hot; long done = -1; hot_lock();
    if (hot_is(o)) {
        if (*pos >= h->size) done = 0;
        else if (*pos >= h->base) { done = h->size - *pos < (off_t)n ? h->size - *pos : (long)n; memcpy(s, h->data + (*pos - h->base), (size_t)done); *pos += done; }
        else if (*pos + (off_t)n > h->disk) hot_save();
    }
    hot_unlock(); return done;
}
static long file_size(struct Open* o) { usize n = 0; if (c_on() && o->type == F_FILE) return c_size(o->path); if (hot_is(o)) flush(); return api->fs_get_file_size(o->path, &n) ? -EIO : (long)n; }
/* eventfd(): the count is in Open.pos, path[0] is set for EFD_SEMAPHORE. */
static long event_read(struct Open* o, char* s, size_t n) {
    if (n < 8) return -EINVAL;
    for (;;) {
        off_t had = o->pos, take = o->path[0] ? 1 : had;
        if (had) { if (!__sync_bool_compare_and_swap(&o->pos, had, had - take)) continue; memcpy(s, &take, 8); return 8; }
        int rc = await(o, 0, -1); if (rc) return rc;
    }
}
static long event_write(struct Open* o, const char* s, size_t n) {
    off_t add; if (n < 8) return -EINVAL;
    memcpy(&add, s, 8); if (add < 0) return -EINVAL;
    (void)__sync_fetch_and_add(&o->pos, add); stir(); return 8;
}
static long read_it(struct Open* o, char* s, size_t n, off_t* pos) {
    if (o->type == F_EVENT) return event_read(o, s, n);
    if (o->type == F_EPOLL) return -EINVAL;
    if (o->type == F_DIR) return -EISDIR;
    if (o->type == F_TTY) return tty_read(s, n, o->flags & O_NONBLOCK);
    if (o->type == F_SOCKET) return socket_read(o, s, n, 0, 0);
    if (o->type == F_PIPE) { int rc = await(o, 0, -1); return rc ? rc : pipe_read(o->pipe, s, n); }
    if (o->type == F_NULL) return 0;
    if (o->type == F_ZERO) { memset(s, 0, n); return (long)n; }
    if (c_on() && o->type == F_FILE) { long r = c_read(o->path, s, n, pos); if (r != -1) return r; }
    else if (hot_is(o)) { long r = hot_read(o, s, n, pos); if (r >= 0) return r; }
    size_t done = 0;
    while (done < n) {
        usize got = 0, part = n - done > FS_IO_MAX ? FS_IO_MAX : n - done;
        if (api->fs_read_area(o->path, (usize)*pos, s + done, part, &got)) {
            long size = o->type == F_FILE ? file_size(o) : 0;
            if (done || (size >= 0 && *pos >= size)) break;
            return -EIO;
        }
        if (o->type == F_FILE) *pos += (off_t)got;
        done += got; if (got < part) break;
    }
    return (long)done;
}
static long do_read(struct Open* o, char* s, size_t n, off_t* pos) { long r = read_it(o, s, n, pos); if (r > 0 && o->type == F_FILE) LX_READ(o, s, r, *pos - r); return r; }
static long write_it(struct Open* o, const char* s, size_t n, off_t* pos) {
    if ((o->flags & O_ACCMODE) == O_RDONLY) return -EBADF;
    if (o->type == F_EVENT) return event_write(o, s, n);
    if (o->type == F_TTY) { tty_write(s, n); return (long)n; }
    if (o->type == F_SOCKET) return socket_write(o, s, n, 0, 0);
    if (o->type == F_PIPE) return pipe_write(o->pipe, s, n, o->flags & O_NONBLOCK);
    if (o->type != F_FILE) return (long)n;
    if (!n) return 0;
    long hot = late(); if (!hot && c_on()) return c_write(o->path, s, n, pos, o->flags & O_APPEND); if (!hot) hot = hot_write(o, s, n, pos); if (hot) return hot;
    long size = file_size(o); if (size < 0) return size;
    if (o->flags & O_APPEND) *pos = size;
    if (*pos == size) { if (api->fs_append_file(o->path, s, n)) return -ENOSPC; }
    else {      /* SDOS writes whole files or appends: anything else rewrites the file */
        size_t end = (size_t)*pos + n, all = end > (size_t)size ? end : (size_t)size; char* b = api->mem_alloc(all + 1); usize got = 0;
        if (!b) return -ENOMEM;
        memset(b, 0, all); int bad = size && api->fs_read_file(o->path, b, (usize)size + 1, &got);
        if (!bad) { memcpy(b + *pos, s, n); bad = api->fs_write_file(o->path, b, all); }
        api->mem_free(b); if (bad) return -EIO;
    }
    *pos += (off_t)n; return (long)n;
}
static long do_write(struct Open* o, const char* s, size_t n, off_t* pos) { long r = write_it(o, s, n, pos); if (r > 0 && o->type == F_FILE) LX_WROTE(o, s, r, *pos - r); return r; }
static long truncate_held(const char* path, long size) {
    usize old = 0, got = 0; c_drop(path, 1); if (api->fs_get_file_size(path, &old)) return -ENOENT;
    if ((usize)size == old) return 0;
    if ((usize)size > old) {      /* only the new part: a download makes room for its files in many steps */
        usize part = (usize)size - old < 8UL << 20 ? (usize)size - old : 8UL << 20; char* zero = api->mem_alloc(part); if (!zero) return -ENOMEM; memset(zero, 0, part); int bad = 0;
        while (!bad && old < (usize)size) { usize n = (usize)size - old < part ? (usize)size - old : part; bad = api->fs_append_file(path, zero, n); old += n; }
        api->mem_free(zero); return bad ? -ENOSPC : 0;
    }
    char* b = api->mem_alloc((usize)size + 1); if (!b) return -ENOMEM; memset(b, 0, (size_t)size + 1);
    int bad = size && old && api->fs_read_area(path, 0, b, old < (usize)size ? old : (usize)size, &got);
    if (!bad) bad = api->fs_write_file(path, b, (usize)size);
    api->mem_free(b); return bad ? -EIO : 0;
}
static long truncate_path(const char* path, long size) { if (size < 0) return -EINVAL; c_hold(path, 0); long rc = truncate_held(path, size); c_release(path, 0); if (!rc) LX_CUT(path, size); return rc; }
static long list(struct Open* o, char* out, size_t room) {
    size_t used = 0;
    for (;;) {
        struct FsDirEntry e; memset(&e, 0, sizeof(e));
        if (*o->at < 2) { strcpy(e.name, *o->at ? ".." : "."); e.is_directory = 1; }
        else if (!api->fs_list_dir(o->path, (usize)*o->at - 2, &e)) break;
        size_t n = strlen(e.name), size = (offsetof(struct dirent, d_name) + n + 8) & ~7UL;
        if (used + size > room) return used ? (long)used : -EINVAL;
        struct dirent* d = (void*)(out + used); d->d_ino = (ino_t)*o->at + 1; d->d_off = ++*o->at; d->d_reclen = (unsigned short)size;
        d->d_type = e.is_directory ? DT_DIR : DT_REG; memcpy(d->d_name, e.name, n + 1); used += size;
    }
    return (long)used;
}

/* ---- signals ---------------------------------------------------------- */
static int deliver(void) {
    int ran = 0;
    for (int s = 1; s < 65; s++) {
        unsigned long bit = 1UL << (s - 1);
        if (!(pending & bit) || (blocked & bit)) continue;
        pending &= ~bit; void (*h)(int) = actions[s].handler;
        if (h == SIG_IGN || (h == SIG_DFL && (s == SIGCHLD || s == SIGCONT || s == SIGURG || s == SIGWINCH))) continue;
        if (h == SIG_DFL) leave(s);
        unsigned long old = blocked; blocked |= actions[s].mask | (actions[s].flags & SA_NODEFER ? 0 : bit);
        if (actions[s].flags & SA_RESETHAND) actions[s].handler = SIG_DFL;
        if (actions[s].flags & SA_SIGINFO) {
            siginfo_t info; static char none[1024]; memset(&info, 0, sizeof(info)); info.si_signo = s; info.si_pid = self_pid;
            ((void (*)(int, siginfo_t*, void*))h)(s, &info, none);
        } else h(s);
        blocked = old; ran = 1;
    }
    return ran;
}

/* A fault of the CPU: the kernel starts __sdos_fault at the faulting instruction,
   with the registers in *f on the stack (KernelApi.thread_set_fault_handler). The
   program's signal handler may change them; without one the instruction runs again
   and the kernel ends the program with its usual report. */
void __sdos_fault(struct CpuFault* f);
__asm__(".text\n__sdos_fault: mov %rdi,%rbx; sub $512,%rsp; fxsave (%rsp); mov %rsp,%rsi; call __sdos_faulted; fxrstor (%rsp); mov %rbx,%rsp\n"
" pop %r15; pop %r14; pop %r13; pop %r12; pop %r11; pop %r10; pop %r9; pop %r8; pop %rbp; pop %rdi; pop %rsi; pop %rdx; pop %rcx; pop %rbx; pop %rax\n"
" add $16,%rsp; iretq\n");
__attribute__((used)) void __sdos_faulted(struct CpuFault* f, void* fpu) {
    static const signed char at[15] = {REG_R15, REG_R14, REG_R13, REG_R12, REG_R11, REG_R10, REG_R9, REG_R8, REG_RBP, REG_RDI, REG_RSI, REG_RDX, REG_RCX, REG_RBX, REG_RAX};
    LX_FAULT(f);
    /* A fault inside a handler lies further down the stack; one after a longjmp() out of it does not. */
    static LX_STATIC int depth; static LX_STATIC struct CpuFault* inner; struct CpuFault* outer = inner; int s = f->vector == 0 ? SIGFPE : f->vector == 3 ? SIGTRAP : f->vector == 6 ? SIGILL : SIGSEGV; void (*h)(int) = actions[s].handler;
    if (!outer || f >= outer) { depth = 0; outer = 0; }
    if (h == SIG_DFL || h == SIG_IGN || depth > 8) { if (f->vector == 3) f->ip--; (void)api->thread_set_fault_handler(0); return; }
    ucontext_t c; siginfo_t i; memset(&c, 0, sizeof(c)); memset(&i, 0, sizeof(i)); greg_t* g = c.uc_mcontext.gregs;
    for (int k = 0; k < 15; k++) g[at[k]] = (greg_t)f->regs[k];
    g[REG_RSP] = (greg_t)f->sp; g[REG_RIP] = (greg_t)f->ip; g[REG_EFL] = (greg_t)f->flags; g[REG_ERR] = (greg_t)f->error; g[REG_TRAPNO] = (greg_t)f->vector; g[REG_CR2] = (greg_t)f->address;
    c.uc_mcontext.fpregs = fpu; i.si_signo = s;
    i.si_code = s == SIGFPE ? FPE_INTDIV : s == SIGILL ? ILL_ILLOPN : f->vector != 14 ? SI_KERNEL : f->error & 1 ? SEGV_ACCERR : SEGV_MAPERR;
    i.si_addr = s == SIGSEGV ? (void*)f->address : (void*)f->ip;
    int was = depth++; inner = f; if (actions[s].flags & SA_SIGINFO) ((void (*)(int, siginfo_t*, void*))h)(s, &i, &c); else h(s);
    depth = was; inner = outer;
    for (int k = 0; k < 15; k++) f->regs[k] = (usize)g[at[k]];
    f->sp = (usize)g[REG_RSP]; f->ip = (usize)g[REG_RIP]; f->flags = (usize)g[REG_EFL];
}

/* ---- processes -------------------------------------------------------- */
static int halt(unsigned long limit); static void resume(void); static void service(void);
static struct Saved* keep(struct Saved* list, char* at, size_t size) {
    struct Saved* s = list == (void*)-1 ? 0 : api->mem_alloc(sizeof(*s) + size);
    if (!s) { while (list && list != (void*)-1) { struct Saved* n = list->next; api->mem_free(list); list = n; } return (void*)-1; }
    s->next = list; s->at = at; s->size = size; memcpy(s->data, at, size); return s;
}
static char* stack_top;
static void child_add(struct Child* c, int pid, int depth) { c->pid = pid; c->depth = depth; lock(); c->next = S->children; S->children = c; unlock(); }
/* Pages that mprotect() blocked would stop the copying of memory. */
static void guards(int on) { if (S->guards) (void)api->mem_protect(0, 0, on ? MEM_PROTECT_RESUME : MEM_PROTECT_SUSPEND); }
static void unfreeze(int undo) { for (int i = 0; i < FDS; i++) if (fds[i].open) { fds[i].open->frozen--; if (undo) fds[i].open->refs--; } }
/* top: 0, or the stack pointer of a caller whose child runs in our memory until it starts
   a program or ends (vfork(), posix_spawn()): only the stack below it is kept. */
static int do_fork(uintptr_t top) {
    if (halt(10000)) { resume(); return -EAGAIN; }
    c_drop("", 1);
    struct Fork* f = api->mem_alloc(sizeof(*f)); struct Child* c = api->mem_alloc(sizeof(*c));
    if (!f || !c) { api->mem_free(f); api->mem_free(c); resume(); return -EAGAIN; }
    memset(c, 0, sizeof(*c)); f->shared = top != 0; f->child = c; f->up = S->fork; f->pid = S->next_pid++; (void)api->cwd_get(f->cwd, sizeof(f->cwd));
    for (int i = 0; i < FDS; i++) if (fds[i].open) { (void)__sync_fetch_and_add(&fds[i].open->refs, 1); fds[i].open->frozen++; }
    if (__sdos_save(&f->back)) {                 /* the child is gone or runs its own program: memory is ours again */
        f = S->fork; int pid = f->pid; S->fork = f->up; (void)api->cwd_set(f->cwd); unfreeze(0);
        if (S->started) S->started = 0;
        else { f->child->status = S->status; child_add(f->child, pid, S->depth); pending |= 1UL << (SIGCHLD - 1); }
        if (!S->fork) guards(1);
        api->mem_free(f); resume(); return pid;
    }
    guards(0);
    struct Saved* m = keep(0, __data_start, (size_t)(__bss_end - __data_start));
    /* A thread's stack is a region; only the first thread has this one. */
    char* low = (char*)f->back.rsp - 256; if (top) m = keep(m, low, top - (uintptr_t)low); else if (low < stack_top && low > stack_top - STACK_SIZE) m = keep(m, low, (size_t)(stack_top - low));
    if (!top) { for (struct Region* r = S->regions.next; r; r = r->next) if (!r->dead) m = keep(m, r->base, r->size); m = LX_KEEP(m); }
    if (m == (void*)-1) { unfreeze(1); if (!S->fork) guards(1); api->mem_free(f); api->mem_free(c); resume(); return -ENOMEM; }
    f->memory = m; S->fork = f; S->depth++;
    parent_pid = self_pid; self_pid = f->pid; pending = 0; return 0;
}
static void put_back(void* unused) {             /* on the helper stack: the program's own is overwritten */
    (void)unused; struct Fork* f = S->fork; S->depth--;
    for (struct Region* r = S->regions.next; r;) { struct Region* n = r->next; if (r->depth > S->depth) region_free(r); else if (r->dead == 1) r->dead = 0; r = n; }
    unsigned long note = LX_BACK(f->shared);
    for (struct Saved* s = f->memory; s;) { struct Saved* n = s->next; memcpy(s->at, s->data, s->size); api->mem_free(s); s = n; }
    LX_DONE(f->shared, note); __sdos_resume(&f->back, 1);
}
static void leave(int status) {                  /* status as wait() reports it */
    if (!S->fork) LX_LEAVE(status);
    flush(); lock();
    for (struct Child **q = &S->children, *c; (c = *q);) {
        if (c->depth == S->depth) { if (!c->run && !c->busy) { *q = c->next; api->mem_free(c); continue; } c->depth = -1; }
        q = &c->next;
    }
    unlock();
    if (!S->fork) {
        unsigned tries = 0; while (S->children) linger(&tries, 2);     /* they use our memory */
        (void)halt(2000);
    }
    for (int i = 0; i < FDS; i++) if (fds[i].open) (void)fd_close(i);
    S->status = status;
    if (S->fork) __sdos_on_stack(S->helper_stack + 65536, put_back, 0);
    if (S->exec) { S->exec->status = status; S->exec->done = 1; }
    if (current()) {        /* only the first thread can end the program: it does so in parked() */
        S->ending = 1; unsigned long start = now_ms(); while (now_ms() - start < 5000) api->yield();
        for (;;) { (void)api->proc_kill(api->proc_getpid()); api->yield(); }
    }
    __sdos_resume(&S->leave, 1);
}
static int running(int pid) { struct ProcessInfo* p = api->mem_alloc(sizeof(*p)); int yes = 0; for (usize i = 0; p && api->proc_list(i, p); i++) if (p->pid == pid) { yes = 1; break; } api->mem_free(p); return yes; }
static void run_free(struct Exec* x) { for (int i = 0; i < EXEC_FDS; i++) if (x->fd[i].from) open_drop(x->fd[i].from); api->mem_free(x); }
/* Called while waiting and after system calls: children that ended, pipes that need room. */
static void service(void) {
    LX_SERVICE();
    if (!S->children && !S->pipes) return;
    struct Child* gone = 0; lock(); int look = !(++S->ticks & 63);
    for (struct Child* c = S->children; c; c = c->next) if (c->run && !c->busy && (c->run->done || look) && !running(c->real)) { c->busy = 1; gone = c; break; }
    for (struct Pipe** q = &S->pipes; *q;) { struct Pipe* p = *q; if (p->refs) { q = &p->next; continue; } *q = p->next; chunks_free(p->first); chunks_free(p->spare); api->mem_free(p); }
    for (struct Pipe* p = S->pipes; p; p = p->next) if (p->want == 1) {
        pipe_lock(p); int reader = live(p->reader);
        if (p->spare) p->want = 0;
        else if (p->bytes < (reader ? 1UL << 20 : PIPE_LIMIT)) { p->want = 0; for (int i = 0; i < 4 && pipe_grow(p); i++); }
        else if (!reader) p->want = 2;
        pipe_unlock(p);
    }
    unlock(); if (!gone) return;
    gone->status = gone->run->done ? gone->run->status : gone->signal ? gone->signal : SIGSEGV;
    run_free(gone->run); lock(); gone->run = 0; gone->busy = 0;
    if (gone->depth == S->depth) pending |= 1UL << (SIGCHLD - 1);
    if (gone->depth < 0) { for (struct Child** q = &S->children; *q; q = &(*q)->next) if (*q == gone) { *q = gone->next; break; } api->mem_free(gone); }
    unlock();
}
static char** strings(char* const* from, char*** list, char** text) {
    char** start = *list; for (; *from; from++) { size_t n = strlen(*from) + 1; memcpy(*text, *from, n); *(*list)++ = *text; *text += n; }
    *(*list)++ = 0; return start;
}
/* The program runs beside us from here on; it gets copies of everything it is given. */
static int start(const char* path, char* const* argv, char* const* envp) {
    size_t n = 2, size = 0; for (char* const* q = argv; *q; q++, n++) size += strlen(*q) + 1; for (char* const* q = envp; q && *q; q++, n++) size += strlen(*q) + 1;
    struct Exec* x = api->mem_alloc(sizeof(*x) + n * sizeof(char*) + size); struct Child* c = S->fork ? S->fork->child : api->mem_alloc(sizeof(*c)); if (!x || !c) { api->mem_free(x); return -ENOMEM; }
    if (!S->fork) memset(c, 0, sizeof(*c));
    static char* none[1]; char **list = (char**)(x + 1), *text = (char*)(list + n);
    memset(x, 0, sizeof(*x)); x->magic = EXEC_MAGIC; LX_GIVE(x); x->pid = self_pid; strcpy(x->path, path); x->argv = strings(argv, &list, &text); x->envp = strings(envp ? envp : none, &list, &text);
    for (int i = 0; i < EXEC_FDS; i++) if (fds[i].open && !fds[i].cloexec) {
        struct Open* o = fds[i].open; x->fd[i].from = o; (void)__sync_fetch_and_add(&o->refs, 1);
        x->fd[i].open = *o; x->fd[i].open.refs = 1000; x->fd[i].open.frozen = 0;       /* we own what it refers to */
    }
    char arg[32] = "@sdx:"; for (int i = 0; i < 16; i++) arg[5 + i] = "0123456789abcdef"[(uintptr_t)x >> (60 - 4 * i) & 15];
    int pid = api->proc_spawn(LX_LOADER(path), arg, 0); if (pid <= 0) { run_free(x); return -EAGAIN; }
    c->real = pid; c->run = x; child_add(c, self_pid, S->fork ? S->depth - 1 : S->depth); S->started = c; return 0;
}
/* An ordinary SDOS program: arguments as one line, console or captured output. */
static int run_native(const char* path, char* const* argv) {
    char args[PROC_ARGS_MAX]; size_t k = 0;
    for (int i = 1; argv[0] && argv[i]; i++) {
        size_t n = strlen(argv[i]); int quote = !n || strchr(argv[i], ' ') != 0;
        if (k + n + 4 >= sizeof(args)) { tty_write("argument list too long\n", 23); return 126 << 8; }
        if (i > 1) args[k++] = ' ';
        if (quote) args[k++] = '"';
        memcpy(args + k, argv[i], n); k += n; if (quote) args[k++] = '"';
    }
    args[k] = 0; struct Open *in = at_fd(0), *out = at_fd(1);
    if ((!in || in->type == F_TTY || in->type == F_NULL) && out && out->type == F_TTY) {
        int pid = api->proc_spawn(path, args, 0); if (pid <= 0) return 126 << 8;
        unsigned tries = 0; while (running(pid)) linger(&tries, 5);
        return 0;
    }
    struct PtyRequest r = {.size = sizeof(r), .columns = 80, .rows = 25}; char b[2048]; size_t have = 0, at = 0; int ended = !in || in->type == F_TTY;
    if (!api->pty_control || api->pty_control(PTY_OPEN, &r, sizeof(r))) return 126 << 8;
    r.path = path; r.args = args; if (api->pty_control(PTY_SPAWN, &r, sizeof(r))) { (void)api->pty_control(PTY_CLOSE, &r, sizeof(r)); return 126 << 8; }
    char input[512];
    for (;;) {
        if (!ended && at == have) { long n = do_read(in, input, sizeof(input), in->at); at = 0; have = n > 0 ? (size_t)n : 0; if (!have) ended = 1; }
        if (at < have) { r.data = input + at; r.length = have - at; r.transferred = 0; if (!api->pty_control(PTY_WRITE, &r, sizeof(r))) at += r.transferred; else have = at = 0; }
        r.data = b; r.length = sizeof(b); r.transferred = 0; int rc = api->pty_control(PTY_READ, &r, sizeof(r));
        if (r.transferred && out) (void)do_write(out, b, r.transferred, out->at);
        if (rc == PTY_ENDED || rc < 0) break;
        if (rc == PTY_PENDING) rest();
    }
    (void)api->pty_control(PTY_CLOSE, &r, sizeof(r)); return 0;
}
static long do_exec(const char* given, char* const* argv, char* const* envp) {
    char path[512], head[256]; usize got = 0; int rc = absolute(AT_FDCWD, given, path); if (rc) return rc;
    add_bin(path); if (api->fs_is_dir(path)) return -EACCES; if (!api->fs_is_file(path)) return -ENOENT;
    memset(head, 0, sizeof(head)); if (api->fs_read_area(path, 0, head, sizeof(head) - 1, &got)) return -EIO;
    if (head[0] == '#' && head[1] == '!') {
        char* line = head + 2; line[strcspn(line, "\r\n")] = 0; int n = 0; while (argv[n]) n++;
        char** v = map(sizeof(char*) * (size_t)(n + 4), 1); if (!v) return -ENOMEM;
        int k = 0; char *w = strtok(line, " \t"), *program = w; if (!w) return -ENOEXEC;
        char* base = strrchr(w, '/'); if (base && !strcmp(base, "/env")) program = w = strtok(0, " \t");
        if (!program) return -ENOEXEC;
        base = strrchr(program, '/'); base = base ? base + 1 : program; int shell = LX_SHELL && (!strcmp(base, "sh") || !strcmp(base, "bash"));
        v[k++] = program; if ((w = strtok(0, ""))) v[k++] = w;
        v[k++] = path; for (int i = 1; i < n; i++) v[k++] = argv[i];
        return do_exec(shell ? BASH_PATH : program, v, envp);
    }
    if (memcmp(head, "\177ELF", 4)) return -ENOEXEC;
    if (memcmp(head + 9, "SDPOSIX", 7) && LX_NATIVE(path)) leave(run_native(path, argv));
    rc = start(path, argv, envp); if (rc) return rc;
    if (!S->fork) { struct Child* c = S->started; unsigned tries = 0; while (c->run || c->busy) linger(&tries, 2); leave(c->status); }
    leave(0);
}
static long do_wait(int pid, int* status, int options) {
    for (unsigned tries = 0;;) {
        int any = 0; service(); lock();
        for (struct Child **q = &S->children, *c; (c = *q); q = &c->next) if (c->depth == S->depth && (pid <= 0 || c->pid == pid)) {
            any = 1; if (c->run || c->busy) continue;
            int found = c->pid; if (status) *status = c->status;
            *q = c->next; unlock(); api->mem_free(c); return found;
        }
        unlock(); if (!any) return -ECHILD;
        if (options & WNOHANG) return 0;
        if (deliver()) return -EINTR;
        linger(&tries, 1);
    }
}
/* Not while it holds the lock of a pipe we share. */
static int end_child(int pid, int signal) {
    int rc = -ESRCH; lock();
    for (struct Child* c = S->children; c; c = c->next) if (c->pid == pid) {
        rc = 0; struct Exec* x = c->run; if (!x || c->busy || !signal) break;
        struct Pipe* held[EXEC_FDS]; int n = 0;
        for (int i = 0; i < EXEC_FDS; i++) { struct Pipe* p = x->fd[i].from ? x->fd[i].from->pipe : 0; int k = 0; while (k < n && held[k] != p) k++; if (p && k == n) { pipe_lock(p); held[n++] = p; } }
        c->signal = signal; if (!x->done) (void)api->proc_kill(c->real);
        while (n) pipe_unlock(held[--n]);
        break;
    }
    unlock(); return rc;
}

/* ---- threads ---------------------------------------------------------- */
static void* main_robust;
struct Thread { struct Thread* next; int (*call)(void*); void *arg, *tls, *stack; volatile int tid; int* clear; void* robust; struct Context back; void* unmap; size_t unmap_size; unsigned long due, mask; unsigned ran; char rest[4096] __attribute__((aligned(16))); };
static struct Thread* threads;
static void lock(void) { lock_on(&S->lock); }
static void unlock(void) { __sync_lock_release(&S->lock); }
#ifndef SDOS_LINUX
static void* self(void) { void* p; __asm__("mov %%fs:0,%0" : "=r"(p)); return p; }
#else
static int lx_tls; static void* self(void) { void* p = 0; if (lx_tls) __asm__ volatile("mov %%fs:0,%0" : "=r"(p)); return p; }       /* volatile: never before the question */
#endif
static struct Thread* current(void) { void* tls = self(); struct Thread* t; lock(); for (t = threads; t && t->tls != tls; t = t->next); unlock(); return t; }
/* fork() copies the memory of a program and puts it back later, so its other
   threads must not run meanwhile. They wait at their next system call, on a stack
   that is not part of that memory. */
static void parked(void* first) { __sync_fetch_and_add(&S->parked, 1); while (S->stop) { if (first && S->ending) __sdos_resume(&S->leave, 1); (void)api->thread_wait(0, 0, 1); } __sync_fetch_and_sub(&S->parked, 1); }
static void park(void) {
    if (!S->stop || S->stop == self()) return;
    struct Thread* t = current(); __sdos_on_stack((t ? t->rest : S->rest_stack) + 4096, parked, t ? 0 : S);
}
static int halt(unsigned long limit) {
    if (!threads) return 0;
    void* me = self(); unsigned long start = now_ms();
    for (;;) { lock(); if (S->stop == me || (!S->stop && !S->parked)) { S->stop = me; unlock(); break; } unlock(); park(); api->yield(); }
    for (;;) {
        int n = 0; lock(); for (struct Thread* t = threads; t; t = t->next) n++; n = S->parked >= n; unlock();
        if (n) return 0;
        if (now_ms() - start >= limit) return -1;
        api->yield();
    }
}
static void resume(void) { if (!S->fork) S->stop = 0; }
static void rest(void) { api->yield(); park(); LX_OWN(); service(); hot_tick(); }
/* Sleeps for at most ms while *at is value. Never long: there may be work for park(),
   service() or hot_tick(). 1: nothing happened. */
static int doze(const volatile void* at, unsigned value, unsigned long ms) {
    LX_SEAT(at); int rc = api->thread_wait(at, value, ms > 50 ? 50 : (u32)ms); LX_SEAT(0); park(); LX_OWN(); service(); hot_tick(); return rc;
}
/* For what nobody tells us about (a key, a child that ends): look a few times, then every ms. */
static void linger(unsigned* tries, unsigned long ms) { if (++*tries < 8) rest(); else (void)doze(0, 0, ms); }
/* For threads that wait for a pipe, event or socket: look a few times, then sleep.
   stir() wakes them; what comes from outside this process is seen after 1 ms. */
static void listen_for(unsigned seen, unsigned* tries, unsigned long left) {
    if (++*tries < 8) { rest(); return; }
    __sync_fetch_and_add(&S->listeners, 1); (void)doze(&S->stirred, seen, left < 1 ? left : 1); __sync_fetch_and_sub(&S->listeners, 1);
}
static void stir(void) { __sync_fetch_and_add(&S->stirred, 1); if (S->listeners) (void)api->thread_wake(&S->stirred, 0x7fffffff); }
static void thread_call(void* p) { struct Thread* t = p; (void)t->call(t->arg); __sdos_resume(&t->back, 1); }
static void thread_entry(void* p) {
    struct Thread* t = p; while (!t->tid) api->yield();
    (void)api->thread_set_fault_handler(__sdos_fault);
    if (!api->thread_set_tls(t->tls) && !__sdos_save(&t->back)) __sdos_on_stack(t->stack, thread_call, t);
    lock(); for (struct Thread** q = &threads; *q; q = &(*q)->next) if (*q == t) { *q = t->next; break; }
    LX_GOES(t);
    if (t->unmap) unmap(t->unmap, t->unmap_size);
    if (t->clear) { *t->clear = 0; (void)api->thread_wake((void*)t->clear, 0x7fffffff); }
    unlock();
    api->mem_free(t);
}
int __clone(int (*call)(void*), void* stack, int flags, void* arg, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, arg);
    int* parent = __builtin_va_arg(ap, int*); void* tls = __builtin_va_arg(ap, void*); int* clear = __builtin_va_arg(ap, int*); __builtin_va_end(ap);
    if (!(flags & 0x10000 /* CLONE_THREAD */)) { int pid = do_fork(0); if (!pid) leave((call(arg) & 255) << 8); return pid; }
    park(); struct Thread* t = api->mem_alloc(sizeof(*t)); if (!t) return -EAGAIN;
    if (!K && !S->fork) { flush(); c_start(); }
    memset(t, 0, sizeof(*t)); t->call = call; t->arg = arg; t->stack = stack; t->tls = tls; t->clear = clear; LX_BORN(t);
    int id = api->thread_create(thread_entry, t, 65536); if (id <= 0) { api->mem_free(t); return -EAGAIN; }
    lock(); t->next = threads; threads = t; unlock();
    if (!S->saver && !__sync_lock_test_and_set(&S->saver, 1) && api->thread_create(saver, 0, 65536) <= 0) S->saver = 0;
    if (parent) *parent = id;
    t->tid = id; return id;
}
void __unmapself(void* base, size_t size) { struct Thread* t = current(); t->unmap = base; t->unmap_size = size; __sdos_resume(&t->back, 1); }
int __set_thread_area(void* p) { return api->thread_set_tls(p) ? -ENOSYS : 0; }
static long futex(int* at, int op, int value, const struct timespec* t) {
    unsigned long look = op & 128 ? 50 : 10; op &= 127;       /* one that other programs may share: their wake does not reach us */
    if (op == 1) return api->thread_wake((void*)at, value);
    if (op == 3 || op == 4) return api->thread_wake((void*)at, 0x7fffffff);     /* requeue: they look again */
    if (op) return -ENOSYS;
    if (*(volatile int*)at != value) return -EAGAIN;
    unsigned long end = t ? now_ms() + (unsigned long)t->tv_sec * 1000 + (unsigned long)(t->tv_nsec + 999999) / 1000000 : 0;
    for (;;) {
        unsigned long now = t ? now_ms() : 0; if (t && now >= end) return -ETIMEDOUT;
        if (doze(at, (unsigned)value, t && end - now < look ? end - now : look) != 1) return 0;
    }
}

/* ---- the system calls ------------------------------------------------- */
static int socket_ready(struct Open* o, int write);
static int epoll_scan(struct Open* o, struct epoll_event* out, int room);
static int ready(struct Open* o, int write) {
    LX_READY(o, write);
    if (o->type == F_EVENT) return write || *(volatile off_t*)&o->pos;
    if (o->type == F_EPOLL) return !write && epoll_scan(o, 0, 1);
    if (o->type == F_SOCKET) return socket_ready(o, write);
    if (o->type == F_PIPE) return pipe_ready(o->pipe, write);
    if (write) return 1;
    if (o->type == F_TTY) return S->line_length || key_poll();
    return 1;
}
static int await(struct Open* o, int write, long ms) {
    unsigned long start = now_ms(); unsigned tries = 0;
    for (unsigned seen; seen = S->stirred, !ready(o, write);) {
        if (o->flags & O_NONBLOCK) return -EAGAIN;
        if (ms > 0 && now_ms() - start >= (unsigned long)ms) return -EAGAIN;
        if (deliver()) return -EINTR;
        listen_for(seen, &tries, 1);
    }
    return 0;
}

/* ---- sockets ---------------------------------------------------------- */
static struct Open* listening[32];
static int net_error(int rc) {
    return rc == NET_TRANSPORT_PERMISSION ? -EACCES : rc == NET_TRANSPORT_BUSY ? -EADDRINUSE : rc == NET_TRANSPORT_LIMIT ? -ENOBUFS :
           rc == NET_TRANSPORT_UNSUPPORTED ? -ENETDOWN : rc == NET_TRANSPORT_OWNER ? -EBADF : rc == NET_TRANSPORT_INVALID ? -EINVAL : -ECONNRESET;
}
static int net_call(struct Socket* n, unsigned op, struct NetTransportRequest* r) {
    r->version = NET_TRANSPORT_VERSION; r->handle = n->handle; lock(); int rc = api->net_transport(op, r, sizeof(*r)); unlock(); return rc;
}
static int net_share(struct Socket* n) {
    struct NetTransportRequest r = {.port = n->kind == SOCK_DGRAM}; return net_call(n, NET_TCP_SHARE, &r);
}
static struct Open* socket_new(int kind, int flags) {
    struct Open* o = open_new(F_SOCKET, O_RDWR | flags); struct Socket* n = LX_SHARE(api->mem_alloc(sizeof(*n))); if (!o || !n) { api->mem_free(o); api->mem_free(n); return 0; }
    memset(n, 0, sizeof(*n)); n->kind = kind; n->here.sin_family = n->there.sin_family = AF_INET; o->net = n; return o;
}
static void socket_drop(struct Open* o) {
    struct Socket* n = o->net;
    for (int i = 0; i < 32; i++) if (listening[i] == o) listening[i] = 0;
    for (int i = 0; i < n->waiting; i++) open_drop(n->queue[i]);
    if (n->out) { lock(); (void)__sync_fetch_and_sub(&n->out->writers, 1); pipe_drop(n->out); unlock(); }
    if (n->handle) {
        struct NetTransportRequest r = {0};
        if (n->state == S_NET && n->kind == SOCK_STREAM) { unsigned long start = now_ms(); while (net_call(n, NET_TCP_DRAIN, &r) == 2 && now_ms() - start < 10000) api->yield(); }
        (void)net_call(n, n->kind == SOCK_DGRAM ? NET_UDP_CLOSE : NET_TCP_CLOSE, &r);
    }
    api->mem_free(n->data); api->mem_free(n);
}
static int socket_join(struct Open* a, struct Open* b) {
    struct Pipe *p = pipe_new(), *q = pipe_new(); if (!p || !q) { lock(); if (p) { p->refs = 1; pipe_drop(p); } if (q) { q->refs = 1; pipe_drop(q); } unlock(); return -ENOMEM; }
    a->pipe = b->net->out = p; b->pipe = a->net->out = q; a->net->state = b->net->state = S_PAIR; return 0;
}
/* Keeps one block of received data, so that waiting can tell whether there is any. */
static void socket_fill(struct Open* o) {
    struct Socket* n = o->net; if (n->full || n->ended || !n->handle || n->state != S_NET) return;
    if (!n->data && !(n->data = LX_SHARE(api->mem_alloc(16384)))) return;
    struct NetTransportRequest r = {.data = n->data, .length = n->kind == SOCK_DGRAM ? NET_UDP_MAX_PAYLOAD : 16384};
    r.version = NET_TRANSPORT_VERSION; r.handle = n->handle; lock();
    if (!n->full && !n->ended) {
        int rc = api->net_transport(n->kind == SOCK_DGRAM ? NET_UDP_RECV : NET_TCP_RECV, &r, sizeof(r));
        if (!rc) { n->at = 0; n->have = r.transferred; n->from.sin_family = AF_INET; n->from.sin_port = htons(r.port); memcpy(&n->from.sin_addr, r.address, 4); n->full = 1; }
        else if (rc == 1) n->ended = 1;
        else if (rc < 0) { n->ended = 1; n->error = -net_error(rc); }
    }
    unlock();
}
static int socket_ready(struct Open* o, int write) {
    struct Socket* n = o->net; struct NetTransportRequest r = {0};
    if (n->state == S_CONNECTING) {
        int rc = net_call(n, NET_TCP_POLL, &r); if (rc == 2) return 0;
        if (rc) { n->state = S_DEAD; n->error = rc == NET_TRANSPORT_OWNER ? EBADF : ECONNREFUSED; n->ended = 1; } else { n->state = S_NET; }
        return write || rc;
    }
    if (n->state == S_LISTEN) {
        if (!n->waiting && n->handle && !net_call(n, NET_TCP_ACCEPT, &r)) {
            struct Open* c = socket_new(SOCK_STREAM, 0); u32 handle = r.handle;
            if (c) { c->net->handle = handle; (void)net_share(c->net); c->net->state = S_NET; c->net->here = n->here; c->net->there.sin_port = htons(r.port); memcpy(&c->net->there.sin_addr, r.address, 4); lock(); n->queue[n->waiting++] = c; unlock(); }
        }
        return !write && n->waiting;
    }
    if (write) return 1;
    if (n->state == S_PAIR) return o->pipe->bytes || !o->pipe->writers || n->ended;
    if (n->state == S_NET) { socket_fill(o); return n->full || n->ended; }
    return n->kind == SOCK_STREAM;
}
static long socket_read(struct Open* o, char* s, size_t size, struct sockaddr_in* from, int flags) {
    struct Socket* n = o->net; if (n->state == S_LISTEN || (n->kind == SOCK_STREAM && n->state == S_NEW)) return -ENOTCONN;
    if (from) *from = n->there;
    size_t done = 0;
    do {
        if ((flags & MSG_DONTWAIT) && !ready(o, 0)) return done ? (long)done : -EAGAIN;
        int rc = await(o, 0, n->receive_ms); if (rc) return done ? (long)done : rc;
        size_t k;
        if (n->state == S_PAIR) k = (flags & MSG_PEEK) ? 0 : (size_t)pipe_read(o->pipe, s + done, size - done);
        else {
            lock(); k = n->full ? n->have - n->at : 0; if (k > size - done) k = size - done;
            memcpy(s + done, n->data ? n->data + n->at : s, k); if (from && n->kind == SOCK_DGRAM) *from = n->from;
            if (!(flags & MSG_PEEK) && n->full) { n->at += k; if (n->at == n->have || n->kind == SOCK_DGRAM) n->full = 0; }
            unlock();
            if (!k && n->error) { int e = n->error; n->error = 0; return -e; }
        }
        done += k; if (!k) break;
    } while ((flags & MSG_WAITALL) && done < size);
    return (long)done;
}
static int udp_open(struct Socket* n) {
    if (n->handle) return 0;
    struct NetTransportRequest r = {.port = ntohs(n->here.sin_port)}; int rc = net_call(n, NET_UDP_OPEN, &r); if (rc) return net_error(rc);
    n->handle = r.handle; n->here.sin_port = htons(r.port); n->state = S_NET; return net_share(n) ? -ENETDOWN : 0;
}
static char* dotted(const struct sockaddr_in* a, char* q) {
    const unsigned char* b = (const void*)&a->sin_addr; char* start = q;
    for (int i = 0; i < 4; i++) { int v = b[i]; if (v > 99) *q++ = (char)('0' + v / 100); if (v > 9) *q++ = (char)('0' + v / 10 % 10); *q++ = (char)('0' + v % 10); *q++ = i < 3 ? '.' : 0; }
    return start;
}
static long socket_write(struct Open* o, const char* s, size_t size, const struct sockaddr_in* to, int flags) {
    struct Socket* n = o->net; char host[20]; int none = (flags & MSG_DONTWAIT) || (o->flags & O_NONBLOCK);
    if (n->kind == SOCK_DGRAM) {
        if (!to) to = &n->there;
        if (!to->sin_port) return -EDESTADDRREQ;
        if (size > NET_UDP_MAX_PAYLOAD) return -EMSGSIZE;
        int rc = udp_open(n); if (rc) return rc;
        struct NetTransportRequest r = {.host = dotted(to, host), .port = ntohs(to->sin_port), .data = (void*)s, .length = size};
        rc = net_call(n, NET_UDP_SEND, &r); return rc ? -ENETUNREACH : (long)size;
    }
    if (n->state == S_CONNECTING) { int rc = await(o, 1, n->send_ms); if (rc) return rc; }
    if (n->state == S_PAIR) return n->out ? pipe_write(n->out, s, size, none) : -EPIPE;
    if (n->state != S_NET) return n->state == S_DEAD ? -EPIPE : -ENOTCONN;
    if (n->finished) return -EPIPE;
    size_t done = 0; unsigned long start = now_ms();
    while (done < size) {
        size_t k = size - done > NET_TCP_SEND_MAX ? NET_TCP_SEND_MAX : size - done; struct NetTransportRequest r = {.data = (void*)(s + done), .length = k};
        int rc = net_call(n, NET_TCP_SEND, &r);
        if (!rc) { done += k; start = now_ms(); continue; }
        if (rc < 0) return done ? (long)done : -EPIPE;
        if (none || (n->send_ms && now_ms() - start >= n->send_ms)) return done ? (long)done : -EAGAIN;
        if (deliver()) return done ? (long)done : -EINTR;
        rest();
    }
    return (long)done;
}
static int local(const struct sockaddr_in* a) { return *(const unsigned char*)&a->sin_addr == 127 || !a->sin_addr.s_addr; }
static int socket_connect(struct Open* o, const struct sockaddr_in* to) {
    struct Socket* n = o->net; char host[20];
    if (to->sin_family == AF_UNSPEC) { memset(&n->there, 0, sizeof(n->there)); n->there.sin_family = AF_INET; return 0; }
    if (to->sin_family != AF_INET) return -EAFNOSUPPORT;
    if (n->kind == SOCK_DGRAM) { n->there = *to; return udp_open(n); }
    if (n->state == S_CONNECTING) return -EALREADY;
    if (n->state != S_NEW) return -EISCONN;
    n->there = *to;
    if (local(to)) {
        for (int i = 0; i < 32; i++) if (listening[i] && listening[i]->net->here.sin_port == to->sin_port && listening[i]->net->waiting < 16) {
            struct Open* c = socket_new(SOCK_STREAM, 0); if (!c) return -ENOMEM;
            int rc = socket_join(o, c); if (rc) { open_drop(c); return rc; }
            static unsigned short next = 40000; n->here.sin_port = htons(next); if (++next > 48000) next = 40000;
            n->here.sin_addr.s_addr = c->net->here.sin_addr.s_addr = htonl(INADDR_LOOPBACK); n->there.sin_addr = n->here.sin_addr; c->net->here.sin_port = to->sin_port; c->net->there = n->here;
            lock(); struct Socket* l = listening[i]->net; l->queue[l->waiting++] = c; unlock(); return 0;
        }
        return -ECONNREFUSED;
    }
    struct NetTransportRequest r = {.host = dotted(to, host), .port = ntohs(to->sin_port), .timeout_ms = 60000};
    int rc = net_call(n, NET_TCP_START, &r); if (rc < 0) return rc == NET_TRANSPORT_UNSUPPORTED ? -ENETDOWN : -ENETUNREACH;
    n->handle = r.handle; n->state = S_CONNECTING; rc = net_share(n); if (rc) return -ENETDOWN;
    struct NetDebugInfo d; memset(&d, 0, sizeof(d)); if (!api->net_get_debug(&d)) memcpy(&n->here.sin_addr, d.ip, 4);
    if (o->flags & O_NONBLOCK) return socket_ready(o, 1) ? (n->state == S_NET ? 0 : -n->error) : -EINPROGRESS;
    rc = await(o, 1, n->send_ms); if (rc) return rc == -EAGAIN ? -ETIMEDOUT : rc;
    if (n->state == S_NET) return 0;
    rc = -n->error; n->error = 0; return rc;
}
static int socket_listen(struct Open* o) {
    struct Socket* n = o->net; if (n->kind != SOCK_STREAM || (n->state != S_NEW && n->state != S_LISTEN)) return -EINVAL;
    if (n->state == S_LISTEN) return 0;
    int slot = -1; for (int i = 0; i < 32; i++) { if (!listening[i]) slot = i; else if (n->here.sin_port && listening[i]->net->here.sin_port == n->here.sin_port) return -EADDRINUSE; }
    if (slot < 0) return -ENOBUFS;
    /* A socket bound to 127.0.0.1 must not be reachable from the network. */
    if (*(unsigned char*)&n->here.sin_addr == 127) { static unsigned short next = 48001; if (!n->here.sin_port) n->here.sin_port = htons(next++); }
    else {
        struct NetTransportRequest r = {.port = ntohs(n->here.sin_port)}; int rc = net_call(n, NET_TCP_LISTEN, &r);
        /* An app without the permission SERVER: only its own programs reach this one. */
        if (rc == NET_TRANSPORT_PERMISSION && (!r.port || r.port >= 1024)) { static unsigned short next = 47001; if (!n->here.sin_port) n->here.sin_port = htons(next++); }
        else if (rc) return net_error(rc);
        else { n->handle = r.handle; n->here.sin_port = htons(r.port); if (net_share(n)) return -ENETDOWN; }
    }
    n->state = S_LISTEN; listening[slot] = o; return 0;
}
static void give(const struct sockaddr_in* a, void* to, socklen_t* size) {
    if (!to || !size) return;
    memcpy(to, a, *size < sizeof(*a) ? *size : sizeof(*a)); *size = sizeof(*a);
}
static long socket_call(long n, long a, long b, long c, long d, long e, long f) {
    struct Open* o; struct Socket* s;
    if (n == SYS_socket || n == SYS_socketpair) {
        int flags = (b & SOCK_NONBLOCK) ? O_NONBLOCK : 0, x = !!(b & SOCK_CLOEXEC), kind = (int)b & 15;
        if (!api->net_transport || (kind != SOCK_STREAM && kind != SOCK_DGRAM)) return -EPROTONOSUPPORT;
        if (n == SYS_socket) return a == AF_INET ? fd_new(socket_new(kind, flags), 0, x) : -EAFNOSUPPORT;
        struct Open *p = socket_new(SOCK_STREAM, flags), *q = socket_new(SOCK_STREAM, flags); if (!p || !q) return -ENOMEM;
        int rc = socket_join(p, q); if (rc) { open_drop(p); open_drop(q); return rc; }
        int i = fd_new(p, 0, x); if (i < 0) { open_drop(q); return i; }
        int j = fd_new(q, 0, x); if (j < 0) { (void)fd_close(i); return j; }
        ((int*)d)[0] = i; ((int*)d)[1] = j; return 0;
    }
    if (!(o = at_fd((int)a))) return -EBADF;
    if (!(s = o->net)) return -ENOTSOCK;
    switch (n) {
    case SYS_connect: return (socklen_t)c < 2 ? -EINVAL : socket_connect(o, (void*)b);
    case SYS_bind: if (((struct sockaddr_in*)b)->sin_family != AF_INET) return -EAFNOSUPPORT; if (s->state != S_NEW) return -EINVAL; s->here = *(struct sockaddr_in*)b; if (s->kind == SOCK_DGRAM) return udp_open(s); if (!s->here.sin_port) { static unsigned short next = 48001; s->here.sin_port = htons(next); if (++next > 49000) next = 48001; } return 0;
    case SYS_listen: return socket_listen(o);
    case SYS_accept: case SYS_accept4: {
        if (s->state != S_LISTEN) return -EINVAL;
        struct Open* got = 0;
        while (!got) { int rc = await(o, 0, s->receive_ms); if (rc) return rc; lock(); if (s->waiting) { got = s->queue[0]; memmove(s->queue, s->queue + 1, (size_t)--s->waiting * sizeof(s->queue[0])); } unlock(); }
        if (n == SYS_accept4 && (d & SOCK_NONBLOCK)) got->flags |= O_NONBLOCK;
        give(&got->net->there, (void*)b, (void*)c); return fd_new(got, 0, n == SYS_accept4 && (d & SOCK_CLOEXEC)); }
    case SYS_getsockname: give(&s->here, (void*)b, (void*)c); return 0;
    case SYS_getpeername: if (s->state != S_NET && s->state != S_PAIR) return -ENOTCONN; give(&s->there, (void*)b, (void*)c); return 0;
    case SYS_sendto: return socket_write(o, (char*)b, (size_t)c, (void*)e, (int)d);
    case SYS_recvfrom: { struct sockaddr_in from; long r = socket_read(o, (char*)b, (size_t)c, &from, (int)d); if (r >= 0) give(&from, (void*)e, (void*)f); return r; }
    case SYS_sendmsg: {
        const struct msghdr* m = (void*)b; size_t all = 0; for (int i = 0; i < m->msg_iovlen; i++) all += m->msg_iov[i].iov_len;
        char* t = api->mem_alloc(all + 1); size_t k = 0; if (!t) return -ENOMEM;
        for (int i = 0; i < m->msg_iovlen; i++) { memcpy(t + k, m->msg_iov[i].iov_base, m->msg_iov[i].iov_len); k += m->msg_iov[i].iov_len; }
        long r = socket_write(o, t, all, m->msg_name, (int)c); api->mem_free(t); return r; }
    case SYS_recvmsg: {
        struct msghdr* m = (void*)b; size_t all = 0; for (int i = 0; i < m->msg_iovlen; i++) all += m->msg_iov[i].iov_len;
        char* t = api->mem_alloc(all + 1); struct sockaddr_in from; if (!t) return -ENOMEM;
        long r = socket_read(o, t, all, &from, (int)c); size_t k = 0;
        for (int i = 0; r > 0 && i < m->msg_iovlen && k < (size_t)r; i++) { size_t w = m->msg_iov[i].iov_len; if (w > (size_t)r - k) w = (size_t)r - k; memcpy(m->msg_iov[i].iov_base, t + k, w); k += w; }
        if (r >= 0) { give(&from, m->msg_name, &m->msg_namelen); m->msg_controllen = 0; m->msg_flags = 0; }
        api->mem_free(t); return r; }
    case SYS_shutdown:
        if (b != SHUT_RD && s->out) { struct Pipe* p = s->out; s->out = 0; lock(); (void)__sync_fetch_and_sub(&p->writers, 1); pipe_drop(p); unlock(); }
        if (b != SHUT_RD && s->state == S_NET && s->kind == SOCK_STREAM && !s->finished) { struct NetTransportRequest r = {0}; (void)net_call(s, NET_TCP_FINISH, &r); s->finished = 1; }
        if (b != SHUT_WR) s->ended = 1;
        return 0;
    case SYS_setsockopt:
        if (b == SOL_SOCKET && (c == SO_RCVTIMEO || c == SO_SNDTIMEO) && (socklen_t)e >= sizeof(struct timeval)) { const struct timeval* t = (void*)d; u32 ms = (u32)(t->tv_sec * 1000 + (t->tv_usec + 999) / 1000); if (c == SO_RCVTIMEO) s->receive_ms = ms; else s->send_ms = ms; }
        return 0;
    case SYS_getsockopt: {
        int v = 0; if (!d || !e || *(socklen_t*)e < sizeof(int)) return -EINVAL;
        if (b == SOL_SOCKET) { if (c == SO_ERROR) { v = s->error; s->error = 0; } else if (c == SO_TYPE) v = s->kind; else if (c == SO_ACCEPTCONN) v = s->state == S_LISTEN; else if (c == SO_RCVBUF || c == SO_SNDBUF) v = 65536; else if (c == SO_DOMAIN) v = AF_INET; }
        *(int*)d = v; *(socklen_t*)e = sizeof(int); return 0; }
    }
    return -ENOSYS;
}
static long do_poll(struct pollfd* p, unsigned long n, long ms) {
    unsigned long start = now_ms(); unsigned tries = 0;
    for (;;) {
        int found = 0; unsigned seen = S->stirred;
        for (unsigned long i = 0; i < n; i++) {
            struct Open* o = at_fd(p[i].fd); p[i].revents = 0; if (p[i].fd < 0) continue;
            if (!o) p[i].revents = POLLNVAL;
            else { if ((p[i].events & POLLIN) && ready(o, 0)) p[i].revents |= POLLIN; if ((p[i].events & POLLOUT) && ready(o, 1)) p[i].revents |= POLLOUT; if (o->net && o->net->state == S_DEAD) p[i].revents |= POLLERR; }
            found += p[i].revents != 0;
        }
        if (found || (ms >= 0 && now_ms() - start >= (unsigned long)ms)) return found;
        if (deliver()) return -EINTR;
        listen_for(seen, &tries, 1);
    }
}
/* What is ready now, at most room; without out it only looks. EPOLLET works like the
   normal mode: such programs see an event again, but never miss one. */
static int epoll_scan(struct Open* o, struct epoll_event* out, int room) {
    struct Watches* w = watches(o); int found = 0;
    for (int i = 0; found < room; i++) {
        lock(); if (i >= w->count) { unlock(); break; }
        struct Watch one = w->list[i];
        if (at_fd(one.fd) != one.open) { w->list[i--] = w->list[--w->count]; unlock(); continue; }     /* closed meanwhile */
        unlock();
        unsigned now = 0;
        if (!(one.event.events & (EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLPRI))) continue;     /* EPOLLONESHOT that fired */
        if ((one.event.events & EPOLLIN) && ready(one.open, 0)) now |= EPOLLIN;
        if ((one.event.events & EPOLLOUT) && ready(one.open, 1)) now |= EPOLLOUT;
        if (one.open->net && one.open->net->state == S_DEAD) now |= EPOLLERR;
        if (!now) continue;
        if (out) {
            out[found].events = now; out[found].data = one.event.data;
            if (one.event.events & EPOLLONESHOT) { lock(); for (int k = 0; k < w->count; k++) if (w->list[k].fd == one.fd && w->list[k].open == one.open) w->list[k].event.events = EPOLLONESHOT; unlock(); }
        }
        found++;
    }
    return found;
}
static long epoll_control(struct Open* o, int op, int fd, const struct epoll_event* e) {
    struct Open* t = at_fd(fd); if (!o || !t) return -EBADF;
    if (o->type != F_EPOLL || o == t) return -EINVAL;
    if (t->type == F_FILE || t->type == F_DIR) return -EPERM;
    if (op != EPOLL_CTL_DEL && !e) return -EFAULT;
    struct Watches* w = watches(o); long rc = 0; int i = 0; lock();
    while (i < w->count && w->list[i].fd != fd) i++;
    int known = i < w->count && w->list[i].open == t;
    if (op == EPOLL_CTL_ADD) {
        if (known) rc = -EEXIST;
        else {
            if (i == w->room) { int room = w->room ? w->room * 2 : 16; struct Watch* p = api->mem_realloc(w->list, (size_t)room * sizeof(*p)); if (p) { w->list = p; w->room = room; } else rc = -ENOMEM; }
            if (!rc) { w->list[i] = (struct Watch){fd, t, *e}; if (i == w->count) w->count++; }
        }
    } else if (!known) rc = -ENOENT;
    else if (op == EPOLL_CTL_MOD) w->list[i].event = *e;
    else if (op == EPOLL_CTL_DEL) w->list[i] = w->list[--w->count];
    else rc = -EINVAL;
    unlock(); return rc;
}
static long epoll_await(struct Open* o, struct epoll_event* out, int room, long ms) {
    if (!o) return -EBADF;
    if (o->type != F_EPOLL || room <= 0) return -EINVAL;
    unsigned long start = now_ms(); unsigned tries = 0;
    for (;;) {
        unsigned seen = S->stirred; int found = epoll_scan(o, out, room); if (found || (ms >= 0 && now_ms() - start >= (unsigned long)ms)) return found;
        if (deliver()) return -EINTR;
        listen_for(seen, &tries, 1);
    }
}
static long do_select(int n, fd_set* r, fd_set* w, fd_set* e, long ms) {
    struct pollfd p[FDS]; int k = 0; if (n > FDS) n = FDS;
    for (int i = 0; i < n; i++) { short ev = (short)((r && FD_ISSET(i, r) ? POLLIN : 0) | (w && FD_ISSET(i, w) ? POLLOUT : 0)); if (ev) p[k++] = (struct pollfd){i, ev, 0}; }
    long rc = do_poll(p, (unsigned long)k, ms); if (rc < 0) return rc;
    if (r) FD_ZERO(r);
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    rc = 0; for (int i = 0; i < k; i++) { if (p[i].revents & POLLNVAL) return -EBADF; if (p[i].revents & POLLIN) { FD_SET(p[i].fd, r); rc++; } if (p[i].revents & POLLOUT) { FD_SET(p[i].fd, w); rc++; } }
    return rc;
}
static long nap(unsigned long ms) { unsigned long s = now_ms(); for (unsigned long gone; (gone = now_ms() - s) < ms;) { if (deliver()) return -EINTR; (void)doze(0, 0, ms - gone); } return 0; }
static long do_ioctl(int fd, unsigned long op, void* p) {
    struct Open* o = at_fd(fd); if (!o) return -EBADF;
    if (op == FIONBIO) { o->flags = *(int*)p ? o->flags | O_NONBLOCK : o->flags & ~O_NONBLOCK; return 0; }
    if (op == FIOCLEX || op == FIONCLEX) { fds[fd].cloexec = op == FIOCLEX; return 0; }
    if (op == FIONREAD && o->type != F_TTY) {
        long n = o->type == F_FILE ? file_size(o) - *o->at : o->pipe ? (long)o->pipe->bytes : 0;
        if (o->net && o->net->state == S_NET) { socket_fill(o); n = o->net->full ? (long)(o->net->have - o->net->at) : 0; }
        *(int*)p = n > 0 ? (int)n : 0; return 0;
    }
    if (o->type != F_TTY) return -ENOTTY;
    if (op == TCGETS) { memcpy(p, &S->tty, 36); return 0; }
    if (op == TCSETS || op == TCSETSW || op == TCSETSF) { memcpy(&S->tty, p, 36); return 0; }
    if (op == TIOCGWINSZ) { *(struct winsize*)p = (struct winsize){25, 80, 0, 0}; return 0; }
    if (op == TIOCGPGRP) { *(int*)p = self_pid; return 0; }
    if (op == FIONREAD) { *(int*)p = key_poll() ? (int)(S->key_in - S->key_out) : 0; return 0; }
    return op == TIOCSPGRP || op == TIOCSWINSZ || op == TCFLSH || op == TCXONC || op == TCSBRK ? 0 : -EINVAL;
}
static long rename_held(const char* from, const char* to) {
    c_drop(from, 1); c_drop(to, 0); if (!api->fs_is_file(from) && !api->fs_is_dir(from)) return -ENOENT;
    if (LX_APART(from, to)) return -EXDEV;      /* the program copies then */
    if (api->fs_is_file(to) && strcasecmp(from, to) && api->fs_delete_file(to)) return -EACCES;
    return api->fs_rename(from, to) ? -EACCES : 0;
}
static long two_paths(int d1, const char* a, int d2, const char* b) {
    char from[512], to[512]; int rc = absolute(d1, a, from); if (!rc) rc = absolute(d2, b, to); if (rc) return rc;
    if (api->fs_is_file(from) && strcasecmp(from, to)) LX_GONE(to);
    c_hold(from, to); long done = rename_held(from, to); c_release(from, to); if (!done) LX_MOVED(from, to); return done;
}
static long sys(long n, long a, long b, long c, long d, long e, long f) {
    char path[512]; struct Open* o; int rc; (void)f;
    LX_CALL
    if (c_on()) switch (n) {        /* other programs may look */
    case SYS_sync: case SYS_execve: case SYS_wait4: case SYS_kill: flush();
    }
    else if (S->hot.on) switch (n) {     /* calls that see files by name, or other programs */
    case SYS_open: case SYS_creat: case SYS_openat: case SYS_stat: case SYS_lstat: case SYS_newfstatat: case SYS_access: case SYS_faccessat: case SYS_faccessat2:
    case SYS_getdents64: case SYS_dup2: case SYS_dup3: case SYS_mkdir: case SYS_mkdirat: case SYS_rmdir: case SYS_unlink: case SYS_unlinkat: case SYS_rename:
    case SYS_renameat: case SYS_renameat2: case SYS_symlink: case SYS_readlink: case SYS_truncate: case SYS_ftruncate: case SYS_fsync: case SYS_fdatasync: case SYS_sync:
    case SYS_fork: case SYS_vfork: case SYS_execve: case SYS_wait4: case SYS_kill: flush();
    }
    switch (n) {
    case SYS_read: if (!(o = at_fd((int)a))) return -EBADF; return do_read(o, (char*)b, (size_t)c, o->at);
    case SYS_write: {
        if (!(o = at_fd((int)a))) return -EBADF;
        long w = do_write(o, (const char*)b, (size_t)c, o->at);
        if (w == -EPIPE) { pending |= 1UL << (SIGPIPE - 1); (void)deliver(); }
        return w; }
    case SYS_pread64: { if (!(o = at_fd((int)a))) return -EBADF; off_t at = d; return do_read(o, (char*)b, (size_t)c, &at); }
    case SYS_pwrite64: { if (!(o = at_fd((int)a))) return -EBADF; off_t at = d; return do_write(o, (const char*)b, (size_t)c, &at); }
    case SYS_readv: case SYS_writev: {
        const struct iovec* v = (void*)b; long all = 0;
        for (long i = 0; i < c; i++) { if (!v[i].iov_len) continue; long r = sys(n == SYS_readv ? SYS_read : SYS_write, a, (long)v[i].iov_base, (long)v[i].iov_len, 0, 0, 0); if (r < 0) return all ? all : r; all += r; if ((size_t)r < v[i].iov_len) break; }
        return all; }
    case SYS_open: return do_open(AT_FDCWD, (char*)a, (int)b);
    case SYS_creat: return do_open(AT_FDCWD, (char*)a, O_CREAT | O_WRONLY | O_TRUNC);
    case SYS_openat: return do_open((int)a, (char*)b, (int)c);
    case SYS_close: if ((o = at_fd((int)a)) && hot_is(o)) { flush(); (void)fd_close((int)a); return late(); } return fd_close((int)a);
    case SYS_stat: case SYS_lstat: rc = absolute(AT_FDCWD, (char*)a, path); return rc ? rc : stat_path(path, (void*)b);
    case SYS_newfstatat: if ((d & AT_EMPTY_PATH) && !*(char*)b) return sys(SYS_fstat, a, c, 0, 0, 0, 0); rc = absolute((int)a, (char*)b, path); return rc ? rc : stat_path(path, (void*)c);
    case SYS_fstat: if (!(o = at_fd((int)a))) return -EBADF; if (!c_on() && hot_is(o)) flush(); if (o->type == F_FILE || o->type == F_DIR) { strcpy(path, o->path); return stat_path(path, (void*)b); } stat_fill((void*)b, o->type, "", 0); LX_STAT(o, (struct kstat*)b); if (o->pipe) ((struct kstat*)b)->st_ino = (ino_t)o->pipe; return 0;
    case SYS_access: case SYS_faccessat: case SYS_faccessat2: { struct kstat k; rc = n == SYS_access ? absolute(AT_FDCWD, (char*)a, path) : absolute((int)a, (char*)b, path); return rc ? rc : stat_path(path, &k); }
    case SYS_lseek: {
        if (!(o = at_fd((int)a))) return -EBADF; if (o->type != F_FILE && o->type != F_DIR) return -ESPIPE;
        off_t to = b; if (c == SEEK_CUR) to += *o->at; else if (c == SEEK_END) { long s = file_size(o); if (s < 0) return s; to += s; } else if (c != SEEK_SET) return -EINVAL;
        if (to < 0) return -EINVAL; return *o->at = to; }
    case SYS_getdents64: if (!(o = at_fd((int)a))) return -EBADF; return o->type == F_DIR ? list(o, (char*)b, (size_t)c) : -ENOTDIR;
    case SYS_mmap: {
        void* p; o = (d & MAP_ANONYMOUS) ? 0 : at_fd((int)e); if (!(d & MAP_ANONYMOUS) && !o) return -EBADF;
        /* The Java VM reserves address space with MAP_NORESERVE and takes it into use with
           MAP_FIXED, which clears it. Thread stacks (PROT_NONE, then mprotect) must be zero. */
        if (d & MAP_FIXED) { if (S->guards && !S->fork) (void)api->mem_protect((void*)a, ((size_t)b + 4095) & ~4095UL, MEM_PROTECT_NONE); if (c) memset((void*)a, 0, (size_t)b); p = (void*)a; } else { lock(); p = map((size_t)b, c != PROT_NONE || !(d & MAP_NORESERVE)); unlock(); if (!p) { c_shrink(); lock(); p = map((size_t)b, c != PROT_NONE || !(d & MAP_NORESERVE)); unlock(); } }
        if (!p) return -ENOMEM;
        if (o) { off_t at = f; if (do_read(o, p, (size_t)b, &at) < 0) return -EIO; }
        return (long)p; }
    case SYS_munmap: lock(); unmap((void*)a, (size_t)b); unlock(); return 0;
    case SYS_mremap: {
        /* pthread_getattr_np() probes for the end of the first stack this way. */
        if ((char*)a < stack_top - STACK_SIZE + 4096 && (char*)a > stack_top - STACK_SIZE - 65536) return -EFAULT;
        lock(); struct Region* r = region((void*)a); void* p = 0;
        if (r && (size_t)c <= r->size) p = (void*)a;
        else if ((d & MREMAP_MAYMOVE) && (p = map((size_t)c, 1))) { memcpy(p, (void*)a, (size_t)(b < c ? b : c)); unmap((void*)a, (size_t)b); }
        unlock(); return p ? (long)p : -ENOMEM; }
    case SYS_brk: return 0;
    case SYS_mprotect:              /* only "no access" exists, for guard pages */
        if (c == PROT_NONE) S->guards = 1;
        if (S->guards && !S->fork) (void)api->mem_protect((void*)a, ((size_t)b + 4095) & ~4095UL, c == PROT_NONE ? MEM_PROTECT_FAULT : MEM_PROTECT_NONE);
        return 0;
    case SYS_madvise: case SYS_msync: case SYS_mlock: case SYS_munlock: return 0;
    case SYS_ioctl: return do_ioctl((int)a, (unsigned long)b, (void*)c);
    case SYS_fcntl:
        if (!(o = at_fd((int)a))) return -EBADF;
        if (b == F_DUPFD || b == F_DUPFD_CLOEXEC) { if (c < 0 || c >= FDS) return -EINVAL; (void)__sync_fetch_and_add(&o->refs, 1); return fd_new(o, (int)c, b == F_DUPFD_CLOEXEC); }
        if (b == F_GETFD) return fds[a].cloexec; if (b == F_SETFD) { fds[a].cloexec = c & 1; return 0; }
        if (b == F_GETFL) return o->flags & ~(O_CREAT | O_EXCL | O_TRUNC | O_CLOEXEC); if (b == F_SETFL) { o->flags = (o->flags & O_ACCMODE) | ((int)c & ~O_ACCMODE); return 0; }
        if (b == F_GETLK || b == F_OFD_GETLK) { ((struct flock*)c)->l_type = F_UNLCK; return 0; }       /* locks are not kept: nobody has one */
        return b == F_SETLK || b == F_SETLKW || b == F_OFD_SETLK || b == F_OFD_SETLKW ? 0 : -EINVAL;
    case SYS_dup: if (!(o = at_fd((int)a))) return -EBADF; (void)__sync_fetch_and_add(&o->refs, 1); return fd_new(o, 0, 0);
    case SYS_dup2: case SYS_dup3:
        if (!(o = at_fd((int)a)) || b < 0 || b >= FDS) return -EBADF; if (a == b) return n == SYS_dup3 ? -EINVAL : b;
        (void)__sync_fetch_and_add(&o->refs, 1); (void)fd_close((int)b); fds[b].open = o; fds[b].cloexec = n == SYS_dup3 && (c & O_CLOEXEC); return b;
    case SYS_pipe: case SYS_pipe2: {
        struct Pipe* p = pipe_new(); int more = n == SYS_pipe2 && (b & O_NONBLOCK) ? O_NONBLOCK : 0; struct Open *r = open_new(F_PIPE, O_RDONLY | more), *w = open_new(F_PIPE, O_WRONLY | more); if (!p || !r || !w) return -ENOMEM;
        r->pipe = w->pipe = p; p->reader = r; p->writer = w; int x = n == SYS_pipe2 && (b & O_CLOEXEC), i = fd_new(r, 0, x); if (i < 0) { open_drop(w); return i; }
        int j = fd_new(w, 0, x); if (j < 0) { (void)fd_close(i); return j; } ((int*)a)[0] = i; ((int*)a)[1] = j; return 0; }
    case SYS_epoll_create: case SYS_epoll_create1: {
        struct Watches* w = api->mem_alloc(sizeof(*w)); if (!w) return -ENOMEM;
        memset(w, 0, sizeof(*w)); w->home = S; if (!(o = open_new(F_EPOLL, O_RDWR))) { api->mem_free(w); return -ENOMEM; }
        memcpy(o->path, &w, sizeof(w)); return fd_new(o, 0, n == SYS_epoll_create1 && (a & EPOLL_CLOEXEC)); }
    case SYS_epoll_ctl: return epoll_control(at_fd((int)a), (int)b, (int)c, (void*)d);
    case SYS_epoll_wait: case SYS_epoll_pwait: return epoll_await(at_fd((int)a), (void*)b, (int)c, (int)d);
    case SYS_eventfd: case SYS_eventfd2:
        if (!(o = open_new(F_EVENT, O_RDWR | (n == SYS_eventfd2 && (b & EFD_NONBLOCK) ? O_NONBLOCK : 0)))) return -ENOMEM;
        o->pos = (unsigned)a; o->path[0] = n == SYS_eventfd2 && (b & EFD_SEMAPHORE); return fd_new(o, 0, n == SYS_eventfd2 && (b & EFD_CLOEXEC));
    case SYS_poll: return do_poll((void*)a, (unsigned long)b, (int)c);
    case SYS_ppoll: return do_poll((void*)a, (unsigned long)b, c ? ((struct timespec*)c)->tv_sec * 1000 + ((struct timespec*)c)->tv_nsec / 1000000 : -1);
    case SYS_select: return do_select((int)a, (void*)b, (void*)c, (void*)d, e ? ((struct timeval*)e)->tv_sec * 1000 + ((struct timeval*)e)->tv_usec / 1000 : -1);
    case SYS_pselect6: return do_select((int)a, (void*)b, (void*)c, (void*)d, e ? ((struct timespec*)e)->tv_sec * 1000 + ((struct timespec*)e)->tv_nsec / 1000000 : -1);
    case SYS_mkdir: case SYS_mkdirat: rc = n == SYS_mkdir ? absolute(AT_FDCWD, (char*)a, path) : absolute((int)a, (char*)b, path); if (rc) return rc; if (api->fs_is_dir(path) || api->fs_is_file(path)) return -EEXIST; rc = api->fs_mkdir(path); c_changed(path); return rc ? -EACCES : 0;
    case SYS_rmdir: rc = absolute(AT_FDCWD, (char*)a, path); if (rc) return rc; if (!api->fs_is_dir(path)) return api->fs_is_file(path) ? -ENOTDIR : -ENOENT; rc = api->fs_rmdir(path); c_changed(path); return rc ? -ENOTEMPTY : 0;
    case SYS_unlink: rc = absolute(AT_FDCWD, (char*)a, path); if (rc) return rc; { char t[512]; if (api->fs_readlink(path, t, sizeof(t)) >= 0) { rc = api->fs_delete_file(path); c_changed(path); return rc ? -EACCES : 0; } }     /* the link, not what it stands for */
        if (api->fs_is_dir(path)) return -EISDIR; if (!api->fs_is_file(path)) return -ENOENT; LX_GONE(path); c_hold(path, 0); c_drop(path, 0); rc = api->fs_delete_file(path); c_release(path, 0); return rc ? -EACCES : 0;
    case SYS_unlinkat: rc = absolute((int)a, (char*)b, path); return rc ? rc : sys((c & AT_REMOVEDIR) ? SYS_rmdir : SYS_unlink, (long)path, 0, 0, 0, 0, 0);
    case SYS_rename: return two_paths(AT_FDCWD, (char*)a, AT_FDCWD, (char*)b);
    case SYS_renameat: case SYS_renameat2: return two_paths((int)a, (char*)b, (int)c, (char*)d);
    case SYS_symlink: rc = absolute(AT_FDCWD, (char*)b, path); if (rc) return rc; rc = api->fs_symlink((char*)a, path); c_changed(path); return rc ? -EPERM : 0;
    case SYS_readlink: if (!strcmp((char*)a, "/proc/self/exe")) { size_t l = strlen(self_path); if (l > (size_t)c) l = (size_t)c; memcpy((void*)b, self_path, l); return (long)l; } rc = absolute(AT_FDCWD, (char*)a, path); if (rc) return rc; { char t[512]; if (c_on() && c_plain(path)) return -EINVAL; if (api->fs_readlink(path, t, sizeof(t)) < 0) { if (c_on()) c_no_link(path); return -EINVAL; } size_t l = strlen(t); if (l > (size_t)c) l = (size_t)c; memcpy((void*)b, t, l); return (long)l; }
    case SYS_truncate: rc = absolute(AT_FDCWD, (char*)a, path); return rc ? rc : truncate_path(path, b);
    case SYS_ftruncate: if (!(o = at_fd((int)a))) return -EBADF; return o->type == F_FILE ? truncate_path(o->path, b) : -EINVAL;
    case SYS_getcwd: if (api->cwd_get(path, sizeof(path))) return -ENOENT; if (strlen(path) + 1 > (size_t)b) return -ERANGE; strcpy((char*)a, path); return (long)strlen(path) + 1;
    case SYS_chdir: rc = absolute(AT_FDCWD, (char*)a, path); if (rc) return rc; rc = api->cwd_set(path); return rc == -2 ? -ENOTDIR : rc ? -ENOENT : 0;
    case SYS_fchdir: if (!(o = at_fd((int)a))) return -EBADF; return o->type != F_DIR ? -ENOTDIR : api->cwd_set(o->path) ? -ENOENT : 0;
    case SYS_fsync: case SYS_fdatasync: if (!(o = at_fd((int)a))) return -EBADF; if (o->type == F_FILE) c_sync(o->path); return late();
    case SYS_flock: case SYS_chmod: case SYS_fchmod: case SYS_fchmodat: case SYS_chown: case SYS_fchown: case SYS_lchown: case SYS_fchownat: case SYS_utimensat: case SYS_sync: return 0;
    case SYS_umask: { unsigned old = umask_value; umask_value = (unsigned)a & 0777; return old; }
    case SYS_fork: case SYS_vfork: return do_fork(0);
    case SYS_execve: return do_exec((char*)a, (void*)b, (void*)c);
    case SYS_exit: { struct Thread* t = S->fork ? 0 : current(); if (t) __sdos_resume(&t->back, 1); leave((int)(a & 255) << 8); }
    case SYS_exit_group: leave((int)(a & 255) << 8);
    case SYS_wait4: return do_wait((int)a, (void*)b, (int)c);
    case SYS_kill: if (a != self_pid && a != 0 && a != -self_pid) { if (!end_child((int)a, (int)b)) return 0; if (b) return api->proc_kill((int)a) ? -ESRCH : 0; return -ESRCH; } /* fall through */
    case SYS_tkill: case SYS_tgkill: { long s = n == SYS_tgkill ? c : b; if (s < 0 || s > 64) return -EINVAL; if (s) { pending |= 1UL << (s - 1); (void)deliver(); } return 0; }
    case SYS_rt_sigaction: if (a < 1 || a > 64) return -EINVAL; if (c) memcpy((void*)c, &actions[a], 32); if (b) memcpy(&actions[a], (void*)b, 32); return 0;
    case SYS_rt_sigprocmask: if (c) *(unsigned long*)c = blocked; if (b) { unsigned long m = *(unsigned long*)b; blocked = a == SIG_BLOCK ? blocked | m : a == SIG_UNBLOCK ? blocked & ~m : m; (void)deliver(); } return 0;
    case SYS_rt_sigpending: *(unsigned long*)a = pending & blocked; return 0;
    case SYS_rt_sigsuspend: { unsigned long old = blocked; blocked = *(unsigned long*)a; unsigned tries = 0; while (!deliver()) linger(&tries, 1); blocked = old; return -EINTR; }
    case SYS_pause: { unsigned tries = 0; while (!deliver()) linger(&tries, 1); return -EINTR; }
    case SYS_sigaltstack: case SYS_alarm: case SYS_setitimer: case SYS_getitimer: return 0;
    case SYS_getpid: return self_pid;
    case SYS_getppid: return parent_pid;
    case SYS_gettid: { struct Thread* t = self() ? current() : 0; return t ? t->tid : self_pid; }
    case SYS_set_tid_address: return self_pid;
    case SYS_set_robust_list: { struct Thread* t = self() ? current() : 0; *(t ? &t->robust : &main_robust) = (void*)a; return 0; }
    case SYS_get_robust_list: { struct Thread* t = self() ? current() : 0; if (a && a != (t ? t->tid : self_pid)) return -EPERM; *(void**)b = t ? t->robust : main_robust; *(size_t*)c = 3 * sizeof(long); return 0; }
    case SYS_setpgid: case SYS_setsid: case SYS_setuid: case SYS_setgid: case SYS_setresuid: case SYS_setresgid: case SYS_setgroups: case SYS_getgroups: return 0;
    case SYS_getpgrp: case SYS_getpgid: case SYS_getsid: return self_pid;
    case SYS_getuid: case SYS_geteuid: case SYS_getgid: case SYS_getegid: return 0;
    case SYS_getresuid: case SYS_getresgid: *(unsigned*)a = *(unsigned*)b = *(unsigned*)c = 0; return 0;
    case SYS_clock_gettime: return clock_now((int)a, (void*)b);
    case SYS_clock_getres: if (b) *(struct timespec*)b = (struct timespec){0, 10000000}; return 0;
    case SYS_gettimeofday: { struct timespec t; rc = clock_now(CLOCK_REALTIME, &t); if (!rc && a) *(struct timeval*)a = (struct timeval){t.tv_sec, t.tv_nsec / 1000}; return rc; }
    case SYS_time: { struct timespec t; if (clock_now(CLOCK_REALTIME, &t)) return -EINVAL; if (a) *(long*)a = t.tv_sec; return t.tv_sec; }
    case SYS_nanosleep: { const struct timespec* t = (void*)a; return nap((unsigned long)t->tv_sec * 1000 + (unsigned long)(t->tv_nsec + 999999) / 1000000); }
    case SYS_clock_nanosleep: {
        const struct timespec* t = (void*)c; unsigned long ms = (unsigned long)t->tv_sec * 1000 + (unsigned long)(t->tv_nsec + 999999) / 1000000;
        if (b & TIMER_ABSTIME) { struct timespec now; (void)clock_now((int)a, &now); unsigned long at = (unsigned long)now.tv_sec * 1000 + (unsigned long)now.tv_nsec / 1000000; ms = ms > at ? ms - at : 0; }
        return nap(ms); }
    case SYS_times: { unsigned long t = now_ms() / 10; if (a) { memset((void*)a, 0, 32); *(long*)a = (long)t; } return (long)t; }
    case SYS_getrusage: { memset((void*)b, 0, 144);      /* as the kernel's; musl's has room for more behind it */ unsigned long t = now_ms(); ((struct rusage*)b)->ru_utime = (struct timeval){(time_t)(t / 1000), (long)(t % 1000) * 1000}; return 0; }
    case SYS_getrlimit: ((struct rlimit*)b)->rlim_cur = ((struct rlimit*)b)->rlim_max = a == RLIMIT_NOFILE ? FDS : a == RLIMIT_STACK ? STACK_SIZE : RLIM_INFINITY; return 0;
    case SYS_prlimit64: return d ? sys(SYS_getrlimit, b, d, 0, 0, 0, 0) : 0;
    case SYS_uname: { struct utsname* u = (void*)a; memset(u, 0, sizeof(*u)); strcpy(u->sysname, "SDOS"); strcpy(u->nodename, "sdos"); strcpy(u->release, "1.0"); strcpy(u->version, "SDOS"); strcpy(u->machine, "x86_64"); return 0; }
    case SYS_sysinfo: { struct SystemUsage u; struct sysinfo* i = (void*)a; memset(i, 0, sizeof(*i)); if (api->system_usage(&u, sizeof(u))) return -EIO; i->uptime = (long)(now_ms() / 1000); i->totalram = u.heap_total; i->freeram = u.heap_free; i->mem_unit = 1; i->procs = (unsigned short)u.process_count; return 0; }
    case SYS_getrandom: { usize got = 0; return api->fs_read_area("/dev/urandom", 0, (void*)a, (usize)b, &got) ? -EIO : (long)got; }
    case SYS_sched_yield: rest(); return 0;
    case SYS_sched_getaffinity: if (b < 8) return -EINVAL; *(unsigned long*)c = (1UL << processors()) - 1; return 8;
    case SYS_getcpu: if (a) *(unsigned*)a = 0; if (b) *(unsigned*)b = 0; return 0;
    case SYS_futex: return futex((int*)a, (int)b, (int)c, (void*)d);
    case SYS_socket: case SYS_socketpair: case SYS_connect: case SYS_bind: case SYS_listen: case SYS_accept: case SYS_accept4: case SYS_getsockname: case SYS_getpeername:
    case SYS_sendto: case SYS_recvfrom: case SYS_sendmsg: case SYS_recvmsg: case SYS_shutdown: case SYS_setsockopt: case SYS_getsockopt: return socket_call(n, a, b, c, d, e, f);
    }
    return -ENOSYS;
}
long __sdos_syscall(long n, long a, long b, long c, long d, long e, long f) {
    if (S->stop) park();
    long r = sys(n, a, b, c, d, e, f); service(); hot_tick();
    if (pending & ~blocked) (void)deliver();
    LX_OWN(); return r;
}

#ifndef SDOS_LINUX
/* ---- start ------------------------------------------------------------ */
int main(int, char**, char**);
int __libc_start_main(int (*)(int, char**, char**), int, char**, void (*)(void), void (*)(void), void (*)(void));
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
static void begin(void* p) { long* s = p; __libc_start_main(main, (int)s[0], (char**)(s + 1), 0, 0, 0); }
enum { ENV_MOST = 128 };
/* The variables of SDOS (env_api.h, the scripts in /SDOS/env) in place of ours; who we are is not theirs to say. */
static void system_env(char** env) {
    struct EnvRequest* r; if (!api->env_control || !(r = api->mem_alloc(sizeof(*r)))) return;
    for (unsigned i = 0, k; i < ENV_MOST; i++) {
        r->size = sizeof(*r); r->index = i; if (api->env_control(ENV_LIST, r, sizeof(*r))) break;
        size_t n = strlen(r->name), v = strlen(r->value); if (!strcmp(r->name, "HOME") || !strcmp(r->name, "USER")) continue;
        for (k = 0; env[k] && (strncmp(env[k], r->name, n) || env[k][n] != '='); k++);
        char* s = k < ENV_MOST - 1 ? api->mem_alloc(n + v + 2) : 0; if (!s) break;
        memcpy(s, r->name, n); s[n] = '='; memcpy(s + n + 1, r->value, v + 1); env[k] = s;
    }
    api->mem_free(r);
}
void app_main(const struct KernelApi* given) {
    static char line[PROC_ARGS_MAX], home[96] = "HOME=", user[48] = "USER=", temporary[112] = "TMPDIR="; static char* words[128];
    static char* env[ENV_MOST] = {home, user, temporary, "PATH=/SDOS/TERM/TOOLS:/SDOS/TERM/NETWORK:/SDOS/TERM/CORE:/SDOS/PROGRAMS/SDCUTILS",
                          "TERM=dumb", "SHELL=" BASH_PATH, "LANG=C.UTF-8", 0};
    api = given;
    struct Shared* s = api->mem_alloc(sizeof(*s)); char* stack = api->mem_alloc(STACK_SIZE); char* helper = api->mem_alloc(65536);
    if (!s || !stack || !helper) { api->print("Not enough memory.\n"); return; }
    memset(s, 0, sizeof(*s)); S = s; s->helper_stack = helper; s->next_pid = 100000 + api->proc_getpid() * 64;
    s->tty.c_iflag = ICRNL; s->tty.c_oflag = OPOST | ONLCR; s->tty.c_cflag = CS8 | CREAD | B38400; s->tty.c_lflag = ICANON | ECHO | ECHOE | ISIG | IEXTEN;
    s->tty.c_cc[VMIN] = 1; s->tty.c_cc[VERASE] = 8; s->tty.c_cc[VEOF] = 4; s->tty.c_cc[VINTR] = 3;
    self_pid = api->proc_getpid(); parent_pid = 1; int argc; char* const* argv = words; char* const* envp = env;
    strncpy(line, api->get_command_line(), sizeof(line) - 1);
    if (!strncmp(line, "@sdx:", 5)) {
        uintptr_t x = 0; for (char* q = line + 5; *q; q++) x = x << 4 | (uintptr_t)(*q <= '9' ? *q - '0' : *q - 'a' + 10);
        struct Exec* given_exec = (void*)x; if (given_exec->magic != EXEC_MAGIC) return;
        s->exec = given_exec; self_pid = given_exec->pid; strcpy(self_path, given_exec->path); argv = given_exec->argv; envp = given_exec->envp; for (argc = 0; argv[argc]; argc++);
        for (int i = 0; i < EXEC_FDS; i++) if (given_exec->fd[i].from) {
            fds[i].open = &given_exec->fd[i].open;
        }
    } else {
        static char own[PROC_PATH_MAX] = "program"; struct ProcessInfo* p = api->mem_alloc(sizeof(*p));
        for (usize i = 0; p && api->proc_list(i, p) > 0; i++) if (p->pid == self_pid && p->path[0]) { memcpy(own, p->path, sizeof(own)); own[sizeof(own) - 1] = 0; break; }
        api->mem_free(p); words[0] = own;
        /* Unix-style name: /SDOS/TERM/TOOLS/BASH.BIN is /SDOS/TERM/TOOLS/bash (add_bin finds it). */
        char* base = strrchr(own, '/'); size_t end = strlen(own);
        if (!strncasecmp(own, "/SDOS/", 6) && end > 4 && !strcasecmp(own + end - 4, ".BIN")) { own[end - 4] = 0; for (; *base; base++) if (*base >= 'A' && *base <= 'Z') *base += 32; }
        strcpy(self_path, own); argc = 1 + split(line, words + 1, 126); words[argc] = 0;
        struct UserInfo u; memset(&u, 0, sizeof(u)); if (api->user_control(USER_CURRENT, 0, &u, sizeof(u))) strcpy(u.home, "/");
        strcat(home, u.home); strcat(user, u.name); strcat(temporary, u.home); strcat(temporary, "/.tmp"); if (!api->fs_is_dir(temporary + 7)) (void)api->fs_mkdir(temporary + 7);
        system_env(env);
        struct Open* t = open_new(F_TTY, O_RDWR); if (!t) return;
        t->refs = 3; for (int i = 0; i < 3; i++) fds[i].open = t;
    }
    if (!api->thread_wait || !api->thread_set_tls || api->thread_set_tls(0) || api->thread_set_fault_handler(__sdos_fault)) { api->print("This program needs a newer SDOS kernel.\n"); return; }
    /* The stack a Linux kernel would hand over: argc, argv, envp, auxv. */
    int nenv = 0; while (envp[nenv]) nenv++;
    static unsigned char seed[16]; usize got = 0; (void)api->fs_read_area("/dev/urandom", 0, seed, 16, &got);
    stack_top = (char*)(((uintptr_t)stack + STACK_SIZE) & ~15UL); long* top = (long*)stack_top - ((argc + nenv + 24) | 1) - 1; long* q = top;
    *q++ = argc; for (int i = 0; i < argc; i++) *q++ = (long)argv[i];
    *q++ = 0; for (int i = 0; i < nenv; i++) *q++ = (long)envp[i];
    static Elf64_Phdr parts[2]; parts[1] = (Elf64_Phdr){.p_type = PT_GNU_STACK, .p_memsz = THREAD_STACK}; parts[0] = (Elf64_Phdr){.p_type = PT_TLS, .p_vaddr = (Elf64_Addr)__tls_start, .p_filesz = (Elf64_Xword)(__tls_data_end - __tls_start), .p_memsz = (Elf64_Xword)(__tls_end - __tls_start), .p_align = 64};
    *q++ = 0; *q++ = AT_PHDR; *q++ = (long)parts; *q++ = AT_PHENT; *q++ = sizeof(parts[0]); *q++ = AT_PHNUM; *q++ = 2;
    *q++ = AT_PAGESZ; *q++ = 4096; *q++ = AT_RANDOM; *q++ = (long)seed; *q++ = AT_NULL; *q = 0;
    if (!__sdos_save(&s->leave)) __sdos_on_stack(top, begin, top);
    if (threads || s->saver) return;             /* they still stand on this memory; the system frees it */
    s = S; for (struct Region* r = s->regions.next; r;) { struct Region* next = r->next; api->mem_free(r); r = next; }
    (void)api->thread_set_tls(0); (void)api->thread_set_fault_handler(0); api->mem_free(s->hot.data); api->mem_free(s->helper_stack); api->mem_free(stack); api->mem_free(s);
}
#endif
