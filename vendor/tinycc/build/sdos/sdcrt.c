/* sdcrt.c: runtime for programs compiled by TCC on SDOS (x86_64).

   Installed as /SDOS/PROGRAMS/SDCUTILS/TCC/lib/sdcrt.c; the TCC driver adds
   it to every program it links. Provides:
     _start         entry: calls app_main(api) if defined, else main(argc, argv)
     sdos_api       the KernelApi pointer (see <user_api.h>)
     exit/abort     return to _start, which returns to the shell
     a small libc   <stdio.h> (printf family, puts, putchar, simple FILE I/O),
                    <stdlib.h> (malloc family, atoi, strtol, abs, exit, qsort, getenv),
                    <string.h> (mem*, str*), setjmp/longjmp
   GCC/TCC may also call memcpy/memset/memmove for struct copies. */
#include <stdarg.h>
#include <stddef.h>
#include "user_api.h"
#include "env_api.h"
#include "user_home.h"

const struct KernelApi* sdos_api;

void app_main(const struct KernelApi* api) __attribute__((weak));
int main(int argc, char** argv) __attribute__((weak));

/* setjmp/longjmp: jmp_buf holds rbx rbp r12-r15 rsp rip. */
__asm__(".text\n"
        ".global setjmp\n.global _setjmp\n.global longjmp\n"
        "setjmp:\n_setjmp:\n"
        "  movq %rbx,(%rdi)\n  movq %rbp,8(%rdi)\n  movq %r12,16(%rdi)\n  movq %r13,24(%rdi)\n"
        "  movq %r14,32(%rdi)\n  movq %r15,40(%rdi)\n  leaq 8(%rsp),%rdx\n  movq %rdx,48(%rdi)\n"
        "  movq (%rsp),%rdx\n  movq %rdx,56(%rdi)\n  xorl %eax,%eax\n  ret\n"
        "longjmp:\n"
        "  movl %esi,%eax\n  testl %eax,%eax\n  jnz 1f\n  incl %eax\n1:\n"
        "  movq (%rdi),%rbx\n  movq 8(%rdi),%rbp\n  movq 16(%rdi),%r12\n  movq 24(%rdi),%r13\n"
        "  movq 32(%rdi),%r14\n  movq 40(%rdi),%r15\n  movq 48(%rdi),%rsp\n  jmp *56(%rdi)\n");
int setjmp(long* env);
void longjmp(long* env, int value);

static long exit_jump[8];
static int exit_code;

/* ---- memory and strings ---- */
void* memcpy(void* d, const void* s, size_t n) { unsigned char* a = d; const unsigned char* b = s; while (n--) *a++ = *b++; return d; }
void* memmove(void* d, const void* s, size_t n) {
    unsigned char* a = d; const unsigned char* b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void* memset(void* d, int c, size_t n) { unsigned char* a = d; while (n--) *a++ = (unsigned char)c; return d; }
int memcmp(const void* x, const void* y, size_t n) {
    const unsigned char* a = x; const unsigned char* b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
size_t strlen(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char* a, const char* b, size_t n) {
    for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; }
    return 0;
}
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
char* strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
char* strcat(char* d, const char* s) { strcpy(d + strlen(d), s); return d; }
char* strchr(const char* s, int c) { for (;; s++) { if (*s == (char)c) return (char*)s; if (!*s) return 0; } }
char* strrchr(const char* s, int c) { const char* r = 0; for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char*)r; } }
char* strstr(const char* h, const char* n) { size_t l = strlen(n); for (; *h; h++) if (!strncmp(h, n, l)) return (char*)h; return l ? 0 : (char*)h; }

void* malloc(size_t n) { return sdos_api->mem_alloc(n ? n : 1); }
void free(void* p) { if (p) sdos_api->mem_free(p); }
void* realloc(void* p, size_t n) { if (!p) return malloc(n); if (!n) { free(p); return 0; } return sdos_api->mem_realloc(p, n); }
void* calloc(size_t a, size_t b) { size_t n = a * b; void* p = malloc(n); if (p) memset(p, 0, n); return p; }
char* strdup(const char* s) { size_t n = strlen(s) + 1; char* p = malloc(n); if (p) memcpy(p, s, n); return p; }

long strtol(const char* s, char** end, int base) {
    const char* p = s; long v = 0; int negative = 0, any = 0;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    if (*p == '-' || *p == '+') negative = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; base = 16; }
    else if (base == 0) base = *p == '0' ? 8 : 10;
    for (;; p++) {
        int d = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 10 : *p >= 'A' && *p <= 'Z' ? *p - 'A' + 10 : 99;
        if (d >= base) break;
        v = v * base + d; any = 1;
    }
    if (end) *end = (char*)(any ? p : s);
    return negative ? -v : v;
}
int atoi(const char* s) { return (int)strtol(s, 0, 10); }
/* The next call may change what the last one returned. */
char* getenv(const char* name) {
    static struct EnvRequest r; size_t n = 0;
    if (!name || !sdos_api->env_control) return 0;
    while (name[n]) if (n + 1 < sizeof(r.name)) { r.name[n] = name[n]; n++; } else return 0;
    r.name[n] = 0; r.size = sizeof(r);
    return sdos_api->env_control(ENV_GET, &r, sizeof(r)) ? 0 : r.value;
}
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
void qsort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*)) {
    unsigned char* a = base;
    for (size_t gap = count / 2; gap; gap /= 2)
        for (size_t i = gap; i < count; i++)
            for (size_t j = i; j >= gap && compare(a + (j - gap) * size, a + j * size) > 0; j -= gap)
                for (size_t k = 0; k < size; k++) { unsigned char t = a[(j - gap) * size + k]; a[(j - gap) * size + k] = a[j * size + k]; a[j * size + k] = t; }
}

/* ---- output ---- */
static char line[256]; static int line_used;
static void flush_line(void) { if (line_used) { line[line_used] = 0; sdos_api->print(line); line_used = 0; } }
static void out_char(char c) { if (!c) return; line[line_used++] = c; if (c == '\n' || line_used == 255) flush_line(); }

struct Out { char* buffer; size_t size, used; int to_screen; };
static void put(struct Out* o, char c) {
    if (o->to_screen) out_char(c);
    else if (o->used + 1 < o->size) o->buffer[o->used] = c;
    o->used++;
}
static void put_padded(struct Out* o, const char* s, int n, int width, int left, char pad) {
    if (!left) for (int i = n; i < width; i++) put(o, pad);
    for (int i = 0; i < n; i++) put(o, s[i]);
    if (left) for (int i = n; i < width; i++) put(o, ' ');
}
static int format(struct Out* o, const char* f, va_list ap) {
    for (; *f; f++) {
        if (*f != '%') { put(o, *f); continue; }
        f++;
        int left = 0, zero = 0, width = 0, precision = -1, longs = 0;
        for (;; f++) { if (*f == '-') left = 1; else if (*f == '0') zero = 1; else if (*f != '+' && *f != ' ' && *f != '#') break; }
        if (*f == '*') { width = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') { f++; precision = 0; if (*f == '*') { precision = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') precision = precision * 10 + *f++ - '0'; }
        while (*f == 'l' || *f == 'z' || *f == 'h') { if (*f != 'h') longs++; f++; }
        char text[64]; int n = 0; char c = *f;
        if (!c) break;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'p' || c == 'o') {
            unsigned long u; int negative = 0;
            if (c == 'p') { u = (unsigned long)va_arg(ap, void*); text[n++] = '0'; text[n++] = 'x'; }
            else if (c == 'd' || c == 'i') { long v = longs ? va_arg(ap, long) : va_arg(ap, int); negative = v < 0; u = negative ? 0UL - (unsigned long)v : (unsigned long)v; }
            else u = longs ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            unsigned base = c == 'o' ? 8 : (c == 'd' || c == 'i' || c == 'u') ? 10 : 16;
            const char* digits = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char rev[24]; int r = 0; do { rev[r++] = digits[u % base]; u /= base; } while (u);
            if (negative) { if (zero && !left) { put(o, '-'); width--; } else text[n++] = '-'; }
            while (r) text[n++] = rev[--r];
            put_padded(o, text, n, width, left, zero && !left ? '0' : ' ');
        } else if (c == 'c') { text[0] = (char)va_arg(ap, int); put_padded(o, text, 1, width, left, ' '); }
        else if (c == 's') {
            const char* s = va_arg(ap, const char*); if (!s) s = "(null)";
            int len = 0; while (s[len] && (precision < 0 || len < precision)) len++;
            put_padded(o, s, len, width, left, ' ');
        } else if (c == 'f' || c == 'g' || c == 'e') {
            double v = va_arg(ap, double);
            if (precision < 0) precision = 6;
            if (v < 0) { text[n++] = '-'; v = -v; }
            double scale = 1; for (int i = 0; i < precision; i++) scale *= 10;
            unsigned long whole = (unsigned long)v, frac = (unsigned long)((v - (double)whole) * scale + 0.5);
            if ((double)frac >= scale) { whole++; frac = 0; }
            char rev[24]; int r = 0; do { rev[r++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
            while (r) text[n++] = rev[--r];
            if (precision) {
                text[n++] = '.';
                for (int i = precision - 1; i >= 0; i--) { text[n + i] = (char)('0' + frac % 10); frac /= 10; }
                n += precision;
            }
            put_padded(o, text, n, width, left, ' ');
        } else put(o, c);
    }
    if (!o->to_screen && o->size) o->buffer[o->used < o->size ? o->used : o->size - 1] = 0;
    return (int)o->used;
}
int vsnprintf(char* b, size_t n, const char* f, va_list ap) { struct Out o = {b, n, 0, 0}; return format(&o, f, ap); }
int snprintf(char* b, size_t n, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, n, f, ap); va_end(ap); return r; }
int sprintf(char* b, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, 1 << 30, f, ap); va_end(ap); return r; }
int vprintf(const char* f, va_list ap) { struct Out o = {0, 0, 0, 1}; return format(&o, f, ap); }
int printf(const char* f, ...) { va_list ap; va_start(ap, f); int r = vprintf(f, ap); va_end(ap); return r; }
int putchar(int c) { out_char((char)c); return c; }
int puts(const char* s) { while (*s) out_char(*s++); out_char('\n'); return 0; }
int getchar(void) { flush_line(); return sdos_api->read_char ? (unsigned char)sdos_api->read_char() : -1; }

/* ---- whole-file helpers (<stdio.h> FILE is read/written in one go;
   paths without a leading / are in the home folder) ---- */
struct SdFile { char path[FS_NAME_MAX]; unsigned char* data; size_t size, capacity, position; int writing; };
typedef struct SdFile FILE;
FILE* fopen(const char* path, const char* mode) {
    FILE* f = calloc(1, sizeof(FILE)); if (!f) return 0;
    /* "~/x" is in the home folder, relative "x" in the current folder (CD). */
    size_t n = 0;
    if (path[0] != '/') {
        int folder = path[0] != '~' && sdos_api->cwd_get && sdos_api->cwd_get(f->path, FS_NAME_MAX) == 0;
        if (folder && strcmp(f->path, "/") == 0) f->path[0] = 0;
        else if (!folder && sdos_expand_home_for(sdos_api, "~", f->path, FS_NAME_MAX)) strcpy(f->path, "");
        n = strlen(f->path); f->path[n++] = '/';
        if (path[0] == '~') { path++; if (*path == '/') path++; }
    }
    for (size_t i = 0; path[i] && n + 1 < FS_NAME_MAX; i++) f->path[n++] = path[i];
    f->writing = mode[0] == 'w' || mode[0] == 'a';
    if (mode[0] != 'w') {
        usize size = 0;
        if (sdos_api->fs_get_file_size(f->path, &size)) { if (mode[0] == 'r') { free(f); return 0; } size = 0; }
        f->data = malloc(size + 1); f->capacity = size + 1;
        for (usize done = 0; done < size;) {
            usize want = size - done, got = 0; if (want > FS_IO_MAX) want = FS_IO_MAX;
            if (sdos_api->fs_read_area(f->path, done, f->data + done, want, &got) || !got) { free(f->data); free(f); return 0; }
            done += got;
        }
        f->size = size;
        if (mode[0] == 'a') f->position = size;
    }
    return f;
}
size_t fread(void* p, size_t size, size_t count, FILE* f) {
    size_t want = size * count; if (want > f->size - f->position) want = f->size - f->position;
    memcpy(p, f->data + f->position, want); f->position += want;
    return size ? want / size : 0;
}
size_t fwrite(const void* p, size_t size, size_t count, FILE* f) {
    size_t n = size * count, end = f->position + n;
    if (end > f->capacity) { size_t c = f->capacity ? f->capacity * 2 : 1024; while (c < end) c *= 2; unsigned char* g = realloc(f->data, c); if (!g) return 0; f->data = g; f->capacity = c; }
    memcpy(f->data + f->position, p, n); f->position = end; if (end > f->size) f->size = end;
    return count;
}
int fgetc(FILE* f) { return f->position < f->size ? f->data[f->position++] : -1; }
int fputc(int c, FILE* f) { unsigned char b = (unsigned char)c; return fwrite(&b, 1, 1, f) ? c : -1; }
int fputs(const char* s, FILE* f) { return fwrite(s, 1, strlen(s), f) ? 0 : -1; }
char* fgets(char* s, int n, FILE* f) {
    int i = 0; while (i + 1 < n) { int c = fgetc(f); if (c < 0) break; s[i++] = (char)c; if (c == '\n') break; }
    if (!i) return 0; s[i] = 0; return s;
}
int fprintf(FILE* f, const char* fmt, ...) {
    char buffer[1024]; va_list ap; va_start(ap, fmt); int n = vsnprintf(buffer, sizeof(buffer), fmt, ap); va_end(ap);
    fputs(buffer, f); return n;
}
int fclose(FILE* f) {
    int rc = 0;
    if (f->writing) {
        size_t done = 0;
        do {
            size_t n = f->size - done; if (n > FS_IO_MAX) n = FS_IO_MAX;
            if (done ? sdos_api->fs_append_file(f->path, f->data + done, n) : sdos_api->fs_write_file(f->path, f->data ? f->data : (unsigned char*)"", n)) { rc = -1; break; }
            done += n;
        } while (done < f->size);
    }
    free(f->data); free(f); return rc;
}
int feof(FILE* f) { return f->position >= f->size; }
int fseek(FILE* f, long offset, int whence) { long base = whence == 0 ? 0 : whence == 1 ? (long)f->position : (long)f->size; if (base + offset < 0) return -1; f->position = (size_t)(base + offset); return 0; }
long ftell(FILE* f) { return (long)f->position; }
int remove(const char* path) { return sdos_api->fs_delete_file(path) ? -1 : 0; }

/* ---- process ---- */
void exit(int code) { flush_line(); exit_code = code; longjmp(exit_jump, 1); }
void abort(void) { puts("abort"); exit(134); }

void _start(const struct KernelApi* api) {
    static char text[PROC_ARGS_MAX + 1]; static char* argv[64];
    sdos_api = api; line_used = 0;
    if (setjmp(exit_jump)) { flush_line(); return; }
    if (app_main) { app_main(api); flush_line(); return; }
    if (!main) { api->print("sdcrt: program has neither main() nor app_main()\n"); return; }
    int argc = 0; size_t n = 0;
    const char* args = api->get_command_line ? api->get_command_line() : "";
    argv[argc++] = "program";
    while (*args && argc < 63) {
        while (*args == ' ') args++;
        if (!*args) break;
        argv[argc++] = text + n;
        while (*args && *args != ' ' && n < PROC_ARGS_MAX) text[n++] = *args++;
        text[n++] = 0;
    }
    argv[argc] = 0;
    exit_code = main(argc, argv);
    flush_line();
}
