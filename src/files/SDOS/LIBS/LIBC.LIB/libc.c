/* SDOS LIBC.LIB: a shared C library as an ordinary KLIB, built for ring 3
   (SDOS_RING=3), so it runs in the ring of whoever imports it.

   Usage (see libc.h):
       int h = api->lib_open("/SDOS/LIBS/LIBC.LIB");
       struct SdosLibc libc; sdos_libc_bind(api, h, &libc);
   or look up single exports with lib_get_export. Each importing process gets
   its own instance (libraries are loaded per owner), so the allocator hook and
   rand() state are private to the importer. */
#include <stdarg.h>
#include "user_api.h"
#define SDOS_LIBC_IMPLEMENTATION
#include "libc.h"

static const struct KernelApi* g_api;
static unsigned long g_seed = 1;

int libc_abi(void) { return SDOS_LIBC_ABI; }
int libc_init(const struct KernelApi* api) { g_api = api; return api ? 0 : -1; }

/* ---- memory ---- */
void* memcpy(void* to, const void* from, usize n) {
    u8* d = to; const u8* s = from;
    while (n >= sizeof(usize) && !(((usize)d | (usize)s) & (sizeof(usize) - 1))) {
        *(usize*)d = *(const usize*)s; d += sizeof(usize); s += sizeof(usize); n -= sizeof(usize);
    }
    while (n--) *d++ = *s++;
    return to;
}
void* memmove(void* to, const void* from, usize n) {
    u8* d = to; const u8* s = from;
    if (d == s || !n) return to;
    if (d < s || d >= s + n) return memcpy(to, from, n);
    while (n--) d[n] = s[n];
    return to;
}
void* memset(void* to, int value, usize n) {
    u8* d = to;
    while (n--) *d++ = (u8)value;
    return to;
}
int memcmp(const void* a, const void* b, usize n) {
    const u8* x = a; const u8* y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
void* memchr(const void* p, int c, usize n) {
    const u8* s = p;
    for (; n; n--, s++) if (*s == (u8)c) return (void*)s;
    return 0;
}

/* ---- strings ---- */
usize strlen(const char* s) { const char* p = s; while (*p) p++; return (usize)(p - s); }
usize strnlen(const char* s, usize max) { usize n = 0; while (n < max && s[n]) n++; return n; }
int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return (u8)*a - (u8)*b;
}
int strncmp(const char* a, const char* b, usize n) {
    for (; n; n--, a++, b++) { if (*a != *b || !*a) return (u8)*a - (u8)*b; }
    return 0;
}
int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int strcasecmp(const char* a, const char* b) {
    while (*a && tolower((u8)*a) == tolower((u8)*b)) { a++; b++; }
    return tolower((u8)*a) - tolower((u8)*b);
}
int strncasecmp(const char* a, const char* b, usize n) {
    for (; n; n--, a++, b++) {
        int x = tolower((u8)*a), y = tolower((u8)*b);
        if (x != y || !x) return x - y;
    }
    return 0;
}
char* strcpy(char* to, const char* from) { char* d = to; while ((*d++ = *from++)) {} return to; }
char* strncpy(char* to, const char* from, usize n) {
    usize i = 0;
    for (; i < n && from[i]; i++) to[i] = from[i];
    for (; i < n; i++) to[i] = 0;
    return to;
}
char* strcat(char* to, const char* from) { strcpy(to + strlen(to), from); return to; }
char* strncat(char* to, const char* from, usize n) {
    char* d = to + strlen(to);
    while (n-- && *from) *d++ = *from++;
    *d = 0;
    return to;
}
char* strchr(const char* s, int c) {
    for (;; s++) { if (*s == (char)c) return (char*)s; if (!*s) return 0; }
}
char* strrchr(const char* s, int c) {
    const char* last = 0;
    for (;; s++) { if (*s == (char)c) last = s; if (!*s) return (char*)last; }
}
char* strstr(const char* hay, const char* needle) {
    usize n = strlen(needle);
    if (!n) return (char*)hay;
    for (; *hay; hay++) if (*hay == *needle && !strncmp(hay, needle, n)) return (char*)hay;
    return 0;
}
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isalnum(int c) { return isdigit(c) || isalpha(c); }
int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 32 && c < 127; }

/* ---- numbers ---- */
unsigned long strtoul(const char* s, char** end, int base) {
    const char* p = s; unsigned long value = 0; int any = 0;
    while (isspace((u8)*p)) p++;
    if (*p == '+') p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((u8)p[2])) { p += 2; base = 16; }
    else if (base == 0 && p[0] == '0') base = 8;
    else if (base == 0) base = 10;
    for (;; p++) {
        int d = isdigit((u8)*p) ? *p - '0' : isalpha((u8)*p) ? tolower((u8)*p) - 'a' + 10 : 99;
        if (d >= base) break;
        value = value * (unsigned long)base + (unsigned long)d; any = 1;
    }
    if (end) *end = (char*)(any ? p : s);
    return value;
}
long strtol(const char* s, char** end, int base) {
    const char* p = s; int negative = 0;
    while (isspace((u8)*p)) p++;
    if (*p == '-' || *p == '+') negative = *p++ == '-';
    char* stop; unsigned long value = strtoul(p, &stop, base);
    if (end) *end = stop == p ? (char*)s : stop;
    return negative ? -(long)value : (long)value;
}
int atoi(const char* s) { return (int)strtol(s, 0, 10); }
int abs(int v) { return v < 0 ? -v : v; }
long labs(long v) { return v < 0 ? -v : v; }
int rand(void) { g_seed = g_seed * 1103515245UL + 12345UL; return (int)((g_seed >> 16) & 0x7fff); }
void srand(unsigned seed) { g_seed = seed; }

/* ---- sorting ---- */
static void swap_bytes(u8* a, u8* b, usize n) { while (n--) { u8 t = *a; *a++ = *b; *b++ = t; } }
void qsort(void* base, usize count, usize size, int (*compare)(const void*, const void*)) {
    u8* items = base;
    /* Shell sort: no recursion, bounded stack in any ring. */
    for (usize gap = count / 2; gap; gap /= 2)
        for (usize i = gap; i < count; i++)
            for (usize j = i; j >= gap && compare(items + (j - gap) * size, items + j * size) > 0; j -= gap)
                swap_bytes(items + (j - gap) * size, items + j * size, size);
}
void* bsearch(const void* key, const void* base, usize count, usize size, int (*compare)(const void*, const void*)) {
    const u8* items = base; usize low = 0, high = count;
    while (low < high) {
        usize mid = low + (high - low) / 2; int c = compare(key, items + mid * size);
        if (!c) return (void*)(items + mid * size);
        if (c < 0) high = mid; else low = mid + 1;
    }
    return 0;
}

/* ---- heap (kernel allocator of the importer) ---- */
void* malloc(usize n) { return g_api && g_api->mem_alloc ? g_api->mem_alloc(n ? n : 1) : 0; }
void free(void* p) { if (p && g_api && g_api->mem_free) g_api->mem_free(p); }
void* realloc(void* p, usize n) {
    if (!p) return malloc(n);
    return g_api && g_api->mem_realloc ? g_api->mem_realloc(p, n ? n : 1) : 0;
}
void* calloc(usize count, usize size) {
    if (size && count > (usize)-1 / size) return 0;
    void* p = malloc(count * size);
    if (p) memset(p, 0, count * size);
    return p;
}
char* strdup(const char* s) {
    usize n = strlen(s) + 1; char* p = malloc(n);
    return p ? memcpy(p, s, n) : 0;
}

/* ---- formatting ---- */
struct Out { char* buffer; usize size, length; };
static void put(struct Out* o, char c) { if (o->length + 1 < o->size) o->buffer[o->length] = c; o->length++; }
static void put_padded(struct Out* o, const char* text, usize n, int width, int left, char pad) {
    int fill = width > (int)n ? width - (int)n : 0;
    if (!left) while (fill-- > 0) put(o, pad);
    for (usize i = 0; i < n; i++) put(o, text[i]);
    if (left) while (fill-- > 0) put(o, ' ');
}
/* 64-bit by small-base division in 32-bit steps: i686 links no libgcc. */
static unsigned div_small(unsigned long long* value, unsigned base) {
    u32 hi = (u32)(*value >> 32), lo = (u32)*value;
    u32 qhi = hi / base, r = hi % base;
    u32 mid = (r << 16) | (lo >> 16), qmid = mid / base; r = mid % base;
    u32 low = (r << 16) | (lo & 0xffffU), qlo = low / base; r = low % base;
    *value = ((unsigned long long)qhi << 32) | ((unsigned long long)qmid << 16) | qlo;
    return r;
}
static void put_number(struct Out* o, unsigned long long value, int negative, unsigned base, int upper,
                       int width, int precision, int left, int zero, char sign) {
    char digits[72]; usize n = 0;
    const char* set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do { digits[n++] = set[div_small(&value, base)]; } while (value && n < 64);
    while ((int)n < precision && n < 64) digits[n++] = '0';
    if (negative) digits[n++] = '-'; else if (sign) digits[n++] = sign;
    char text[72];
    for (usize i = 0; i < n; i++) text[i] = digits[n - 1 - i];
    if (zero && !left && precision < 0 && width > (int)n) {
        usize lead = (negative || sign) ? 1 : 0;
        for (usize i = 0; i < lead; i++) put(o, text[i]);
        for (int fill = width - (int)n; fill > 0; fill--) put(o, '0');
        for (usize i = lead; i < n; i++) put(o, text[i]);
        return;
    }
    put_padded(o, text, n, width, left, ' ');
}
int vsnprintf(char* buffer, usize size, const char* format, va_list args) {
    struct Out o = {buffer, size, 0};
    for (const char* f = format; *f; f++) {
        if (*f != '%') { put(&o, *f); continue; }
        f++;
        int left = 0, zero = 0, width = 0, precision = -1, longs = 0; char sign = 0;
        for (;; f++) {
            if (*f == '-') left = 1; else if (*f == '0') zero = 1;
            else if (*f == '+') sign = '+'; else if (*f == ' ') { if (!sign) sign = ' '; }
            else break;
        }
        if (*f == '*') { width = va_arg(args, int); if (width < 0) { left = 1; width = -width; } f++; }
        else while (isdigit((u8)*f)) width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            f++; precision = 0;
            if (*f == '*') { precision = va_arg(args, int); f++; }
            else while (isdigit((u8)*f)) precision = precision * 10 + (*f++ - '0');
        }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j' || *f == 't') {
            if (*f == 'l') longs++;
            else if (*f == 'z' || *f == 'j' || *f == 't') longs = sizeof(usize) == 8 ? 1 : 0;
            f++;
        }
        switch (*f) {
        case 'd': case 'i': {
            long long v = longs >= 2 ? va_arg(args, long long) : longs ? va_arg(args, long) : va_arg(args, int);
            put_number(&o, v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v, v < 0, 10, 0, width, precision, left, zero, sign);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            unsigned long long v = longs >= 2 ? va_arg(args, unsigned long long) : longs ? va_arg(args, unsigned long) : va_arg(args, unsigned);
            put_number(&o, v, 0, *f == 'o' ? 8 : *f == 'u' ? 10 : 16, *f == 'X', width, precision, left, zero, 0);
            break;
        }
        case 'p':
            put(&o, '0'); put(&o, 'x');
            put_number(&o, (usize)va_arg(args, void*), 0, 16, 0, 0, -1, 0, 0, 0);
            break;
        case 'c': { char c = (char)va_arg(args, int); put_padded(&o, &c, 1, width, left, ' '); break; }
        case 's': {
            const char* s = va_arg(args, const char*);
            if (!s) s = "(null)";
            put_padded(&o, s, precision >= 0 ? strnlen(s, (usize)precision) : strlen(s), width, left, ' ');
            break;
        }
        case 'f': {
            double v = va_arg(args, double);
            int digits = precision < 0 ? 6 : precision > 9 ? 9 : precision;
            int negative = v < 0;
            if (negative) v = -v;
            if (v > 2000000000.0) v = 2000000000.0;   /* integer part kept in 32 bits */
            int scale = 1;
            for (int i = 0; i < digits; i++) scale *= 10;
            int whole = (int)v;
            int part = (int)((v - (double)whole) * (double)scale + 0.5);
            if (part >= scale) { whole++; part -= scale; }
            char text[48]; struct Out t = {text, sizeof(text), 0};
            put_number(&t, (unsigned)whole, negative, 10, 0, 0, -1, 0, 0, sign);
            if (digits) { put(&t, '.'); put_number(&t, (unsigned)part, 0, 10, 0, 0, digits, 0, 0, 0); }
            put_padded(&o, text, t.length < sizeof(text) ? t.length : sizeof(text) - 1, width, left, ' ');
            break;
        }
        case '%': put(&o, '%'); break;
        case 0: f--; break;
        default: put(&o, '%'); put(&o, *f); break;
        }
    }
    if (size) buffer[o.length < size ? o.length : size - 1] = 0;
    return (int)o.length;
}
int snprintf(char* buffer, usize size, const char* format, ...) {
    va_list args; va_start(args, format);
    int n = vsnprintf(buffer, size, format, args);
    va_end(args);
    return n;
}
int sprintf(char* buffer, const char* format, ...) {
    va_list args; va_start(args, format);
    int n = vsnprintf(buffer, (usize)0x7fffffff, format, args);
    va_end(args);
    return n;
}
int vprintf(const char* format, va_list args) {
    char text[1024];
    int n = vsnprintf(text, sizeof(text), format, args);
    if (g_api && g_api->print) g_api->print(text);
    return n;
}
int printf(const char* format, ...) {
    va_list args; va_start(args, format);
    int n = vprintf(format, args);
    va_end(args);
    return n;
}
int puts(const char* s) {
    if (!g_api || !g_api->print) return -1;
    g_api->print(s); g_api->print("\n");
    return 0;
}
