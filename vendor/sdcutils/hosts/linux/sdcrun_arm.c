/* sdcrun for arm32 apps: runs an SDOS arm32 app (SDCASM, SDCC) under
   qemu-arm, to test compiler output without booting SDOS.

     qemu-arm sdcrun-arm HELLO.bin [arguments...]

   There is no arm Linux C library here, so this is a freestanding program
   with its own system calls (clang --target=arm-none-eabi, lld, libgcc; see
   sdcutils_build.sh). It loads the ELF32 image as the SDOS loader does
   (kernel/core/library/library.c) and offers the console, files, memory,
   time and the command line. Built with -DSDC_ABI_HOST it is the host of
   tests/abi instead. */
#include "user_api.h"

static long sys(long n, long a, long b, long c, long d, long e, long f) {
    register long r7 __asm__("r7") = n; register long r0 __asm__("r0") = a; register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c; register long r3 __asm__("r3") = d; register long r4 __asm__("r4") = e; register long r5 __asm__("r5") = f;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
    return r0;
}
#define SYS1(n, a) sys(n, (long)(a), 0, 0, 0, 0, 0)
#define SYS2(n, a, b) sys(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define SYS3(n, a, b, c) sys(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
static void quit(int code) { SYS1(248, code); for (;;) {} }
void* memcpy(void* d, const void* s, usize n) { u8* a = d; const u8* b = s; while (n--) *a++ = *b++; return d; }
void* memset(void* d, int v, usize n) { u8* a = d; while (n--) *a++ = (u8)v; return d; }
static usize length(const char* s) { usize n = 0; while (s[n]) n++; return n; }
static void put(int fd, const char* s) { SYS3(4, fd, s, length(s)); }
static void* map(usize n) { return (void*)sys(192, 0, (long)n, 7, 0x22, -1, 0); }   /* mmap2, read/write/execute, private, anonymous */

#ifdef SDC_ABI_HOST
#include "abi.h"
void out(const char* name, u64 value) {
    char line[128]; usize n = 0;
    while (name[n]) { line[n] = name[n]; n++; }
    line[n++] = ' ';
    for (int k = 60; k >= 0; k -= 4) line[n++] = "0123456789abcdef"[(value >> k) & 15];
    line[n++] = '\n'; line[n] = 0;
    put(1, line);
}
void start_c(long* stack) { (void)stack; run(); quit(0); }
#else
static char command_line[4096];
static u8 color = 7;
static void api_print(const char* s) { put(1, s); }
static void api_put_char(char c) { SYS3(4, 1, &c, 1); }
static char api_read_char(void) { char c; return SYS3(3, 0, &c, 1) == 1 ? c : 0; }
static char api_read_char_nonblock(void) { return 0; }
static void api_set_color(u8 c) { color = c; }
static u8 api_get_color(void) { return color; }
static int read_file(const char* path, void* data, usize max, usize* out) {
    long fd = SYS3(5, path, 0, 0); if (fd < 0) return -1;
    usize at = 0; long n;
    while (at < max && (n = SYS3(3, fd, (char*)data + at, max - at)) > 0) at += (usize)n;
    SYS1(6, fd);
    if (out) *out = at;
    return 0;
}
static int write_mode(const char* path, const void* data, usize size, int flags) {
    long fd = SYS3(5, path, flags, 0666); if (fd < 0) return -1;
    long n = SYS3(4, fd, data, size); SYS1(6, fd);
    return n == (long)size ? 0 : -1;
}
static int api_fs_write_file(const char* path, const void* data, usize size) { return write_mode(path, data, size, 01 | 0100 | 01000); }
static int api_fs_append_file(const char* path, const void* data, usize size) { return write_mode(path, data, size, 01 | 0100 | 02000); }
static int api_fs_delete_file(const char* path) { return SYS1(10, path) ? -1 : 0; }
static int api_fs_mkdir(const char* path) { return SYS2(39, path, 0777) ? -1 : 0; }
static int api_fs_rmdir(const char* path) { return SYS1(40, path) ? -1 : 0; }
static int api_fs_rename(const char* a, const char* b) { return SYS2(38, a, b) ? -1 : 0; }
static int mode_of(const char* path, usize* size) {   /* stat64 */
    u32 s[32]; if (SYS2(195, path, s)) return 0;
    if (size) *size = s[12];
    return (int)(s[4] & 0170000);
}
static int api_fs_is_dir(const char* path) { return mode_of(path, 0) == 0040000; }
static int api_fs_is_file(const char* path) { return mode_of(path, 0) == 0100000; }
static int api_fs_get_file_size(const char* path, usize* out) { return mode_of(path, out) == 0100000 ? 0 : -1; }
static const char* api_get_command_line(void) { return command_line; }
static int api_proc_getpid(void) { return (int)SYS1(20, 0); }
static void* api_mem_alloc(usize n) { u32* p = map(n + 8); if ((u32)p > 0xfffff000u) return 0; p[0] = n; return p + 2; }
static void api_mem_free(void* p) { if (p) SYS2(91, (u32*)p - 2, ((u32*)p)[-2] + 8); }
static void* api_mem_realloc(void* p, usize n) {
    void* q = api_mem_alloc(n); if (!q || !p) return q;
    usize old = ((u32*)p)[-2]; memcpy(q, p, old < n ? old : n); api_mem_free(p);
    return q;
}
static void api_yield(void) { SYS1(158, 0); }
static u32 api_uptime_ms(void) { u32 t[2] = {0, 0}; SYS2(263, 1, t); return t[0] * 1000u + t[1] / 1000000u; }
static int api_cwd_get(char* out, usize size) { return SYS2(183, out, size) > 0 ? 0 : -1; }
static int api_cwd_set(const char* path) { return SYS1(12, path) ? -1 : 0; }
static void api_unsupported(void) { put(2, "\nsdcrun-arm: the app called a KernelApi function that is not provided here\n"); quit(70); }

static u32 r32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u32 r16(const u8* p) { return p[0] | (u32)p[1] << 8; }
static void add32(u8* p, u32 v) { v += r32(p); p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static void bad(const char* why) { put(2, "sdcrun-arm: "); put(2, why); put(2, "\n"); quit(1); }
static void* load(const u8* file, usize n) {
    if (n < 52 || r32(file) != 0x464c457f || file[4] != 1 || r16(file + 18) != 40 || (r16(file + 16) != 2 && r16(file + 16) != 3)) bad("not an SDOS arm32 app");
    u32 offset = r32(file + 32), stride = r16(file + 46), count = r16(file + 48), end = 0;
    if (offset > n || stride < 40 || stride * count > n - offset || r16(file + 50) >= count) bad("bad section table");
    for (u32 i = 0; i < count; i++) {
        const u8* s = file + offset + i * stride;
        if (!(r32(s + 8) & 2)) continue;
        if (r32(s + 32) && (r32(s + 12) & (r32(s + 32) - 1))) bad("misaligned section");
        if (r32(s + 12) + r32(s + 20) > end) end = r32(s + 12) + r32(s + 20);
    }
    u8* base = map(end + 4096);
    for (u32 i = 0; i < count; i++) {
        const u8* s = file + offset + i * stride;
        if ((r32(s + 8) & 2) && r32(s + 4) != 8) memcpy(base + r32(s + 12), file + r32(s + 16), r32(s + 20));
    }
    for (u32 i = 0; i < count; i++) {
        const u8* s = file + offset + i * stride;
        if (r32(s + 4) != 9 || !(r32(file + offset + r32(s + 28) * stride + 8) & 2)) continue;
        const u8* symbols = file + r32(file + offset + r32(s + 24) * stride + 16);
        for (u32 j = 0; j < r32(s + 20); j += 8) {
            const u8* r = file + r32(s + 16) + j; u32 at = r32(r), type = r[4], section = r16(symbols + (r32(r + 4) >> 8) * 16 + 14);
            if (type == 40) continue;
            if (!section || at > end - 4) bad("bad relocation");
            if (type == 2) { if (section != 0xfff1) add32(base + at, (u32)base); }
            else if (type != 3 && type != 28 && type != 29 && type != 42) bad("unsupported relocation type");
        }
    }
    SYS3(0xf0002, base, base + end, 0);   /* cacheflush */
    if (r32(file + 24) & 3 || r32(file + 24) >= end) bad("bad entry address");
    return base + r32(file + 24);
}
void start_c(long* stack) {
    int argc = (int)stack[0]; char** argv = (char**)(stack + 1);
    if (argc < 2) { put(2, "usage: sdcrun-arm APP.bin [arguments...]\n"); quit(2); }
    usize size = 0, got = 0, at = 0;
    if (api_fs_get_file_size(argv[1], &size)) bad("cannot open the app");
    u8* file = map(size + 1);
    if (read_file(argv[1], file, size, &got) || got != size) bad("cannot read the app");
    for (int i = 2; i < argc; i++) {
        usize k = length(argv[i]);
        if (at + k + 2 >= sizeof(command_line)) break;
        if (at) command_line[at++] = ' ';
        memcpy(command_line + at, argv[i], k); at += k;
    }
    static struct KernelApi api;
    void** slots = (void**)&api;
    for (usize i = 0; i < sizeof(api) / sizeof(void*); i++) slots[i] = (void*)api_unsupported;
    api.print = api_print; api.put_char = api_put_char; api.read_char = api_read_char; api.read_char_nonblock = api_read_char_nonblock;
    api.set_color = api_set_color; api.get_color = api_get_color;
    api.fs_read_file = read_file; api.fs_write_file = api_fs_write_file; api.fs_append_file = api_fs_append_file;
    api.fs_delete_file = api_fs_delete_file; api.fs_mkdir = api_fs_mkdir; api.fs_rmdir = api_fs_rmdir;
    api.fs_rename = api_fs_rename; api.fs_is_dir = api_fs_is_dir; api.fs_is_file = api_fs_is_file; api.fs_get_file_size = api_fs_get_file_size;
    api.get_command_line = api_get_command_line; api.proc_getpid = api_proc_getpid;
    api.mem_alloc = api_mem_alloc; api.mem_realloc = api_mem_realloc; api.mem_free = api_mem_free;
    api.yield = api_yield; api.uptime_ms = api_uptime_ms; api.cwd_get = api_cwd_get; api.cwd_set = api_cwd_set;
    void (*entry)(const struct KernelApi*) = (void (*)(const struct KernelApi*))load(file, size);
    entry(&api);
    quit(0);
}
#endif
__asm__(".global _start\n_start:\n    mov r0, sp\n    bic sp, sp, #7\n    b start_c\n");
