/* SDC_C_COMPILER feature test: sdcutils_build.sh test compiles this with
   gcc and with sdcc and compares the output. Only portable C here. */
#define COUNT 8
#define GREETING "hello"

typedef struct Point { int x, y; } Point;
struct Node { int value; struct Node* next; };
union Bits { long long whole; unsigned char bytes[8]; };
enum Color { RED, GREEN = 5, BLUE };

static int counter;
int table[] = {5, 3, 9, 1, 7, 2, 8, 6};
char message[] = "global string";
char* names[] = {"zero", "one", "two"};
Point origin = {10, -20};
long big = 1234567890123L;
unsigned char small = 250;
short negative_short = -1234;

static int square(int v) { return v * v; }
int add3(int a, int b, int c) { return a + b + c; }
long sum6(long a, long b, long c, long d, long e, long f) { return a + b + c + d + e + f; }
long sum9(long a, long b, long c, long d, long e, long f, int g, char h, long i) { return a + b + c + d + e + f + g * 100 + h * 1000 + i * 10000; }
int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
void bump(int* p) { (*p)++; counter++; }
int string_length(char* s) { int n = 0; while (*s++) n++; return n; }

void sort(int* a, int n) {
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (a[j] < a[i]) { int t = a[i]; a[i] = a[j]; a[j] = t; }
}

int classify(int v) {
    switch (v) {
    case 0: return 100;
    case 1:
    case 2: return 200;
    case -5: return 300;
    default: break;
    }
    return -1;
}

int next_id(void) { static int id = 40; return ++id; }

int main(int argc, char** argv) {
    printf("argc=%d argv1=%s argv2=%s\n", argc, argv[1], argv[2]);
    /* arithmetic */
    int a = 17, b = 5;
    printf("arith %d %d %d %d %d\n", a + b, a - b, a * b, a / b, a % b);
    printf("neg %d %d %d\n", -a / b, -a % b, -(a * b));
    printf("bits %d %d %d %d %d %d\n", a & b, a | b, a ^ b, a << 3, a >> 2, ~a);
    printf("cmp %d %d %d %d %d %d\n", a < b, a <= b, a > b, a >= b, a == b, a != b);
    printf("logic %d %d %d %d\n", a && b, a && 0, 0 || b, !a);
    unsigned int u = 4000000000u;
    printf("unsigned %u %u %d\n", u, u / 3, u > 5);
    long l = big * 3;
    printf("long %ld %ld\n", l, big % 1000);
    printf("hex %x %X %08x\n", 48879, 3054, 255);
    char c = 200; unsigned char uc = 200;
    printf("char %d %d %d\n", c, uc, small + 10);
    printf("short %d\n", negative_short);
    int shift = -16;
    printf("shift %d %u\n", shift >> 2, (unsigned)shift >> 28);
    /* assignment operators */
    int x = 10;
    x += 5; x -= 3; x *= 4; x /= 6; x %= 5; x <<= 3; x >>= 1; x |= 1; x &= 13; x ^= 6;
    printf("ops %d\n", x);
    int i = 5;
    int pre = ++i, post = i++;
    int after_post = i--;
    int after_pre = --i;
    printf("incdec %d %d %d %d %d\n", pre, post, after_post, after_pre, i);
    /* arrays, pointers */
    sort(table, COUNT);
    for (int k = 0; k < COUNT; k++) printf("%d ", table[k]);
    printf("\n");
    int* p = table + 2;
    printf("ptr %d %d %d %d\n", *p, p[1], *(p + 2), (int)(p - table));
    p += 3; p--;
    printf("ptr2 %d\n", *p);
    int grid[3][4];
    for (int r = 0; r < 3; r++) for (int k = 0; k < 4; k++) grid[r][k] = r * 10 + k;
    printf("grid %d %d %d\n", grid[1][2], grid[2][3], (int)sizeof(grid));
    char local[] = "local";
    int counts[5] = {1, 2};
    printf("init %s %d %d %d %d\n", local, counts[0], counts[1], counts[4], (int)sizeof(local));
    /* strings */
    printf("strings %s %d %s %s\n", message, string_length(message), names[2], GREETING);
    char buffer[32];
    strcpy(buffer, "abc");
    strcat(buffer, "def");
    printf("buffer %s %d %d\n", buffer, (int)strlen(buffer), strcmp(buffer, "abcdef"));
    /* structs, unions, enums */
    Point pt = {3, 4};
    Point copy = pt;
    copy.x = 30;
    Point* pp = &pt;
    pp->y += 1;
    printf("struct %d %d %d %d %d %d\n", pt.x, pt.y, copy.x, copy.y, origin.x, origin.y);
    struct Node n3 = {3, 0}, n2 = {2, &n3}, n1 = {1, &n2};
    int total = 0;
    for (struct Node* n = &n1; n; n = n->next) total += n->value;
    printf("list %d %d\n", total, (int)sizeof(struct Node));
    union Bits bits;
    bits.whole = 0x0102030405060708L;
    printf("union %d %d %d\n", bits.bytes[0], bits.bytes[7], (int)sizeof(union Bits));
    printf("enum %d %d %d\n", RED, GREEN, BLUE);
    /* functions */
    printf("calls %d %d %ld %d %ld\n", square(9), add3(1, 2, 3), sum6(1, 2, 3, 4, 5, 6), fib(15), sum9(1, 2, 3, 4, 5, 6, 7, 8, 9));
    printf("many %d %d %d %d %d %d %d %d %d %s\n", 1, 2, 3, 4, 5, 6, 7, 8, 9, "ten");
    int value = 7;
    bump(&value); bump(&value);
    printf("bump %d %d\n", value, counter);
    printf("static %d %d %d\n", next_id(), next_id(), next_id());
    printf("switch %d %d %d %d %d\n", classify(0), classify(2), classify(-5), classify(9), classify(1));
    /* control flow */
    int loops = 0;
    for (int k = 0; k < 100; k++) { if (k % 2) continue; if (k > 20) break; loops++; }
    int w = 0; while (w < 10) w += 3;
    int d = 0; do { d++; } while (d < 5);
    printf("loops %d %d %d %d\n", loops, w, d, a > b ? a : b);
    /* heap */
    int* heap = malloc(10 * sizeof(int));
    for (int k = 0; k < 10; k++) heap[k] = k * k;
    printf("heap %d %d\n", heap[3], heap[9]);
    free(heap);
    char* text = (char*)malloc(16);
    memset(text, 'x', 5); text[5] = 0;
    printf("memset %s\n", text);
    free(text);
    printf("casts %d %d %ld %d\n", (char)300, (unsigned char)-1, (long)-1, (int)sizeof(long));
    printf("pad [%5d] [%-5s] [%5s] [%c]\n", 42, "ab", "cd", 'z');
    puts("done");
    return 0;
}
