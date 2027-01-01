/* Address space without memory (KernelApi.mem_reserve), x86_64; part of paging.c.

   Programs like browsers and Java VMs reserve many gigabytes of addresses and use
   little of them. SDOS maps RAM where it is; the addresses above it, from 2 TiB
   on, are free. A reservation gets a page of zeroed RAM the first time something
   touches it, in ring 3 or in the kernel (a file read into it): the page fault
   ends in paging_reserve_fault().

   The RAM for programs comes from their heap. The page tables come from the kernel
   heap only: a program that could write them could change any memory.

   Heap functions never touch a program's memory and no task switch happens inside
   the kernel, so the fault handler may take RAM from the heap. */
#ifndef SDOS_X86_RESERVE_H
#define SDOS_X86_RESERVE_H

typedef unsigned long long rv_u64;
#define RV_PML4 0x800000UL
#define RV_FIRST (4UL << 39)             /* soft_restart.c uses PML4 entry 2 for itself */
#define RV_LAST (128UL << 39)            /* the end of the lower canonical half: entries 128-255 stay empty */
#define RV_GIGA (1UL << 30)
#define RV_ADDRESS 0x000ffffffffff000ULL
#define RV_REGIONS 512U
#define RV_CHUNKS 8192U                  /* the number of a chunk fits into 13 free bits of an entry */
#define RV_ALIAS (1ULL << 62)            /* the page belongs to somebody else (paging_reserve_alias) */
#define RV_CHUNK_PAGES 256U              /* 1 MiB: large enough for the heaps outside the scarce low RAM */

#define RV_TABLE_PAGES 64U               /* chunks of page tables: the kernel heap is small */

struct RvChunk { void* raw; unsigned long base; rv_u64 free[RV_CHUNK_PAGES / 64U]; unsigned left; };
struct RvRegion { unsigned long base, span, low, high; unsigned long pages; int pid; };
struct RvPool { struct RvChunk* chunks; unsigned hint, pages; };   /* no chunk before hint has a free page; pages per chunk */
static struct RvPool rv_data = {0, 0, RV_CHUNK_PAGES}, rv_tables = {0, 0, RV_TABLE_PAGES};
static struct RvRegion rv_regions[RV_REGIONS];

static void views_forget(unsigned long address);

static rv_u64 rv_entry(const struct RvPool* p, unsigned chunk, unsigned page) {
    return (p->chunks[chunk].base + page * 4096UL) | 7ULL | ((rv_u64)(chunk & 0x3ffU) << 52) | ((rv_u64)(chunk >> 10) << 9);
}
/* A zeroed page as a page table entry, or 0. */
static rv_u64 rv_take(struct RvPool* p) {
    while (p->hint < RV_CHUNKS && p->chunks[p->hint].raw && !p->chunks[p->hint].left) p->hint++;
    unsigned at = p->hint;
    if (at < RV_CHUNKS && !p->chunks[at].raw) {
        struct RvChunk* c = &p->chunks[at];
        usize bytes = p->pages * 4096UL + 4096UL;
        c->raw = p == &rv_tables ? kernel_api_table_alloc(bytes) : kernel_api_user_mem_alloc(bytes);
        if (c->raw) {
            kernel_api_mem_disown(c->raw);   /* pages of several programs lie in it */
            c->base = ((unsigned long)c->raw + 4095UL) & ~4095UL; c->left = p->pages;
            for (unsigned i = 0; i < RV_CHUNK_PAGES / 64U; i++) c->free[i] = i < p->pages / 64U ? ~0ULL : 0;
        } else {                             /* no RAM: perhaps a later chunk has a page */
            while (at < RV_CHUNKS && !p->chunks[at].left) at++;
        }
    }
    if (at >= RV_CHUNKS) return 0;
    struct RvChunk* c = &p->chunks[at];
    unsigned word = 0;
    while (!c->free[word]) word++;
    unsigned page = word * 64U + (unsigned)__builtin_ctzll(c->free[word]);
    c->free[word] &= c->free[word] - 1ULL; c->left--;
    void* to = (void*)(c->base + page * 4096UL); unsigned long count = 512UL;
    __asm__ volatile("rep stosq" : "+D"(to), "+c"(count) : "a"(0ULL) : "memory");
    return rv_entry(p, at, page);
}
static void rv_give(struct RvPool* p, rv_u64 entry) {
    if (entry & RV_ALIAS) { kernel_api_page_aliased((unsigned long)(entry & RV_ADDRESS), -1); return; }
    unsigned chunk = (unsigned)(entry >> 52 & 0x3ffU) | (unsigned)(entry >> 9 & 7U) << 10;
    struct RvChunk* c = &p->chunks[chunk];
    unsigned page = (unsigned)(((unsigned long)(entry & RV_ADDRESS) - c->base) >> 12);
    c->free[page / 64U] |= 1ULL << (page & 63U);
    if (++c->left == p->pages) { void* raw = c->raw; c->raw = 0; c->left = 0; kernel_api_mem_free(raw); }
    if (chunk < p->hint) p->hint = chunk;
}
/* The entry for address in the table of the given level (39, 30, 21 or 12 bits);
   0 when a table above it is missing and make is 0, or there is no RAM for it. */
static volatile rv_u64* rv_walk(unsigned long address, unsigned level, int make) {
    volatile rv_u64* table = (volatile rv_u64*)RV_PML4;
    for (unsigned shift = 39U;; shift -= 9U) {
        volatile rv_u64* entry = &table[(address >> shift) & 511UL];
        if (shift == level) return entry;
        if (!(*entry & 1ULL)) {
            if (!make) return 0;
            rv_u64 fresh = rv_take(&rv_tables);
            if (!fresh) return 0;
            *entry = fresh;
        }
        table = (volatile rv_u64*)(unsigned long)(*entry & RV_ADDRESS);
    }
}
static struct RvRegion* rv_find(unsigned long address) {
    if (address < RV_FIRST || address >= RV_LAST) return 0;
    for (unsigned i = 0; i < RV_REGIONS; i++)
        if (rv_regions[i].span && address >= rv_regions[i].low && address < rv_regions[i].high) return &rv_regions[i];
    return 0;
}
static usize rv_lock(void) { usize flags; __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory"); return flags; }
static void rv_unlock(usize flags) { __asm__ volatile("push %0; popfq" :: "r"(flags) : "memory", "cc"); }

/* The page fault handler asks here first: 1 if the access can be repeated. */
int paging_reserve_fault(unsigned long address) {
    struct RvRegion* r = rv_find(address);
    if (!r) return 0;
    volatile rv_u64* entry = rv_walk(address, 12U, 1);
    if (!entry) return 0;
    if (*entry & 1ULL) return 1;
    rv_u64 fresh = rv_take(&rv_data);
    if (!fresh) return 0;
    *entry = fresh; r->pages++;
    return 1;
}
/* No processor knows the old entries any more. */
static rv_u64 rv_waiting[256];               /* pages that go back after that */
static unsigned rv_waiting_count;
static void rv_flush(void) {
    usize cr3; __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=r"(cr3) :: "memory");
    cpus_flush(1);
    while (rv_waiting_count) rv_give(&rv_data, rv_waiting[--rv_waiting_count]);
}
static void rv_later(rv_u64 entry) {
    if (rv_waiting_count == sizeof(rv_waiting) / sizeof(*rv_waiting)) rv_flush();
    rv_waiting[rv_waiting_count++] = entry;
}
/* Gives the RAM of [low, high) back; the addresses stay reserved and read as zero. */
static void rv_discard(struct RvRegion* r, unsigned long low, unsigned long high) {
    unsigned long at = low, freed = 0;
    while (at < high) {
        unsigned level = 39U;
        volatile rv_u64* entry = 0;
        for (; level >= 12U; level -= 9U) { entry = rv_walk(at, level, 0); if (!entry || !(*entry & 1ULL)) { entry = 0; break; } }
        if (entry) {
            rv_u64 old = *entry; *entry = 0; freed++; level = 12U;
            if (cpus_count() > 1) rv_later(old); else rv_give(&rv_data, old);
        }
        at = (at & ~((1UL << level) - 1UL)) + (1UL << level);
    }
    if (freed) { rv_flush(); r->pages -= freed; }
}
static void rv_release(struct RvRegion* r) {
    rv_discard(r, r->low, r->high);
    for (unsigned long at = r->base; at < r->base + r->span; at += RV_GIGA) {
        volatile rv_u64* top = rv_walk(at, 30U, 0);
        if (!top || !(*top & 1ULL)) continue;
        rv_u64 old = *top;
        volatile rv_u64* directory = (volatile rv_u64*)(unsigned long)(old & RV_ADDRESS);
        *top = 0; views_forget(at); rv_flush();
        for (unsigned i = 0; i < 512U; i++) if (directory[i] & 1ULL) rv_give(&rv_tables, directory[i]);
        rv_give(&rv_tables, old);
    }
    r->span = 0;
}
static int rv_start(void) {
    if (rv_data.chunks) return 0;                    /* both lists */
    struct RvChunk* c = kernel_api_table_alloc(2U * RV_CHUNKS * sizeof(*c));
    if (!c) return -1;
    kernel_api_mem_disown(c);
    for (unsigned i = 0; i < 2U * RV_CHUNKS; i++) { c[i].raw = 0; c[i].left = 0; }
    rv_data.chunks = c; rv_tables.chunks = c + RV_CHUNKS;
    return 0;
}
void* paging_reserve(int pid, usize size, usize align) {
    if (!size || size > RV_LAST - RV_FIRST || (align & (align - 1UL)) || align > RV_LAST - RV_FIRST) return 0;
    if (rv_start()) return 0;
    if (align < RV_GIGA) align = RV_GIGA;            /* so that page directories have one owner */
    unsigned long span = (size + RV_GIGA - 1UL) & ~(RV_GIGA - 1UL), at = (RV_FIRST + align - 1UL) & ~(align - 1UL);
    usize flags = rv_lock();
    struct RvRegion* r = 0;
    for (unsigned i = 0; i < RV_REGIONS; i++) if (!rv_regions[i].span) { r = &rv_regions[i]; break; }
    for (unsigned i = 0; r && i < RV_REGIONS;) {
        const struct RvRegion* o = &rv_regions[i++];
        if (!o->span || at >= o->base + o->span || at + span <= o->base) continue;
        at = (o->base + o->span + align - 1UL) & ~(align - 1UL); i = 0;
    }
    if (r && at + span <= RV_LAST) {
        r->base = at; r->span = span; r->low = at; r->high = at + ((size + 4095UL) & ~4095UL); r->pages = 0; r->pid = pid;
    } else at = 0;
    rv_unlock(flags);
    return (void*)at;
}
int paging_reserve_change(int pid, void* address, usize size, int release) {
    unsigned long low = (unsigned long)address, high = low + size;
    if ((low & 4095UL) || high < low) return -1;
    high = (high + 4095UL) & ~4095UL;
    usize flags = rv_lock();
    struct RvRegion* r = rv_find(low);
    int result = -1;
    if (r && r->pid == pid) {
        result = 0;
        if (high > r->high) high = r->high;
        if (release && low == r->low && high == r->high) rv_release(r);
        else {
            rv_discard(r, low, high);
            if (release && low == r->low) r->low = high;
            else if (release && high == r->high) r->high = low;
        }
    }
    rv_unlock(flags);
    return result;
}
/* Pages from address on, in a reservation, show the RAM at memory (from the heap: it
   lies at its own address). Freed before they are released, it is kept until then. */
int paging_reserve_alias(int pid, void* address, void* memory, usize size) {
    unsigned long at = (unsigned long)address, from = (unsigned long)memory, end = at + size;
    if (!size || end < at || ((at | from | size) & 4095UL) || from + size > RV_FIRST || from + size < from || !paging_user_writable(from, size)) return -1;
    usize flags = rv_lock();
    struct RvRegion* r = rv_find(at);
    int result = -1;
    if (r && r->pid == pid && end <= r->high) {
        rv_discard(r, at, end); result = 0;
        for (; at < end; at += 4096UL, from += 4096UL) {
            volatile rv_u64* entry = rv_walk(at, 12U, 1);
            if (!entry) { result = -1; break; }
            *entry = from | 7ULL | RV_ALIAS; r->pages++; kernel_api_page_aliased(from, 1);
        }
        if (result) rv_discard(r, (unsigned long)address, at);
    }
    rv_unlock(flags);
    return result;
}
/* 1: the pages from address on have memory, 0: not yet; *run: for how many bytes that holds. */
int paging_reserve_present(int pid, const void* address, usize size, usize* run) {
    unsigned long from = (unsigned long)address & ~4095UL, at = from, end = (unsigned long)address + size;
    usize flags = rv_lock();
    struct RvRegion* r = rv_find(from);
    int result = -1;
    if (size && end > from && r && r->pid == pid) {
        if (end > r->high) end = r->high;
        while (at < end) {
            unsigned level = 39U;
            volatile rv_u64* entry = 0;
            for (;; level -= 9U) { entry = rv_walk(at, level, 0); if (!entry || !(*entry & 1ULL)) { entry = 0; break; } if (level == 12U) break; }
            if (result < 0) result = entry != 0;
            else if (result != (entry != 0)) break;
            at = (at & ~((1UL << level) - 1UL)) + (1UL << level);
        }
        if (at > end) at = end;
        *run = at - (unsigned long)address;
    }
    rv_unlock(flags);
    return result;
}
void paging_reserve_release_owner(int pid) {
    usize flags = rv_lock();
    for (unsigned i = 0; i < RV_REGIONS; i++) if (rv_regions[i].span && rv_regions[i].pid == pid) rv_release(&rv_regions[i]);
    rv_unlock(flags);
}
usize paging_reserve_used(int pid) {
    usize pages = 0;
    for (unsigned i = 0; i < RV_REGIONS; i++) if (rv_regions[i].span && rv_regions[i].pid == pid) pages += rv_regions[i].pages;
    return pages * 4096UL;
}
/* For paging_user_writable(): all pages of reservations can be written. */
static int rv_user_page(unsigned long address) {
    usize flags = rv_lock(); int there = paging_reserve_fault(address); rv_unlock(flags); return there;
}
#endif
