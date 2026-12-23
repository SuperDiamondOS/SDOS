#ifndef PAGING_H
#define PAGING_H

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
/* x86_64: makes [start, end) (2 MiB aligned) supervisor-only. 0 on success. */
int paging_kernel_only(unsigned long start, unsigned long end);
int paging_guard_page(unsigned long address, int guard);
/* Writes to a framebuffer go out in bursts instead of one by one. Whole large
   pages around the range: device memory only. 0 or -1 (nothing changed). */
int paging_write_combine(unsigned long address, unsigned long size);
/* x86_64: 1 if CPL 3 code may write all of [address, address + size). */
int paging_user_writable(unsigned long address, unsigned long size);

#endif
