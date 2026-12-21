/* Shared source of the crash-test apps (x86: i686 and x86_64).

     CRASHAPP        ring 3 app            a fault stops only the app
     CRASHAPPKERNEL  ring 0 app            a fault in its own code stops only the app
                     (/SDOS/TERM/TEST/CRASHKRN.BIN)
     CRASHBSOD       ring 0 app built with SDOS_I_LOVE_BSODS=1: a fault halts
                     the machine with the kernel exception screen
                     (/SDOS/TERM/TEST/CRASHBSD.BIN)

   Run without arguments for the list of modes: one per CPU exception vector
   (0-31) plus null/stack/thread. Where the CPU cannot raise an exception on
   purpose (machine check, NMI, virtualization, ...), the mode executes
   "int N", which enters the same IDT vector as a software interrupt; that
   needs ring 0 (from ring 3, int N is itself a general protection fault,
   except int3/into, whose gates allow ring 3). The including file defines
   CRASH_RING (0 or 3), CRASH_BSOD (0 or 1) and CRASH_NAME. */
#include "user_api.h"

#ifndef CRASH_RING
#error define CRASH_RING
#endif

#define noinline __attribute__((noinline))
typedef void (*crash_fn)(void);

static const struct KernelApi* g_api;
static volatile int zero;
struct Record { int id; int values[4]; };

static void say(const char* text) { g_api->print(text); }
static void say_number(unsigned value) {
    char text[12]; int n = 0;
    do { text[n++] = (char)('0' + value % 10U); value /= 10U; } while (value && n < 11);
    char out[12]; int i = 0;
    while (n) out[i++] = text[--n];
    out[i] = 0;
    say(out);
}
static int same(const char* a, const char* b) {
    while (*a && *b) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* ---- the faults ------------------------------------------------------- */
noinline static void write_through(struct Record* record, int value) {
    record->values[2] = value;  /* faults here when record is null */
}
noinline static void do_null(void) { write_through((struct Record*)(usize)zero, 42); }
noinline static void do_de(void) {
    __asm__ volatile("xor %%edx, %%edx\n\tmov $1, %%eax\n\tdivl %0" :: "r"(zero) : "eax", "edx");
}
noinline static void do_db(void) { __asm__ volatile(".byte 0xf1"); }       /* icebp / int1 */
noinline static void do_bp(void) { __asm__ volatile("int3"); }
noinline static void do_of(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("int $4");                                            /* no INTO in 64-bit mode */
#else
    __asm__ volatile("mov $0x7f, %%al\n\tadd $1, %%al\n\t.byte 0xce" ::: "eax", "cc");   /* into */
#endif
}
__attribute__((unused)) static int g_bounds[2] = {1, 2};
noinline static void do_br(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("int $5");                                            /* no BOUND in 64-bit mode */
#else
    __asm__ volatile("mov $5, %%eax\n\t.byte 0x62, 0x01" :: "c"(g_bounds) : "eax");    /* bound eax,[ecx] */
#endif
}
noinline static void do_ud(void) { __asm__ volatile("ud2"); }
noinline static void do_nm(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("mov %%cr0, %%rax\n\tor $8, %%rax\n\tmov %%rax, %%cr0\n\tfld1" ::: "rax");    /* CR0.TS */
#else
    __asm__ volatile("mov %%cr0, %%eax\n\tor $8, %%eax\n\tmov %%eax, %%cr0\n\tfld1" ::: "eax");
#endif
}
noinline static void do_ts(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("int $10");
#else
    /* IRET with EFLAGS.NT set returns to the TSS back link, which is null. */
    __asm__ volatile("pushfl\n\torl $0x4000, (%%esp)\n\tpopfl\n\tiret" ::: "memory");
#endif
}
/* Not-present data descriptors the kernel keeps for this: x86_64 0x50
   (DPL 3); i686 0x30 (DPL 3) and 0x38 (DPL 0). */
noinline static void do_np(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("mov %0, %%ax\n\tmov %%ax, %%ds" :: "i"(CRASH_RING == 3 ? 0x53 : 0x50) : "eax");
#else
    __asm__ volatile("mov %0, %%ax\n\tmov %%ax, %%ds" :: "i"(CRASH_RING == 3 ? 0x33 : 0x30) : "eax");
#endif
}
noinline static void do_ss(void) {
#ifdef SDOS_X86_64
    /* A non-canonical address through rsp uses SS: #SS instead of #GP. */
    __asm__ volatile("movabs $0x8000000000000000, %%rax\n\tmov (%%rsp,%%rax,1), %%rdx" ::: "rax", "rdx");
#else
    __asm__ volatile("mov %0, %%ax\n\tmov %%ax, %%ss" :: "i"(CRASH_RING == 3 ? 0x33 : 0x38) : "eax");
#endif
}
noinline static void do_gp(void) {
#if CRASH_RING == 3
    __asm__ volatile("hlt");                                               /* privileged */
#elif defined(SDOS_X86_64)
    __asm__ volatile("movabs $0x8000000000000000, %%rax\n\tmov (%%rax), %%rdx" ::: "rax", "rdx");
#else
    __asm__ volatile("mov $0xfff8, %%ax\n\tmov %%ax, %%ds" ::: "eax");     /* beyond the GDT */
#endif
}
noinline static void do_pf(void) {
#ifdef SDOS_X86_64
    (void)*(volatile int*)0x00007f0000000000UL;                            /* not mapped */
#else
    (void)*(volatile int*)0x0013f000U;                                     /* i686 fault-probe page (never mapped) */
#endif
}
noinline static void do_mf(void) {
    static unsigned short control = 0x037b;                                /* unmask zero divide */
    __asm__ volatile("fninit\n\tfldcw %0\n\tfld1\n\tfldz\n\tfdivrp\n\tfwait" :: "m"(control));
}
noinline static void do_ac(void) {
#ifdef SDOS_X86_64
    __asm__ volatile("pushfq\n\torq $0x40000, (%%rsp)\n\tpopfq\n\tmov 1(%%rsp), %%rax" ::: "rax", "memory");
#else
    __asm__ volatile("pushfl\n\torl $0x40000, (%%esp)\n\tpopfl\n\tmov 1(%%esp), %%eax" ::: "eax", "memory");
#endif
}
noinline static void do_xm(void) {
    static unsigned csr = 0x1d00;                                          /* unmask invalid + zero divide */
    __asm__ volatile("ldmxcsr %0\n\txorps %%xmm0, %%xmm0\n\tdivss %%xmm0, %%xmm0" :: "m"(csr) : "xmm0");
}
#pragma GCC diagnostic ignored "-Winfinite-recursion"   /* on purpose */
noinline static int recurse(int depth) {
    volatile char pad[512];
    pad[0] = (char)depth;
    return recurse(depth + 1) + pad[0];
}
noinline static void do_stack(void) { (void)recurse(0); }
/* Kernel memory protection: the kernel heap lies below the user heap, so
   reading downwards from a mem_alloc block in 2 MiB steps reaches it. Only
   reads, so nothing is damaged when it is not protected. */
noinline static void do_kmem(void) {
    volatile unsigned char* block = g_api->mem_alloc ? g_api->mem_alloc(64) : 0;
    if (!block) return;
    for (usize a = (usize)block; a >= 0x400000UL; a -= 0x200000UL) (void)*(volatile unsigned char*)a;
}

#define SOFT(n) noinline static void soft_##n(void) { __asm__ volatile("int $" #n); }
SOFT(0) SOFT(1) SOFT(2) SOFT(3) SOFT(4) SOFT(5) SOFT(6) SOFT(7) SOFT(8) SOFT(9) SOFT(10) SOFT(11)
SOFT(12) SOFT(13) SOFT(14) SOFT(15) SOFT(16) SOFT(17) SOFT(18) SOFT(19) SOFT(20) SOFT(21) SOFT(22)
SOFT(23) SOFT(24) SOFT(25) SOFT(26) SOFT(27) SOFT(28) SOFT(29) SOFT(30) SOFT(31)
static const crash_fn g_soft[32] = {
    soft_0, soft_1, soft_2, soft_3, soft_4, soft_5, soft_6, soft_7, soft_8, soft_9, soft_10, soft_11,
    soft_12, soft_13, soft_14, soft_15, soft_16, soft_17, soft_18, soft_19, soft_20, soft_21, soft_22,
    soft_23, soft_24, soft_25, soft_26, soft_27, soft_28, soft_29, soft_30, soft_31};
/* Vectors where the CPU pushes an error code: "int N" pushes none. */
__attribute__((unused)) static int error_code_vector(int v) { return v == 8 || (v >= 10 && v <= 14) || v == 17 || v == 21 || v == 29 || v == 30; }

/* ---- the table -------------------------------------------------------- */
#define ANY   0
#define R0    1   /* ring 0 only */
#define R3    2   /* ring 3 only */
#define SOFTV 4   /* int N (software); see soft_reason() */
#define NONE  8   /* not available here */
#define KMEM  16  /* needs x86_64 kernel memory protection */
struct Mode { const char* name; int vector; const char* title; const char* what; int needs; crash_fn run; };

#ifdef SDOS_X86_64
#define X64_SOFT SOFTV
#define I686_ONLY_OR_SOFT SOFTV
#else
#define X64_SOFT 0
#define I686_ONLY_OR_SOFT 0
#endif
static const struct Mode g_modes[] = {
    {"null", 14, "null pointer write", "write through a null pointer (page 0 is mapped for ring 0)", R3, do_null},
    {"de", 0, "divide error", "integer divide by zero", ANY, do_de},
    {"db", 1, "debug (icebp)", "icebp (int1) raises a debug exception", ANY, do_db},
    {"nmi", 2, "NMI (int 2)", "int $2 (a real NMI needs hardware)", SOFTV, 0},
    {"bp", 3, "breakpoint (int3)", "int3", ANY, do_bp},
    {"of", 4, "overflow (into)", "INTO after a signed overflow (x86_64 has no INTO: int $4)", ANY, do_of},
    {"br", 5, "bound range", "BOUND with an index outside the bounds (x86_64 has no BOUND: int $5)", I686_ONLY_OR_SOFT, do_br},
    {"ud", 6, "invalid opcode (ud2)", "ud2", ANY, do_ud},
    {"nm", 7, "device not available", "x87 instruction with CR0.TS set", R0, do_nm},
    {"df", 8, "double fault (int 8)", "int $8 (a real double fault needs a broken IDT or stack)", SOFTV, 0},
    {"cso", 9, "coproc. overrun (int 9)", "int $9 (raised only by the 386 and its FPU)", SOFTV, 0},
    {"ts", 10, "invalid TSS", "IRET with EFLAGS.NT set and a null back link (x86_64: int $10)", X64_SOFT, do_ts},
    {"np", 11, "segment not present", "load DS with a not-present descriptor", ANY, do_np},
    {"ss", 12, "stack-segment fault", "x86_64: non-canonical address through RSP; i686: load SS with a not-present descriptor", ANY, do_ss},
    {"gp", 13, "general protection", "ring 3: hlt; ring 0: non-canonical address (i686: selector beyond the GDT)", ANY, do_gp},
    {"pf", 14, "page fault", "read an unmapped address", ANY, do_pf},
    {"r15", 15, "reserved (int 15)", "int $15", SOFTV, 0},
    {"mf", 16, "x87 FP exception", "unmasked x87 divide by zero", ANY, do_mf},
    {"ac", 17, "alignment check", "EFLAGS.AC + misaligned load (the CPU checks at CPL 3 only)", R3, do_ac},
    {"mc", 18, "machine check (int 18)", "int $18 (a real machine check needs failing hardware)", SOFTV, 0},
    {"xm", 19, "SIMD FP exception", "unmasked SSE 0/0", ANY, do_xm},
    {"ve", 20, "virtualization (int 20)", "int $20 (raised only inside a VM with EPT)", SOFTV, 0},
    {"cp", 21, "control prot. (int 21)", "int $21 (CET shadow stacks are off)", SOFTV, 0},
    {"r22", 22, "reserved (int 22)", "int $22", SOFTV, 0},
    {"r23", 23, "reserved (int 23)", "int $23", SOFTV, 0},
    {"r24", 24, "reserved (int 24)", "int $24", SOFTV, 0},
    {"r25", 25, "reserved (int 25)", "int $25", SOFTV, 0},
    {"r26", 26, "reserved (int 26)", "int $26", SOFTV, 0},
    {"r27", 27, "reserved (int 27)", "int $27", SOFTV, 0},
    {"hv", 28, "hypervisor inj. (int 28)", "int $28 (AMD SEV-SNP)", SOFTV, 0},
    {"vc", 29, "VMM comm. (int 29)", "int $29 (AMD SEV-ES)", SOFTV, 0},
    {"sx", 30, "security exc. (int 30)", "int $30 (AMD SVM)", SOFTV, 0},
    {"r31", 31, "reserved (int 31)", "int $31", SOFTV, 0},
    {"kmem", 14, "read kernel memory", "read downwards from a mem_alloc block into the kernel heap", R3 | KMEM, do_kmem},
    {"stack", 14, "stack overflow", "endless recursion until the stack guard page", ANY, do_stack},
    {"thread", 14, "fault in a thread", "page fault in a second thread; the main thread keeps running", ANY, 0},
};
#define MODE_COUNT (sizeof(g_modes) / sizeof(g_modes[0]))

/* Why a mode cannot run in this build, or 0. */
static const char* unavailable(const struct Mode* m) {
    if ((m->needs & R0) && CRASH_RING == 3) return "ring 0 only (try CRASHAPPKERNEL / CRASHBSOD)";
    if ((m->needs & R3) && CRASH_RING == 0) {
        if (same(m->name, "null")) return "page 0 is mapped for ring 0, so no fault (use pf)";
        if (same(m->name, "kmem")) return "ring 0 code may read all memory (try CRASHAPP)";
        return "the CPU only checks alignment at CPL 3 (try CRASHAPP)";
    }
    if (m->needs & SOFTV) {
        if (CRASH_RING == 3 && m->vector != 3 && m->vector != 4)
            return "int N needs ring 0; in ring 3 it is a #GP (try CRASHAPPKERNEL)";
#ifndef SDOS_X86_64
        if (error_code_vector(m->vector)) return "i686: int N pushes no error code, the frame would be misread";
#endif
    }
#ifndef SDOS_X86_64
    if (same(m->name, "stack")) return "i686 has no stack guard pages yet: it would overwrite kernel memory";
    if (m->needs & KMEM) return "i686 does not protect kernel memory from ring 3 yet";
#endif
    return 0;
}

static void pad(unsigned used, unsigned width) { while (used++ < width) say(" "); }
static unsigned text_length(const char* s) { unsigned n = 0; while (s[n]) n++; return n; }
static void show_modes(void) {
    say(CRASH_NAME ": crash on purpose. ");
    say(CRASH_RING == 3 ? "Ring 3 app: a fault stops only this app.\n" :
        CRASH_BSOD ? "Ring 0, SDOS_I_LOVE_BSODS=1: a fault halts the machine.\n" :
                     "Ring 0 app: a fault in its own code stops only this app.\n");
    say("Usage: " CRASH_NAME " <mode>  or  " CRASH_NAME " int <0-31>    (- = not in this build)\n");
    /* Two columns of 39 characters: [-]name #vector title */
    for (unsigned i = 0; i < MODE_COUNT; i++) {
        const struct Mode* m = &g_modes[i];
        say(unavailable(m) ? "-" : " ");
        say(m->name); pad(text_length(m->name), 7);
        say("#"); say_number((unsigned)m->vector); pad(m->vector < 10 ? 1 : 2, 3);
        say(m->title);
        if (i % 2 == 0 && i + 1 < MODE_COUNT) pad(1 + 7 + 1 + 3 + text_length(m->title), 39);
        else say("\n");
    }
    say("Running a mode prints what it does, or why it is not available here.\n");
}
static void crash_thread(void* arg) { (void)arg; do_pf(); }

static void run_mode(const struct Mode* m) {
    say(CRASH_NAME ": about to fault ("); say(m->name); say(", vector "); say_number((unsigned)m->vector);
    say("): "); say(m->what); say("\n");
    if (same(m->name, "thread")) {
        int id = g_api->thread_create ? g_api->thread_create(crash_thread, 0, 0) : -1;
        if (id < 0) { say(CRASH_NAME ": thread_create failed\n"); return; }
        g_api->thread_join(id, 5000);
        say(CRASH_NAME ": main thread still running after the thread crashed\n");
        return;
    }
    if (m->run) m->run(); else g_soft[m->vector]();
    say(CRASH_NAME ": did not fault?\n");
}

void app_main(const struct KernelApi* api) {
    g_api = api;
    const char* args = api->get_command_line ? api->get_command_line() : "";
    while (*args == ' ') args++;
    if (!*args) { show_modes(); return; }
    char word[16]; unsigned n = 0;
    while (args[n] && args[n] != ' ' && n + 1 < sizeof(word)) { word[n] = args[n]; n++; }
    word[n] = 0;
    const char* rest = args + n;
    while (*rest == ' ') rest++;
    if (same(word, "int")) {
        int v = 0, digits = 0;
        while (*rest >= '0' && *rest <= '9') { v = v * 10 + (*rest++ - '0'); digits++; }
        if (!digits || v > 31) { say("Usage: " CRASH_NAME " int <0-31>\n"); return; }
#ifndef SDOS_X86_64
        if (error_code_vector(v)) { say(CRASH_NAME ": i686 cannot simulate an error-code vector with int N\n"); return; }
#endif
        say(CRASH_NAME ": about to execute int "); say_number((unsigned)v); say("\n");
        g_soft[v]();
        say(CRASH_NAME ": did not fault?\n");
        return;
    }
    for (unsigned i = 0; i < MODE_COUNT; i++) {
        if (!same(word, g_modes[i].name)) continue;
        const char* why = unavailable(&g_modes[i]);
        if (why) { say(CRASH_NAME " "); say(word); say(": not available here: "); say(why); say("\n"); return; }
        run_mode(&g_modes[i]);
        return;
    }
    say(CRASH_NAME ": unknown mode '"); say(word); say("'. Run " CRASH_NAME " without arguments for the list.\n");
}
