#include "abi.h"

int a_double(int v) { return v * 2; }
struct S8 a_make(int a, int b) { struct S8 r; r.a = a * 10; r.b = b - 1; return r; }
static int callback(int a, i64 b, struct S8 c) { return a + (int)(b >> 30) * 3 + c.a * 5 + c.b * 7; }

void run(void) {
    out("ints", (u64)b_ints(1, -2, 3, -4, 5, -6));
    out("wide", (u64)b_wide(1, 0x100000002LL, -3, 4, 0xfffffffffffffff0ULL));
    out("split", (u64)b_pair_split(1, 2, 3, 0x1234567890LL));
    out("small", (u64)b_small('A', 200, -300, 60000, -7));
    struct S1 s1 = {5}; out("s1", (u64)b_s1(s1, 3).a);
    struct S3 s3 = {{1, 2, 3}}; s3 = b_s3(s3, 4); out("s3", (u64)(s3.a[0] * 10000 + s3.a[1] * 100 + s3.a[2]));
    struct S4 s4 = {-5, 6}; s4 = b_s4(2, s4); out("s4", (u64)(s4.a * 1000 + s4.b));
    struct S8 s8 = b_s8(a_make(1, 2), a_make(3, 4)); out("s8", (u64)(s8.a * 1000 + s8.b));
    struct S12 s12 = {7, 0x700000001LL}; s12 = b_s12(3, s12); out("s12", (u64)(s12.b + s12.a)); out("size", sizeof(struct S12) * 100 + sizeof(struct Item));
    struct S40 s40; for (int i = 0; i < 9; i++) s40.a[i] = i * i; for (int i = 0; i < 4; i++) s40.tail[i] = (char)('a' + i);
    s40 = b_s40(s40, 0x200000003LL, s4);
    u64 h = 0; for (int i = 0; i < 9; i++) h = h * 7 + (unsigned)s40.a[i]; for (int i = 0; i < 4; i++) h = h * 7 + (unsigned char)s40.tail[i];
    out("s40", h);
    out("variadic", (u64)b_variadic("ilsipli", 11, 0x500000006LL, "text", -3, &s4, 0x7000000000000000LL, 9));
    out("callback", (u64)b_callback(callback, 6));
    out("narrow", (u64)(b_schar(0x1ff) * 100000 + b_ushort(0x1fffe)));
    for (int i = 0; i < 3; i++) out(b_items[i].name, (u64)(b_items[i].run(i + 5) + b_items[i].data.a + b_items[i].data.b + b_items[i].flag));
    out("addresses", (u64)b_addresses());
    out("order", (u64)b_order());
    b_counter += 5; out("counter", (u64)b_ints(b_counter, 0, 0, 0, 0, 0));
}
