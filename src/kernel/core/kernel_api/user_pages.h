#ifndef SDOS_USER_PAGES_H
#define SDOS_USER_PAGES_H
/* Memory of programs, in whole pages: a page never holds data of two programs, so
   page tables can keep programs apart.

   What the kernel knows about the pages (struct UserPage) lies at the start of the
   region, in pages that programs must not reach; up_reserved() says how many bytes.
   Nothing in the pages of programs is ever read or trusted here.

   Up to UP_SMALL bytes: several pieces of one size in a page (kind UP_SMALL_PAGE).
   More: a run of pages. Free runs are in lists by size and merge with their
   neighbours. Callers keep interrupts or task switches away, as for the heap. */
#include "types.h"

#define UP_PAGE 4096U
#define UP_SMALL 2048U
#define UP_NONE 0xffffffffU
#define UP_BINS 32U
#define UP_CLASSES 13U
#define UP_HASH 64U

/* Called when pages are freed or get another owner. */
#ifndef UP_CHANGED
#define UP_CHANGED(r, at, pages) ((void)0)
#endif

/* Is any of these pages still in use, although it is freed now? Then it is nobody's from now
   on, but not free yet: up_kept() looks again. */
#ifndef UP_IN_USE
#define UP_IN_USE(r, at, pages) 0
#endif
#define UP_KEPT (-1)         /* group of such a run; its owner is 0 */

enum { UP_FREE, UP_FREE_BODY, UP_RUN, UP_RUN_BODY, UP_SMALL_PAGE };

struct UserPage {
    u32 run;                 /* first and last page of a free run, first page of a used one: its pages */
    u32 next, prev;          /* in a list of free runs, or of small pages with room */
    int owner, group;        /* pid; group: see KernelApi.mem_give */
    u16 kind;
    u8 size_class, left;     /* small page: free pieces */
    unsigned long long free[2];
    u32 aliases, reserved;   /* other addresses that show this page (KernelApi.mem_alias) */
};
struct UserPages {
    usize base;              /* of the first page for programs */
    u32 count;               /* 0: no such region */
    u32 free_pages;
    u32 kept;                /* runs that wait in up_kept() */
    struct UserPage* page;
    u32 bins[UP_BINS], bin_map;
    u32 room[UP_CLASSES][UP_HASH];
};

static const u16 up_sizes[UP_CLASSES] = {32, 48, 64, 96, 128, 192, 256, 384, 512, 768, 1024, 1360, 2048};

static unsigned up_bin(u32 pages) { return 31U - (unsigned)__builtin_clz(pages); }
static unsigned up_class(usize size) {
    unsigned c = 0;
    while (up_sizes[c] < size) c++;
    return c;
}
/* The lowest bit that is set. In halves: i686 has no libgcc for __builtin_ctzll. */
static unsigned up_lowest(unsigned long long bits) {
    return (u32)bits ? (unsigned)__builtin_ctz((u32)bits) : 32U + (unsigned)__builtin_ctz((u32)(bits >> 32));
}
static u32 up_pieces(unsigned size_class) { return UP_PAGE / up_sizes[size_class]; }

static void up_link(struct UserPages* r, u32* head, u32 at) {
    r->page[at].prev = UP_NONE; r->page[at].next = *head;
    if (*head != UP_NONE) r->page[*head].prev = at;
    *head = at;
}
static void up_unlink(struct UserPages* r, u32* head, u32 at) {
    struct UserPage* p = &r->page[at];
    if (p->prev != UP_NONE) r->page[p->prev].next = p->next; else *head = p->next;
    if (p->next != UP_NONE) r->page[p->next].prev = p->prev;
}
static void up_free_add(struct UserPages* r, u32 at, u32 pages) {
    unsigned bin = up_bin(pages);
    r->page[at].kind = UP_FREE; r->page[at].run = pages;
    r->page[at].owner = -1; r->page[at].group = 0;
    if (pages > 1U) { r->page[at + pages - 1U].kind = UP_FREE_BODY; r->page[at + pages - 1U].run = pages; }
    up_link(r, &r->bins[bin], at); r->bin_map |= 1U << bin;
}
static void up_free_remove(struct UserPages* r, u32 at) {
    unsigned bin = up_bin(r->page[at].run);
    up_unlink(r, &r->bins[bin], at);
    if (r->bins[bin] == UP_NONE) r->bin_map &= ~(1U << bin);
}

/* Bytes at the start of a region for the table, a multiple of align (a power of 2). */
static usize up_reserved(usize size, usize align) {
    return (size / UP_PAGE * sizeof(struct UserPage) + align - 1U) & ~(align - 1U);
}
/* base and size: multiples of a page. 0, or -1 if the region is too small. */
static int up_start(struct UserPages* r, usize base, usize size, usize align) {
    usize table = up_reserved(size, align);
    r->count = 0;
    if (((base | size) & (UP_PAGE - 1U)) || align < UP_PAGE || table >= size || size / UP_PAGE >= 0x7fffffffU) return -1;
    r->page = (struct UserPage*)base; r->base = base + table;
    r->count = r->free_pages = (u32)((size - table) / UP_PAGE); r->kept = 0;
    for (u32 i = 0; i < r->count; i++) { r->page[i].kind = UP_FREE_BODY; r->page[i].run = 0; r->page[i].owner = -1; r->page[i].group = 0; r->page[i].aliases = 0; }
    for (unsigned i = 0; i < UP_BINS; i++) r->bins[i] = UP_NONE;
    for (unsigned c = 0; c < UP_CLASSES; c++) for (unsigned i = 0; i < UP_HASH; i++) r->room[c][i] = UP_NONE;
    r->bin_map = 0;
    up_free_add(r, 0, r->count);
    return 0;
}
static int up_contains(const struct UserPages* r, const void* p) {
    return r->count && (usize)p >= r->base && ((usize)p - r->base) / UP_PAGE < r->count;
}
static void* up_address(const struct UserPages* r, u32 at) { return (void*)(r->base + (usize)at * UP_PAGE); }

static u32 up_take_run(struct UserPages* r, u32 pages, int owner) {
    unsigned bin = up_bin(pages);
    u32 at = r->bins[bin], looked = 0;
    /* Some of its own list, then any of a longer one (all fit), then the rest of its own. */
    for (; at != UP_NONE && looked < 32U && r->page[at].run < pages; looked++) at = r->page[at].next;
    if (at == UP_NONE || r->page[at].run < pages) {
        u32 larger = bin >= 31U ? 0U : r->bin_map & ~((2U << bin) - 1U);
        if (larger) at = r->bins[__builtin_ctz(larger)];
        else while (at != UP_NONE && r->page[at].run < pages) at = r->page[at].next;
        if (at == UP_NONE) return UP_NONE;
    }
    u32 all = r->page[at].run;
    up_free_remove(r, at);
    if (all > pages) up_free_add(r, at + pages, all - pages);
    for (u32 i = 0; i < pages; i++) { r->page[at + i].kind = UP_RUN_BODY; r->page[at + i].run = i; r->page[at + i].owner = owner; r->page[at + i].group = 0; }
    r->page[at].kind = UP_RUN; r->page[at].run = pages;
    r->free_pages -= pages;
    return at;
}
static void up_give_run(struct UserPages* r, u32 at, u32 pages) {
    UP_CHANGED(r, at, pages);
    int keep = UP_IN_USE(r, at, pages);
    for (u32 i = 0; i < pages && !keep; i++) keep = r->page[at + i].aliases != 0;
    if (keep) {
        for (u32 i = 0; i < pages; i++) { r->page[at + i].kind = UP_RUN_BODY; r->page[at + i].run = i; r->page[at + i].owner = 0; r->page[at + i].group = UP_KEPT; }
        r->page[at].kind = UP_RUN; r->page[at].run = pages; r->kept++;
        return;
    }
    r->free_pages += pages;
    for (u32 i = 0; i < pages; i++) { r->page[at + i].kind = UP_FREE_BODY; r->page[at + i].run = 0; r->page[at + i].owner = -1; r->page[at + i].group = 0; }
    if (at + pages < r->count && r->page[at + pages].kind == UP_FREE) {
        u32 next = at + pages; up_free_remove(r, next); pages += r->page[next].run; r->page[next].kind = UP_FREE_BODY;
    }
    if (at && (r->page[at - 1U].kind == UP_FREE || r->page[at - 1U].kind == UP_FREE_BODY)) {
        u32 before = at - r->page[at - 1U].run; up_free_remove(r, before); pages += at - before; at = before;
    }
    up_free_add(r, at, pages);
}

static u32* up_room(struct UserPages* r, unsigned size_class, int owner) { return &r->room[size_class][(u32)owner % UP_HASH]; }

static void* up_alloc(struct UserPages* r, usize size, int owner) {
    if (!size || !r->count || size > (usize)r->count * UP_PAGE) return 0;
    if (size > UP_SMALL) {
        u32 at = up_take_run(r, (u32)((size + UP_PAGE - 1U) / UP_PAGE), owner);
        return at == UP_NONE ? 0 : up_address(r, at);
    }
    unsigned c = up_class(size);
    u32* head = up_room(r, c, owner);
    u32 at = *head;
    while (at != UP_NONE && r->page[at].owner != owner) at = r->page[at].next;
    if (at == UP_NONE) {
        if ((at = up_take_run(r, 1U, owner)) == UP_NONE) return 0;
        struct UserPage* p = &r->page[at];
        u32 pieces = up_pieces(c);
        p->kind = UP_SMALL_PAGE; p->size_class = (u8)c; p->left = (u8)pieces;
        p->free[0] = pieces >= 64U ? ~0ULL : (1ULL << pieces) - 1ULL;
        p->free[1] = pieces <= 64U ? 0ULL : pieces == 128U ? ~0ULL : (1ULL << (pieces - 64U)) - 1ULL;
        up_link(r, head, at);
    }
    struct UserPage* p = &r->page[at];
    unsigned word = p->free[0] ? 0U : 1U, bit = up_lowest(p->free[word]);
    p->free[word] &= p->free[word] - 1ULL;
    if (!--p->left) up_unlink(r, head, at);
    return (u8*)up_address(r, at) + (usize)(word * 64U + bit) * up_sizes[c];
}

/* The page of a block that is in use, or UP_NONE: pointers come from programs. */
static u32 up_find(const struct UserPages* r, const void* pointer, unsigned* piece) {
    if (!up_contains(r, pointer)) return UP_NONE;
    usize offset = (usize)pointer - r->base;
    u32 at = (u32)(offset / UP_PAGE), inside = (u32)(offset % UP_PAGE);
    const struct UserPage* p = &r->page[at];
    *piece = 0;
    if (p->kind == UP_RUN) return inside ? UP_NONE : at;
    if (p->kind != UP_SMALL_PAGE || inside % up_sizes[p->size_class]) return UP_NONE;
    unsigned n = inside / up_sizes[p->size_class];
    if (n >= up_pieces(p->size_class) || (p->free[n / 64U] >> (n % 64U) & 1ULL)) return UP_NONE;
    *piece = n;
    return at;
}
/* Bytes that fit into the block, 0 if it is none. */
static usize up_size(const struct UserPages* r, const void* pointer) {
    unsigned piece; u32 at = up_find(r, pointer, &piece);
    if (at == UP_NONE) return 0;
    return r->page[at].kind == UP_RUN ? (usize)r->page[at].run * UP_PAGE : up_sizes[r->page[at].size_class];
}
static int up_free(struct UserPages* r, const void* pointer) {
    unsigned piece; u32 at = up_find(r, pointer, &piece);
    if (at == UP_NONE) return -1;
    struct UserPage* p = &r->page[at];
    if (p->kind == UP_RUN) { up_give_run(r, at, p->run); return 0; }
    u32* head = up_room(r, p->size_class, p->owner);
    if (!p->left) up_link(r, head, at);
    p->free[piece / 64U] |= 1ULL << (piece % 64U);
    if (++p->left == up_pieces(p->size_class)) { up_unlink(r, head, at); up_give_run(r, at, 1U); }
    return 0;
}
/* Changes the size where the block is. 0, or -1: it has to move. */
static int up_resize(struct UserPages* r, const void* pointer, usize size) {
    unsigned piece; u32 at = up_find(r, pointer, &piece);
    if (at == UP_NONE || !size || size > (usize)r->count * UP_PAGE) return -1;
    struct UserPage* p = &r->page[at];
    if (p->kind == UP_SMALL_PAGE) return size <= up_sizes[p->size_class] ? 0 : -1;
    u32 pages = (u32)((size + UP_PAGE - 1U) / UP_PAGE), old = p->run;
    if (pages < old) { p->run = pages; up_give_run(r, at + pages, old - pages); return 0; }
    if (pages == old) return 0;
    u32 next = at + old, more = pages - old;
    if (next >= r->count || r->page[next].kind != UP_FREE || r->page[next].run < more) return -1;
    u32 all = r->page[next].run;
    up_free_remove(r, next);
    if (all > more) up_free_add(r, next + more, all - more);
    for (u32 i = old; i < pages; i++) { r->page[at + i].kind = UP_RUN_BODY; r->page[at + i].run = i; r->page[at + i].owner = p->owner; r->page[at + i].group = p->group; }
    p->run = pages; r->free_pages -= more;
    return 0;
}
/* For walks: at is the first page of something; how many pages, how many blocks in use. */
static u32 up_length(const struct UserPages* r, u32 at) { return r->page[at].kind == UP_SMALL_PAGE ? 1U : r->page[at].run; }
static u32 up_blocks(const struct UserPages* r, u32 at) {
    const struct UserPage* p = &r->page[at];
    return p->kind == UP_SMALL_PAGE ? up_pieces(p->size_class) - p->left : p->kind == UP_RUN;
}
static void up_page_owner(struct UserPages* r, u32 at, int owner, int group) {
    struct UserPage* p = &r->page[at];
    int listed = p->kind == UP_SMALL_PAGE && p->left;
    u32 pages = up_length(r, at);
    if (listed) up_unlink(r, up_room(r, p->size_class, p->owner), at);
    for (u32 i = 0; i < pages; i++) { r->page[at + i].owner = owner; r->page[at + i].group = group; }
    UP_CHANGED(r, at, pages);
    if (listed) up_link(r, up_room(r, p->size_class, owner), at);
}
/* Another owner. A small block takes its page along, with all that is in it. */
static int up_set_owner(struct UserPages* r, const void* pointer, int owner, int group) {
    unsigned piece; u32 at = up_find(r, pointer, &piece);
    if (at == UP_NONE) return -1;
    up_page_owner(r, at, owner, group);
    return 0;
}
static int up_group(const struct UserPages* r, const void* pointer) {
    return up_contains(r, pointer) ? r->page[((usize)pointer - r->base) / UP_PAGE].group : 0;
}
/* The start of the run of pages around address, 0 if there is none in use. */
static void* up_run_of(const struct UserPages* r, const void* address) {
    if (!up_contains(r, address)) return 0;
    u32 at = (u32)(((usize)address - r->base) / UP_PAGE);
    if (r->page[at].kind == UP_RUN_BODY) at -= r->page[at].run;
    return r->page[at].kind == UP_RUN ? up_address(r, at) : 0;
}
/* Whose page it is; -1: nobody's. */
static int up_owner(const struct UserPages* r, const void* pointer) {
    return up_contains(r, pointer) ? r->page[((usize)pointer - r->base) / UP_PAGE].owner : -1;
}
/* Frees the kept runs that nothing uses any more. */
static void up_kept(struct UserPages* r) {
    u32 left = r->kept;
    for (u32 at = 0; left && at < r->count;) {
        struct UserPage* p = &r->page[at];
        u32 pages = up_length(r, at), next = at + pages;
        if (p->kind == UP_RUN && !p->owner && p->group == UP_KEPT) {
            if (next < r->count && r->page[next].kind == UP_FREE) next += r->page[next].run;
            left--; r->kept--;
            up_give_run(r, at, pages);       /* counts it again if it is still in use */
        }
        at = next;
    }
}
/* All blocks of a program that has ended. */
static void up_release_owner(struct UserPages* r, int owner) {
    for (u32 at = 0; at < r->count;) {
        struct UserPage* p = &r->page[at];
        u32 pages = p->kind == UP_SMALL_PAGE ? 1U : p->run;
        if ((p->kind == UP_RUN || p->kind == UP_SMALL_PAGE) && p->owner == owner) {
            u32 next = at + pages;           /* a free run there becomes part of this one */
            if (next < r->count && r->page[next].kind == UP_FREE) next += r->page[next].run;
            if (p->kind == UP_SMALL_PAGE && p->left) up_unlink(r, up_room(r, p->size_class, owner), at);
            up_give_run(r, at, pages);
            at = next;
        } else at += pages;
    }
}
#endif
