/* CPU: how fast the processor really runs, and the highest clock it offers.

     CPU [INFO]     name, clocks, what holds it back
     CPU MAX        ask for its highest clock (the processor still slows itself down when it gets hot)

   The clock registers are only touched on Intel processors that say they have them,
   and not in a virtual machine. Nothing beyond the maker's own top ratio is asked for. */
#include "user_api.h"
typedef unsigned long long u64_;
static const struct KernelApi* k;
static char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static int equal(const char* a, const char* b) { while (*a && up(*a) == up(*b)) { a++; b++; } return up(*a) == up(*b); }
static void cpuid(u32 leaf, u32* r) { __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0)); }
static u64_ msr(u32 n) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(n)); return (u64_)d << 32 | a; }
static void set_msr(u32 n, u64_ v) { __asm__ volatile("wrmsr" :: "c"(n), "a"((u32)v), "d"((u32)(v >> 32))); }
static u64_ tsc(void) { u32 a, d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return (u64_)d << 32 | a; }
static void number(u32 n) { char b[11]; int i = 10; b[i] = 0; do { b[--i] = (char)('0' + n % 10); n /= 10; } while (n); k->print(b + i); }
static void hex(u64_ v) { char b[17]; for (int i = 0; i < 16; i++) b[i] = "0123456789abcdef"[(u32)(v >> (60 - 4 * i)) & 15]; b[16] = 0; k->print(b); }
static void line(const char* s, u32 n, const char* unit) { k->print(s); number(n); k->print(unit); k->print("\n"); }
/* Additions that wait for each other take one clock each; the shortest of many tries has no interruption in it. */
static u32 ticks_per_1000(void) {
    u32 best = ~0u;
    for (int t = 0; t < 300; t++) {
        u32 n = 25000; usize x = 1; u64_ a = tsc();
        __asm__ volatile("1: add %1, %1\n add %1, %1\n add %1, %1\n add %1, %1\n add %1, %1\n add %1, %1\n add %1, %1\n add %1, %1\n sub $1, %0\n jnz 1b" : "+r"(n), "+r"(x) :: "cc");
        u32 d = (u32)(tsc() - a); if (d < best) best = d;
    }
    return best / 200;      /* 200000 additions */
}
static int clocks, turbo, haswell, bias;      /* which registers there are */
static u32 base;
static void look(void) {
    u32 r[4], most, name[13]; cpuid(0, r); most = r[0]; int intel = r[1] == 0x756e6547;
    cpuid(1, r); u32 family = r[0] >> 8 & 15, model = (r[0] >> 4 & 15) | (r[0] >> 12 & 0xf0); int guest = (int)(r[2] >> 31), step = (int)(r[2] >> 7 & 1);
    if (intel && family == 6 && !guest && step && most >= 6) {
        cpuid(6, r); turbo = (int)(r[0] >> 1 & 1); bias = (int)(r[2] >> 3 & 1); clocks = (int)(r[2] & 1);
        haswell = model == 0x3c || model == 0x45 || model == 0x46;
    }
    cpuid(0x80000000u, r); if (r[0] >= 0x80000004u) { for (u32 i = 0; i < 3; i++) cpuid(0x80000002u + i, name + 4 * i); name[12] = 0; const char* s = (const char*)name; while (*s == ' ') s++; k->print(s); k->print("\n"); }
}
static u32 now_mhz(void) { u32 t = ticks_per_1000(); return base && t ? (u32)((u64_)base * 1000 / t) : 0; }
static void info(void) {
    if (!clocks || !haswell) { line("Time stamp ticks for 1000 clocks: ", ticks_per_1000(), ""); k->print("Clock registers: not used on this processor\n"); return; }
    u64_ plat = msr(0xce), enable = msr(0x1a0), therm = msr(0x19c), mod = msr(0x19a), hold = msr(0x690);
    base = (u32)(plat >> 8 & 255) * 100;
    line("Runs now at:  ", now_mhz(), " MHz (measured)");
    line("Normal clock: ", base, " MHz"); if (turbo) line("Top clock:    ", (u32)(msr(0x1ad) & 255) * 100, " MHz");
    line("Asked for:    ", (u32)(msr(0x199) >> 8 & 255) * 100, " MHz"); line("Chip says:    ", (u32)(msr(0x198) >> 8 & 255) * 100, " MHz");
    line("Temperature:  ", (u32)(msr(0x1a2) >> 16 & 255) - (u32)(therm >> 16 & 127), " C");
    if (therm & 1) k->print("It is too hot and slows down.\n");
    if (mod & 16) k->print("The clock is being interrupted (clock modulation).\n");
    if (enable >> 38 & 1) k->print("Turbo is switched off.\n");
    if (!(enable >> 16 & 1)) k->print("SpeedStep is switched off: the clock cannot be changed.\n");
    k->print("Registers: 19a "); hex(mod); k->print(" 19c "); hex(therm); k->print("\n 1a0 "); hex(enable); k->print(" 1b0 "); hex(bias ? msr(0x1b0) : 0);
    k->print("\n 610 "); hex(msr(0x610)); k->print(" 690 "); hex(hold); k->print("\n");
}
static void max(void) {
    if (!clocks || !haswell) { k->print("CPU: the clock of this processor is not known to SDOS.\n"); return; }
    u64_ enable = msr(0x1a0); base = (u32)(msr(0xce) >> 8 & 255) * 100; u32 before = now_mhz();
    if (!(enable >> 16 & 1)) { if (enable >> 20 & 1) { k->print("CPU: the BIOS has locked the clock.\n"); return; } set_msr(0x1a0, enable | 1u << 16); }
    u32 top = turbo && !(enable >> 38 & 1) ? (u32)(msr(0x1ad) & 255) : base / 100;
    set_msr(0x199, (msr(0x199) & ~(u64_)0xffff) | (top << 8)); if (bias) set_msr(0x1b0, msr(0x1b0) & ~(u64_)15);
    for (int i = 0; i < 20; i++) (void)ticks_per_1000();
    line("Before: ", before, " MHz"); line("Now:    ", now_mhz(), " MHz");
}
void app_main(const struct KernelApi* api) {
    k = api; const char* s = k->get_command_line ? k->get_command_line() : ""; char w[8]; usize n = 0; while (*s == ' ') s++; while (*s && *s != ' ' && n < 7) w[n++] = *s++; w[n] = 0;
    if (w[0] && !equal(w, "INFO") && !equal(w, "MAX")) { k->print("Usage: CPU [INFO]   how fast the processor runs\n       CPU MAX      ask for its highest clock\n"); return; }
    look(); if (equal(w, "MAX")) max(); else info();
}