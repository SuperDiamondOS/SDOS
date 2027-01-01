#include "paging.h"
#include "types.h"
#include "task.h"
#include "kernel_api.h"
#include "cpus.h"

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
#define PDPT64_BASE 0x801000UL
/* The entry for the 2 MiB around address; 0 where nothing is mapped. */
static volatile unsigned long long* pd64(unsigned long address) {
    unsigned long giga = address >> 30;
    if (giga < 4UL) return (volatile unsigned long long*)PD64_BASE + (address >> 21);
    if (giga >= 512UL) return 0;
    unsigned long long entry = ((volatile unsigned long long*)PDPT64_BASE)[giga];
    if ((entry & 7ULL) != 7ULL) return 0;
    return (volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL) + ((address >> 21) & 511UL);
}
/* The two entries for 4-8 MiB (SDOS itself keeps nothing there) show the memory of the
   process that runs, see paging.h. No other entry of the tables is ever different. */
static unsigned long window_now;
struct PagingView;
static struct PagingView* view_now;       /* views.h; 0: the kernel's own tables */
static void views_sync(unsigned long address);
static void view_window(void);
void paging_window(unsigned long memory) {
    static unsigned long long plain[2];
    volatile unsigned long long* pd = (volatile unsigned long long*)PD64_BASE + 2;
    if (memory == window_now) { view_window(); return; }
    if (!window_now) { plain[0] = pd[0]; plain[1] = pd[1]; }
    pd[0] = memory ? memory | 0x87ULL : plain[0];            /* present, writable, user, 2 MiB */
    pd[1] = memory ? (memory + 0x200000UL) | 0x87ULL : plain[1];
    window_now = memory;
    __asm__ volatile("invlpg (%0); invlpg (%1)" :: "r"(0x400000UL), "r"(0x600000UL) : "memory");
    view_window();
}
unsigned long paging_window_shown(void) { return window_now; }
int paging_map_ram(unsigned long address, unsigned long long physical, unsigned long size) {
    const unsigned long two = 0x200000UL;
    if (address != physical || !size || ((address | size) & (two - 1UL)) || address < 1UL << 32 ||
        address + size < address || address + size > 1UL << 39) return -1;
    volatile unsigned long long* pdpt = (volatile unsigned long long*)PDPT64_BASE;
    for (unsigned long at = address; at < address + size; at += two) {
        unsigned long giga = at >> 30;
        if ((pdpt[giga] & 7ULL) != 7ULL) {   /* also start.asm's test page at 4 GiB */
            unsigned char* raw = kernel_api_table_alloc(8192U);
            if (!raw) return -1;
            unsigned long long* table = (unsigned long long*)(((unsigned long)raw + 4095UL) & ~4095UL);
            for (unsigned long i = 0; i < 512UL; i++) table[i] = 0;
            pdpt[giga] = (unsigned long long)(unsigned long)table | 7ULL;
        }
        *pd64(at) = at | 0x87ULL;            /* present, writable, user, 2 MiB */
    }
    unsigned long cr3;
    __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
    cpus_flush(0);
    return 0;
}
int paging_guard_page(unsigned long address, int guard) {
    if (address & 4095UL) return -1;
    if (address >> 21 < 8UL) return -1;   /* never the kernel/table area */
    volatile unsigned long long* pd = pd64(address);
    if (!pd) return -1;
    const unsigned long index = 0;
    unsigned long long flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    unsigned long long entry = pd[index];
    int result = 0;
    if (!(entry & PTE_PRESENT)) result = -1;
    else if (entry & PTE_SIZE) {
        if (!guard) goto done;   /* never split: nothing to restore */
        /* Split once into a 4 KiB table (kept for good). */
        unsigned char* raw = kernel_api_table_alloc(8192U);
        if (!raw) { result = -1; goto done; }
        unsigned long long* pt = (unsigned long long*)(((unsigned long)raw + 4095UL) & ~4095UL);
        unsigned long long base = entry & 0x000fffffffe00000ULL, leaf = entry & 0x1fULL;  /* P RW US PWT PCD */
        for (unsigned long i = 0; i < 512UL; i++) pt[i] = (base + i * 4096ULL) | leaf;
        pd[index] = (unsigned long long)(unsigned long)pt | 7ULL;
        unsigned long cr3;
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
        cpus_flush(0);
        entry = pd[index];
        views_sync(address);
    }
    {
        volatile unsigned long long* pt = (volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL);
        unsigned long slot = (address >> 12) & 511UL;
        if (guard) pt[slot] &= ~PTE_PRESENT; else pt[slot] |= PTE_PRESENT;
        __asm__ volatile("invlpg (%0)" :: "r"(address) : "memory");
        cpus_flush(0);
        views_sync(address);
    }
done:
    __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc");
    return result;
}

#include "reserve.h"
#include "views.h"
/* 4-8 MiB in the view that is in use: as in the kernel's tables. */
static void view_window(void) {
    for (unsigned long at = 0x400000UL; view_now && at < 0x800000UL; at += VIEW_TWO) {
        *view_entry(view_now, at) = *pd64(at);
        __asm__ volatile("invlpg (%0)" :: "r"(at) : "memory");
    }
}

int paging_user_writable(unsigned long address, unsigned long size) {
    const unsigned long long wanted = 7ULL;   /* present, writable, user */
    unsigned long end = address + size;
    if (!size || end < address) return 0;
    for (unsigned long at = address & ~4095UL; at < end; at += 4096UL) {
        if (!view_allows(at)) return 0;
        if (at >= RV_FIRST) { if (!rv_user_page(at)) return 0; continue; }
        volatile unsigned long long* pd = pd64(at);
        unsigned long long entry = pd ? *pd : 0;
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
    if (start >> 21 < 8UL) return -1;
    for (unsigned long at = start; at < end; at += 0x200000UL) if (!pd64(at)) return -1;
    unsigned long long flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    for (unsigned long at = start; at < end; at += 0x200000UL) {
        volatile unsigned long long* pd = pd64(at);
        unsigned long long entry = *pd;
        if (!(entry & PTE_PRESENT)) continue;
        if (entry & PTE_SIZE) { *pd = entry & ~PTE_USER; continue; }
        volatile unsigned long long* pt = (volatile unsigned long long*)(unsigned long)(entry & 0x000ffffffffff000ULL);
        for (unsigned long j = 0; j < 512UL; j++) pt[j] &= ~PTE_USER;
    }
    unsigned long cr3;
    __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
    cpus_flush(1);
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
        for (unsigned long i = first; i <= last; i++) { pd[i] |= 8ULL; views_sync(i << 21); }
        unsigned long cr3;
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3; wbinvd" : "=r"(cr3) :: "memory");
        cpus_flush(1);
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
/* PAE: the same identity map with 64-bit entries (2 MiB pages), which can also
   lead to RAM above 4 GiB. Built when such RAM is found (paging_map_ram). */
typedef unsigned long long Entry64;
static Entry64 pae_top[4] __attribute__((aligned(32)));
/* Four directories, then two tables for the low 4 MiB; in the kernel's own
   memory, which programs cannot write (the heap is open to them on i686). */
static Entry64 pae_tables[6U * 512U] __attribute__((aligned(4096)));
static Entry64* pae_directory;            /* 4 x 512 entries; 0: 32-bit tables in use */
static int g_current_context = 0;

/* The boot loaders still reserve the old app region; nothing needs it now. */
int paging_set_app_memory(unsigned int physical_base, unsigned int size) {
    (void)physical_base; (void)size;
    return 1;
}


static void activate_page_tables(const void* pd, u32 cr4_bits) {
#ifdef SDOS_PAGING_HOST_TEST
    (void)pd; (void)cr4_bits;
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
        "or %1, %%eax\n"
        "mov %%eax, %%cr4\n"
        "mov %0, %%cr3\n"
        "mov %%cr0, %%eax\n"
        "and $0xFFFEFFFF, %%eax\n"
        "or $0x80000000, %%eax\n"
        "mov %%eax, %%cr0\n"
        "jmp 1f\n"
        "1:\n"
        :
        : "r"(cr3_value), "r"(cr4_bits)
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
    activate_page_tables(kernel_page_directory, 0x10U);
}

static int pae_start(void) {
#ifdef SDOS_PAGING_HOST_TEST
    return -1;
#else
    u32 a = 1, b, c = 0, d, flags;
    if (pae_directory) return 0;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    if (!(d & (1U << 6))) return -1;
    Entry64* table = pae_tables;
    for (u32 i = 0; i < 2048U; i++) {
        u32 old = kernel_page_directory[i / 2U];   /* keeps write combining */
        table[i] = ((Entry64)i << 21) | (old & 0x1ffU);
    }
    for (u32 i = 0; i < 1024U; i++) table[2048U + i] = kernel_low_page_table[i];
    for (u32 i = 0; i < 2U; i++) table[i] = (u32)(usize)(table + 2048U + i * 512U) | PAGE_PRESENT | PAGE_RW | PAGE_USER;
    for (u32 i = 0; i < 4U; i++) pae_top[i] = (u32)(usize)(table + i * 512U) | PAGE_PRESENT;
    __asm__ volatile("pushfl; pop %0" : "=r"(flags) :: "memory");
    activate_page_tables(pae_top, 0x30U);
    __asm__ volatile("push %0; popfl" :: "r"(flags) : "memory", "cc");
    pae_directory = table;
    return 0;
#endif
}
int paging_map_ram(unsigned long address, unsigned long long physical, unsigned long size) {
    const u32 mask = 0x1fffffU;
    u32 cr3;
    if (!size || ((address | size | (u32)physical) & mask) || address + size < address ||
        address < 0x01000000U || (physical + size) >> 36 || pae_start()) return -1;
    for (u32 at = 0; at < size; at += mask + 1U)
        pae_directory[(address + at) >> 21] = (physical + at) | PAGE_PRESENT | PAGE_RW | PAGE_USER | PAGE_PS;
    __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
    return 0;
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
#ifdef SDOS_PAGING_HOST_TEST
#define paging_plain_range paging_user_range
#else
static
#endif
int paging_plain_range(unsigned long address, unsigned long size, int write) {
    const u32 wanted = PAGE_PRESENT | PAGE_USER | (write ? PAGE_RW : 0U);
    unsigned long last = address + size - 1UL;
    if (!size || last < address) return 0;
    for (unsigned long at = address & ~4095UL;;) {
        u32 entry, step;
        if (at < 0x400000UL) { entry = kernel_low_page_table[at >> 12]; step = PAGE_SIZE; }
        else if (pae_directory) { entry = (u32)pae_directory[at >> 21]; step = 0x200000U; }
        else { entry = kernel_page_directory[at >> 22]; step = 0x400000U; }
        if ((entry & wanted) != wanted) return 0;
        at = (at & ~(unsigned long)(step - 1U)) + step;
        if (!at || at > last) return 1;
    }
}
#ifndef SDOS_PAGING_HOST_TEST
/* Separate memory for programs (views.h) needs PAE: 2 MiB pages and room for marks. Without
   it, in processors before the Pentium Pro, programs and kernel share one heap. */
typedef unsigned long long rv_u64;
#define PTE_PRESENT 1ULL
#define PTE_SIZE 0x80ULL
#define RV_ADDRESS 0x000ffffffffff000ULL
static volatile rv_u64* pd64(unsigned long address) { return pae_directory ? &pae_directory[address >> 21] : 0; }
static usize rv_lock(void) { usize flags; __asm__ volatile("pushfl; pop %0; cli" : "=r"(flags) :: "memory"); return flags; }
static void rv_unlock(usize flags) { __asm__ volatile("push %0; popfl" :: "r"(flags) : "memory", "cc"); }
struct PagingView;
static struct PagingView* view_now;       /* 0: the kernel's own tables */
#include "views.h"
int paging_kernel_only(unsigned long start, unsigned long end) {
    if (((start | end) & 0x1fffffUL) || end <= start || start >> 21 < 8UL || pae_start()) return -1;
    usize flags = rv_lock();
    for (unsigned long at = start; at < end; at += 0x200000UL) view_set(&pae_directory[at >> 21], pae_directory[at >> 21] & ~(Entry64)PAGE_USER);
    view_flush();
    rv_unlock(flags);
    return 0;
}
#endif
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
        for (unsigned long i = first; i <= last; i++) {
            kernel_page_directory[i] |= 8U;
            if (pae_directory) {
                pae_directory[i * 2U] |= 8U; pae_directory[i * 2U + 1U] |= 8U;
                views_sync(i << 22); views_sync((i << 22) + 0x200000UL);
            }
        }
        __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3; wbinvd" : "=r"(cr3) :: "memory");
    }
    __asm__ volatile("push %0; popfl" :: "r"(flags) : "memory", "cc");
    return done ? 0 : -1;
#endif
}
#endif
