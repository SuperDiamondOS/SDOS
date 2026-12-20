#include "paging.h"
#include "types.h"
#include "task.h"
#include "kernel_api.h"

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
#else

#define PAGE_PRESENT 0x001U
#define PAGE_RW 0x002U
#define PAGE_PS 0x080U
/* Ring 3 apps (core/ring3): user-accessible identity map; the low 4 MiB
   (kernel image, BSS, boot data) is read-only for CPL 3 except the app slot.
   CR0.WP is clear so ring 0 still writes those pages. */
#define PAGE_USER 0x004U

#define ENTRIES_PER_TABLE 1024U
#define PAGE_SIZE 4096U
#define BOOT_CONTEXTS 33U
#define APP_VIRT_BASE 0x00140000U
#define APP_SIZE_BYTES 0x00040000U
#define APP_PHYS_BASE 0x01000000U
#define APP_SLOT_STRIDE 0x00040000U
#define APP_MEMORY_REQUIRED (BOOT_CONTEXTS * APP_SLOT_STRIDE)
#define APP_GUARD_BELOW_BYTES 0x00010000U
#define APP_GUARD_ABOVE_BYTES 0x00010000U

static u32 kernel_page_directory[ENTRIES_PER_TABLE] __attribute__((aligned(4096)));
static u32 kernel_low_page_table[ENTRIES_PER_TABLE] __attribute__((aligned(4096)));
struct PagingContext {void* allocation;u32* directory;};
static int g_current_context = 0;
static u32 g_app_phys_base = APP_PHYS_BASE;

int paging_set_app_memory(unsigned int physical_base, unsigned int size) {
    if ((physical_base & (PAGE_SIZE - 1U)) != 0U ||
        size < APP_MEMORY_REQUIRED) {
        return 0;
    }
    g_app_phys_base = physical_base;
    return 1;
}

static void load_cr3(u32* pd) {
#ifdef SDOS_PAGING_HOST_TEST
    (void)pd;
#else
    u32 cr3_value = (u32)(usize)pd;
    __asm__ volatile ("mov %0, %%cr3" : : "r"(cr3_value) : "memory");
#endif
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
    g_current_context = 0;
    activate_initial_page_directory(kernel_page_directory);
}

int paging_prepare_context(int ctx) {
    if(task_reserve(ctx))return 0;
    if(task_data(ctx,TASK_DATA_PAGING))return 1;
    /* Keep firmware's original reserved slots. Extra slots and page tables
       come from the checked heap, never from an extended fixed RAM range. */
    usize bytes=sizeof(struct PagingContext)+PAGE_SIZE*3U+((u32)ctx>=BOOT_CONTEXTS?APP_SIZE_BYTES:0U);
    void* allocation=kernel_api_mem_alloc(bytes);
    if(!allocation)return 0;
    struct PagingContext* context=allocation;
    context->allocation=allocation;
    u32* pd=(u32*)(((usize)(context+1)+PAGE_SIZE-1U)&~(usize)(PAGE_SIZE-1U));
    u32* pt=pd+ENTRIES_PER_TABLE;
    u32 physical=(u32)ctx>=BOOT_CONTEXTS?(u32)(usize)(pt+ENTRIES_PER_TABLE):g_app_phys_base+(u32)ctx*APP_SLOT_STRIDE;
    u32 i;
    u32 app_first_page = APP_VIRT_BASE / PAGE_SIZE;
    u32 app_page_count = APP_SIZE_BYTES / PAGE_SIZE;
    u32 guard_below_pages = APP_GUARD_BELOW_BYTES / PAGE_SIZE;
    u32 guard_above_pages = APP_GUARD_ABOVE_BYTES / PAGE_SIZE;

        for (i = 0; i < ENTRIES_PER_TABLE; i++) {
            pd[i] = kernel_page_directory[i];
            pt[i] = kernel_low_page_table[i];
        }

        for (i = 0; i < app_page_count; i++) {
            u32 phys = physical + i * PAGE_SIZE;
            pt[app_first_page + i] = phys | PAGE_PRESENT | PAGE_RW | PAGE_USER;
        }

        for (i = 0; i < guard_below_pages; i++) {
            if (app_first_page > i) {
                pt[app_first_page - 1U - i] = 0;
            }
        }
        for (i = 0; i < guard_above_pages; i++) {
            u32 page = app_first_page + app_page_count + i;
            if (page < ENTRIES_PER_TABLE) {
                pt[page] = 0;
            }
        }

        pd[0] = (u32)(usize)pt | PAGE_PRESENT | PAGE_RW | PAGE_USER;
        context->directory=pd;
        if(task_set_data(ctx,TASK_DATA_PAGING,context)){
            kernel_api_mem_free(allocation);return 0;
        }
        return 1;
}

void paging_release_context(int context_id) {
    if(context_id<=0||context_id==g_current_context||task_live(context_id))return;
    struct PagingContext* context=task_data(context_id,TASK_DATA_PAGING);
    if(context){task_set_data(context_id,TASK_DATA_PAGING,0);kernel_api_mem_free(context->allocation);}
}

void paging_switch_context(int context_id) {
    if (context_id < 0 || context_id >= task_capacity()) {
        context_id = 0;
    }
    g_current_context = context_id;
    struct PagingContext* context=task_data(context_id,TASK_DATA_PAGING);
    load_cr3(context?context->directory:kernel_page_directory);
}

int paging_get_current_context(void) {
    return g_current_context;
}
#endif
