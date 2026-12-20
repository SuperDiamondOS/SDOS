/* Freestanding helpers shared by the SDC tools. */
#include "sdc.h"
#include <stdarg.h>

sdc_size sdc_strlen(const char* s) { sdc_size n = 0; while (s && s[n]) n++; return n; }
int sdc_streq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int sdc_strieq(const char* a, const char* b) {
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) { a++; b++; }
    return lower((unsigned char)*a) == lower((unsigned char)*b);
}
int sdc_strneq(const char* a, const char* b, sdc_size n) {
    for (sdc_size i = 0; i < n; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
    return 1;
}
void sdc_copy(void* dst, const void* src, sdc_size size) {
    unsigned char* d = dst; const unsigned char* s = src;
    if (d < s) for (sdc_size i = 0; i < size; i++) d[i] = s[i];
    else while (size--) d[size] = s[size];
}
void sdc_fill(void* dst, int value, sdc_size size) {
    unsigned char* d = dst; for (sdc_size i = 0; i < size; i++) d[i] = (unsigned char)value;
}
void* sdc_zalloc(sdc_size size) {
    void* p = sdc_alloc(size ? size : 1);
    if (p) sdc_fill(p, 0, size ? size : 1);
    return p;
}
int sdc_grow(void** array, int* capacity, int need, sdc_size elem) {
    if (need <= *capacity) return 0;
    int next = *capacity ? *capacity : 16;
    while (next < need) next *= 2;
    void* data = sdc_alloc((sdc_size)next * elem);
    if (!data) return -1;
    if (*array) { sdc_copy(data, *array, (sdc_size)*capacity * elem); sdc_free(*array); }
    sdc_fill((char*)data + (sdc_size)*capacity * elem, 0, (sdc_size)(next - *capacity) * elem);
    *array = data; *capacity = next;
    return 0;
}

static int reserve(struct SdcBuf* b, sdc_size more) {
    if (b->failed) return -1;
    if (b->len + more + 1 <= b->cap) return 0;
    sdc_size next = b->cap ? b->cap : 256;
    while (next < b->len + more + 1) next *= 2;
    char* data = sdc_alloc(next);
    if (!data) { b->failed = 1; return -1; }
    if (b->data) { sdc_copy(data, b->data, b->len); sdc_free(b->data); }
    b->data = data; b->cap = next;
    return 0;
}
void sdc_buf_put(struct SdcBuf* b, const void* data, sdc_size size) {
    if (!size || reserve(b, size)) return;
    sdc_copy(b->data + b->len, data, size);
    b->len += size;
}
void sdc_buf_byte(struct SdcBuf* b, int byte) { unsigned char c = (unsigned char)byte; sdc_buf_put(b, &c, 1); }
void sdc_buf_str(struct SdcBuf* b, const char* text) { sdc_buf_put(b, text, sdc_strlen(text)); }
void sdc_buf_zero(struct SdcBuf* b, sdc_size size) {
    if (!size || reserve(b, size)) return;
    sdc_fill(b->data + b->len, 0, size);
    b->len += size;
}
void sdc_buf_num(struct SdcBuf* b, sdc_i64 value) {
    char text[24]; int n = 0;
    sdc_u64 v = value < 0 ? (sdc_u64)0 - (sdc_u64)value : (sdc_u64)value;
    do { text[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    if (value < 0) text[n++] = '-';
    while (n) sdc_buf_byte(b, text[--n]);
}
void sdc_buf_hex(struct SdcBuf* b, sdc_u64 value) {
    char text[20]; int n = 0;
    do { text[n++] = "0123456789abcdef"[value & 15]; value >>= 4; } while (value);
    while (n) sdc_buf_byte(b, text[--n]);
}
void sdc_buf_fmt(struct SdcBuf* b, const char* format, ...) {
    va_list args;
    va_start(args, format);
    sdc_buf_vfmt(b, format, args);
    va_end(args);
}
void sdc_buf_vfmt(struct SdcBuf* b, const char* format, va_list args) {
    for (const char* p = format; *p; p++) {
        if (*p != '%' || !p[1]) { sdc_buf_byte(b, *p); continue; }
        p++;
        if (*p == 's') { const char* s = va_arg(args, const char*); sdc_buf_str(b, s ? s : "(null)"); }
        else if (*p == 'c') sdc_buf_byte(b, va_arg(args, int));
        else if (*p == 'd') sdc_buf_num(b, va_arg(args, int));
        else if (*p == 'D') sdc_buf_num(b, va_arg(args, sdc_i64));
        else if (*p == 'x') sdc_buf_hex(b, va_arg(args, sdc_u64));
        else sdc_buf_byte(b, *p);
    }
}
const char* sdc_buf_cstr(struct SdcBuf* b) {
    if (reserve(b, 0)) return "";
    b->data[b->len] = 0;
    return b->data;
}
void sdc_buf_free(struct SdcBuf* b) {
    if (b->data) sdc_free(b->data);
    b->data = 0; b->len = b->cap = 0; b->failed = 0;
}
