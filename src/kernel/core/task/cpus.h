#ifndef SDOS_CPUS_H
#define SDOS_CPUS_H
#include "types.h"
/* Several processors (x86_64). One of them at a time is in the kernel: it holds the lock of
   task.c. Ring 3 code runs on all of them at once. Processor 0 is the one that started the
   computer; it also keeps the time and runs task 0.

   With one processor all of this does nothing. */
#define CPUS_MAX 16U

/* ---- task.c ---- */
int cpus_count(void);
/* Interrupts are off for these two: when ring 3 code enters the kernel, and before it goes on. */
void cpus_enter(void);
void cpus_leave(void);
/* After a change of page tables that takes something away. users: other processors may be
   using what was taken away in ring 3 right now; returns when none of them does any more. */
void cpus_flush(int users);
/* The current task goes on on processor 0 and the others stop for good: before memory is
   cleared. Not from an interrupt. */
void cpus_park(void);
/* Processor number `index` begins its work here, on a stack of its own. */
void cpus_run(unsigned index) __attribute__((noreturn));
/* Every millisecond on processors other than 0. */
void cpus_tick(const usize* frame);

/* ---- arch_specific/x86_64/smp.c ---- */
enum CpuMessage { CPU_WAKE = 0x41, CPU_FLUSH = 0x42 };
unsigned cpus_index(void);
void cpus_send(unsigned index, enum CpuMessage message);
/* The timer of this processor, 1 ms: on or off. */
void cpus_timer(int on);
void cpus_reload_tables(void);
/* Finds and starts the other processors; returns how many there are in all. */
unsigned cpus_start(void);
/* Why there are not more of them, or 0. */
const char* cpus_problem(void);
void cpus_halt_others(void);
#endif
