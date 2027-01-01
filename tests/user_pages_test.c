/* The allocator for the memory of programs (src/kernel/core/kernel_api/user_pages.h):
   random use against a simple model, with every rule checked again and again. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* One piece of memory that "the kernel" uses right now: freeing it must wait. */
static unsigned long in_use_start, in_use_end;
#define UP_IN_USE(r, at, pages) ((r)->base + (unsigned long)(at) * 4096UL < in_use_end && (r)->base + (unsigned long)((at) + (pages)) * 4096UL > in_use_start)
#include "user_pages.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s (step %u)\n", __LINE__, #x, step); exit(1); } } while (0)
#define BLOCKS 6000
static struct { unsigned char* p; usize size; int owner; unsigned char mark; } blocks[BLOCKS];
static struct UserPages r;
static unsigned step;
static unsigned long long seed = 88172645463325252ULL;
static unsigned rnd(unsigned n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (unsigned)(seed >> 11) % n; }

static usize some_size(void) {
    switch (rnd(8)) {
    case 0: return 1 + rnd(200000);
    case 1: return 2040 + rnd(20);
    case 2: return 4096U * (1 + rnd(5)) - rnd(2);
    case 3: return 1 + rnd(4000);
    default: return 1 + rnd(300);
    }
}
static void fill(int i) { memset(blocks[i].p, blocks[i].mark, blocks[i].size); }
static void intact(int i) {
    const unsigned char* p = blocks[i].p; usize n = blocks[i].size;
    CHECK(p[0] == blocks[i].mark && p[n - 1] == blocks[i].mark && p[n / 2] == blocks[i].mark);
    for (usize k = 0; k < n; k += 61) CHECK(p[k] == blocks[i].mark);
}
/* Lists, runs and counts agree, and no page has two owners. */
static void whole(void) {
    u32 at = 0, free_pages = 0, free_runs = 0, listed = 0, room = 0, roomy = 0; int was_free = 0;
    while (at < r.count) {
        struct UserPage* p = &r.page[at]; u32 pages = p->kind == UP_SMALL_PAGE ? 1 : p->run;
        CHECK(pages && at + pages <= r.count);
        if (p->kind == UP_FREE) {
            CHECK(!was_free); CHECK(r.page[at + pages - 1].run == pages);
            free_pages += pages; free_runs++; was_free = 1;
        } else {
            was_free = 0; CHECK(p->kind == UP_RUN || p->kind == UP_SMALL_PAGE); CHECK(p->owner > 0);
            if (p->kind == UP_SMALL_PAGE) {
                CHECK(p->left == (unsigned)(__builtin_popcountll(p->free[0]) + __builtin_popcountll(p->free[1])));
                CHECK(p->left < up_pieces(p->size_class)); roomy += p->left != 0;
            } else for (u32 i = 1; i < pages; i++) CHECK(r.page[at + i].kind == UP_RUN_BODY && r.page[at + i].owner == p->owner);
        }
        at += pages;
    }
    CHECK(at == r.count); CHECK(free_pages == r.free_pages);
    for (unsigned b = 0; b < UP_BINS; b++) {
        CHECK((r.bins[b] != UP_NONE) == (r.bin_map >> b & 1U));
        for (u32 i = r.bins[b]; i != UP_NONE; i = r.page[i].next) { CHECK(r.page[i].kind == UP_FREE && up_bin(r.page[i].run) == b); listed++; }
    }
    CHECK(listed == free_runs);
    for (unsigned c = 0; c < UP_CLASSES; c++) for (unsigned h = 0; h < UP_HASH; h++)
        for (u32 i = r.room[c][h]; i != UP_NONE; i = r.page[i].next) {
            CHECK(r.page[i].kind == UP_SMALL_PAGE && r.page[i].size_class == c && (u32)r.page[i].owner % UP_HASH == h && r.page[i].left); room++;
        }
    CHECK(room == roomy);
}
/* Pages that are still in use when they are freed: nobody's, not given out again, free later. */
static void kept(void) {
    u32 before = r.free_pages, at; unsigned char* p = up_alloc(&r, 5 * UP_PAGE, 3), *q = up_alloc(&r, 100, 3);
    if (!p || !q) { if (p) up_free(&r, p); if (q) up_free(&r, q); return; }
    u32 taken = before - r.free_pages;
    in_use_start = (usize)p + 2 * UP_PAGE + 5; in_use_end = in_use_start + 10;
    if (rnd(2)) { CHECK(!up_resize(&r, p, UP_PAGE)); CHECK(r.kept == 1 && up_owner(&r, p) == 3); CHECK(!up_free(&r, p)); }
    else CHECK(!up_free(&r, p));
    CHECK(r.kept == 1 && !up_owner(&r, p + 2 * UP_PAGE) && up_group(&r, p + 2 * UP_PAGE) == UP_KEPT);
    CHECK(r.free_pages < before);
    up_kept(&r); up_release_owner(&r, 0x7ffffff0);
    CHECK(r.kept == 1);
    for (int i = 0; i < 20; i++) {
        unsigned char* other = up_alloc(&r, (1 + rnd(6)) * UP_PAGE, 4);
        if (!other) continue;
        usize n = up_size(&r, other);
        CHECK((usize)other + n <= in_use_start || (usize)other >= in_use_end); CHECK(!up_free(&r, other));
    }
    in_use_start = in_use_end = 0;
    /* A second address shows the page of the small block. */
    at = (u32)(((usize)q - r.base) / UP_PAGE); r.page[at].aliases++;
    up_kept(&r); CHECK(!r.kept);
    int alone = up_blocks(&r, at) == 1;
    CHECK(!up_free(&r, q)); CHECK(r.kept == (u32)alone);
    r.page[at].aliases--; up_kept(&r);
    CHECK(!r.kept && r.free_pages == before && taken >= 5);
}
static void nonsense(void) {
    int i = (int)rnd(BLOCKS); unsigned char local;
    u32 before = r.free_pages;
    CHECK(up_free(&r, 0)); CHECK(up_free(&r, &local)); CHECK(up_free(&r, (void*)r.page));
    CHECK(up_free(&r, (void*)(r.base + (usize)r.count * UP_PAGE)));
    if (blocks[i].p) { CHECK(up_free(&r, blocks[i].p + 1)); CHECK(up_free(&r, blocks[i].p + 16)); CHECK(up_resize(&r, blocks[i].p + 8, 1)); }
    CHECK(before == r.free_pages);
}

int main(int argc, char** argv) {
    usize size = 48U << 20, align = 2U << 20;
    unsigned steps = argc > 1 ? (unsigned)atoi(argv[1]) : 300000U;
    unsigned char* memory = aligned_alloc(align, size);
    memset(memory, 0xee, size);
    CHECK(up_start(&r, (usize)memory, 4096, 4096));           /* no room for a table and a page */
    CHECK(!up_alloc(&r, 1, 1));
    CHECK(!up_start(&r, (usize)memory, size, align));
    CHECK(!((r.base - (usize)memory) & (align - 1)) && r.base - (usize)memory >= r.count * sizeof(struct UserPage));
    u32 all = r.count;
    CHECK(!up_alloc(&r, 0, 1)); CHECK(!up_alloc(&r, ~(usize)0, 1)); CHECK(!up_alloc(&r, (usize)all * UP_PAGE + 1, 1));
    void* everything = up_alloc(&r, (usize)all * UP_PAGE, 1);
    CHECK(everything && !r.free_pages && !up_alloc(&r, 1, 2)); CHECK(!up_free(&r, everything) && r.free_pages == all); CHECK(up_free(&r, everything));
    unsigned failed = 0, grown = 0;
    for (step = 0; step < steps; step++) {
        int i = (int)rnd(BLOCKS), what = (int)rnd(100);
        if (!blocks[i].p) {
            usize n = some_size(); int owner = 1 + (int)rnd(90);   /* more than UP_HASH: owners share lists */
            unsigned char* p = up_alloc(&r, n, owner);
            if (!p) { failed++; continue; }
            CHECK(!((usize)p & 15U) && up_size(&r, p) >= n && up_owner(&r, p) == owner && up_owner(&r, p + n - 1) == owner);
            CHECK((usize)p >= r.base && (usize)p + n <= r.base + (usize)r.count * UP_PAGE);
            blocks[i].p = p; blocks[i].size = n; blocks[i].owner = owner; blocks[i].mark = (unsigned char)rnd(256); fill(i);
        } else if (what < 70) {
            intact(i); CHECK(!up_free(&r, blocks[i].p)); blocks[i].p = 0;
        } else if (what < 95) {
            usize n = some_size(), old = blocks[i].size; intact(i);
            if (!up_resize(&r, blocks[i].p, n)) {
                CHECK(up_size(&r, blocks[i].p) >= n && up_owner(&r, blocks[i].p + n - 1) == blocks[i].owner);
                grown += n > old; blocks[i].size = n < old ? n : old; intact(i); blocks[i].size = n; fill(i);
            } else intact(i);
        } else if (what < 98) {
            int owner = 1 + (int)rnd(90); usize page = (usize)blocks[i].p / UP_PAGE, all_of_it = up_size(&r, blocks[i].p);
            CHECK(!up_set_owner(&r, blocks[i].p, owner, 7) && up_group(&r, blocks[i].p) == 7); blocks[i].owner = owner;
            if (all_of_it < UP_PAGE) for (int k = 0; k < BLOCKS; k++) if (blocks[k].p && (usize)blocks[k].p / UP_PAGE == page) blocks[k].owner = owner;
            CHECK(up_owner(&r, blocks[i].p) == owner);
            CHECK(up_run_of(&r, blocks[i].p + all_of_it - 1) == (all_of_it < UP_PAGE ? 0 : (void*)blocks[i].p));
        } else { nonsense(); kept(); }
        if (!(step % 20011U)) {
            int owner = 1 + (int)rnd(90); up_release_owner(&r, owner);
            for (int k = 0; k < BLOCKS; k++) if (blocks[k].p && blocks[k].owner == owner) { CHECK(!up_size(&r, blocks[k].p) || up_owner(&r, blocks[k].p) != owner); blocks[k].p = 0; }
            whole();
            for (int k = 0; k < BLOCKS; k++) if (blocks[k].p) intact(k);
        }
    }
    for (int owner = 1; owner <= 90; owner++) up_release_owner(&r, owner);
    whole();
    CHECK(r.free_pages == all && r.page[0].run == all);
    printf("user pages: PASS, %u-bit, %u steps, %u full, %u grown in place\n", (unsigned)sizeof(void*) * 8U, steps, failed, grown);
    return 0;
}
