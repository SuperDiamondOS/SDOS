#include "abi.h"

int b_counter = 37;
int b_ints(int a, int b, int c, int d, int e, int f) { return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6; }
i64 b_wide(int a, i64 b, i64 c, int d, u64 e) { return a + b * 2 + c * 3 + d * 4 + (i64)(e / 16); }
i64 b_pair_split(int a, int b, int c, i64 d) { return d * a + b + c; }
int b_small(char a, unsigned char b, short c, unsigned short d, signed char e) { return a + b * 2 + c * 3 + d * 4 + e * 5; }
struct S1 b_s1(struct S1 v, int k) { v.a = (char)(v.a * k); return v; }
struct S3 b_s3(struct S3 v, int k) { for (int i = 0; i < 3; i++) v.a[i] = (char)(v.a[i] + k); return v; }
struct S4 b_s4(int k, struct S4 v) { v.a = (short)(v.a * k); v.b = (short)(v.b + k); return v; }
struct S8 b_s8(struct S8 v, struct S8 w) { v.a += w.b; v.b -= w.a; return v; }
struct S12 b_s12(int k, struct S12 v) { v.a += k; v.b *= k; return v; }
struct S40 b_s40(struct S40 v, i64 k, struct S4 w) {
    for (int i = 0; i < 9; i++) v.a[i] += (int)(k >> 32) + w.a;
    v.tail[3] = (char)(v.tail[3] + w.b + (int)k);
    return v;
}
int b_variadic(const char* kinds, ...) {
    __builtin_va_list ap, copy; int r = 0;
    __builtin_va_start(ap, kinds);
    __builtin_va_copy(copy, ap);
    for (const char* k = kinds; *k; k++) {
        if (*k == 'i') r = r * 3 + __builtin_va_arg(ap, int);
        else if (*k == 'l') { i64 v = __builtin_va_arg(ap, i64); r = r * 3 + (int)(v >> 32) + (int)v; }
        else if (*k == 's') { const char* s = __builtin_va_arg(ap, const char*); while (*s) r = r * 3 + *s++; }
        else r = r * 3 + ((struct S4*)__builtin_va_arg(ap, void*))->b;
    }
    r += __builtin_va_arg(copy, int);
    __builtin_va_end(copy); __builtin_va_end(ap);
    return r;
}
int b_callback(int (*f)(int, i64, struct S8), int n) { int r = 0; for (int i = 0; i < n; i++) r = r * 2 + f(i, (i64)i << 31, a_make(i, n)); return r; }
signed char b_schar(int v) { return (signed char)v; }
unsigned short b_ushort(int v) { return (unsigned short)v; }
static _Bool flag; static i64 total;
static int adds(int v) { total += v; return v; }
int b_order(void) {   /* _Bool x-- and x++; a compound assignment whose right side changes the variable */
    int r = flag--; r = r * 2 + flag; r = r * 2 + flag--; r = r * 2 + flag; flag = 256; r = r * 2 + flag++; r = r * 2 + flag;
    total = 10; total += adds(5); total -= adds(1) * 2;
    return r * 1000 + (int)total;
}
static int twice(int v) { return a_double(v) + 1; }
static struct S40 place = {{0, 11, 22, 33}, "end"};
static int* const inside[] = {&place.a[2], place.a + 1, &b_counter};
static const char* const ends[3] = {place.tail, &place.tail[1], &"abcdef"[2]};
int b_addresses(void) { return *inside[0] * 100 + *inside[1] + (inside[2] == &b_counter) * 1000 + *ends[0] * 10000 + (int)(ends[1] - ends[0]) + *ends[2] * 1000000; }
struct Item b_items[3] = {{"item-double", a_double, {1, 0x100000000LL}, 200}, {"item-static", twice, {-2, -3}, 1}, {"item-null", a_double, {0, 0}, 0}};
