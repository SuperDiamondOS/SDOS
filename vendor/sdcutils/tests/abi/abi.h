/* The calling convention test: side_a.c and side_b.c call each other with
   every kind of argument. Each side is built once by SDCC and once by the
   reference compiler (gcc, clang for arm32); all combinations must print the
   same. Only out() comes from the host (abi_host.c). */
typedef unsigned long long u64;
typedef long long i64;
struct S1 { char a; };
struct S3 { char a[3]; };
struct S4 { short a, b; };
struct S8 { int a, b; };
struct S12 { int a; i64 b; };
struct S40 { int a[9]; char tail[4]; };
struct Item { const char* name; int (*run)(int); struct S12 data; unsigned char flag; };

void out(const char* name, u64 value);

int b_ints(int a, int b, int c, int d, int e, int f);
i64 b_wide(int a, i64 b, i64 c, int d, u64 e);
i64 b_pair_split(int a, int b, int c, i64 d);
int b_small(char a, unsigned char b, short c, unsigned short d, signed char e);
struct S1 b_s1(struct S1 v, int k);
struct S3 b_s3(struct S3 v, int k);
struct S4 b_s4(int k, struct S4 v);
struct S8 b_s8(struct S8 v, struct S8 w);
struct S12 b_s12(int k, struct S12 v);
struct S40 b_s40(struct S40 v, i64 k, struct S4 w);
int b_variadic(const char* kinds, ...);
int b_callback(int (*f)(int, i64, struct S8), int n);
signed char b_schar(int v); unsigned short b_ushort(int v);
extern struct Item b_items[3];
extern int b_counter;
int b_addresses(void);
int b_order(void);
int a_double(int v);
struct S8 a_make(int a, int b);
void run(void);
