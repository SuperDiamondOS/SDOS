#ifndef SDOS_HEAP_CORE_H
#define SDOS_HEAP_CORE_H
/* Kernel heap allocator, one instance per struct Heap (kernel_api.c keeps a
   kernel heap that CPL 3 cannot touch and a user heap for app memory).

   Blocks stay in one address-ordered list (next/prev) because diagnostics,
   ownership accounting and MEMTEST walk it. Free blocks are additionally kept
   in segregated free lists (bin k holds sizes [16<<k, 32<<k)), linked through
   their own payload, so allocation no longer scans every live block and free
   no longer searches for the pointer and re-coalesces the whole heap. Both
   used to be O(number of blocks): a page script holding hundreds of
   thousands of objects made every free cost milliseconds.

   The includer defines HEAP_BLOCK_MAGIC and HEAP_ALIGNMENT (16) before
   including this header. */

struct HeapBlock {
    u32 magic;
    int used;
    usize size;
    int owner_pid;
    int group;                         /* KernelApi.mem_give: who inherits it, 0: nobody */
    struct HeapBlock* next;
    struct HeapBlock* prev;
} __attribute__((aligned(16)));

struct HeapFreeLinks { struct HeapBlock* next; struct HeapBlock* prev; };
#ifndef HEAP_COPY
#define HEAP_COPY(d, s, n) do { u8* hd_ = (u8*)(d); const u8* hs_ = (const u8*)(s); \
    for (usize hi_ = 0; hi_ < (n); hi_++) hd_[hi_] = hs_[hi_]; } while (0)
#endif

#define HEAP_BINS 40U
struct Heap {
    usize base, size;                  /* size 0: empty heap */
    struct HeapBlock* first;
    struct HeapBlock* bins[HEAP_BINS];
    u32 bin_map[2];
};

static usize heap_align(usize size) {
    if (size > ~(usize)0 - (HEAP_ALIGNMENT - 1U)) {
        return 0U;
    }
    return (size + HEAP_ALIGNMENT - 1U) & ~(usize)(HEAP_ALIGNMENT - 1U);
}
static unsigned heap_bin(usize size) {
    unsigned bin = 0;
    usize s = size >> 4;
    while (s > 1U && bin < HEAP_BINS - 1U) { s >>= 1; bin++; }
    return bin;
}
static struct HeapFreeLinks* heap_links(struct HeapBlock* b) {
    return (struct HeapFreeLinks*)(void*)(b + 1);
}
static void heap_bin_insert(struct Heap* h, struct HeapBlock* b) {
    unsigned bin = heap_bin(b->size);
    struct HeapFreeLinks* l = heap_links(b);
    l->prev = 0; l->next = h->bins[bin];
    if (h->bins[bin]) heap_links(h->bins[bin])->prev = b;
    h->bins[bin] = b;
    h->bin_map[bin >> 5] |= 1U << (bin & 31U);
}
static void heap_bin_remove(struct Heap* h, struct HeapBlock* b) {
    unsigned bin = heap_bin(b->size);
    struct HeapFreeLinks* l = heap_links(b);
    if (l->prev) heap_links(l->prev)->next = l->next;
    else h->bins[bin] = l->next;
    if (l->next) heap_links(l->next)->prev = l->prev;
    if (!h->bins[bin]) h->bin_map[bin >> 5] &= ~(1U << (bin & 31U));
}

static void heap_initialize(struct Heap* h) {
    if (h->first || h->size <= sizeof(struct HeapBlock) + HEAP_ALIGNMENT) {
        return;
    }
    h->first = (struct HeapBlock*)h->base;
    h->first->magic = HEAP_BLOCK_MAGIC;
    h->first->size = h->size - sizeof(struct HeapBlock);
    h->first->used = 0;
    h->first->owner_pid = -1;
    h->first->next = 0;
    h->first->prev = 0;
    for (unsigned i = 0; i < HEAP_BINS; i++) h->bins[i] = 0;
    h->bin_map[0] = h->bin_map[1] = 0;
    heap_bin_insert(h, h->first);
}

/* Merges b->next (free, already out of its bin) into b. */
static void heap_absorb_next(struct HeapBlock* b) {
    struct HeapBlock* n = b->next;
    b->size += sizeof(struct HeapBlock) + n->size;
    b->next = n->next;
    if (n->next) n->next->prev = b;
    n->magic = 0;
}
/* Returns the free block now containing b (b, or its merged predecessor). */
static struct HeapBlock* heap_release_block(struct Heap* h, struct HeapBlock* b) {
    b->used = 0;
    b->owner_pid = -1;
    if (b->next && !b->next->used && b->next->magic == HEAP_BLOCK_MAGIC) {
        heap_bin_remove(h, b->next);
        heap_absorb_next(b);
    }
    if (b->prev && !b->prev->used && b->prev->magic == HEAP_BLOCK_MAGIC) {
        struct HeapBlock* p = b->prev;
        heap_bin_remove(h, p);
        heap_absorb_next(p);
        b = p;
    }
    heap_bin_insert(h, b);
    return b;
}
/* Shrinks a used block to wanted bytes; the tail becomes a free block. */
static void heap_split_block(struct Heap* h, struct HeapBlock* block, usize wanted) {
    struct HeapBlock* remainder;
    usize remaining;
    if (!block || block->size < wanted) {
        return;
    }
    remaining = block->size - wanted;
    if (remaining <= sizeof(struct HeapBlock) + HEAP_ALIGNMENT) {
        return;
    }
    remainder = (struct HeapBlock*)((u8*)(block + 1) + wanted);
    remainder->magic = HEAP_BLOCK_MAGIC;
    remainder->size = remaining - sizeof(struct HeapBlock);
    remainder->used = 1;
    remainder->owner_pid = -1;
    remainder->next = block->next;
    remainder->prev = block;
    if (block->next) block->next->prev = remainder;
    block->next = remainder;
    block->size = wanted;
    (void)heap_release_block(h, remainder);
}

static int heap_contains(const struct Heap* h, const void* pointer) {
    usize address = (usize)pointer;
    return h->size && address >= h->base && address < h->base + h->size;
}

/* O(1) pointer validation: a real block header sits right before it and is
   linked consistently with its neighbours (rejects interior pointers). */
static struct HeapBlock* heap_find_pointer(struct Heap* h, void* pointer) {
    usize address = (usize)pointer;
    if (!pointer || (address & (HEAP_ALIGNMENT - 1U))) {
        return 0;
    }
    heap_initialize(h);
    if (!h->first || address < h->base + sizeof(struct HeapBlock) ||
        address >= h->base + h->size) {
        return 0;
    }
    struct HeapBlock* block = (struct HeapBlock*)pointer - 1;
    if (block->magic != HEAP_BLOCK_MAGIC) return 0;
    if (block->prev ? block->prev->next != block : block != h->first) return 0;
    if (block->next && block->next->prev != block) return 0;
    return block;
}

static struct HeapBlock* heap_take(struct Heap* h, usize wanted) {
    unsigned bin = heap_bin(wanted);
    /* Bounded first fit in the exact bin, then any block of a larger bin
       (all of which fit), then the rest of the exact bin. */
    unsigned scanned = 0;
    struct HeapBlock* b = h->bins[bin];
    for (; b && scanned < 48U; b = heap_links(b)->next, scanned++) {
        if (b->magic != HEAP_BLOCK_MAGIC) return 0;
        if (b->size >= wanted) return b;
    }
    for (unsigned k = bin + 1U; k < HEAP_BINS; k++) {
        if (!(h->bin_map[k >> 5] & (1U << (k & 31U)))) {
            if (!(k & 31U) && !h->bin_map[k >> 5]) k += 31U;
            continue;
        }
        if (h->bins[k]->magic != HEAP_BLOCK_MAGIC) return 0;
        return h->bins[k];
    }
    for (; b; b = heap_links(b)->next) {
        if (b->magic != HEAP_BLOCK_MAGIC) return 0;
        if (b->size >= wanted) return b;
    }
    return 0;
}

static void* heap_alloc_core(struct Heap* h, usize size) {
    usize wanted = heap_align(size);
    if (wanted == 0U) {
        return 0;
    }
    heap_initialize(h);
    if (!h->first) return 0;
    struct HeapBlock* block = heap_take(h, wanted);
    if (!block) return 0;
    heap_bin_remove(h, block);
    block->used = 1;
    block->owner_pid = -1;
    block->group = 0;
    heap_split_block(h, block, wanted);
    return block + 1;
}

static void heap_free_core(struct Heap* h, void* pointer) {
    struct HeapBlock* block = heap_find_pointer(h, pointer);
    if (!block || !block->used) {
        return;
    }
    (void)heap_release_block(h, block);
}

static void* heap_realloc_core(struct Heap* h, void* pointer, usize size) {
    if (!pointer) {
        return heap_alloc_core(h, size);
    }
    if (size == 0U) {
        heap_free_core(h, pointer);
        return 0;
    }
    struct HeapBlock* block = heap_find_pointer(h, pointer);
    usize wanted = heap_align(size);
    if (!block || !block->used || wanted == 0U) {
        return 0;
    }
    if (block->size >= wanted) {
        heap_split_block(h, block, wanted);
        return pointer;
    }
    struct HeapBlock* next = block->next;
    if (next && !next->used && next->magic == HEAP_BLOCK_MAGIC &&
        block->size + sizeof(struct HeapBlock) + next->size >= wanted) {
        heap_bin_remove(h, next);
        heap_absorb_next(block);
        heap_split_block(h, block, wanted);
        return pointer;
    }
    void* replacement = heap_alloc_core(h, size);
    if (!replacement) {
        return 0;
    }
    ((struct HeapBlock*)replacement - 1)->owner_pid = block->owner_pid;
    ((struct HeapBlock*)replacement - 1)->group = block->group;
    usize copy_size = block->size < size ? block->size : size;
    HEAP_COPY(replacement, pointer, copy_size);
    heap_free_core(h, pointer);
    return replacement;
}

/* Frees every block owned by pid (process exit). */
static void heap_release_owner_core(struct Heap* h, int pid) {
    struct HeapBlock* b = h->first;
    while (b) {
        if (b->magic != HEAP_BLOCK_MAGIC) return;
        if (b->used && b->owner_pid == pid) b = heap_release_block(h, b);
        b = b->next;
    }
}
#endif
