#ifndef PAGING_H
#define PAGING_H
#include "types.h"

int paging_set_app_memory(unsigned int physical_base, unsigned int size);
void paging_init(void);
int paging_prepare_context(int context_id);
void paging_release_context(int context_id);
void paging_switch_context(int context_id);
int paging_get_current_context(void);
/* x86_64: make the 4 KiB page at address (page aligned, identity-mapped heap)
   not present (guard=1) or present again (guard=0). Splits a 2 MiB mapping
   into 4 KiB pages the first time. 0 on success, -1 where unsupported. Used
   for stack guard pages so an overflow faults instead of overwriting the
   heap. Weak on other targets. */
/* x86: makes [start, end) (2 MiB aligned) supervisor-only. 0 on success; i686 needs PAE. */
int paging_kernel_only(unsigned long start, unsigned long end);
/* Makes RAM usable that the boot page tables leave out: size bytes at physical
   appear at address (all multiples of 2 MiB). x86_64: address == physical, above
   4 GiB. i686: any address without RAM or devices; needs a processor with PAE. */
int paging_map_ram(unsigned long address, unsigned long long physical, unsigned long size);
int paging_guard_page(unsigned long address, int guard);
/* Writes to a framebuffer go out in bursts instead of one by one. Whole large
   pages around the range: device memory only. 0 or -1 (nothing changed). */
int paging_write_combine(unsigned long address, unsigned long size);
/* x86_64: 1 if CPL 3 code may write all of [address, address + size). */
int paging_user_writable(unsigned long address, unsigned long size);
/* x86: may the program that runs read (or write) all of [address, address + size) itself? */
int paging_user_range(unsigned long address, unsigned long size, int write);
/* x86_64: address space without memory for KernelApi.mem_reserve (reserve.h). The
   fault handler asks paging_reserve_fault first; 1: repeat the access. */
void* paging_reserve(int pid, usize size, usize align);
int paging_reserve_change(int pid, void* address, usize size, int release);
int paging_reserve_alias(int pid, void* address, void* memory, usize size);
int paging_reserve_present(int pid, const void* address, usize size, usize* run);
void paging_reserve_release_owner(int pid);
usize paging_reserve_used(int pid);
int paging_reserve_fault(unsigned long address);
/* x86: page tables of their own for ring 3 programs (views.h). 0: no memory for them, or no PAE.
   show: in use from now on, 0: those of the kernel. changed: pages were freed or have
   another owner. paging_fault gets every page fault first; 1: repeat the access. */
void* paging_view_create(int pid);
void paging_view_show(void* view);
void paging_view_destroy(void* view);
/* The view that the running processor has loaded, and after another one was in the kernel: this one it is. */
void* paging_view_loaded(void);
void paging_view_assume(void* view);
void paging_view_changed(unsigned long start, unsigned long size);
int paging_fault(unsigned long address, unsigned code);
/* x86_64: the addresses 4-8 MiB show the 4 MiB at memory (a multiple of 2 MiB) from now
   on; 0: what is really there. The scheduler calls it for the process that runs next. */
void paging_window(unsigned long memory);
unsigned long paging_window_shown(void);

#endif
