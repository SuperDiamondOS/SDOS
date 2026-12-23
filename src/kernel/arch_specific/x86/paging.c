#include "paging.h"
#include "types.h"
#include "task.h"
#include "kernel_api.h"

/* PAT entry 1 (chosen by PWT) becomes write combining. 0 without a PAT. */
static int pat_write_combining(void) {
#ifdef SDOS_PAGING_HOST_TEST
    return 0;
#else
    u32 a=1,b,c=0,d,low,high;
    __asm__ volatile("cpuid":"+a"(a),"=b"(b),"+c"(c),"=d"(d));
    if(!(d&(1U<<16)))return 0;
    __asm__ volatile("rdmsr":"=a"(low),"=d"(high):"c"(0x277U));
    if((low>>8&7U)!=1U) {
        low=(low&~0xff00U)|0x100U;
        __asm__ volatile("wbinvd; wrmsr"::"a"(low),"d"(high),"c"(0x277U):"memory");
    }
    return 1;
#endif
}

#ifdef SDOS_X86_64
/* Long-mode entry owns the four-level identity map. Native ELF images use
   disjoint heap allocations, not the i686 fixed-address application slot. */
static int native_context;
int paging_set_app_memory(unsigned int base,unsigned int size){(void)base;(void)size;return 1;}
void paging_init(void){}
int paging_prepare_context(int context){return !task_reserve(context);}
void paging_release_context(int context){(void)context;}
void paging_switch_context(int context){native_context=context>=0&&context<task_capacity()?context:0;}
int paging_get_current_context(void){return native_context;}

/* start.asm: PML4 0x800000, PDPT 0x801000, four contiguous page directories
   at 0x802000 (2048 entries, 2 MiB each, 0-4 GiB). */
#define PD64_BASE 0x802000UL
#define PD64_ENTRIES 2048UL
#define PTE_PRESENT 1ULL
#define PTE_SIZE 0x80ULL
int paging_guard_page(unsigned long address, int guard) {
    if (address & 4095UL) return -1;
    unsigned long index = address >> 21;
    if (index >= PD64_ENTRIES || index < 8UL) return -1;   /* never the kernel/table area */
    volatile unsigned long long* pd = (volatile unsigned long long*)PD64_BASE;
    unsigned long long flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    unsigned long long entry = pd[index];
    int result = 0;
    if (!(entry & PTE_PRESENT)) result = -1;
    else if (entry & PTE_SIZE) {
        if (!guard) goto done;   /* never split: nothing to restore */
        /* Split once into a 4 KiB table (kept for good). */
        unsigned char* raw = kernel_api_mem_alloc(8192U);
        if (!raw) { result = -1; goto done; }
        unsigned long long* pt = (unsigned long long*)(((unsigned long)raw + 4095UL) & ~4095UL);
        unsigned long long base = entry & 0x000fffffffe00000ULL, leaf = entry & 0x1fULL;  /* P RW US PWT PCD */
        for (unsigned long i = 0; i < 512UL; i++) pt[i] = (base + i * 4096ULL) | leaf;
        pd[index] = (unsigned long long)(unsigned long)pt | 7ULL;
        unsigned long cr3;
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
        entry = pd[index];
    }
    {
        volatile unsigned long long* pt = (volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL);
        unsigned long slot = (address >> 12) & 511UL;
        if (guard) pt[slot] &= ~PTE_PRESENT; else pt[slot] |= PTE_PRESENT;
        __asm__ volatile("invlpg (%0)" :: "r"(address) : "memory");
    }
done:
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
    return result;
}

int paging_user_writable(unsigned long address, unsigned long size) {
    const unsigned long long wanted = 7ULL;   /* present, writable, user */
    unsigned long end = address + size;
    if (!size || end < address || end > PD64_ENTRIES << 21) return 0;
    for (unsigned long at = address & ~4095UL; at < end; at += 4096UL) {
        unsigned long long entry = ((volatile unsigned long long*)PD64_BASE)[at >> 21];
        if ((entry & wanted) != wanted) return 0;
        if (entry & PTE_SIZE) continue;
        entry = ((volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL))[(at >> 12) & 511UL];
        if ((entry & wanted) != wanted) return 0;
    }
    return 1;
}

/* Clears U/S for [start, end) (2 MiB aligned): CPL 3 can no longer read or
   write it, ring 0 is unaffected. Used for the kernel heap. */
#define PTE_USER 4ULL
int paging_kernel_only(unsigned long start, unsigned long end) {
    if (((start | end) & 0x1fffffUL) || end <= start) return -1;
    unsigned long first = start >> 21, last = end >> 21;
    if (first < 8UL || last > PD64_ENTRIES) return -1;
    volatile unsigned long long* pd = (volatile unsigned long long*)PD64_BASE;
    unsigned long long flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    for (unsigned long i = first; i < last; i++) {
        unsigned long long entry = pd[i];
        if (!(entry & PTE_PRESENT)) continue;
        if (entry & PTE_SIZE) { pd[i] = entry & ~PTE_USER; continue; }
        volatile unsigned long long* pt = (volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL);
        for (unsigned long j = 0; j < 512UL; j++) pt[j] &= ~PTE_USER;
    }
    unsigned long cr3;
    __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
    return 0;
}
int paging_write_combine(unsigned long address, unsigned long size) {
    unsigned long first = address >> 21, last = (address + size - 1UL) >> 21;
    if (!size || address + size < address || first < 8UL || last >= PD64_ENTRIES) return -1;
    volatile unsigned long long* pd = (volatile unsigned long long*)PD64_BASE;
    for (unsigned long i = first; i <= last; i++) if ((pd[i] & (PTE_PRESENT | PTE_SIZE)) != (PTE_PRESENT | PTE_SIZE)) return -1;
    unsigned long long flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    int done = pat_write_combining();
    if (done) {
        for (unsigned long i = first; i <= last; i++) pd[i] |= 8ULL;
        unsigned long cr3;
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3; wbinvd" : "=r"(cr3) :: "memory");
    }
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
    return done ? 0 : -1;
}
#else

#define PAGE_PRESENT 0x001U
#define PAGE_RW 0x002U
#define PAGE_PS 0x080U
/* Ring 3 apps (core/ring3): user-accessible identity map; the low 4 MiB
   (kernel image, BSS, boot data) is read-only for CPL 3. CR0.WP is clear so
   ring 0 still writes those pages.
   Apps have no fixed slot any more: each app image is a relocatable ELF in
   its own heap allocation (library.c), so every task shares this one
   identity map and a "context" is only bookkeeping, as on x86_64. */
#define PAGE_USER 0x004U

#define ENTRIES_PER_TABLE 1024U
#define PAGE_SIZE 4096U
/* One page that is never mapped, so crash tests (CRASHAPP, ERROR PF) can
   cause a genuine page fault. It was the guard page below the old slot. */
#define FAULT_PROBE_PAGE 0x0013F000U

static u32 kernel_page_directory[ENTRIES_PER_TABLE] __attribute__((aligned(4096)));
static u32 kernel_low_page_table[ENTRIES_PER_TABLE] __attribute__((aligned(4096)));
static int g_current_context = 0;

/* The boot loaders still reserve the old app region; nothing needs it now. */
int paging_set_app_memory(unsigned int physical_base, unsigned int size) {
    (void)physical_base; (void)size;
    return 1;
}


static void activate_initial_page_directory(u32* pd) {
#ifdef SDOS_PAGING_HOST_TEST
    (void)pd;
#else
    u32 cr3_value = (u32)(usize)pd;

    /* UEFI may hand us an active PAE page table. Disable paging before
       switching to SDOS's non-PAE, 4 MiB-page layout. */
    __asm__ volatile (
        "cli\n"
        "mov %%cr0, %%eax\n"
        "and $0x7FFFFFFF, %%eax\n"
        "mov %%eax, %%cr0\n"
        "mov %%cr4, %%eax\n"
        "and $0xFFFFFFDF, %%eax\n"
        "or $0x00000010, %%eax\n"
        "mov %%eax, %%cr4\n"
        "mov %0, %%cr3\n"
        "mov %%cr0, %%eax\n"
        "and $0xFFFEFFFF, %%eax\n"
        "or $0x80000000, %%eax\n"
        "mov %%eax, %%cr0\n"
        "jmp 1f\n"
        "1:\n"
        :
        : "r"(cr3_value)
        : "eax", "memory");
#endif
}

void paging_init(void) {
    u32 i;
    for (i = 0; i < ENTRIES_PER_TABLE; i++) {
        kernel_low_page_table[i] = (i * PAGE_SIZE) | PAGE_PRESENT | (i ? PAGE_USER : PAGE_RW);
        kernel_page_directory[i] = (i << 22) | PAGE_PRESENT | PAGE_RW | PAGE_PS | PAGE_USER;
    }
    kernel_page_directory[0] = (u32)(usize)kernel_low_page_table | PAGE_PRESENT | PAGE_RW | PAGE_USER;
    kernel_low_page_table[FAULT_PROBE_PAGE / PAGE_SIZE] = 0;
    g_current_context = 0;
    activate_initial_page_directory(kernel_page_directory);
}

/* All tasks share the kernel identity map (apps live in heap allocations). */
int paging_prepare_context(int ctx) {return !task_reserve(ctx);}
void paging_release_context(int context_id) {(void)context_id;}
void paging_switch_context(int context_id) {
    if (context_id < 0 || context_id >= task_capacity()) context_id = 0;
    g_current_context = context_id;
}

int paging_get_current_context(void) {
    return g_current_context;
}
int paging_write_combine(unsigned long address, unsigned long size) {
    unsigned long first = address >> 22, last = (address + size - 1UL) >> 22;
    if (!size || address + size < address || first < 4UL) return -1;
    for (unsigned long i = first; i <= last; i++) if (!(kernel_page_directory[i] & PAGE_PS)) return -1;
#ifdef SDOS_PAGING_HOST_TEST
    return -1;
#else
    u32 flags, cr3;
    __asm__ volatile("pushfl; pop %0; cli" : "=r"(flags) :: "memory");
    int done = pat_write_combining();
    if (done) {
        for (unsigned long i = first; i <= last; i++) kernel_page_directory[i] |= 8U;
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3; wbinvd" : "=r"(cr3) :: "memory");
    }
    __asm__ volatile("push %0; popfl" :: "r"(flags) : "memory", "cc");
    return done ? 0 : -1;
#endif
}
#endif
