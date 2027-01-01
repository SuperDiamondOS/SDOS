#ifndef SDOS_RING3_H
#define SDOS_RING3_H
#include "types.h"
#include "user_api.h"

/* Privilege metadata written by src/build/build.py (keep in sync).
   Libraries: flags word of every KLIB export entry. x86_64 apps: ELF e_flags.
   i686 flat apps: 'SDR3' at byte 2 (src/runtime/bin_entry_ring3.asm). */
#define KLIB_FLAG_RING3        0x0001U /* code runs at the importer's ring */
#define KLIB_FLAG_RING3_IMPORT 0x0002U /* ring-0 library open to ring 3 */
/* Of one function, set in header.asm of such a library: */
#define KLIB_EXPORT_KERNEL_TABLE 0x0004U /* its first argument is a KernelApi*: always the kernel's own */
#define KLIB_EXPORT_KERNEL_ONLY  0x0008U /* not for ring 3 */
#define KLIB_EXPORT_OUTPUT 0x0010U       /* its third argument leads to memory that it writes, the fourth is the size:
                                            checked for ring 3. Other addresses it has to check by itself */
#define SDOS_ELF_RING_MAGIC    0x53440000U
#define SDOS_ELF_RING_MASK     0xffff0000U
#define SDOS_ELF_RING3         0x0001U
/* SDOS_I_LOVE_BSODS=1 (ring 0 apps): a CPU fault halts the machine with the
   kernel exception screen instead of stopping only the app. i686 flat apps
   carry the tag 'SDB0' at byte 2 (src/runtime/bin_entry_bsod.asm). */
#define SDOS_ELF_BSOD          0x0004U

/* CPU fault that stopped a ring 3 run: filled in before the run unwinds, so
   the launcher can print a crash report (kernel_api.c). */
#define RING3_FAULT_REGS 16U
#define RING3_FAULT_STACK 48U
struct Ring3Fault {
    unsigned vector, reg_count, stack_count;
    usize ip, error, address, sp;
    const char* const* reg_names;
    usize regs[RING3_FAULT_REGS];
    usize stack[RING3_FAULT_STACK];  /* words from the faulting user stack */
};

/* One synchronous excursion into CPL 3, nested per task (an app may run_bin
   another). saved_sp/kstack_top are written by the arch entry code. */
#define RING3_USED_MAX 6U
struct Ring3Frame {
    usize saved_sp;      /* kernel context to resume on exit or fault */
    usize kstack_top;    /* TSS stack for interrupts/syscalls from CPL 3 */
    struct Ring3Frame* prev;
    usize stack_low, stack_high;     /* this run's user stack */
    struct Ring3Fault* fault;        /* optional report destination */
    usize code_low, code_high;       /* ring 0 runs: the app image */
    usize args_area;                 /* ring 3: get_command_line copy (user memory) */
    usize fault_handler;             /* x86_64 ring 3: KernelApi.thread_set_fault_handler */
    usize syscall_handler;           /* the same for thread_set_syscall_handler */
    int user_call;                   /* the API function called next gets its arguments from ring 3 */
    int refused;                     /* the message about a wrong address was shown */
    unsigned used_count;             /* memory of the program that the kernel uses in this call */
    struct { usize start, end; } used[RING3_USED_MAX];
};

/* Addresses from ring 3, for the API gates (kernel_api/user_requests.h). A gate asks first
   if its caller is a ring 3 program (ring3_user_call), and says when the call is over. Until
   then the memory that the two checks allowed stays the program's (ring3_in_use). */
#define RING3_READ 0
#define RING3_WRITE 1
#define RING3_SHORT 2                /* not used any more when the call waits */
int ring3_user_call(void);
void ring3_user_done(void);
int ring3_user_range(const void* address, usize size, int how);
int ring3_user_string(const char* text);      /* 0 is allowed */
int ring3_in_use(usize start, usize size);
void ring3_refused(const char* function);

/* Runs entry(api) at CPL 3 on a private user stack. Returns 0 when the app
   returns, or a negative value when a CPU fault terminated it. *stack_slot
   holds the user stack while it runs, so process teardown can free it. */
int ring3_run(user_entry_t entry, void** stack_slot, struct Ring3Fault* fault);
/* Same, but entry(arg) on a stack_size user stack (0: defaults; arg 0 passes
   the syscall table). Used for application threads. */
int ring3_run_arg(const void* entry, usize arg, usize stack_size, void** stack_slot, struct Ring3Fault* fault);
/* Stack with a not-present guard page under it (x86_64; plain elsewhere).
   Returns the allocation to free with guarded_stack_free; *usable is the
   stack base, with size usable bytes above it. */
void* guarded_stack_alloc(usize size, void** usable);
void guarded_stack_free(void* allocation);
/* i686 flat images carry the tag in their first bytes. */
int ring3_flat_image(const void* image);
int ring3_flat_image_bsod(const void* image);

/* Ring 0 apps: runs entry(arg) in ring 0 but remembers the kernel context,
   so a CPU fault whose instruction lies in [code_low, code_high) (the app's
   own code) stops only this run instead of halting the machine. Returns 0
   when entry returns, or -(100 + vector) after a fault (fault is filled in
   like for ring 3). bsod: no guard at all (SDOS_I_LOVE_BSODS=1). */
int ring0_run(const void* entry, usize arg, usize code_low, usize code_high, int bsod, struct Ring3Fault* fault);
/* Fault handlers call this for a CPL 0 fault before the exception screen;
   returns only when the fault is not recoverable. */
void ring0_fault_check(unsigned vector, usize ip, usize error, usize sp, const usize* regs);
usize ring0_enter(usize entry, usize arg, struct Ring3Frame* frame);
/* Context-switch hook: publish the next task's kernel stack for CPL 3. */
void ring3_task_switched(int task);
/* Nonzero while the current task's innermost frame is in ring 3 code. */
int ring3_task_active(void);

/* Arch layer (arch_specific/<arch>/ring3.asm + ring3.c). */
usize ring3_enter(usize entry, usize api, usize user_sp, struct Ring3Frame* frame);
void ring3_leave(struct Ring3Frame* frame, usize code) __attribute__((noreturn));
void ring3_activate(struct Ring3Frame* frame);
int ring3_arch_init(void);
void ring3_arch_set_stack(usize top);
/* Called by fault handlers for a CPL 3 fault; does not return. regs holds
   the general registers (x86_64: R15..RAX as pushed; i686: pushad order). */
void ring3_fault(unsigned vector, usize ip, usize error, usize sp, const usize* regs) __attribute__((noreturn));
/* x86_64: hands a CPL 3 fault to the program's own handler, by changing the
   pushed frame f (faults.asm) that the CPU then resumes. 0: it has none. */
int ring3_fault_deliver(usize* f);
int ring3_set_fault_handler(usize handler);
int ring3_set_syscall_handler(usize handler);
/* "page fault", "general protection fault", ... */
const char* ring3_fault_name(unsigned vector);
/* x86: the stubs for programs and what the processor needs for ring 3. 0: not possible. */
int ring3_prepare(void);
#endif
