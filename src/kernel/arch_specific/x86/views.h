/* A view: the page tables of one ring 3 program, x86_64 and i686 with PAE; part of paging.c.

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
struct PagingView { struct PagingView* next; void* raw; rv_u64 *pml4, *pdpt; unsigned directories; int pid; };
static struct PagingView* views;
#ifdef SDOS_X86_64
#define VIEW_OWN (1ULL << 62)            /* this entry leads to a table of the view itself */
#define VIEW_TABLE() rv_take(&rv_tables)
#define VIEW_TABLE_FREE(entry) rv_give(&rv_tables, entry)
#else
/* PAE: pml4 is not used, pdpt are the four top entries and the page directories follow
   each other. Most of the upper bits must be 0 in PAE: the mark is one of the bits that
   the processor leaves to the system. The tables come from chunks of the kernel heap. */
#define VIEW_OWN (1ULL << 9)
#define VIEW_TABLE() view_table_take()
#define VIEW_TABLE_FREE(entry) view_table_free(entry)
#define VIEW_CHUNKS 256U
static struct ViewChunk { void* raw; u32 base, used; } view_chunks[VIEW_CHUNKS];   /* 16 tables each */
static rv_u64 view_table_take(void) {
    struct ViewChunk* empty = 0;
    for (unsigned i = 0; i < VIEW_CHUNKS; i++) {
        struct ViewChunk* c = &view_chunks[i];
        if (!c->raw) { if (!empty) empty = c; continue; }
        if (c->used == 0xffffU) continue;
        unsigned at = (unsigned)__builtin_ctz(~c->used);
        c->used |= 1U << at;
        return (c->base + at * 4096U) | 7ULL;
    }
    if (!empty || !(empty->raw = kernel_api_table_alloc(17U * 4096U))) return 0;
    kernel_api_mem_disown(empty->raw);
    empty->base = ((u32)(usize)empty->raw + 4095U) & ~4095U; empty->used = 1U;
    return empty->base | 7ULL;
}
static void view_table_free(rv_u64 entry) {
    u32 address = (u32)entry & ~4095U;
    for (unsigned i = 0; i < VIEW_CHUNKS; i++) {
        struct ViewChunk* c = &view_chunks[i];
        if (!c->raw || address < c->base || address >= c->base + 16U * 4096U) continue;
        c->used &= ~(1U << ((address - c->base) >> 12));
        if (!c->used) { void* raw = c->raw; c->raw = 0; kernel_api_mem_free(raw); }
        return;
    }
}
#endif
/* An entry that is in use. i686 writes it in two halves: not present in between. */
static void view_set(volatile rv_u64* entry, rv_u64 value) {
#ifdef SDOS_X86_64
    *entry = value;
#else
    volatile u32* half = (volatile u32*)entry;
    half[0] = 0; half[1] = (u32)(value >> 32); half[0] = (u32)value;
#endif
}

static void view_flush(void) { unsigned long cr3; __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory"); }
static volatile rv_u64* view_entry(const struct PagingView* v, unsigned long address) {
#ifndef SDOS_X86_64
    return (volatile rv_u64*)(unsigned long)(v->pdpt[0] & RV_ADDRESS) + (address >> 21);
#else
    unsigned long giga = address >> 30;
    if (giga >= 512UL || !(v->pdpt[giga] & PTE_PRESENT)) return 0;
    return (volatile rv_u64*)(unsigned long)(v->pdpt[giga] & RV_ADDRESS) + ((address >> 21) & 511UL);
#endif
}
static volatile rv_u64* view_table(rv_u64 entry) { return (volatile rv_u64*)(unsigned long)(entry & RV_ADDRESS); }
/* Closed for the program if it is programs' memory. A table of the kernel's stays in use: it has the guard pages. */
static rv_u64 view_plain(unsigned long address, rv_u64 entry) {
    return kernel_api_program_chunk(address) ? entry & ~4ULL : entry;
}
static void view_reset(volatile rv_u64* entry, unsigned long address, rv_u64 kernel) {
    rv_u64 old = *entry;
    view_set(entry, view_plain(address, kernel));
#ifdef SDOS_X86_64
    /* Another processor may be walking through this table in ring 3. */
    if ((old & VIEW_OWN) && cpus_count() > 1) { view_flush(); cpus_flush(1); }
#endif
    if (old & VIEW_OWN) VIEW_TABLE_FREE(old & ~VIEW_OWN);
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
#ifdef SDOS_X86_64
    cpus_flush(0);
#endif
    rv_unlock(flags);
}
#ifdef SDOS_X86_64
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
#else
void* paging_view_create(int pid) {
    if (pae_start()) return 0;
    struct PagingView* v = kernel_api_table_alloc(sizeof(*v));
    u8* raw = v ? kernel_api_table_alloc(6U * 4096U) : 0;
    if (!raw) { kernel_api_mem_free(v); return 0; }
    kernel_api_mem_disown(v); kernel_api_mem_disown(raw);
    rv_u64* page = (rv_u64*)(((unsigned long)raw + 4095UL) & ~4095UL);
    v->raw = raw; v->pid = pid; v->directories = 4U; v->pml4 = 0; v->pdpt = page;
    for (u32 i = 0; i < 4U; i++) page[i] = (u32)(usize)(page + (i + 1U) * 512U) | PTE_PRESENT;
    usize flags = rv_lock();
    for (u32 i = 0; i < 2048U; i++) page[512U + i] = view_plain(i << 21, pae_directory[i]);
    v->next = views; views = v;
    rv_unlock(flags);
    return v;
}
#endif
void paging_view_show(void* view) {
    if (view == view_now) return;
    usize flags = rv_lock();
    view_now = view;
#ifdef SDOS_X86_64
    unsigned long top = view_now ? (unsigned long)view_now->pml4 : RV_PML4;
#else
    unsigned long top = (unsigned long)(view_now ? view_now->pdpt : pae_top);
#endif
    __asm__ volatile("mov %0,%%cr3" :: "r"(top) : "memory");
    rv_unlock(flags);
}
void* paging_view_loaded(void) { return view_now; }
void paging_view_assume(void* view) { view_now = view; }
void paging_view_destroy(void* view) {
    struct PagingView* v = view;
    if (!v) return;
    usize flags = rv_lock();
    if (view_now == v) paging_view_show(0);
    for (struct PagingView** at = &views; *at; at = &(*at)->next) if (*at == v) { *at = v->next; break; }
    const rv_u64* directory = v->pdpt + 512U;
    for (unsigned i = 0; i < v->directories * 512U; i++) if (directory[i] & VIEW_OWN) VIEW_TABLE_FREE(directory[i] & ~VIEW_OWN);
#ifdef SDOS_X86_64
    for (unsigned i = RV_FIRST >> 39; i < RV_LAST >> 39; i++) if (v->pml4[i] & PTE_PRESENT) rv_give(&rv_tables, v->pml4[i]);
#endif
    rv_unlock(flags);
    kernel_api_mem_free(v->raw); kernel_api_mem_free(v);
}
/* Pages of programs' memory were freed or have another owner: closed in all views. */
void paging_view_changed(unsigned long start, unsigned long size) {
    if (!views) return;
    unsigned long end = start + size;
    int flush = 0, open = 0;
    usize flags = rv_lock();
    for (struct PagingView* v = views; v; v = v->next)
        for (unsigned long chunk = start & ~(VIEW_TWO - 1UL); chunk < end; chunk += VIEW_TWO) {
            volatile rv_u64* entry = view_entry(v, chunk);
            if (!entry || !(*entry & 4ULL)) continue;
            if (v == view_now) flush = 1;
            open = 1;
            if (!(*entry & VIEW_OWN) || (start <= chunk && end - chunk >= VIEW_TWO)) { view_reset(entry, chunk, *pd64(chunk)); continue; }
            volatile rv_u64* table = view_table(*entry);
            for (unsigned long at = chunk < start ? start : chunk; at < end && at < chunk + VIEW_TWO; at += 4096UL) table[(at >> 12) & 511UL] &= ~4ULL;
        }
    if (flush) view_flush();
#ifdef SDOS_X86_64
    if (open) cpus_flush(1);
#else
    (void)open;
#endif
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
    if ((kernel & PTE_SIZE) && count == 512U) view_reset(entry, chunk, kernel), view_set(entry, kernel | 4ULL);
    else {
        rv_u64 own = old & VIEW_OWN ? old : VIEW_TABLE();
        if (!own) return 0;
        volatile rv_u64 *table = view_table(own), *from = view_table(kernel);
        for (unsigned long i = 0; i < 512UL; i++) {
            rv_u64 leaf = kernel & PTE_SIZE ? ((kernel & 0x000fffffffe00000ULL) + i * 4096ULL) | (kernel & 0x1fULL) : from[i];
            table[i] = seen[i / 64U] >> (i % 64U) & 1ULL ? leaf | 4ULL : leaf & ~4ULL;
        }
        view_set(entry, own | 7ULL | VIEW_OWN);
    }
    view_flush();
    return 1;
}
/* All page faults come here first. 1: repeat the access. */
int paging_fault(unsigned long address, unsigned code) {
    int user = (code & 4U) != 0, missing = !(code & 1U);
    if (code & 8U) return 0;
#ifdef SDOS_X86_64
    if (address >= RV_FIRST && address < RV_LAST) {
        struct RvRegion* r = rv_find(address);
        int seen = r && (!view_now || kernel_api_shares_memory(view_now->pid, r->pid));
        if (!r || (user && !seen) || (missing && !paging_reserve_fault(address))) return 0;
        if (!view_now) return missing;
        volatile rv_u64* top = &view_now->pml4[address >> 39];
        if (!(*top & PTE_PRESENT)) { rv_u64 fresh = rv_take(&rv_tables); if (!fresh) return 0; *top = fresh; }
        volatile rv_u64 *entry = &view_table(*top)[(address >> 30) & 511UL], *kernel = rv_walk(address, 30U, 0);
        rv_u64 wanted = kernel ? seen ? *kernel : *kernel & ~4ULL : 0;
        /* Equal: a page was missing, or this processor had an old entry from before another one filled it. */
        if (*entry == wanted) return missing || (seen && paging_reserve_fault(address));
        *entry = wanted; view_flush();
        return 1;
    }
#endif
    return user && !missing && view_now ? view_fill(view_now, address) : 0;
}
/* As the processor would decide it, in the tables that are in use. Pages that the view
   does not show yet are opened as by paging_fault(). */
int paging_user_range(unsigned long address, unsigned long size, int write) {
    unsigned long end = address + size, at = address;
    const rv_u64 wanted = PTE_PRESENT | 4ULL | (write ? 2ULL : 0ULL);
    if (!size || end < address) return 0;
#ifndef SDOS_X86_64
    if (!pae_directory) return paging_plain_range(address, size, write);
#endif
    usize flags = rv_lock();
    int opened = 0;
    while (at < end && at >= address) {          /* not past the last address */
#ifdef SDOS_X86_64
        if (at >= RV_FIRST) {                    /* reserved: pages that are missing come when they are used */
            struct RvRegion* r = rv_find(at);
            if (!r || (view_now && !kernel_api_shares_memory(view_now->pid, r->pid))) break;
            at = r->high; continue;
        }
#endif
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
#ifdef SDOS_X86_64
/* May the program that runs use this page, which its tables could show? */
static int view_allows(unsigned long address) {
    if (!view_now) return 1;
    if (address >= RV_FIRST) { struct RvRegion* r = rv_find(address); return r && kernel_api_shares_memory(view_now->pid, r->pid); }
    return !kernel_api_program_chunk(address) || kernel_api_program_page(address, view_now->pid);
}
#endif
#endif
