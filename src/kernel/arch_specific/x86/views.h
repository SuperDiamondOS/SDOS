/* A view: the page tables of one ring 3 program, x86_64; part of paging.c.

   All views and the kernel's own tables show the same memory at the same addresses. In
   a view, the pages of other programs are there for the kernel only. What belongs to
   whom is in the table of kernel_api.c (user_pages.h); a view is a copy that fills by
   itself: at first no page of the programs' memory is open, the first access faults,
   and paging_fault() opens what the program may see in these 2 MiB. Pages that are freed
   or change their owner are closed at once (paging_view_changed).

   Programs that share memory (KernelApi.mem_give) see each other's pages.

   Everything else, such as the kernel's memory and devices, is as in the kernel's tables. */
#ifndef SDOS_X86_VIEWS_H
#define SDOS_X86_VIEWS_H

#define VIEW_TWO 0x200000UL
#define VIEW_OWN (1ULL << 62)            /* this entry leads to a table of the view itself */

struct PagingView { struct PagingView* next; void* raw; rv_u64 *pml4, *pdpt; unsigned directories; int pid; };
static struct PagingView* views;

static void view_flush(void) { unsigned long cr3; __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory"); }
static volatile rv_u64* view_entry(const struct PagingView* v, unsigned long address) {
    unsigned long giga = address >> 30;
    if (giga >= 512UL || !(v->pdpt[giga] & PTE_PRESENT)) return 0;
    return (volatile rv_u64*)(unsigned long)(v->pdpt[giga] & RV_ADDRESS) + ((address >> 21) & 511UL);
}
static volatile rv_u64* view_table(rv_u64 entry) { return (volatile rv_u64*)(unsigned long)(entry & RV_ADDRESS); }
/* Closed for the program if it is programs' memory. A table of the kernel's stays in use: it has the guard pages. */
static rv_u64 view_plain(unsigned long address, rv_u64 entry) {
    return kernel_api_program_chunk(address) ? entry & ~4ULL : entry;
}
static void view_reset(volatile rv_u64* entry, unsigned long address, rv_u64 kernel) {
    rv_u64 old = *entry;
    *entry = view_plain(address, kernel);
    if (old & VIEW_OWN) rv_give(&rv_tables, old & ~VIEW_OWN);
}
/* The kernel's entry for the 2 MiB around address is another one now. */
static void views_sync(unsigned long address) {
    volatile unsigned long long* kernel = pd64(address);
    if (!views || !kernel) return;
    usize flags = rv_lock();
    for (struct PagingView* v = views; v; v = v->next) {
        volatile rv_u64* entry = view_entry(v, address);
        if (entry) view_reset(entry, address, *kernel);
    }
    view_flush();
    rv_unlock(flags);
}
/* The tables of a reserved GiB go away. */
static void views_forget(unsigned long address) {
    for (struct PagingView* v = views; v; v = v->next) {
        rv_u64 top = v->pml4[address >> 39];
        if (top & PTE_PRESENT) view_table(top)[(address >> 30) & 511UL] = 0;
    }
}

void* paging_view_create(int pid) {
    const volatile rv_u64 *pml4 = (const volatile rv_u64*)RV_PML4, *pdpt = (const volatile rv_u64*)PDPT64_BASE;
    unsigned directories = 0;
    if (rv_start()) return 0;
    for (unsigned i = 0; i < 512U; i++) if (pdpt[i] & PTE_PRESENT) directories++;
    struct PagingView* v = kernel_api_table_alloc(sizeof(*v));
    u8* raw = v ? kernel_api_table_alloc((directories + 3UL) * 4096UL) : 0;
    if (!raw) { kernel_api_mem_free(v); return 0; }
    kernel_api_mem_disown(v); kernel_api_mem_disown(raw);
    rv_u64* page = (rv_u64*)(((unsigned long)raw + 4095UL) & ~4095UL);
    v->raw = raw; v->pid = pid; v->directories = directories; v->pml4 = page; v->pdpt = page + 512;
    for (unsigned i = 0; i < 512U; i++) { v->pml4[i] = i >= RV_FIRST >> 39 && i < RV_LAST >> 39 ? 0 : pml4[i]; v->pdpt[i] = 0; }
    v->pml4[0] = (unsigned long)v->pdpt | 7ULL;
    page += 1024;
    for (unsigned long i = 0; i < 512UL; i++) {
        if (!(pdpt[i] & PTE_PRESENT)) continue;
        const volatile rv_u64* from = view_table(pdpt[i]);
        for (unsigned long j = 0; j < 512UL; j++) page[j] = view_plain(i << 30 | j << 21, from[j]);
        v->pdpt[i] = (unsigned long)page | (pdpt[i] & 7ULL);
        page += 512;
    }
    usize flags = rv_lock();
    v->next = views; views = v;
    rv_unlock(flags);
    return v;
}
void paging_view_show(void* view) {
    if (view == view_now) return;
    usize flags = rv_lock();
    view_now = view;
    __asm__ volatile("mov %0,%%cr3" :: "r"(view_now ? (unsigned long)view_now->pml4 : RV_PML4) : "memory");
    rv_unlock(flags);
}
void paging_view_destroy(void* view) {
    struct PagingView* v = view;
    if (!v) return;
    usize flags = rv_lock();
    if (view_now == v) paging_view_show(0);
    for (struct PagingView** at = &views; *at; at = &(*at)->next) if (*at == v) { *at = v->next; break; }
    for (unsigned i = 0; i < v->directories * 512U; i++) { rv_u64 entry = v->pml4[1024U + i]; if (entry & VIEW_OWN) rv_give(&rv_tables, entry & ~VIEW_OWN); }
    for (unsigned i = RV_FIRST >> 39; i < RV_LAST >> 39; i++) if (v->pml4[i] & PTE_PRESENT) rv_give(&rv_tables, v->pml4[i]);
    rv_unlock(flags);
    kernel_api_mem_free(v->raw); kernel_api_mem_free(v);
}
/* Pages of programs' memory were freed or have another owner: closed in all views. */
void paging_view_changed(unsigned long start, unsigned long size) {
    if (!views) return;
    unsigned long end = start + size;
    int flush = 0;
    usize flags = rv_lock();
    for (struct PagingView* v = views; v; v = v->next)
        for (unsigned long chunk = start & ~(VIEW_TWO - 1UL); chunk < end; chunk += VIEW_TWO) {
            volatile rv_u64* entry = view_entry(v, chunk);
            if (!entry || !(*entry & 4ULL)) continue;
            if (v == view_now) flush = 1;
            if (!(*entry & VIEW_OWN) || (start <= chunk && end - chunk >= VIEW_TWO)) { view_reset(entry, chunk, *pd64(chunk)); continue; }
            volatile rv_u64* table = view_table(*entry);
            for (unsigned long at = chunk < start ? start : chunk; at < end && at < chunk + VIEW_TWO; at += 4096UL) table[(at >> 12) & 511UL] &= ~4ULL;
        }
    if (flush) view_flush();
    rv_unlock(flags);
}
/* Opens what the program may see of the 2 MiB around address. 1: repeat the access. */
static int view_fill(struct PagingView* v, unsigned long address) {
    unsigned long chunk = address & ~(VIEW_TWO - 1UL), slot = (address >> 12) & 511UL;
    volatile rv_u64* entry = view_entry(v, chunk);
    rv_u64 seen[8];
    if (!entry || !kernel_api_program_chunk(chunk)) return 0;
    unsigned count = kernel_api_program_seen(chunk, v->pid, seen);
    if (!(seen[slot / 64U] >> (slot % 64U) & 1ULL)) return 0;
    rv_u64 kernel = *pd64(chunk), old = *entry;
    if (!(kernel & PTE_PRESENT)) return 0;
    if ((kernel & PTE_SIZE) && count == 512U) view_reset(entry, chunk, kernel), *entry = kernel | 4ULL;
    else {
        rv_u64 own = old & VIEW_OWN ? old : rv_take(&rv_tables);
        if (!own) return 0;
        volatile rv_u64 *table = view_table(own), *from = view_table(kernel);
        for (unsigned long i = 0; i < 512UL; i++) {
            rv_u64 leaf = kernel & PTE_SIZE ? ((kernel & 0x000fffffffe00000ULL) + i * 4096ULL) | (kernel & 0x1fULL) : from[i];
            table[i] = seen[i / 64U] >> (i % 64U) & 1ULL ? leaf | 4ULL : leaf & ~4ULL;
        }
        *entry = own | 7ULL | VIEW_OWN;
    }
    view_flush();
    return 1;
}
/* All page faults come here first. 1: repeat the access. */
int paging_fault(unsigned long address, unsigned code) {
    int user = (code & 4U) != 0, missing = !(code & 1U);
    if (code & 8U) return 0;
    if (address >= RV_FIRST && address < RV_LAST) {
        struct RvRegion* r = rv_find(address);
        int seen = r && (!view_now || kernel_api_shares_memory(view_now->pid, r->pid));
        if (!r || (user && !seen) || (missing && !paging_reserve_fault(address))) return 0;
        if (!view_now) return missing;
        volatile rv_u64* top = &view_now->pml4[address >> 39];
        if (!(*top & PTE_PRESENT)) { rv_u64 fresh = rv_take(&rv_tables); if (!fresh) return 0; *top = fresh; }
        volatile rv_u64 *entry = &view_table(*top)[(address >> 30) & 511UL], *kernel = rv_walk(address, 30U, 0);
        rv_u64 wanted = kernel ? seen ? *kernel : *kernel & ~4ULL : 0;
        if (*entry == wanted) return missing;
        *entry = wanted; view_flush();
        return 1;
    }
    return user && !missing && view_now ? view_fill(view_now, address) : 0;
}
/* As the processor would decide it, in the tables that are in use. Pages that the view
   does not show yet are opened as by paging_fault(). */
int paging_user_range(unsigned long address, unsigned long size, int write) {
    unsigned long end = address + size, at = address;
    const rv_u64 wanted = PTE_PRESENT | 4ULL | (write ? 2ULL : 0ULL);
    if (!size || end < address) return 0;
    usize flags = rv_lock();
    int opened = 0;
    while (at < end) {
        if (at >= RV_FIRST) {                    /* reserved: pages that are missing come when they are used */
            struct RvRegion* r = rv_find(at);
            if (!r || (view_now && !kernel_api_shares_memory(view_now->pid, r->pid))) break;
            at = r->high; continue;
        }
        volatile rv_u64* entry = view_now ? view_entry(view_now, at) : pd64(at);
        rv_u64 leaf = entry ? *entry : 0;
        unsigned long step = VIEW_TWO;
        if (!(leaf & PTE_PRESENT)) break;
        if (!(leaf & PTE_SIZE) && (leaf & 4ULL)) { leaf = view_table(leaf)[(at >> 12) & 511UL]; step = 4096UL; }
        if ((leaf & wanted) == wanted) { at = (at & ~(step - 1UL)) + step; opened = 0; continue; }
        if ((leaf & 4ULL) || opened || !view_now || !view_fill(view_now, at)) break;
        opened = 1;                              /* look again, once */
    }
    rv_unlock(flags);
    return at >= end;
}
/* May the program that runs use this page, which its tables could show? */
static int view_allows(unsigned long address) {
    if (!view_now) return 1;
    if (address >= RV_FIRST) { struct RvRegion* r = rv_find(address); return r && kernel_api_shares_memory(view_now->pid, r->pid); }
    return !kernel_api_program_chunk(address) || kernel_api_program_page(address, view_now->pid);
}
#endif
