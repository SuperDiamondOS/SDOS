/* CPL 3 applications and libraries on x86 (i686 and x86_64).

   A ring 3 app runs synchronously inside launch_binary_internal: the kernel
   saves its own context, drops to CPL 3 on a private user stack and resumes
   when the app returns (exit syscall) or faults. Every KernelApi entry the
   app receives is a tiny stub that enters the kernel by SYSCALL (x86_64) or
   int 0x80 (i686); the dispatcher calls the existing preemption gates, so
   kernel bookkeeping is unchanged. Libraries keep the ring they were built
   for: ring 3 libraries are plain code in the importer's ring, while ring 0
   libraries are only visible to ring 3 code when built with
   SDOS_CAN_RING_3_IMPORT=1, through thunks that run them in ring 0.

   Memory: all tasks use the same addresses. The kernel image, low memory and page
   tables are read-only for CPL 3 (CR0.WP is clear, so ring 0 may still
   write them), and the kernel heap is supervisor-only: CPL 3 code
   only reaches the pages of programs (kernel_api.c heaps_init). There, each
   program has page tables of its own (x86/views.h) that open only its image,
   stacks, allocations and window surfaces, and the syscall stubs.
   Privileged instructions and port I/O fault in ring 3, and a fault
   terminates only the offending app. i686 without PAE (before the Pentium
   Pro): ring 3 apps can still overwrite each other's memory and the heap. */
#include "ring3.h"
#include "task.h"
#include "kernel_api.h"
#include "terminal.h"
#include "paging.h"
#include "cpus.h"
typedef unsigned long long r3_u64;
__attribute__((weak)) int paging_guard_page(unsigned long address, int guard);

#define R3_STACK_SIZE (512U * 1024U)
#define R3_ARGS_BYTES 1024U   /* top of the user stack: get_command_line copy */
#define R3_EXIT_CALL 0x7fff0001U
#define R3_THUNK_CALL 0x40000000U
#define R3_THUNK_COUNT 512U
#define R3_STUB_BYTES 16U
#define R3_API_COUNT (sizeof(struct KernelApi) / sizeof(void*))

const struct KernelApi* kernel_api_user_table(void);
int kernel_api_lib_flags(int handle);

typedef r3_u64 (*r3_call_fn)(usize, usize, usize, usize, usize, usize, usize,
                          usize, usize, usize, usize, usize, usize, usize);
int kernel_api_lib_open_ring3(const char* path, int owner);
int kernel_api_lib_owner(int handle);
int kernel_api_lib_export_flags(int handle, const void* symbol);
struct Ring3Thunk { void* target; int handle, owner, table, output; };
static struct Ring3Thunk g_thunks[R3_THUNK_COUNT];
static u8* g_stub_code;          /* API stubs, exit stub, then thunks */
static struct KernelApi* g_syscall_api;
static usize g_exit_stub;
static void fault_reset_cpu_state(unsigned vector);
static int g_ready, g_failed;

static usize irq_off(void) {
    usize flags;
#ifdef SDOS_X86_64
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
#else
    __asm__ volatile("pushfl; pop %0; cli" : "=r"(flags) :: "memory");
#endif
    return flags;
}
static void irq_restore(usize flags) {
#ifdef SDOS_X86_64
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
#else
    __asm__ volatile("push %0; popfl" :: "r"(flags) : "memory", "cc");
#endif
}

/* x86_64: mov r10,rcx; mov eax,nr; syscall; ret
   i686:   mov eax,nr; int 0x80; ret */
static void emit_call(u8* at, u32 nr) {
    unsigned i = 0;
#ifdef SDOS_X86_64
    at[i++] = 0x49; at[i++] = 0x89; at[i++] = 0xca;
#endif
    at[i++] = 0xb8;
    for (unsigned b = 0; b < 4; b++) at[i++] = (u8)(nr >> (b * 8));
#ifdef SDOS_X86_64
    at[i++] = 0x0f; at[i++] = 0x05;
#else
    at[i++] = 0xcd; at[i++] = 0x80;
#endif
    at[i++] = 0xc3;
    while (i < R3_STUB_BYTES) at[i++] = 0xcc;
}

static int ring3_init(void) {
    if (g_ready) return 1;
    if (g_failed) return 0;
    usize slots = R3_API_COUNT + 1U + R3_THUNK_COUNT;
    g_stub_code = kernel_api_shared_mem_alloc(slots * R3_STUB_BYTES);
    g_syscall_api = kernel_api_shared_mem_alloc(sizeof(*g_syscall_api));
    if (!g_stub_code || !g_syscall_api) {
        kernel_api_mem_free(g_stub_code); kernel_api_mem_free(g_syscall_api);
        g_stub_code = 0; g_syscall_api = 0; g_failed = 1; return 0;
    }
    const void* const* kernel = (const void* const*)kernel_api_user_table();
    void** user = (void**)g_syscall_api;
    for (usize i = 0; i < R3_API_COUNT; i++) {
        emit_call(g_stub_code + i * R3_STUB_BYTES, (u32)i);
        user[i] = kernel[i] ? g_stub_code + i * R3_STUB_BYTES : 0;
    }
    g_exit_stub = (usize)(g_stub_code + R3_API_COUNT * R3_STUB_BYTES);
    emit_call((u8*)g_exit_stub, R3_EXIT_CALL);
    usize flags = irq_off();
    int ok = ring3_arch_init();
    /* CR0.NE: x87 errors raise #MF (not the legacy FERR# IRQ). CR0.AM: ring 3
       code that sets EFLAGS.AC gets #AC on misaligned access. CR4.OSXMMEXCPT
       (with OSFXSR): unmasked SSE errors raise #XM, not #UD. */
    usize cr;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr)); cr |= 0x20U | 0x40000U; __asm__ volatile("mov %0,%%cr0" :: "r"(cr));
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr)); if (cr & 0x200U) { cr |= 0x400U; __asm__ volatile("mov %0,%%cr4" :: "r"(cr)); }
    irq_restore(flags);
    if (!ok) { g_failed = 1; return 0; }
    g_ready = 1;
    return 1;
}

int ring3_prepare(void) { return ring3_init(); }

static u8* thunk_code(unsigned index) {
    return g_stub_code + (R3_API_COUNT + 1U + index) * R3_STUB_BYTES;
}
static void* thunk_for(int handle, void* target) {
    int owner = kernel_api_process_task(task_current()), free_slot = -1;
    for (unsigned i = 0; i < R3_THUNK_COUNT; i++) {
        struct Ring3Thunk* t = &g_thunks[i];
        if (t->target == target && t->handle == handle && t->owner == owner) return thunk_code(i);
        if (free_slot < 0 && (!t->target || kernel_api_lib_flags(t->handle) < 0 || !task_live(t->owner)))
            free_slot = (int)i;
    }
    if (free_slot < 0) return 0;
    struct Ring3Thunk* t = &g_thunks[free_slot];
    t->target = target; t->handle = handle; t->owner = owner;
    t->table = kernel_api_lib_export_flags(handle, target) & KLIB_EXPORT_KERNEL_TABLE;
    t->output = kernel_api_lib_export_flags(handle, target) & KLIB_EXPORT_OUTPUT;
    emit_call(thunk_code((unsigned)free_slot), R3_THUNK_CALL | (u32)free_slot);
    return thunk_code((unsigned)free_slot);
}

/* ---- addresses from ring 3 ---------------------------------------------- */
int ring3_user_call(void) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || !frame->user_call) return 0;
    frame->user_call = 0; frame->used_count = 0;
    return 1;
}
void ring3_user_done(void) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || !frame->used_count) return;
    frame->used_count = 0;
    kernel_api_memory_kept();
}
int ring3_user_range(const void* address, usize size, int how) {
    if (!size) return 1;
    if (!paging_user_range((unsigned long)address, size, how & RING3_WRITE)) return 0;
    if (how & RING3_SHORT) return 1;
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || frame->used_count == RING3_USED_MAX) return 0;
    frame->used[frame->used_count].start = (usize)address;
    frame->used[frame->used_count++].end = (usize)address + size;
    return 1;
}
int ring3_user_string(const char* text) {
    if (!text) return 1;
    for (usize at = (usize)text;;) {
        usize end = (at & ~(usize)4095U) + 4096U;
        if (!paging_user_range(at, end - at, 0)) return 0;
        for (; at < end; at++) if (!*(const volatile char*)at) return ring3_user_range(text, at + 1U - (usize)text, RING3_READ);
    }
}
/* Does a call that is not over yet use any of this memory? Also those of programs that
   started another one and wait for it. */
int ring3_in_use(usize start, usize size) {
    for (int id = 0; id < task_capacity(); id++) {
        if (!task_live(id)) continue;
        for (const struct Ring3Frame* f = task_data(id, TASK_DATA_RING3); f; f = f->prev)
            for (unsigned i = 0; i < f->used_count; i++)
                if (f->used[i].start < start + size && f->used[i].end > start) return 1;
    }
    return 0;
}
/* A mistake in the program, most likely: say so once. */
void ring3_refused(const char* function) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || frame->refused) return;
    frame->refused = 1;
    terminal_print("SDOS: "); terminal_print(function);
    terminal_print(": an address that is not this program's memory. Nothing done.\n");
}

/* For the two library functions below, which have no gate. */
static int ring3_text(const char* text) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (frame) frame->used_count = 0;
    int ok = text && ring3_user_string(text);
    if (!ok) ring3_refused("library");
    return ok;
}
static int ring3_lib_open(const char* path) {
    task_kernel_enter_named("lib_open");
    if (!ring3_text(path)) { task_kernel_leave(); return -1; }
    /* Threads share their process' library instances and thunks. */
    int handle = kernel_api_lib_open_ring3(path, kernel_api_process_task(task_current()));
    if (handle > 0 && !(kernel_api_lib_flags(handle) & (KLIB_FLAG_RING3 | KLIB_FLAG_RING3_IMPORT))) {
        /* A ring 0 library that did not opt in is not importable from ring 3. */
        kernel_api_lib_close(handle);
        handle = -7;
    }
    handle = kernel_api_lib_checked(path, handle);
    ring3_user_done();
    task_kernel_leave();
    return handle;
}
static void* ring3_lib_get_export(int handle, const char* name) {
    task_kernel_enter_named("lib_get_export");
    /* Only its own libraries, not those of drivers and other programs. */
    int mine = ring3_text(name) && kernel_api_lib_owner(handle) == kernel_api_process_task(task_current());
    void* symbol = mine ? kernel_api_lib_get_export(handle, name) : 0;
    int flags = kernel_api_lib_flags(handle);
    if (symbol && !(flags & KLIB_FLAG_RING3) && (kernel_api_lib_export_flags(handle, symbol) & KLIB_EXPORT_KERNEL_ONLY)) symbol = 0;
    if (symbol && (flags < 0 || !(flags & KLIB_FLAG_RING3)))
        symbol = flags >= 0 && (flags & KLIB_FLAG_RING3_IMPORT) ? thunk_for(handle, symbol) : 0;
    ring3_user_done();
    task_kernel_leave();
    return symbol;
}

static r3_u64 call14(const void* fn, const usize* a) {
    return ((r3_call_fn)fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6],
                            a[7], a[8], a[9], a[10], a[11], a[12], a[13]);
}

/* nr comes from the stub; a[] holds the 14 integer argument words. */
r3_u64 ring3_dispatch(usize nr, const usize* a) {
    if (nr == R3_EXIT_CALL) {
        struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
        if (frame) ring3_leave(frame, 0);
        return 0;
    }
    if (nr & R3_THUNK_CALL) {
        usize index = nr & ~(usize)R3_THUNK_CALL;
        if (index >= R3_THUNK_COUNT) return 0;
        struct Ring3Thunk* t = &g_thunks[index];
        if (!t->target || t->owner != kernel_api_process_task(task_current()) || kernel_api_lib_flags(t->handle) < 0) return 0;
        /* The ring 0 library must call the kernel directly: hand it the gated
           kernel table wherever the app passed its syscall table. */
        usize translated[14];
        for (unsigned i = 0; i < 14; i++)
            translated[i] = a[i] == (usize)g_syscall_api ? (usize)kernel_api_user_table() : a[i];
        if (t->table) translated[0] = (usize)kernel_api_user_table();
        if (!t->output) return call14(t->target, translated);
        task_kernel_enter();
        struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
        if (frame) frame->used_count = 0;
        int allowed = frame && a[2] && ring3_user_range((void*)a[2], a[3], RING3_WRITE);
        if (!allowed) ring3_refused("library function");
        task_kernel_leave();
        r3_u64 result = allowed ? call14(t->target, translated) : (r3_u64)-1LL;
        task_kernel_enter(); ring3_user_done(); task_kernel_leave();
        return result;
    }
    if (nr >= R3_API_COUNT) return 0;
    if (nr == __builtin_offsetof(struct KernelApi, lib_open) / sizeof(void*))
        return (r3_u64)(long long)ring3_lib_open((const char*)a[0]);
    if (nr == __builtin_offsetof(struct KernelApi, lib_get_export) / sizeof(void*))
        return (r3_u64)(usize)ring3_lib_get_export((int)a[0], (const char*)a[1]);
    if (nr == __builtin_offsetof(struct KernelApi, get_command_line) / sizeof(void*)) {
        /* The kernel keeps the command line in kernel-only memory: hand out a
           copy at the top of this run's user stack. */
        const char* line = ((const char* (*)(void))((const void* const*)kernel_api_user_table())[nr])();
        struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
        if (!frame || !frame->args_area) return (r3_u64)(usize)line;
        char* copy = (char*)frame->args_area;
        usize n = 0;
        while (line && line[n] && n + 1U < R3_ARGS_BYTES) { copy[n] = line[n]; n++; }
        copy[n] = 0;
        return (r3_u64)(usize)copy;
    }
    const void* fn = ((const void* const*)kernel_api_user_table())[nr];
    if (!fn) return 0;
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (frame) frame->user_call = 1;       /* taken by the gate, see ring3_user_call */
    return call14(fn, a);
}

void ring3_activate(struct Ring3Frame* frame) {
    task_set_data(task_current(), TASK_DATA_RING3, frame);
    ring3_arch_set_stack(frame->kstack_top);
}
void ring3_task_switched(int task) {
    struct Ring3Frame* frame = task_data(task, TASK_DATA_RING3);
    if (frame) ring3_arch_set_stack(frame->kstack_top);
}
int ring3_task_active(void) { return task_data(task_current(), TASK_DATA_RING3) != 0; }

int ring3_flat_image(const void* image) {
    const u8* p = image;
    return p && p[0] == 0xeb && p[2] == 'S' && p[3] == 'D' && p[4] == 'R' && p[5] == '3';
}
int ring3_flat_image_bsod(const void* image) {
    const u8* p = image;
    return p && p[0] == 0xeb && p[2] == 'S' && p[3] == 'D' && p[4] == 'B' && p[5] == '0';
}

/* Stacks with a guard page below them (x86_64): an overflow page-faults
   instead of silently overwriting the heap block underneath. */
#define GUARD_BYTES 4096U
static usize guard_address(void* allocation) {
    return ((usize)allocation + GUARD_BYTES - 1U) & ~(usize)(GUARD_BYTES - 1U);
}
static void* guarded_alloc(usize size, void** usable, int user) {
    usize bytes = size + 2U * GUARD_BYTES;
    /* A kernel stack never comes from the heap of programs, not even when the kernel's is full. */
    u8* allocation = user ? kernel_api_user_mem_alloc(bytes) : kernel_api_table_alloc(bytes);
    if (!allocation) return 0;
    usize guard = guard_address(allocation);
    if (paging_guard_page) (void)paging_guard_page((unsigned long)guard, 1);
    *usable = (void*)(guard + GUARD_BYTES);
    /* No leftovers of the memory's previous owner for the new program. */
    for (usize i = 0; i < size / sizeof(usize); i++) ((volatile usize*)*usable)[i] = 0;
    return allocation;
}
void* guarded_stack_alloc(usize size, void** usable) { return guarded_alloc(size, usable, 0); }
void guarded_stack_free(void* allocation) {
    if (!allocation) return;
    if (paging_guard_page) (void)paging_guard_page((unsigned long)guard_address(allocation), 0);
    kernel_api_mem_free(allocation);
}

int ring3_run(user_entry_t entry, void** stack_slot, struct Ring3Fault* fault) {
    return ring3_run_arg((const void*)entry, 0, 0, stack_slot, fault);
}
/* The caller has called task_app_enter(): the timer may switch tasks here. Not while the
   stack comes from the heap or goes back to it, others use that heap too. */
int ring3_run_arg(const void* entry, usize arg, usize stack_size, void** stack_slot, struct Ring3Fault* fault) {
    task_kernel_enter();
    int ready = entry && ring3_init();
    if (!ready) { task_kernel_leave(); return -1; }
    if (!stack_size) stack_size = R3_STACK_SIZE;
    if (!arg) arg = (usize)g_syscall_api;
    void* usable = 0;
    void* allocation = guarded_alloc(stack_size + R3_ARGS_BYTES, &usable, 1);
    if (allocation && stack_slot) *stack_slot = allocation;
    task_kernel_leave();
    if (!allocation) return -2;
    u8* stack = usable;
    usize args_area = (usize)stack + stack_size;
    usize top = args_area & ~(usize)15;
    usize* sp;
#ifdef SDOS_X86_64
    sp = (usize*)(top - 8);          /* rsp = 8 mod 16 at function entry */
    sp[0] = g_exit_stub;
#else
    sp = (usize*)(top - 20);         /* esp = 12 mod 16 at function entry */
    sp[0] = g_exit_stub; sp[1] = arg;
#endif
    struct Ring3Frame frame = {0, 0, task_data(task_current(), TASK_DATA_RING3), (usize)stack, (usize)stack + stack_size, fault, 0, 0, args_area, 0, 0, 0, 0, 0, {{0, 0}}};
    if (fault) fault->vector = 0xffffffffU;
    usize tls = task_set_tls(0);     /* a program run inside another one's task */
    usize rc = ring3_enter((usize)entry, arg, (usize)sp, &frame);
    (void)task_set_tls(tls);
    usize flags = irq_off();
    task_set_data(task_current(), TASK_DATA_RING3, frame.prev);
    if (frame.prev) ring3_arch_set_stack(frame.prev->kstack_top);
    irq_restore(flags);
    task_kernel_enter();
    if (stack_slot) *stack_slot = 0;
    guarded_stack_free(allocation);
    task_kernel_leave();
    return (int)rc;
}

/* ---- guarded ring 0 runs ------------------------------------------------ */
int ring0_run(const void* entry, usize arg, usize code_low, usize code_high, int bsod, struct Ring3Fault* fault) {
    if (!entry) return -1;
    if (fault) fault->vector = 0xffffffffU;
    /* Same CPU setup as ring 3 runs (CR0.NE, test descriptors, the i686
       fault vectors that check CPL). */
    task_kernel_enter();
    (void)ring3_init();
    task_kernel_leave();
    if (bsod) { ((void (*)(usize))entry)(arg); return 0; }
    struct Ring3Frame frame = {0, 0, task_data(task_current(), TASK_DATA_RING0), 0, 0, fault, code_low, code_high, 0, 0, 0, 0, 0, 0, {{0, 0}}};
    task_set_data(task_current(), TASK_DATA_RING0, &frame);
    usize rc = ring0_enter((usize)entry, arg, &frame);
    task_set_data(task_current(), TASK_DATA_RING0, frame.prev);
    return (int)rc;
}

#ifdef SDOS_X86_64
extern const usize ring3_syscall_entries[CPUS_MAX];   /* one for each processor */
extern usize ring3_kernel_rsp[CPUS_MAX];
void x86_64_set_rsp0(usize top);
static void wrmsr(u32 msr, r3_u64 value) {
    __asm__ volatile("wrmsr" :: "c"(msr), "a"((u32)value), "d"((u32)(value >> 32)));
}
static r3_u64 rdmsr(u32 msr) {
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((r3_u64)hi << 32) | lo;
}
/* Every processor calls it once. */
int ring3_arch_init(void) {
    wrmsr(0xc0000080U, rdmsr(0xc0000080U) | 1U);                  /* EFER.SCE */
    /* STAR. With RPL 3 in it: AMD's SYSRET, unlike Intel's, does not add it to SS, and the IRETQ of the
       next interrupt would fault. */
    wrmsr(0xc0000081U, ((r3_u64)(0x38 | 3) << 48) | ((r3_u64)0x18 << 32));
    wrmsr(0xc0000082U, ring3_syscall_entries[cpus_index()]);              /* LSTAR */
    wrmsr(0xc0000084U, 0x44700U);                                  /* FMASK: TF IF DF NT AC */
    return 1;
}
void ring3_arch_set_stack(usize top) { ring3_kernel_rsp[cpus_index()] = top; x86_64_set_rsp0(top); }
int ring3_set_fault_handler(usize handler) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || handler >> 47) return -1;
    frame->fault_handler = handler;
    return 0;
}
int ring3_set_syscall_handler(usize handler) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    if (!frame || handler >> 47) return -1;
    frame->syscall_handler = handler;
    return 0;
}
int ring3_fault_deliver(usize* f) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    usize vector = f[15];
    /* Breakpoints only for programs of another system (they expect a signal). */
    if (!frame || !frame->fault_handler || !(vector == 0 || vector == 6 || (vector >= 12 && vector <= 14) || (vector == 3 && frame->syscall_handler))) return 0;
    struct CpuFault* out = (struct CpuFault*)((f[20] - 128U - sizeof(*out)) & ~(usize)15);
    if (!paging_user_writable((unsigned long)out, sizeof(*out))) return 0;
    for (unsigned i = 0; i < 22U; i++) ((usize*)out)[i] = f[i];
    out->address = 0;
    if (vector == 14) __asm__ volatile("mov %%cr2,%0" : "=r"(out->address));
    f[9] = (usize)out;                                   /* rdi */
    f[17] = frame->fault_handler; f[20] = (usize)out;
    f[19] = 0x202U;                                      /* IF; DF, TF, NT and AC clear */
    return 1;
}
/* regs: nr, rdi, rsi, rdx, r10, r8, r9, rflags, rip, user rsp. */
r3_u64 ring3_syscall64(usize* regs) {
    usize a[14];
    /* A SYSCALL that is not in one of our stubs belongs to a program of another
       system: its handler goes on in ring 3, with regs on the user stack. */
    if (regs[8] - (usize)g_stub_code >= (R3_API_COUNT + 1U + R3_THUNK_COUNT) * R3_STUB_BYTES) {
        struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
        usize* out = (usize*)((regs[9] - 128U - 80U) & ~(usize)15);
        if (frame && frame->syscall_handler && paging_user_writable((unsigned long)out, 80U)) {
            for (unsigned i = 0; i < 10U; i++) ((volatile usize*)out)[i] = regs[i];
            regs[9] = (usize)out; regs[8] = frame->syscall_handler; regs[7] = 0x202U;
            return 0;
        }
    }
    for (unsigned i = 0; i < 6; i++) a[i] = regs[1 + i];
    usize sp = regs[9];
    const usize* stack = sp && paging_user_range(sp + 8, 64U, 0) ? (const usize*)(sp + 8) : 0;
    for (unsigned i = 0; i < 8; i++) a[6 + i] = stack ? stack[i] : 0;
    return ring3_dispatch(regs[0], a);
}
#else
struct Ring3Tss32 {
    u32 link, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags;
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    u32 es, cs, ss, ds, fs, gs, ldt;
    u16 trap, iomap;
} __attribute__((packed));
static struct Ring3Tss32 g_tss32 __attribute__((aligned(64)));
static unsigned long long g_gdt32[8] __attribute__((aligned(8)));
usize ring3_old_fault_handlers[32];
extern void ring3_int80_entry(void);
extern const usize ring3_fault_stubs[32];
static void set_gate(u8* gate, usize target, u8 type) {
    gate[0] = (u8)target; gate[1] = (u8)(target >> 8);
    gate[2] = 0x08; gate[3] = 0; gate[4] = 0; gate[5] = type;
    gate[6] = (u8)(target >> 16); gate[7] = (u8)(target >> 24);
}
int ring3_arch_init(void) {
    unsigned long long base = (usize)&g_tss32, limit = sizeof(g_tss32) - 1U;
    g_gdt32[0] = 0;
    g_gdt32[1] = 0x00cf9a000000ffffULL;   /* 0x08 kernel code */
    g_gdt32[2] = 0x00cf92000000ffffULL;   /* 0x10 kernel data */
    g_gdt32[3] = 0x00cffa000000ffffULL;   /* 0x18 user code */
    g_gdt32[4] = 0x00cff2000000ffffULL;   /* 0x20 user data */
    g_gdt32[5] = (limit & 0xffffU) | ((base & 0xffffffU) << 16) | (0x89ULL << 40) |
                 (((limit >> 16) & 15U) << 48) | (((base >> 24) & 255U) << 56);
    /* 0x30 / 0x38: NOT-present data segments (DPL 3 / DPL 0). Loading them
       raises #NP / #SS, for the crash-test apps; nothing else uses them. */
    g_gdt32[6] = 0x00cf72000000ffffULL;
    g_gdt32[7] = 0x00cf12000000ffffULL;
    g_tss32.ss0 = 0x10; g_tss32.iomap = sizeof(g_tss32);
    struct { u16 limit; u32 base; } __attribute__((packed)) gdtr = {sizeof(g_gdt32) - 1U, (u32)(usize)g_gdt32}, idtr;
    __asm__ volatile("lgdt %0\n\tljmp $0x08, $1f\n1:\n\t"
                     "mov $0x10, %%ax\n\tmov %%ax, %%ds\n\tmov %%ax, %%es\n\t"
                     "mov %%ax, %%fs\n\tmov %%ax, %%gs\n\tmov %%ax, %%ss"
                     :: "m"(gdtr) : "eax", "memory");
    __asm__ volatile("ltr %w0" :: "r"(0x28));
    __asm__ volatile("sidt %0" : "=m"(idtr));
    if (idtr.limit < 0x80U * 8U + 7U) return 0; /* needs the 256-entry runtime IDT */
    u8* idt = (u8*)(usize)idtr.base;
    for (unsigned v = 0; v < 32; v++) {
        u8* gate = idt + v * 8U;
        ring3_old_fault_handlers[v] = (usize)gate[0] | ((usize)gate[1] << 8) |
                                      ((usize)gate[6] << 16) | ((usize)gate[7] << 24);
        set_gate(gate, ring3_fault_stubs[v], v == 3 || v == 4 ? 0xee : 0x8e);  /* int3/into from ring 3 */
    }
    set_gate(idt + 0x80U * 8U, (usize)ring3_int80_entry, 0xee);
    return 1;
}
void ring3_arch_set_stack(usize top) { g_tss32.esp0 = top; }
/* regs: gs fs es ds eax ebx ecx edx esi edi ebp eip cs eflags esp ss. */
r3_u64 ring3_syscall32(const usize* regs) {
    usize a[14];
    const usize* stack = (const usize*)(regs[14] + 4U);
    int readable = paging_user_range(regs[14] + 4U, 56U, 0);
    for (unsigned i = 0; i < 14; i++) a[i] = readable ? stack[i] : 0;
    return ring3_dispatch(regs[4], a);
}
#endif

static void print_hex(usize value) {
    char text[2 + sizeof(usize) * 2 + 1];
    static const char digits[] = "0123456789ABCDEF";
    text[0] = '0'; text[1] = 'x';
    for (unsigned i = 0; i < sizeof(usize) * 2; i++)
        text[2 + i] = digits[(value >> ((sizeof(usize) * 2 - 1 - i) * 4)) & 15];
    text[2 + sizeof(usize) * 2] = 0;
    terminal_print(text);
}
static const char* fault_name(unsigned vector) {
    static const char* const names[32] = {
        "divide error (#DE)", "debug exception (#DB)", "non-maskable interrupt (NMI)", "breakpoint (#BP)",
        "overflow (#OF)", "bound range exceeded (#BR)", "invalid opcode (#UD)", "device not available (#NM)",
        "double fault (#DF)", "coprocessor segment overrun", "invalid TSS (#TS)", "segment not present (#NP)",
        "stack-segment fault (#SS)", "general protection fault (#GP)", "page fault (#PF)", "reserved exception 15",
        "x87 floating-point exception (#MF)", "alignment check (#AC)", "machine check (#MC)",
        "SIMD floating-point exception (#XM)", "virtualization exception (#VE)", "control protection exception (#CP)",
        "reserved exception 22", "reserved exception 23", "reserved exception 24", "reserved exception 25",
        "reserved exception 26", "reserved exception 27", "hypervisor injection exception (#HV)",
        "VMM communication exception (#VC)", "security exception (#SX)", "reserved exception 31"};
    return vector < 32U ? names[vector] : "CPU exception";
}
#ifdef SDOS_X86_64
static const char* const g_fault_regs[] = {"R15","R14","R13","R12","R11","R10","R9","R8",
                                           "RBP","RDI","RSI","RDX","RCX","RBX","RAX"};
#define FAULT_REG_COUNT 15U
#else
static const char* const g_fault_regs[] = {"EDI","ESI","EBP","ESP","EBX","EDX","ECX","EAX"};
#define FAULT_REG_COUNT 8U
#endif
const char* ring3_fault_name(unsigned vector) { return fault_name(vector); }
void ring3_fault(unsigned vector, usize ip, usize error, usize sp, const usize* regs) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING3);
    usize cr2 = 0;
    if (vector == 14) __asm__ volatile("mov %%cr2,%0" : "=r"(cr2));
    if (!frame) {
        terminal_print("SDOS: ring 3 fault without a frame: ");
        terminal_print(fault_name(vector));
        terminal_print(" at ");
        print_hex(ip);
        terminal_print("\n");
        for (;;) __asm__ volatile("cli; hlt");
    }
    struct Ring3Fault* f = frame->fault;
    if (f) {
        f->vector = vector; f->ip = ip; f->error = error; f->address = cr2; f->sp = sp;
        f->reg_names = g_fault_regs; f->reg_count = regs ? FAULT_REG_COUNT : 0;
        for (unsigned i = 0; i < f->reg_count; i++) f->regs[i] = regs[i];
#ifndef SDOS_X86_64
        if (regs) f->regs[3] = sp;  /* pushad saved the kernel ESP */
#endif
        /* Copy only words that lie inside this run's own user stack. */
        f->stack_count = 0;
        usize at = sp & ~(usize)(sizeof(usize) - 1U);
        while (f->stack_count < RING3_FAULT_STACK && at >= frame->stack_low &&
               at + sizeof(usize) <= frame->stack_high) {
            f->stack[f->stack_count++] = *(const usize*)at;
            at += sizeof(usize);
        }
    }
    fault_reset_cpu_state(vector);
    ring3_leave(frame, (usize)(-(long)(100 + vector)));
}

/* Leave no CPU state behind that would fault again in kernel code. */
static void fault_reset_cpu_state(unsigned vector) {
    if (vector == 7U) __asm__ volatile("clts");
    if (vector == 16U || vector == 19U) {
        static const unsigned mxcsr_default = 0x1f80U;
        usize cr4;
        __asm__ volatile("fnclex\n\tfninit");
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        if (cr4 & 0x200U) __asm__ volatile("ldmxcsr %0" :: "m"(mxcsr_default));
    }
}
static void fill_fault(struct Ring3Fault* f, unsigned vector, usize ip, usize error, usize sp, const usize* regs,
                       usize stack_low, usize stack_high) {
    usize cr2 = 0;
    if (vector == 14) __asm__ volatile("mov %%cr2,%0" : "=r"(cr2));
    f->vector = vector; f->ip = ip; f->error = error; f->address = cr2; f->sp = sp;
    f->reg_names = g_fault_regs; f->reg_count = regs ? FAULT_REG_COUNT : 0;
    for (unsigned i = 0; i < f->reg_count; i++) f->regs[i] = regs[i];
#ifndef SDOS_X86_64
    if (regs) f->regs[3] = sp;
#endif
    f->stack_count = 0;
    usize at = sp & ~(usize)(sizeof(usize) - 1U);
    while (f->stack_count < RING3_FAULT_STACK && at >= stack_low && at + sizeof(usize) <= stack_high) {
        f->stack[f->stack_count++] = *(const usize*)at;
        at += sizeof(usize);
    }
}
void ring0_fault_check(unsigned vector, usize ip, usize error, usize sp, const usize* regs) {
    struct Ring3Frame* frame = task_data(task_current(), TASK_DATA_RING0);
    if (!frame) return;
    /* Only faults in the app's own code: kernel code it called may hold
       locks or half-updated state, so those still stop the machine. */
    if (ip < frame->code_low || ip >= frame->code_high) return;
    /* A stack overflow faults on the guard page under sp: skip that page. */
    usize low = sp;
    if (vector == 14U) {
        usize cr2;
        __asm__ volatile("mov %%cr2,%0" : "=r"(cr2));
        if ((cr2 & ~(usize)4095U) == (sp & ~(usize)4095U)) low = (sp + 4095U) & ~(usize)4095U;
    }
    if (frame->fault) fill_fault(frame->fault, vector, ip, error, sp, regs, low, frame->saved_sp);
    fault_reset_cpu_state(vector);
    ring3_leave(frame, (usize)(-(long)(100 + vector)));
}
