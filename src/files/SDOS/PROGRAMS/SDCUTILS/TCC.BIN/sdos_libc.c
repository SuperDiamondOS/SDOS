/* Minimal hosted C library for ported compilers (TinyCC) on SDOS x86_64.

   The vendor code is compiled against glibc's headers (declarations only), so
   every function here keeps the glibc x86_64 ABI: FILE is opaque to callers,
   errno is reached through __errno_location, jmp_buf's first 8 words hold
   the registers, struct tm/timeval have the standard layout.

   Files: open() reads the whole file into memory; writes are buffered and
   stored on close() with fs_write_file/fs_append_file in FS_IO_MAX chunks.
   SDOS has no working directory: "~/x" and relative paths ("x") are taken
   from the user's home folder (/home/<user>), which the user can write. stdout/stderr go to the app's output (terminal or capture). */
#include <stdarg.h>
#include "user_api.h"
#include "user_home.h"
#include "env_api.h"
#include "sdos_libc.h"

typedef unsigned long size_t;
typedef long ssize_t;
typedef long off_t;
typedef long time_t;

const struct KernelApi* sdos_api;

/* ---- errno, exit ----------------------------------------------------- */
static int errno_value;
int* __errno_location(void) { return &errno_value; }
#define E_NOENT 2
#define E_BADF 9
#define E_NOMEM 12
#define E_INVAL 22
#define E_MFILE 24
#define E_NOSYS 38

static long jump_slot[8];
static int exit_status;
int _setjmp(long* env);
int setjmp(long* env);
void longjmp(long* env, int value) __attribute__((noreturn));
__asm__(".pushsection .text.sdos_setjmp,\"ax\",@progbits\n"
        ".globl _setjmp\n.globl setjmp\n.globl __sigsetjmp\n.globl longjmp\n.globl _longjmp\n"
        "_setjmp:\nsetjmp:\n__sigsetjmp:\n"
        "  mov %rbx,(%rdi)\n  mov %rbp,8(%rdi)\n  mov %r12,16(%rdi)\n  mov %r13,24(%rdi)\n"
        "  mov %r14,32(%rdi)\n  mov %r15,40(%rdi)\n  lea 8(%rsp),%rdx\n  mov %rdx,48(%rdi)\n"
        "  mov (%rsp),%rdx\n  mov %rdx,56(%rdi)\n  xor %eax,%eax\n  ret\n"
        "longjmp:\n_longjmp:\n"
        "  mov %esi,%eax\n  test %eax,%eax\n  jnz 1f\n  inc %eax\n1:\n"
        "  mov (%rdi),%rbx\n  mov 8(%rdi),%rbp\n  mov 16(%rdi),%r12\n  mov 24(%rdi),%r13\n"
        "  mov 32(%rdi),%r14\n  mov 40(%rdi),%r15\n  mov 48(%rdi),%rsp\n  jmp *56(%rdi)\n"
        ".popsection\n");

/* ---- memory and strings ---------------------------------------------- */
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
void* memchr(const void* s, int c, size_t n) { const unsigned char* p = s; for (; n; n--, p++) if (*p == (unsigned char)c) return (void*)p; return 0; }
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
char* strpbrk(const char* s, const char* set) { for (; *s; s++) if (strchr(set, *s)) return (char*)s; return 0; }
char* strstr(const char* h, const char* n) {
    size_t l = strlen(n); if (!l) return (char*)h;
    for (; *h; h++) if (!strncmp(h, n, l)) return (char*)h;
    return 0;
}

void* malloc(size_t n) { void* p = sdos_api->mem_alloc(n ? n : 1); if (!p) errno_value = E_NOMEM; return p; }
void free(void* p) { if (p) sdos_api->mem_free(p); }
void* realloc(void* p, size_t n) {
    if (!p) return malloc(n);
    if (!n) { free(p); return 0; }
    void* r = sdos_api->mem_realloc(p, n); if (!r) errno_value = E_NOMEM; return r;
}
void* calloc(size_t a, size_t b) { size_t n = a * b; if (b && n / b != a) return 0; void* p = malloc(n); if (p) memset(p, 0, n); return p; }
char* strdup(const char* s) { size_t n = strlen(s) + 1; char* p = malloc(n); if (p) memcpy(p, s, n); return p; }

static int is_space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static int digit_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}
static unsigned long long parse_unsigned(const char* s, char** end, int base, int* negative, int* overflow) {
    const char* p = s; unsigned long long v = 0; int any = 0;
    *negative = 0; *overflow = 0;
    while (is_space(*p)) p++;
    if (*p == '-' || *p == '+') *negative = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && digit_value(p[2]) < 16) { p += 2; base = 16; }
    else if ((base == 0 || base == 2) && p[0] == '0' && (p[1] == 'b' || p[1] == 'B') && digit_value(p[2]) < 2) { p += 2; base = 2; }
    else if (base == 0) base = *p == '0' ? 8 : 10;
    for (;; p++) {
        int d = digit_value(*p); if (d >= base) break;
        if (v > (~0ULL - (unsigned)d) / (unsigned)base) *overflow = 1;
        v = v * (unsigned)base + (unsigned)d; any = 1;
    }
    if (end) *end = (char*)(any ? p : s);
    return v;
}
unsigned long long strtoull(const char* s, char** e, int b) { int n, o; unsigned long long v = parse_unsigned(s, e, b, &n, &o); if (o) { errno_value = 34; return ~0ULL; } return n ? 0 - v : v; }
unsigned long strtoul(const char* s, char** e, int b) { return (unsigned long)strtoull(s, e, b); }
long long strtoll(const char* s, char** e, int b) {
    int n, o; unsigned long long v = parse_unsigned(s, e, b, &n, &o);
    if (o || v > (n ? 0x8000000000000000ULL : 0x7fffffffffffffffULL)) { errno_value = 34; return n ? (long long)0x8000000000000000ULL : 0x7fffffffffffffffLL; }
    return n ? -(long long)v : (long long)v;
}
long strtol(const char* s, char** e, int b) { return (long)strtoll(s, e, b); }
long __isoc23_strtol(const char* s, char** e, int b) { return strtol(s, e, b); }
unsigned long __isoc23_strtoul(const char* s, char** e, int b) { return strtoul(s, e, b); }
unsigned long long __isoc23_strtoull(const char* s, char** e, int b) { return strtoull(s, e, b); }
long long __isoc23_strtoll(const char* s, char** e, int b) { return strtoll(s, e, b); }
int atoi(const char* s) { return (int)strtol(s, 0, 10); }
long atol(const char* s) { return strtol(s, 0, 10); }

/* ---- floating point --------------------------------------------------- */
long double ldexpl(long double x, int e) {
    long double r;
    __asm__("fscale" : "=t"(r) : "0"(x), "u"((long double)e));
    return r;
}
double ldexp(double x, int e) { return (double)ldexpl(x, e); }
static long double power10(int e) {
    static const long double table[] = {1e1L, 1e2L, 1e4L, 1e8L, 1e16L, 1e32L, 1e64L, 1e128L, 1e256L, 1e512L, 1e1024L, 1e2048L, 1e4096L};
    long double r = 1.0L; int negative = e < 0; unsigned u = negative ? 0U - (unsigned)e : (unsigned)e;
    for (unsigned i = 0; u && i < sizeof(table) / sizeof(table[0]); i++, u >>= 1) if (u & 1) r *= table[i];
    if (u) r = negative ? 0.0L : 1.0L / 0.0L;
    return negative ? 1.0L / r : r;
}
long double strtold(const char* s, char** end) {
    const char* p = s; int negative = 0;
    while (is_space(*p)) p++;
    if (*p == '-' || *p == '+') negative = *p++ == '-';
    if ((p[0] | 32) == 'i' && (p[1] | 32) == 'n' && (p[2] | 32) == 'f') {
        p += 3; if ((p[0] | 32) == 'i') p += 5;
        if (end) *end = (char*)p;
        return negative ? -1.0L / 0.0L : 1.0L / 0.0L;
    }
    if ((p[0] | 32) == 'n' && (p[1] | 32) == 'a' && (p[2] | 32) == 'n') { if (end) *end = (char*)p + 3; return 0.0L / 0.0L; }
    if (p[0] == '0' && (p[1] | 32) == 'x') {
        /* Hex float: mantissa bits, then a binary exponent. */
        const char* q = p + 2; unsigned long long m = 0; int shift = 0, any = 0, seen_point = 0;
        for (;; q++) {
            if (*q == '.' && !seen_point) { seen_point = 1; continue; }
            int d = digit_value(*q); if (d >= 16) break; any = 1;
            if (m >> 60) { if (!seen_point) shift += 4; } else { m = m * 16 + (unsigned)d; if (seen_point) shift -= 4; }
        }
        if (!any) { if (end) *end = (char*)s; return 0; }
        if ((*q | 32) == 'p') { char* e2; long e = strtol(q + 1, &e2, 10); if (e2 != q + 1) { shift += (int)e; q = e2; } }
        if (end) *end = (char*)q;
        long double v = ldexpl((long double)m, shift); return negative ? -v : v;
    }
    unsigned long long mantissa = 0; int digits = 0, exponent = 0, any = 0, seen_point = 0;
    for (;; p++) {
        if (*p == '.' && !seen_point) { seen_point = 1; continue; }
        if (*p < '0' || *p > '9') break;
        any = 1;
        if (digits < 19) { mantissa = mantissa * 10 + (unsigned)(*p - '0'); if (mantissa) digits++; if (seen_point) exponent--; }
        else if (!seen_point) exponent++;
    }
    if (!any) { if (end) *end = (char*)s; return 0; }
    if ((*p | 32) == 'e') {
        char* e2; long e = strtol(p + 1, &e2, 10);
        if (e2 != p + 1) { if (e > 100000) e = 100000; if (e < -100000) e = -100000; exponent += (int)e; p = e2; }
    }
    if (end) *end = (char*)p;
    long double v = (long double)mantissa;
    if (exponent < -4900) { v *= power10(-4900); exponent += 4900; }
    v *= power10(exponent);
    return negative ? -v : v;
}
double strtod(const char* s, char** e) { return (double)strtold(s, e); }
float strtof(const char* s, char** e) { return (float)strtold(s, e); }
double atof(const char* s) { return strtod(s, 0); }

/* ---- formatted output ------------------------------------------------- */
struct Sink { char* buffer; size_t size, used; void (*flush)(struct Sink*, const char*, size_t); void* context; };
static void sink_put(struct Sink* s, const char* text, size_t n) {
    if (s->flush) { s->flush(s, text, n); s->used += n; return; }
    for (size_t i = 0; i < n; i++, s->used++) if (s->size && s->used + 1 < s->size) s->buffer[s->used] = text[i];
}
static void sink_pad(struct Sink* s, char c, int n) { while (n-- > 0) sink_put(s, &c, 1); }
static int format_float(char* out, long double v, int precision, char kind, int alt) {
    int n = 0;
    if (v != v) { memcpy(out, "nan", 3); return 3; }
    if (v < 0) { out[n++] = '-'; v = -v; }
    if (v > 1e4930L) { memcpy(out + n, "inf", 3); return n + 3; }
    if (precision < 0) precision = 6;
    if (precision > 30) precision = 30;
    int exponent = 0;
    if (v != 0) { while (v >= 10.0L) { v /= 10.0L; exponent++; } while (v < 1.0L) { v *= 10.0L; exponent--; } }
    char lower = kind | 32;
    int use_exp = lower == 'e';
    if (lower == 'g') {
        int p = precision ? precision : 1;
        use_exp = exponent < -4 || exponent >= p;
        precision = use_exp ? p - 1 : p - 1 - exponent;
        if (precision < 0) precision = 0;
    }
    /* digits of v * 10^exponent rounded to `precision` places */
    char digits[64]; int count = use_exp ? precision + 1 : exponent + 1 + precision;
    if (count > 60) count = 60;
    long double r = v;
    if (count < 0) count = 0;
    for (int i = 0; i < count; i++) { int d = (int)r; if (d > 9) d = 9; digits[i] = (char)('0' + d); r = (r - d) * 10.0L; }
    if (r >= 5.0L) {
        int i = count - 1;
        for (; i >= 0; i--) { if (digits[i] == '9') digits[i] = '0'; else { digits[i]++; break; } }
        if (i < 0) { memmove(digits + 1, digits, (size_t)count); digits[0] = '1'; exponent++; if (!use_exp) count++; }
    }
    if (use_exp) {
        out[n++] = count ? digits[0] : '0';
        int frac = count - 1;
        if (lower == 'g' && !alt) while (frac > 0 && digits[frac] == '0') frac--;
        if (frac > 0 || alt) out[n++] = '.';
        for (int i = 1; i <= frac; i++) out[n++] = digits[i];
        out[n++] = kind == 'E' || kind == 'G' ? 'E' : 'e';
        out[n++] = exponent < 0 ? '-' : '+';
        int e = exponent < 0 ? -exponent : exponent;
        if (e >= 1000) out[n++] = (char)('0' + e / 1000 % 10);
        if (e >= 100) out[n++] = (char)('0' + e / 100 % 10);
        out[n++] = (char)('0' + e / 10 % 10); out[n++] = (char)('0' + e % 10);
        return n;
    }
    int whole = exponent + 1; int i = 0;
    if (whole <= 0) out[n++] = '0';
    for (; i < whole; i++) out[n++] = i < count ? digits[i] : '0';
    int frac = precision;
    if (lower == 'g' && !alt) { while (frac > 0 && (whole + frac - 1 >= count || (whole + frac - 1 >= 0 && digits[whole + frac - 1] == '0'))) frac--; }
    if (frac > 0 || alt) out[n++] = '.';
    for (int k = 0; k < frac; k++) { int at = whole + k; out[n++] = at < 0 ? '0' : at < count ? digits[at] : '0'; }
    return n;
}
static int format_core(struct Sink* sink, const char* f, va_list ap) {
    for (; *f; f++) {
        if (*f != '%') { const char* start = f; while (f[1] && f[1] != '%') f++; sink_put(sink, start, (size_t)(f - start + 1)); continue; }
        f++;
        int left = 0, plus = 0, space = 0, zero = 0, alt = 0, width = 0, precision = -1, size = 0;
        for (;; f++) {
            if (*f == '-') left = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1;
            else if (*f == '0') zero = 1; else if (*f == '#') alt = 1; else break;
        }
        if (*f == '*') { width = va_arg(ap, int); if (width < 0) { left = 1; width = -width; } f++; }
        else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') {
            f++; precision = 0;
            if (*f == '*') { precision = va_arg(ap, int); f++; }
            else while (*f >= '0' && *f <= '9') precision = precision * 10 + *f++ - '0';
        }
        for (;; f++) {
            if (*f == 'l') size++; else if (*f == 'h') size--; else if (*f == 'z' || *f == 't' || *f == 'j') size = 2;
            else if (*f == 'L') size = 3; else break;
        }
        char c = *f, text[80]; int n = 0; const char* str = text; char prefix[3] = {0}; int prefix_len = 0;
        if (!c) break;
        if (c == 'd' || c == 'i') {
            long long v = size >= 2 ? va_arg(ap, long long) : size == 1 ? va_arg(ap, long) : va_arg(ap, int);
            if (size == -1) v = (short)v; else if (size < -1) v = (signed char)v;
            unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v;
            if (v < 0) prefix[prefix_len++] = '-'; else if (plus) prefix[prefix_len++] = '+'; else if (space) prefix[prefix_len++] = ' ';
            char rev[24]; int r = 0; do { rev[r++] = (char)('0' + u % 10); u /= 10; } while (u);
            while (r) text[n++] = rev[--r];
            if (precision == 0 && v == 0) n = 0;
        } else if (c == 'u' || c == 'x' || c == 'X' || c == 'o' || c == 'p' || c == 'b') {
            unsigned long long u;
            if (c == 'p') { u = (unsigned long long)(size_t)va_arg(ap, void*); alt = 1; }
            else u = size >= 2 ? va_arg(ap, unsigned long long) : size == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            if (c != 'p' && size == -1) u = (unsigned short)u; else if (c != 'p' && size < -1) u = (unsigned char)u;
            unsigned base = c == 'o' ? 8 : c == 'u' ? 10 : c == 'b' ? 2 : 16;
            const char* digits = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            if (alt && u && base == 16) { prefix[prefix_len++] = '0'; prefix[prefix_len++] = c == 'X' ? 'X' : 'x'; }
            if (c == 'p' && !u) { str = "(nil)"; n = 5; }
            else {
                char rev[66]; int r = 0; do { rev[r++] = digits[u % base]; u /= base; } while (u);
                if (alt && base == 8) rev[r++] = '0';
                while (r) text[n++] = rev[--r];
                if (precision == 0 && n == 1 && text[0] == '0') n = 0;
            }
        } else if (c == 'c') { text[0] = (char)va_arg(ap, int); n = 1; precision = -1; }
        else if (c == 's') {
            str = va_arg(ap, const char*); if (!str) str = "(null)";
            n = 0; while (str[n] && (precision < 0 || n < precision)) n++;
            precision = -1;
        } else if (c == 'f' || c == 'F' || c == 'e' || c == 'E' || c == 'g' || c == 'G' || c == 'a' || c == 'A') {
            long double v = size == 3 ? va_arg(ap, long double) : (long double)va_arg(ap, double);
            n = format_float(text, v, precision, c == 'a' || c == 'A' ? 'e' : c, alt);
            if (text[0] == '-') { prefix[prefix_len++] = '-'; str = text + 1; n--; }
            else if (plus) prefix[prefix_len++] = '+'; else if (space) prefix[prefix_len++] = ' ';
            precision = -1;
        } else if (c == 'n') { int* out = va_arg(ap, int*); if (out) *out = (int)sink->used; continue; }
        else { text[0] = c; n = 1; }
        int zeros = precision > n ? precision - n : 0;
        int total = prefix_len + zeros + n;
        if (!left && !(zero && precision < 0)) sink_pad(sink, ' ', width - total);
        sink_put(sink, prefix, (size_t)prefix_len);
        if (!left && zero && precision < 0) sink_pad(sink, '0', width - total);
        sink_pad(sink, '0', zeros);
        sink_put(sink, str, (size_t)n);
        if (left) sink_pad(sink, ' ', width - total);
    }
    return (int)sink->used;
}
int vsnprintf(char* buffer, size_t size, const char* f, va_list ap) {
    struct Sink s = {buffer, size, 0, 0, 0};
    int n = format_core(&s, f, ap);
    if (size) buffer[s.used < size ? s.used : size - 1] = 0;
    return n;
}
int snprintf(char* b, size_t n, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, n, f, ap); va_end(ap); return r; }
int vsprintf(char* b, const char* f, va_list ap) { return vsnprintf(b, ~(size_t)0 >> 1, f, ap); }
int sprintf(char* b, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsprintf(b, f, ap); va_end(ap); return r; }

/* ---- file descriptors ------------------------------------------------- */
#define MAX_FDS 40
#define O_ACCMODE 3
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_TRUNC 01000
#define O_APPEND 02000
struct Fd { int used, flags, dirty; char path[FS_NAME_MAX]; unsigned char* data; size_t size, capacity, position; };
static struct Fd fds[MAX_FDS];
static char out_line[512]; static size_t out_used;
static void out_flush(void) {
    if (!out_used) return;
    out_line[out_used] = 0; sdos_api->print(out_line); out_used = 0;
}
static void out_write(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!c) continue;  /* print() takes C strings */
        out_line[out_used++] = c;
        if (c == '\n' || out_used + 1 >= sizeof(out_line)) out_flush();
    }
}
void sdos_absolute_path(const char* in, char* out, size_t size) {
    /* "~" is home, other relative paths start in the current folder (older
       kernels without cwd_get: home); then fold "." and ".." components. */
    char joined[FS_NAME_MAX * 2]; size_t n = 0;
    if (in[0] != '/') {
        char home[FS_NAME_MAX];
        int folder_ok = in[0] != '~' && sdos_api->cwd_get && sdos_api->cwd_get(home, sizeof(home)) == 0;
        if (!folder_ok && sdos_expand_home_for(sdos_api, "~", home, sizeof(home))) { home[0] = '/'; home[1] = 0; }
        for (size_t i = 0; home[i] && n + 2 < sizeof(joined); i++) joined[n++] = home[i];
        joined[n++] = '/';
        if (in[0] == '~') { in++; if (*in == '/') in++; }
    }
    for (size_t i = 0; in[i] && n + 1 < sizeof(joined); i++) joined[n++] = in[i] == '\\' ? '/' : in[i];
    joined[n] = 0;
    size_t o = 0; const char* p = joined;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char* start = p; while (*p && *p != '/') p++;
        size_t len = (size_t)(p - start);
        if (len == 1 && start[0] == '.') continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') { while (o && out[o - 1] != '/') o--; if (o) o--; continue; }
        if (o + len + 2 >= size) break;
        out[o++] = '/'; memcpy(out + o, start, len); o += len;
    }
    if (!o) out[o++] = '/';
    out[o] = 0;
}
static int load_file(struct Fd* f) {
    usize total = 0;
    if (!sdos_api->fs_get_file_size || sdos_api->fs_get_file_size(f->path, &total)) return -1;
    f->data = malloc(total + 1); if (!f->data) return -1;
    f->capacity = total + 1; f->size = total;
    for (usize done = 0; done < total;) {
        usize want = total - done, got = 0; if (want > FS_IO_MAX) want = FS_IO_MAX;
        if (sdos_api->fs_read_area(f->path, done, f->data + done, want, &got) || !got) { free(f->data); f->data = 0; return -1; }
        done += got;
    }
    return 0;
}
int open(const char* path, int flags, ...) {
    int fd = 3; while (fd < MAX_FDS && fds[fd].used) fd++;
    if (fd == MAX_FDS) { errno_value = E_MFILE; return -1; }
    struct Fd* f = &fds[fd]; memset(f, 0, sizeof(*f));
    sdos_absolute_path(path, f->path, sizeof(f->path));
    int exists = sdos_api->fs_is_file(f->path) != 0;
    if (!exists && !(flags & O_CREAT)) { errno_value = E_NOENT; return -1; }
    if (exists && !(flags & O_TRUNC) && load_file(f)) { errno_value = E_NOENT; return -1; }
    if (!exists || (flags & O_TRUNC)) f->dirty = (flags & O_ACCMODE) != 0;
    f->used = 1; f->flags = flags;
    if (flags & O_APPEND) f->position = f->size;
    return fd;
}
int creat(const char* path, int mode) { (void)mode; return open(path, O_WRONLY | O_CREAT | O_TRUNC); }
static int store_file(struct Fd* f) {
    size_t done = 0;
    do {
        size_t n = f->size - done; if (n > FS_IO_MAX) n = FS_IO_MAX;
        int rc = done ? sdos_api->fs_append_file(f->path, f->data + done, n) : sdos_api->fs_write_file(f->path, f->data ? f->data : (unsigned char*)"", n);
        if (rc) return -1;
        done += n;
    } while (done < f->size);
    return 0;
}
int close(int fd) {
    if (fd >= 0 && fd < 3) { out_flush(); return 0; }
    if (fd < 3 || fd >= MAX_FDS || !fds[fd].used) { errno_value = E_BADF; return -1; }
    struct Fd* f = &fds[fd]; int rc = 0;
    if (f->dirty && store_file(f)) {
        errno_value = 5; rc = -1;
        out_flush(); sdos_api->print("error: cannot write "); sdos_api->print(f->path); sdos_api->print("\n");
    }
    free(f->data); memset(f, 0, sizeof(*f));
    return rc;
}
ssize_t read(int fd, void* buffer, size_t n) {
    if (fd == 0) return 0;
    if (fd < 3 || fd >= MAX_FDS || !fds[fd].used) { errno_value = E_BADF; return -1; }
    struct Fd* f = &fds[fd];
    if (f->position >= f->size) return 0;
    if (n > f->size - f->position) n = f->size - f->position;
    memcpy(buffer, f->data + f->position, n); f->position += n;
    return (ssize_t)n;
}
ssize_t write(int fd, const void* buffer, size_t n) {
    if (fd == 1 || fd == 2) { out_write(buffer, n); return (ssize_t)n; }
    if (fd < 3 || fd >= MAX_FDS || !fds[fd].used || !(fds[fd].flags & O_ACCMODE)) { errno_value = E_BADF; return -1; }
    struct Fd* f = &fds[fd];
    if (f->flags & O_APPEND) f->position = f->size;
    size_t end = f->position + n;
    if (end + 1 > f->capacity) {
        size_t capacity = f->capacity ? f->capacity : 4096;
        while (capacity < end + 1) capacity *= 2;
        unsigned char* grown = realloc(f->data, capacity); if (!grown) return -1;
        f->data = grown; f->capacity = capacity;
    }
    if (f->position > f->size) memset(f->data + f->size, 0, f->position - f->size);
    memcpy(f->data + f->position, buffer, n); f->position = end;
    if (end > f->size) f->size = end;
    f->dirty = 1;
    return (ssize_t)n;
}
off_t lseek(int fd, off_t offset, int whence) {
    if (fd < 3 || fd >= MAX_FDS || !fds[fd].used) { errno_value = E_BADF; return -1; }
    struct Fd* f = &fds[fd];
    long base = whence == 0 ? 0 : whence == 1 ? (long)f->position : (long)f->size;
    if (base + offset < 0) { errno_value = E_INVAL; return -1; }
    f->position = (size_t)(base + offset);
    return (off_t)f->position;
}
int unlink(const char* path) {
    char full[FS_NAME_MAX]; sdos_absolute_path(path, full, sizeof(full));
    if (sdos_api->fs_delete_file(full)) { errno_value = E_NOENT; return -1; }
    return 0;
}
int remove(const char* path) { return unlink(path); }
char* getcwd(char* buffer, size_t size) {
    char home[FS_NAME_MAX]; sdos_absolute_path(".", home, sizeof(home));
    size_t n = strlen(home) + 1;
    if (!buffer) buffer = malloc(size = n);
    if (!buffer || size < n) { errno_value = 34; return 0; }
    memcpy(buffer, home, n); return buffer;
}
char* realpath(const char* path, char* resolved) {
    if (!resolved) resolved = malloc(FS_NAME_MAX);
    if (!resolved) return 0;
    sdos_absolute_path(path, resolved, FS_NAME_MAX);
    return resolved;
}
char* getenv(const char* name) {
    static struct EnvRequest* r; size_t n = 0; if (!name || !sdos_api->env_control || (!r && !(r = malloc(sizeof(*r))))) return 0;
    while (name[n]) n++;
    if (n >= sizeof(r->name)) return 0;
    r->size = sizeof(*r); r->index = 0; memcpy(r->name, name, n + 1);
    return sdos_api->env_control(ENV_GET, r, sizeof(*r)) ? 0 : r->value;
}
char** environ;
int execvp(const char* file, char* const argv[]) { (void)file; (void)argv; errno_value = E_NOSYS; return -1; }

/* ---- stdio ------------------------------------------------------------ */
struct SdFile { int fd, used, ungot, eof, error; };
static struct SdFile files[MAX_FDS] = {{0, 1, -1, 0, 0}, {1, 1, -1, 0, 0}, {2, 1, -1, 0, 0}};
typedef struct SdFile FILE;
FILE* stdin = &files[0];
FILE* stdout = &files[1];
FILE* stderr = &files[2];
FILE* fdopen(int fd, const char* mode) {
    (void)mode;
    for (int i = 3; i < MAX_FDS; i++) if (!files[i].used) { files[i] = (struct SdFile){fd, 1, -1, 0, 0}; return &files[i]; }
    errno_value = E_MFILE; return 0;
}
FILE* fopen(const char* path, const char* mode) {
    int flags = 0;
    if (mode[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    if (strchr(mode, '+')) flags = (flags & ~O_ACCMODE) | O_RDWR;
    int fd = open(path, flags);
    if (fd < 0) return 0;
    FILE* f = fdopen(fd, mode); if (!f) close(fd);
    return f;
}
FILE* freopen(const char* path, const char* mode, FILE* f) { (void)path; (void)mode; (void)f; errno_value = E_NOSYS; return 0; }
int fclose(FILE* f) { if (!f || !f->used) return -1; int rc = close(f->fd); if (f > stderr) f->used = 0; return rc ? -1 : 0; }
int fflush(FILE* f) { (void)f; out_flush(); return 0; }
size_t fwrite(const void* p, size_t size, size_t count, FILE* f) {
    if (!size || !count) return 0;
    ssize_t n = write(f->fd, p, size * count);
    if (n < 0) { f->error = 1; return 0; }
    return (size_t)n / size;
}
size_t fread(void* p, size_t size, size_t count, FILE* f) {
    if (!size || !count) return 0;
    unsigned char* out = p; size_t want = size * count, got = 0;
    if (f->ungot >= 0) { out[got++] = (unsigned char)f->ungot; f->ungot = -1; }
    ssize_t n = read(f->fd, out + got, want - got);
    if (n > 0) got += (size_t)n;
    if (got < want) f->eof = 1;
    return got / size;
}
int fgetc(FILE* f) { unsigned char c; return fread(&c, 1, 1, f) == 1 ? c : -1; }
int getc(FILE* f) { return fgetc(f); }
int getchar(void) { return -1; }
int ungetc(int c, FILE* f) { if (c < 0) return -1; f->ungot = c & 255; f->eof = 0; return c; }
int fputc(int c, FILE* f) { unsigned char b = (unsigned char)c; return fwrite(&b, 1, 1, f) == 1 ? b : -1; }
int putc(int c, FILE* f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char* s, FILE* f) { size_t n = strlen(s); return fwrite(s, 1, n, f) == n ? 0 : -1; }
int puts(const char* s) { fputs(s, stdout); return fputc('\n', stdout); }
char* fgets(char* s, int n, FILE* f) {
    int i = 0;
    while (i + 1 < n) { int c = fgetc(f); if (c < 0) break; s[i++] = (char)c; if (c == '\n') break; }
    if (!i) return 0;
    s[i] = 0; return s;
}
int fseek(FILE* f, long offset, int whence) { f->ungot = -1; f->eof = 0; return lseek(f->fd, offset, whence) < 0 ? -1 : 0; }
long ftell(FILE* f) { return (long)lseek(f->fd, 0, 1) - (f->ungot >= 0); }
void rewind(FILE* f) { fseek(f, 0, 0); }
int feof(FILE* f) { return f->eof; }
int ferror(FILE* f) { return f->error; }
int fileno(FILE* f) { return f->fd; }
static void file_sink(struct Sink* s, const char* text, size_t n) { fwrite(text, 1, n, (FILE*)s->context); }
int vfprintf(FILE* f, const char* format, va_list ap) { struct Sink s = {0, 0, 0, file_sink, f}; return format_core(&s, format, ap); }
int fprintf(FILE* f, const char* format, ...) { va_list ap; va_start(ap, format); int r = vfprintf(f, format, ap); va_end(ap); return r; }
int vprintf(const char* format, va_list ap) { return vfprintf(stdout, format, ap); }
int printf(const char* format, ...) { va_list ap; va_start(ap, format); int r = vfprintf(stdout, format, ap); va_end(ap); return r; }

/* ---- misc ------------------------------------------------------------- */
char* strerror(int e) {
    switch (e) {
    case E_NOENT: return "No such file or directory";
    case E_BADF: return "Bad file descriptor";
    case E_NOMEM: return "Out of memory";
    case E_INVAL: return "Invalid argument";
    case E_MFILE: return "Too many open files";
    case E_NOSYS: return "Not supported on SDOS";
    default: return "I/O error";
    }
}
static void swap_bytes(unsigned char* a, unsigned char* b, size_t n) { while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; } }
void qsort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*)) {
    /* Shell sort: small code, no recursion, fine for compiler tables. */
    unsigned char* a = base;
    for (size_t gap = count / 2; gap; gap /= 2)
        for (size_t i = gap; i < count; i++)
            for (size_t j = i; j >= gap && compare(a + (j - gap) * size, a + j * size) > 0; j -= gap)
                swap_bytes(a + (j - gap) * size, a + j * size, size);
}
void exit(int code) {
    out_flush();
    for (int fd = 3; fd < MAX_FDS; fd++) if (fds[fd].used) close(fd);
    exit_status = code;
    longjmp(jump_slot, 1);
}
void abort(void) { out_write("abort\n", 6); exit(134); }
void __assert_fail(const char* expr, const char* file, unsigned line, const char* function) {
    fprintf(stderr, "%s:%u: %s: assertion '%s' failed\n", file, line, function, expr);
    exit(134);
}

/* struct tm / timeval in glibc x86_64 layout. */
struct sd_tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char* tm_zone; };
struct sd_timeval { long tv_sec, tv_usec; };
static int leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
time_t time(time_t* out) {
    struct RtcDateTime t; long seconds = 0;
    if (sdos_api->rtc_get_time && !sdos_api->rtc_get_time(&t)) {
        static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        int year = 2000 + t.year; long days = 0;
        for (int y = 1970; y < year; y++) days += leap(y) ? 366 : 365;
        days += before[(t.month ? t.month : 1) - 1] + (t.month > 2 && leap(year)) + (t.day ? t.day : 1) - 1;
        seconds = days * 86400L + t.hour * 3600L + t.minute * 60L + t.second;
    }
    if (out) *out = seconds;
    return seconds;
}
struct sd_tm* localtime(const time_t* when) {
    static struct sd_tm tm; static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    long s = when ? *when : time(0), days = s / 86400; int year = 1970;
    memset(&tm, 0, sizeof(tm));
    tm.tm_sec = (int)(s % 60); tm.tm_min = (int)(s / 60 % 60); tm.tm_hour = (int)(s / 3600 % 24);
    tm.tm_wday = (int)((days + 4) % 7);
    while (days >= (leap(year) ? 366 : 365)) { days -= leap(year) ? 366 : 365; year++; }
    tm.tm_yday = (int)days; tm.tm_year = year - 1900;
    int m = 0; while (days >= dim[m] + (m == 1 && leap(year))) { days -= dim[m] + (m == 1 && leap(year)); m++; }
    tm.tm_mon = m; tm.tm_mday = (int)days + 1; tm.tm_zone = "UTC";
    return &tm;
}
struct sd_tm* gmtime(const time_t* when) { return localtime(when); }
int gettimeofday(struct sd_timeval* tv, void* tz) {
    (void)tz;
    if (tv) { tv->tv_sec = time(0); tv->tv_usec = sdos_api->uptime_ms ? (long)(sdos_api->uptime_ms() % 1000U) * 1000L : 0; }
    return 0;
}

/* ---- more string/ctype/stdio helpers (NASM) ---------------------------- */
void* mempcpy(void* d, const void* s, size_t n) { return (unsigned char*)memcpy(d, s, n) + n; }
size_t strspn(const char* s, const char* set) { size_t n = 0; while (s[n] && strchr(set, s[n])) n++; return n; }
size_t strcspn(const char* s, const char* set) { size_t n = 0; while (s[n] && !strchr(set, s[n])) n++; return n; }
int abs(int v) { return v < 0 ? -v : v; }
int setvbuf(FILE* f, char* buffer, int mode, size_t size) { (void)f; (void)buffer; (void)mode; (void)size; return 0; }
void perror(const char* s) {
    if (s && *s) { fputs(s, stderr); fputs(": ", stderr); }
    fputs(strerror(errno_value), stderr); fputc('\n', stderr);
}
/* glibc ctype tables (little-endian bit layout of <ctype.h>), index -128..255. */
#define C_UPPER 0x100
#define C_LOWER 0x200
#define C_ALPHA 0x400
#define C_DIGIT 0x800
#define C_XDIGIT 0x1000
#define C_SPACE 0x2000
#define C_PRINT 0x4000
#define C_GRAPH 0x8000
#define C_BLANK 0x1
#define C_CNTRL 0x2
#define C_PUNCT 0x4
#define C_ALNUM 0x8
static unsigned short ctype_class[384];
static int ctype_upper[384], ctype_lower[384];
static const unsigned short* ctype_class_pointer;
static const int* ctype_upper_pointer;
static const int* ctype_lower_pointer;
static void ctype_init(void) {
    if (ctype_class_pointer) return;
    for (int i = 0; i < 384; i++) {
        int c = i - 128, u = c & 255;  /* -128..-1 alias 128..255 (signed char) */
        unsigned short m = 0;
        if (c >= 0 && c < 128) {
            if (u >= 'A' && u <= 'Z') m |= C_UPPER | C_ALPHA | C_ALNUM | C_PRINT | C_GRAPH;
            else if (u >= 'a' && u <= 'z') m |= C_LOWER | C_ALPHA | C_ALNUM | C_PRINT | C_GRAPH;
            else if (u >= '0' && u <= '9') m |= C_DIGIT | C_ALNUM | C_PRINT | C_GRAPH;
            else if (u == ' ') m |= C_SPACE | C_BLANK | C_PRINT;
            else if (u == '\t') m |= C_SPACE | C_BLANK | C_CNTRL;
            else if (u >= 10 && u <= 13) m |= C_SPACE | C_CNTRL;
            else if (u < 32 || u == 127) m |= C_CNTRL;
            else m |= C_PUNCT | C_PRINT | C_GRAPH;
            if ((u >= '0' && u <= '9') || ((u | 32) >= 'a' && (u | 32) <= 'f')) m |= C_XDIGIT;
        }
        ctype_class[i] = m;
        ctype_upper[i] = c >= 'a' && c <= 'z' ? c - 32 : c;
        ctype_lower[i] = c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    ctype_class_pointer = ctype_class + 128; ctype_upper_pointer = ctype_upper + 128; ctype_lower_pointer = ctype_lower + 128;
}
const unsigned short** __ctype_b_loc(void) { ctype_init(); return &ctype_class_pointer; }
const int** __ctype_toupper_loc(void) { ctype_init(); return &ctype_upper_pointer; }
const int** __ctype_tolower_loc(void) { ctype_init(); return &ctype_lower_pointer; }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return is_space(c); }
int isxdigit(int c) { return isdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isprint(int c) { return c >= 32 && c < 127; }

/* sscanf: integers (%d %i %u %x %o, with l/ll/h), %s, %c, %n and literals. */
int vsscanf(const char* s, const char* f, va_list ap) {
    int assigned = 0; const char* start = s;
    for (; *f; f++) {
        if (is_space(*f)) { while (is_space(*s)) s++; continue; }
        if (*f != '%' || f[1] == '%') { if (*f == '%') f++; if (*s != *f) break; s++; continue; }
        f++;
        int suppress = 0, width = 0, size = 0;
        if (*f == '*') { suppress = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        for (;; f++) { if (*f == 'l') size++; else if (*f == 'h') size--; else if (*f == 'z' || *f == 'j') size = 2; else break; }
        char c = *f;
        if (c == 'n') { if (!suppress) *va_arg(ap, int*) = (int)(s - start); continue; }
        if (c != 'c') while (is_space(*s)) s++;
        if (!*s) return assigned ? assigned : -1;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'o') {
            char* end; int base = c == 'd' || c == 'u' ? 10 : c == 'i' ? 0 : c == 'o' ? 8 : 16;
            unsigned long long v = (c == 'd' || c == 'i') ? (unsigned long long)strtoll(s, &end, base) : strtoull(s, &end, base);
            if (end == s) break;
            s = end;
            if (!suppress) {
                void* p = va_arg(ap, void*);
                if (size >= 2) *(unsigned long long*)p = v; else if (size == 1) *(unsigned long*)p = (unsigned long)v;
                else if (size == -1) *(unsigned short*)p = (unsigned short)v; else if (size < -1) *(unsigned char*)p = (unsigned char)v;
                else *(unsigned*)p = (unsigned)v;
                assigned++;
            }
        } else if (c == 's') {
            char* out = suppress ? 0 : va_arg(ap, char*); int n = 0;
            while (*s && !is_space(*s) && (!width || n < width)) { if (out) out[n] = *s; n++; s++; }
            if (out) { out[n] = 0; assigned++; }
        } else if (c == 'c') {
            char* out = suppress ? 0 : va_arg(ap, char*); int n = width ? width : 1;
            for (int i = 0; i < n && *s; i++, s++) if (out) out[i] = *s;
            if (out) assigned++;
        } else break;
    }
    return assigned;
}
int sscanf(const char* s, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsscanf(s, f, ap); va_end(ap); return r; }
int __isoc99_sscanf(const char* s, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsscanf(s, f, ap); va_end(ap); return r; }
int __isoc23_sscanf(const char* s, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsscanf(s, f, ap); va_end(ap); return r; }

/* strftime: %Y %m %d %H %M %S %y %j %e %F %T %%; others are copied. */
size_t strftime(char* out, size_t size, const char* f, const struct sd_tm* tm) {
    size_t n = 0; char field[24];
    for (; *f; f++) {
        const char* text = field; field[0] = 0;
        if (*f != '%') { field[0] = *f; field[1] = 0; }
        else {
            f++;
            switch (*f) {
            case 'Y': snprintf(field, sizeof(field), "%04d", tm->tm_year + 1900); break;
            case 'y': snprintf(field, sizeof(field), "%02d", tm->tm_year % 100); break;
            case 'm': snprintf(field, sizeof(field), "%02d", tm->tm_mon + 1); break;
            case 'd': snprintf(field, sizeof(field), "%02d", tm->tm_mday); break;
            case 'e': snprintf(field, sizeof(field), "%2d", tm->tm_mday); break;
            case 'H': snprintf(field, sizeof(field), "%02d", tm->tm_hour); break;
            case 'M': snprintf(field, sizeof(field), "%02d", tm->tm_min); break;
            case 'S': snprintf(field, sizeof(field), "%02d", tm->tm_sec); break;
            case 'j': snprintf(field, sizeof(field), "%03d", tm->tm_yday + 1); break;
            case 'F': snprintf(field, sizeof(field), "%04d-%02d-%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday); break;
            case 'T': snprintf(field, sizeof(field), "%02d:%02d:%02d", tm->tm_hour, tm->tm_min, tm->tm_sec); break;
            case '%': text = "%"; break;
            case 0: f--; break;
            default: field[0] = '%'; field[1] = *f; field[2] = 0; break;
            }
        }
        size_t len = strlen(text);
        if (n + len + 1 > size) return 0;
        memcpy(out + n, text, len); n += len;
    }
    if (size) out[n] = 0;
    return n;
}

/* ---- entry ------------------------------------------------------------ */
int sdos_run_main(const struct KernelApi* api, int (*main_function)(int, char**), const char* program) {
    sdos_api = api;
    static char line[PROC_ARGS_MAX + 1];
    static char* argv[128];
    static int argc;
    argc = 0;
    const char* args = api->get_command_line ? api->get_command_line() : "";
    size_t n = 0;
    argv[argc++] = (char*)program;
    /* Split on spaces; "double quotes" group words. */
    while (*args && argc < 127) {
        while (*args == ' ') args++;
        if (!*args) break;
        argv[argc++] = line + n;
        int quoted = 0;
        while (*args && (quoted || *args != ' ') && n < PROC_ARGS_MAX) {
            if (*args == '"') { quoted = !quoted; args++; continue; }
            line[n++] = *args++;
        }
        line[n++] = 0;
    }
    argv[argc] = 0;
    exit_status = 0;
    if (!setjmp(jump_slot)) exit_status = main_function(argc, argv);
    out_flush();
    for (int fd = 3; fd < MAX_FDS; fd++) if (fds[fd].used) close(fd);
    return exit_status;
}
