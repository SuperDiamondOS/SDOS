#ifndef SDOS_RING3_H
#define SDOS_RING3_H
#include "types.h"
#include "user_api.h"

/* Privilege metadata written by src/build/build.py (keep in sync).
   Libraries: flags word of every KLIB export entry. x86_64 apps: ELF e_flags.
   i686 flat apps: 'SDR3' at byte 2 (src/runtime/bin_entry_ring3.asm). */
#define KLIB_FLAG_RING3        0x0001U /* code runs at the importer's ring */
#define KLIB_FLAG_RING3_IMPORT 0x0002U /* ring-0 library open to ring 3 */
#define SDOS_ELF_RING_MAGIC    0x53440000U
#define SDOS_ELF_RING_MASK     0xffff0000U
#define SDOS_ELF_RING3         0x0001U

/* One synchronous excursion into CPL 3, nested per task (an app may run_bin
   another). saved_sp/kstack_top are written by the arch entry code. */
struct Ring3Frame {
    usize saved_sp;      /* kernel context to resume on exit or fault */
    usize kstack_top;    /* TSS stack for interrupts/syscalls from CPL 3 */
    struct Ring3Frame* prev;
};

/* Runs entry(api) at CPL 3 on a private user stack. Returns 0 when the app
   returns, or a negative value when a CPU fault terminated it. *stack_slot
   holds the user stack while it runs, so process teardown can free it. */
int ring3_run(user_entry_t entry, void** stack_slot);
/* i686 flat images carry the tag in their first bytes. */
int ring3_flat_image(const void* image);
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
/* Called by fault handlers for a CPL 3 fault; does not return. */
void ring3_fault(unsigned vector, usize ip, usize error) __attribute__((noreturn));
#endif
