/* Kernel heap allocator (src/kernel/core/kernel_api/heap_core.h): randomized
   stress test with full invariant checks, plus a benchmark against the old
   linear first-fit/full-coalesce allocator it replaced. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include "types.h"
#define HEAP_BLOCK_MAGIC 0x53444850U
#define HEAP_ALIGNMENT 16U
#include "heap_core.h"
/* The allocator serves several heaps; this test uses one. */
static struct Heap H;
#define g_heap_base H.base
#define g_heap_size H.size
#define g_heap_first H.first
#define g_heap_bins H.bins
#define g_heap_bin_map H.bin_map
#define heap_initialize() heap_initialize(&H)
#define heap_alloc_core(n) heap_alloc_core(&H, n)
#define heap_free_core(p) heap_free_core(&H, p)
#define heap_realloc_core(p, n) heap_realloc_core(&H, p, n)
#define heap_find_pointer(p) heap_find_pointer(&H, p)
#define heap_release_owner_core(pid) heap_release_owner_core(&H, pid)

/* ---- old allocator (verbatim algorithm before the rewrite) ---- */
struct OldBlock { u32 magic; usize size; int used; int owner_pid; struct OldBlock* next; } __attribute__((aligned(16)));
static struct OldBlock* old_first;
static void old_init(void* base, usize size) {
    old_first = base; old_first->magic = HEAP_BLOCK_MAGIC; old_first->size = size - sizeof(struct OldBlock);
    old_first->used = 0; old_first->owner_pid = -1; old_first->next = 0;
}
static void old_split(struct OldBlock* b, usize wanted) {
    usize remaining = b->size - wanted;
    if (remaining <= sizeof(struct OldBlock) + HEAP_ALIGNMENT) return;
    struct OldBlock* r = (struct OldBlock*)((u8*)(b + 1) + wanted);
    r->magic = HEAP_BLOCK_MAGIC; r->size = remaining - sizeof(struct OldBlock); r->used = 0; r->owner_pid = -1;
    r->next = b->next; b->size = wanted; b->next = r;
}
static void* old_alloc(usize size) {
    usize wanted = heap_align(size);
    for (struct OldBlock* b = old_first; b; b = b->next)
        if (!b->used && b->size >= wanted) { old_split(b, wanted); b->used = 1; return b + 1; }
    return 0;
}
static void old_free(void* p) {
    struct OldBlock* b = old_first;
    for (; b; b = b->next) if ((void*)(b + 1) == p) break;
    if (!b || !b->used) return;
    b->used = 0;
    b = old_first;
    while (b && b->next) {
        struct OldBlock* n = b->next;
        if (!b->used && !n->used) { b->size += sizeof(struct OldBlock) + n->size; b->next = n->next; }
        else b = n;
    }
}

/* ---- invariants ---- */
static void check_heap(void) {
    usize total = 0, free_blocks = 0, binned = 0;
    struct HeapBlock* prev = 0;
    for (struct HeapBlock* b = g_heap_first; b; b = b->next) {
        assert(b->magic == HEAP_BLOCK_MAGIC);
        assert(b->prev == prev);
        assert(((usize)(b + 1) & 15U) == 0);
        if (b->next) assert((u8*)b->next == (u8*)(b + 1) + b->size);
        if (!b->used) {
            free_blocks++;
            assert(!b->next || b->next->used);       /* fully coalesced */
            assert(!prev || prev->used);
        }
        total += sizeof(*b) + b->size;
        prev = b;
    }
    assert(total == g_heap_size);
    for (unsigned k = 0; k < HEAP_BINS; k++) {
        int bit = (g_heap_bin_map[k >> 5] >> (k & 31U)) & 1;
        assert(bit == (g_heap_bins[k] != 0));
        struct HeapBlock* back = 0;
        for (struct HeapBlock* b = g_heap_bins[k]; b; b = heap_links(b)->next) {
            assert(!b->used && b->magic == HEAP_BLOCK_MAGIC && heap_bin(b->size) == k);
            assert(heap_links(b)->prev == back);
            back = b; binned++;
        }
    }
    assert(binned == free_blocks);
}

#define SLOTS 4096
static u8* slot_ptr[SLOTS];
static usize slot_size[SLOTS];
static u8 slot_tag[SLOTS];
static unsigned rng = 12345;
static unsigned next_rand(void) { rng = rng * 1103515245U + 12345U; return rng >> 8; }
static usize random_size(void) {
    unsigned r = next_rand() % 100;
    if (r < 70) return 1 + next_rand() % 96;
    if (r < 95) return 1 + next_rand() % 4096;
    return 1 + next_rand() % (512 * 1024);
}
static void verify_slot(int i) {
    for (usize j = 0; j < slot_size[i]; j++) assert(slot_ptr[i][j] == (u8)(slot_tag[i] + j));
}
static void fill_slot(int i) {
    for (usize j = 0; j < slot_size[i]; j++) slot_ptr[i][j] = (u8)(slot_tag[i] + j);
}

static void stress(void) {
    for (int step = 0; step < 200000; step++) {
        int i = (int)(next_rand() % SLOTS);
        unsigned op = next_rand() % 10;
        if (slot_ptr[i]) verify_slot(i);
        if (!slot_ptr[i] || op < 3) {
            if (slot_ptr[i]) heap_free_core(slot_ptr[i]);
            slot_size[i] = random_size(); slot_tag[i] = (u8)next_rand();
            slot_ptr[i] = heap_alloc_core(slot_size[i]);
            assert(slot_ptr[i] && ((usize)slot_ptr[i] & 15U) == 0);
            fill_slot(i);
        } else if (op < 6) {
            usize n = random_size();
            u8* p = heap_realloc_core(slot_ptr[i], n);
            assert(p);
            usize keep = n < slot_size[i] ? n : slot_size[i];
            for (usize j = 0; j < keep; j++) assert(p[j] == (u8)(slot_tag[i] + j));
            slot_ptr[i] = p; slot_size[i] = n; fill_slot(i);
        } else if (op < 9) {
            heap_free_core(slot_ptr[i]); slot_ptr[i] = 0;
        } else {
            /* invalid frees must be ignored */
            heap_free_core(slot_ptr[i] + 16);
            heap_free_core(slot_ptr[i] + 1);
            int dummy; heap_free_core(&dummy);
        }
        if (step % 5000 == 0) check_heap();
    }
    for (int i = 0; i < SLOTS; i++) if (slot_ptr[i]) { verify_slot(i); heap_free_core(slot_ptr[i]); slot_ptr[i] = 0; }
    check_heap();
    assert(g_heap_first->next == 0 && !g_heap_first->used);   /* everything merged back */
    puts("PASS heap stress: 200000 random alloc/realloc/free, invariants, invalid frees ignored");
}

static void owner_release(void) {
    void* keep[64]; void* owned[64];
    for (int i = 0; i < 64; i++) {
        owned[i] = heap_alloc_core(100 + i * 7);
        ((struct HeapBlock*)owned[i] - 1)->owner_pid = 42;
        keep[i] = heap_alloc_core(50);
    }
    heap_release_owner_core(42);
    check_heap();
    for (int i = 0; i < 64; i++) { assert(heap_find_pointer(keep[i])->used); heap_free_core(keep[i]); }
    check_heap();
    assert(g_heap_first->next == 0);
    puts("PASS owner release frees only the owner's blocks and coalesces");
}

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
#define LIVE 60000
static void* bench_ptr[LIVE];
static void bench(u8* region, usize size) {
    /* A script heap: LIVE small objects stay allocated while short-lived
       objects churn (GC-style frees in bursts). */
    double t0 = now_s();
    old_init(region, size);
    for (int i = 0; i < LIVE; i++) bench_ptr[i] = old_alloc(32 + (i % 7) * 16);
    for (int round = 0; round < 3000; round++) {
        int i = (int)(next_rand() % LIVE);
        old_free(bench_ptr[i]); bench_ptr[i] = old_alloc(32 + (round % 9) * 16);
        assert(bench_ptr[i]);
    }
    double old_t = now_s() - t0;
    g_heap_first = 0;
    t0 = now_s();
    for (int i = 0; i < LIVE; i++) bench_ptr[i] = heap_alloc_core(32 + (i % 7) * 16);
    for (int round = 0; round < 3000; round++) {
        int i = (int)(next_rand() % LIVE);
        heap_free_core(bench_ptr[i]); bench_ptr[i] = heap_alloc_core(32 + (round % 9) * 16);
        assert(bench_ptr[i]);
    }
    double new_t = now_s() - t0;
    check_heap();
    printf("BENCH %d live objects + 3000 free/alloc pairs: old %.3f s, new %.4f s (%.0fx)\n",
           LIVE, old_t, new_t, old_t / (new_t > 0 ? new_t : 1e-9));
    assert(new_t * 20 < old_t);
}

int main(void) {
    usize size = 256U * 1024U * 1024U;
    u8* region = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(region != MAP_FAILED && (usize)region + size <= 0xFFFFFFFFULL);
    g_heap_base = (u32)(usize)region; g_heap_size = (u32)size;
    heap_initialize();
    check_heap();
    stress();
    owner_release();
    bench(region, size);
    puts("PASS kernel heap");
    return 0;
}
