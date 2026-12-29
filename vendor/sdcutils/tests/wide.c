/* 64-bit integers, conversions, comparisons, switches, structs, function
   pointers and initialised data; the same output is expected from gcc and
   SDCC on every target. Pointers and long are only used where their size
   does not show. */
typedef unsigned long long u64;
typedef long long i64;
typedef unsigned int u32;
typedef unsigned char u8;

static u64 values[] = {0ULL, 1ULL, 2ULL, 3ULL, 7ULL, 10ULL, 255ULL, 65536ULL, 0x7fffffffULL, 0x80000000ULL, 0xffffffffULL,
                       0x100000000ULL, 0x123456789abcdef0ULL, 0x7fffffffffffffffULL, 0x8000000000000000ULL, 0xfffffffffffffffeULL, 0xffffffffffffffffULL,
                       0xffffffff00000000ULL, 0xffffffff80000000ULL, 1000000007ULL, 0x0000000fffffffffULL};
#define COUNT ((int)(sizeof(values) / sizeof(values[0])))
static u32 sum_lo; static u32 sum_hi;
static void mix(u64 v) {
    u32 a = (u32)v; u32 b = (u32)(v >> 32);
    sum_lo = (sum_lo * 31u) ^ a; sum_hi = (sum_hi * 33u) ^ b ^ (sum_lo >> 7);
}
static void show(const char* name) { printf("%s %08x%08x\n", name, sum_hi, sum_lo); sum_lo = 1u; sum_hi = 2u; }
static void show64(const char* name, u64 v) { printf("%s %08x%08x\n", name, (u32)(v >> 32), (u32)v); }

static void arithmetic(void) {
    for (int i = 0; i < COUNT; i++) for (int j = 0; j < COUNT; j++) { u64 a = values[i]; u64 b = values[j]; mix(a + b); mix(a - b); mix(a & b); mix(a | b); mix(a ^ b); }
    show("addsub");
    for (int i = 0; i < COUNT; i++) for (int j = 0; j < COUNT; j++) mix(values[i] * values[j]);
    show("mul");
    for (int i = 0; i < COUNT; i++) for (int j = 1; j < COUNT; j++) { mix(values[i] / values[j]); mix(values[i] % values[j]); }
    show("udiv");
    for (int i = 0; i < COUNT; i++) for (int j = 1; j < COUNT; j++) {
        i64 a = (i64)values[i]; i64 b = (i64)values[j];
        if (b == -1LL) continue;
        mix((u64)(a / b)); mix((u64)(a % b));
    }
    show("sdiv");
    for (int i = 0; i < COUNT; i++) for (int k = 0; k < 64; k++) { mix(values[i] << k); mix(values[i] >> k); mix((u64)((i64)values[i] >> k)); }
    show("shift");
    for (int i = 0; i < COUNT; i++) {
        u64 v = values[i]; i64 s = (i64)v;
        mix(v << 1); mix(v << 31); mix(v << 32); mix(v << 40); mix(v >> 1); mix(v >> 31); mix(v >> 32); mix(v >> 63);
        mix((u64)(s >> 1)); mix((u64)(s >> 31)); mix((u64)(s >> 32)); mix((u64)(s >> 63));
        mix(v * 8); mix(v / 16); mix(v % 4096); mix(v / 10); mix(v % 10); mix((u64)(s / 8)); mix((u64)(s % 8)); mix((u64)(s / 10)); mix(v * 1000003);
        mix(-v); mix(~v); mix(!v); mix(v + 1); mix(v - 0x100000001ULL); mix(v & 0xffffffff00000000ULL); mix(v | 0x8000000000000000ULL); mix(v ^ 255);
    }
    show("const");
}
static void compare(void) {
    for (int i = 0; i < COUNT; i++) for (int j = 0; j < COUNT; j++) {
        u64 a = values[i]; u64 b = values[j]; i64 c = (i64)a; i64 d = (i64)b; int r = 0;
        r = r * 2 + (a == b); r = r * 2 + (a != b); r = r * 2 + (a < b); r = r * 2 + (a <= b); r = r * 2 + (a > b); r = r * 2 + (a >= b);
        r = r * 2 + (c < d); r = r * 2 + (c <= d); r = r * 2 + (c > d); r = r * 2 + (c >= d);
        if (a < b) r += 1024;
        if (c >= d) r += 2048;
        if (!(a > b) && (c != d || a == 3)) r += 4096;
        while (a > b) { r += 8192; break; }
        if (a) r += 16384;
        r = r * 2 + (c < 0); r = r * 2 + (a > 0xffffffffULL); r = r * 2 + (c <= 5); r = r * 2 + (a == 0x123456789abcdef0ULL);
        mix((u64)r);
    }
    show("compare");
}
static int narrow(int v) { signed char a = (signed char)v; unsigned char b = (unsigned char)v; short c = (short)v; unsigned short d = (unsigned short)v; return a + b * 3 + c * 5 + d * 7; }
static void convert(void) {
    static int numbers[] = {0, 1, -1, 127, 128, 255, 256, -128, -129, 32767, 32768, 65535, 65536, -32769, 0x7fffffff};
    for (int i = 0; i < 15; i++) {
        int v = numbers[i]; u32 u = (u32)v;
        mix((u64)narrow(v)); mix((u64)(i64)v); mix((u64)u); mix((u64)((i64)v * v)); mix((u64)u * u); mix((u64)((i64)v * 1000)); mix((u64)u * 3u);
        i64 w = v; w += u; mix((u64)w); w -= 5; w *= v; mix((u64)w); w >>= 3; mix((u64)w); w <<= 5; w ^= v; w |= 1; w &= ~2LL; mix((u64)w);
        mix((u64)(v < 100 ? (i64)v : (i64)u + 1)); mix((u64)(unsigned char)(w >> 13)); mix((u64)(short)w); mix((u64)(int)w);
    }
    show("convert");
    u64 n = 5; n++; ++n; mix(n++); mix(n--); mix(--n); i64 m = 0; m--; mix((u64)m); m = -4294967296LL; mix((u64)m--); mix((u64)m);
    u8 small = 250; small += 10; mix(small); small--; mix(small--); mix(small); small <<= 4; mix(small); short h = 32767; h++; mix((u64)h);
    show("incdec");
}
static int classify(int v) {
    switch (v) { case -5: return 1; case 0: case 1: return 2; case 100000: v++; /* fall through */ case 7: return v; case 0x7fffffff: return 4; default: break; }
    return -1;
}
static int classify64(i64 v) {
    int r = 0;
    switch (v) { case 1LL: r = 1; break; case 0x100000001LL: r = 2; break; case -1LL: r = 3; break; case 0x7fffffff00000000LL: r = 4; default: r += 10; }
    return r;
}
struct Small { short a; char b; };
struct Pair { int x, y; };
struct Big { int id; u64 big; char name[13]; short tail; };
static struct Pair swap(struct Pair p) { struct Pair r; r.x = p.y; r.y = p.x; return r; }
static struct Small grow(struct Small s, int by) { s.a += by; s.b = (char)(s.b + 1); return s; }
static struct Big make(int id, u64 v, const char* name) {
    struct Big b; b.id = id; b.big = v; int i = 0;
    for (; name[i] && i < 12; i++) b.name[i] = name[i];
    b.name[i] = 0; b.tail = (short)(id * 3);
    return b;
}
static int total(struct Big a, u64 extra, struct Big b, struct Small s) { return (int)(a.big + b.big + extra) + a.id * b.id + a.tail + b.tail + s.a + s.b; }
static int add2(int a, int b) { return a + b; }
static int mul2(int a, int b) { return a * b; }
static u64 wide2(u64 a, int b) { return a * (u64)b + 1; }
static int (*ops[])(int, int) = {add2, mul2, 0};
static const char* const words[] = {"alpha", "beta", "gamma"};
static struct Big table[2] = {{1, 0x1122334455667788ULL, "one", 11}, {2, 5ULL, "two", -22}};
static int apply(int (*f)(int, int), int a, int b) { return f(a, b); }
static int five(int a, u64 b, int c, u64 d, int e, u64 f, char g, short h) { return (int)(a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8); }
static void aggregates(void) {
    struct Pair p = {3, 4}; p = swap(p); printf("pair %d %d %d\n", p.x, p.y, swap(p).x);
    struct Small s = {1000, 65}; s = grow(s, 24); printf("small %d %c\n", s.a, s.b);
    struct Big a = make(7, 0x100000005ULL, "seven"); struct Big b = a; b.name[0] = 'S'; b.id++;
    printf("big %d %s %d %s %d\n", a.id, a.name, b.id, b.name, total(a, 0xffffffffffULL, b, s));
    printf("chosen %s\n", (a.id > 7 ? a : b).name);
    printf("nested %d\n", total(make(1, 2ULL, "x"), 3ULL, make(4, 5ULL, "y"), grow(s, -1)));
    printf("ops %d %d %d\n", ops[0](3, 4), apply(ops[1], 6, 7), ops[2] == 0);
    u64 (*w)(u64, int) = wide2; show64("wide2", w(0x100000000ULL, 3));
    printf("words %s %s %s %d %s %d\n", words[0], words[2], words[1], table[1].id, table[0].name, table[1].tail);
    show64("table", table[0].big);
    printf("five %d\n", five(1, 0x1000000002ULL, 3, 4ULL, 5, 0xffffffffffffffffULL, 'x', -8));
    struct Big zero = {0}; int bits = 0; for (int i = 0; i < 13; i++) bits |= zero.name[i]; printf("zero %d %d %d\n", bits, zero.id, zero.tail);
    int grid[3][4] = {{1, 2, 3, 4}, {5}, {9, 10}}; int t = 0; for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) t = t * 3 + grid[i][j]; printf("grid %d\n", t);
}
/* a frame over 4 KiB, a long function and many constants (arm32 literal pools) */
#define STEP h = (h ^ (k + 0x89abcdefu)) * 16777619u; if (h & 1u << (k & 31)) h += 0x7654321u + k; k += 0x10203u;
#define STEP8 STEP STEP STEP STEP STEP STEP STEP STEP
#define STEP64 STEP8 STEP8 STEP8 STEP8 STEP8 STEP8 STEP8 STEP8
static u32 large(int n) {
    u8 buffer[9000]; int more[700]; u32 h = 2166136261u; u32 k = 0;
    for (int i = 0; i < 9000; i++) buffer[i] = (u8)(i * n);
    for (int i = 0; i < 700; i++) more[i] = i * n;
    STEP64 STEP64
    for (int i = 0; i < 9000; i += 7) h = h * 5 + buffer[i];
    for (int i = 0; i < 700; i++) h += (u32)more[i];
    return h;
}
int main(int argc, char** argv) {
    (void)argc; (void)argv;
    sum_lo = 1; sum_hi = 2;
    arithmetic(); compare(); convert(); aggregates();
    printf("switch %d %d %d %d %d %d\n", classify(-5), classify(1), classify(100000), classify(7), classify(0x7fffffff), classify(8));
    printf("switch64 %d %d %d %d %d\n", classify64(1LL), classify64(0x100000001LL), classify64(-1LL), classify64(0x7fffffff00000000LL), classify64(0LL));
    printf("large %u %u\n", large(3), large(77));
    printf("format [%5d] [%-5s] [%05u] [%x] [%c]\n", 42, "ab", 42u, 0xbeefu, 'z');
    return 0;
}
