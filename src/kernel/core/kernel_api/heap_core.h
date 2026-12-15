#ifndef SDOS_HEAP_CORE_H
#define SDOS_HEAP_CORE_H
/* Kernel heap allocator.

   Blocks stay in one address-ordered list (next/prev) because diagnostics,
   ownership accounting and MEMTEST walk it. Free blocks are additionally kept
   in segregated free lists (bin k holds sizes [16<<k, 32<<k)), linked through
   their own payload, so allocation no longer scans every live block and free
   no longer searches for the pointer and re-coalesces the whole heap. Both
   used to be O(number of blocks): a page script holding hundreds of
   thousands of objects made every free cost milliseconds.

   The includer defines HEAP_BLOCK_MAGIC, HEAP_ALIGNMENT (16), and provides
   g_heap_base/g_heap_size (u32) before including this header. */

struct HeapBlock {
    u32 magic;
    int used;
    usize size;
    int owner_pid;
    struct HeapBlock* next;
    struct HeapBlock* prev;
} __attribute__((aligned(16)));

struct HeapFreeLinks { struct HeapBlock* next; struct HeapBlock* prev; };
#ifndef HEAP_COPY
#define HEAP_COPY(d, s, n) do { u8* hd_ = (u8*)(d); const u8* hs_ = (const u8*)(s); \
    for (usize hi_ = 0; hi_ < (n); hi_++) hd_[hi_] = hs_[hi_]; } while (0)
#endif

#define HEAP_BINS 40U
static struct HeapBlock* g_heap_first = 0;
static struct HeapBlock* g_heap_bins[HEAP_BINS];
static u32 g_heap_bin_map[2];

static usize heap_align(usize size) {
    if (size > 0xFFFFFFFFU - (HEAP_ALIGNMENT - 1U)) {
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
static void heap_bin_insert(struct HeapBlock* b) {
    unsigned bin = heap_bin(b->size);
    struct HeapFreeLinks* l = heap_links(b);
    l->prev = 0; l->next = g_heap_bins[bin];
    if (g_heap_bins[bin]) heap_links(g_heap_bins[bin])->prev = b;
    g_heap_bins[bin] = b;
    g_heap_bin_map[bin >> 5] |= 1U << (bin & 31U);
}
static void heap_bin_remove(struct HeapBlock* b) {
    unsigned bin = heap_bin(b->size);
    struct HeapFreeLinks* l = heap_links(b);
    if (l->prev) heap_links(l->prev)->next = l->next;
    else g_heap_bins[bin] = l->next;
    if (l->next) heap_links(l->next)->prev = l->prev;
    if (!g_heap_bins[bin]) g_heap_bin_map[bin >> 5] &= ~(1U << (bin & 31U));
}

static void heap_initialize(void) {
    if (g_heap_first) {
        return;
    }
    g_heap_first = (struct HeapBlock*)(usize)g_heap_base;
    g_heap_first->magic = HEAP_BLOCK_MAGIC;
    g_heap_first->size = g_heap_size - sizeof(struct HeapBlock);
    g_heap_first->used = 0;
    g_heap_first->owner_pid = -1;
    g_heap_first->next = 0;
    g_heap_first->prev = 0;
    for (unsigned i = 0; i < HEAP_BINS; i++) g_heap_bins[i] = 0;
    g_heap_bin_map[0] = g_heap_bin_map[1] = 0;
    heap_bin_insert(g_heap_first);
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
static struct HeapBlock* heap_release_block(struct HeapBlock* b) {
    b->used = 0;
    b->owner_pid = -1;
    if (b->next && !b->next->used && b->next->magic == HEAP_BLOCK_MAGIC) {
        heap_bin_remove(b->next);
        heap_absorb_next(b);
    }
    if (b->prev && !b->prev->used && b->prev->magic == HEAP_BLOCK_MAGIC) {
        struct HeapBlock* p = b->prev;
        heap_bin_remove(p);
        heap_absorb_next(p);
        b = p;
    }
    heap_bin_insert(b);
    return b;
}
/* Shrinks a used block to wanted bytes; the tail becomes a free block. */
static void heap_split_block(struct HeapBlock* block, usize wanted) {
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
    (void)heap_release_block(remainder);
}

/* O(1) pointer validation: a real block header sits right before it and is
   linked consistently with its neighbours (rejects interior pointers). */
static struct HeapBlock* heap_find_pointer(void* pointer) {
    usize address = (usize)pointer;
    if (!pointer || (address & (HEAP_ALIGNMENT - 1U))) {
        return 0;
    }
    heap_initialize();
    if (address < (usize)g_heap_base + sizeof(struct HeapBlock) ||
        address >= (usize)g_heap_base + g_heap_size) {
        return 0;
    }
    struct HeapBlock* block = (struct HeapBlock*)pointer - 1;
    if (block->magic != HEAP_BLOCK_MAGIC) return 0;
    if (block->prev ? block->prev->next != block : block != g_heap_first) return 0;
    if (block->next && block->next->prev != block) return 0;
    return block;
}

static struct HeapBlock* heap_take(usize wanted) {
    unsigned bin = heap_bin(wanted);
    /* Bounded first fit in the exact bin, then any block of a larger bin
       (all of which fit), then the rest of the exact bin. */
    unsigned scanned = 0;
    struct HeapBlock* b = g_heap_bins[bin];
    for (; b && scanned < 48U; b = heap_links(b)->next, scanned++) {
        if (b->magic != HEAP_BLOCK_MAGIC) return 0;
        if (b->size >= wanted) return b;
    }
    for (unsigned k = bin + 1U; k < HEAP_BINS; k++) {
        if (!(g_heap_bin_map[k >> 5] & (1U << (k & 31U)))) {
            if (!(k & 31U) && !g_heap_bin_map[k >> 5]) k += 31U;
            continue;
        }
        if (g_heap_bins[k]->magic != HEAP_BLOCK_MAGIC) return 0;
        return g_heap_bins[k];
    }
    for (; b; b = heap_links(b)->next) {
        if (b->magic != HEAP_BLOCK_MAGIC) return 0;
        if (b->size >= wanted) return b;
    }
    return 0;
}

static void* heap_alloc_core(usize size) {
    usize wanted = heap_align(size);
    if (wanted == 0U) {
        return 0;
    }
    heap_initialize();
    struct HeapBlock* block = heap_take(wanted);
    if (!block) return 0;
    heap_bin_remove(block);
    block->used = 1;
    block->owner_pid = -1;
    heap_split_block(block, wanted);
    return block + 1;
}

static void heap_free_core(void* pointer) {
    struct HeapBlock* block = heap_find_pointer(pointer);
    if (!block || !block->used) {
        return;
    }
    (void)heap_release_block(block);
}

static void* heap_realloc_core(void* pointer, usize size) {
    if (!pointer) {
        return heap_alloc_core(size);
    }
    if (size == 0U) {
        heap_free_core(pointer);
        return 0;
    }
    struct HeapBlock* block = heap_find_pointer(pointer);
    usize wanted = heap_align(size);
    if (!block || !block->used || wanted == 0U) {
        return 0;
    }
    if (block->size >= wanted) {
        heap_split_block(block, wanted);
        return pointer;
    }
    struct HeapBlock* next = block->next;
    if (next && !next->used && next->magic == HEAP_BLOCK_MAGIC &&
        block->size + sizeof(struct HeapBlock) + next->size >= wanted) {
        heap_bin_remove(next);
        heap_absorb_next(block);
        heap_split_block(block, wanted);
        return pointer;
    }
    void* replacement = heap_alloc_core(size);
    if (!replacement) {
        return 0;
    }
    ((struct HeapBlock*)replacement - 1)->owner_pid = block->owner_pid;
    usize copy_size = block->size < size ? block->size : size;
    HEAP_COPY(replacement, pointer, copy_size);
    heap_free_core(pointer);
    return replacement;
}

/* Frees every block owned by pid (process exit). */
static void heap_release_owner_core(int pid) {
    struct HeapBlock* b = g_heap_first;
    while (b) {
        if (b->magic != HEAP_BLOCK_MAGIC) return;
        if (b->used && b->owner_pid == pid) b = heap_release_block(b);
        b = b->next;
    }
}
#endif
