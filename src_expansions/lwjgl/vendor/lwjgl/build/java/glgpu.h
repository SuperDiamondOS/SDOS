/* The graphics card's part of gl.c, which includes this file. The processor transforms, clips
   and sorts triangles into tiles of 8 x 8 pixels; a shader of the card draws the tiles when the
   picture is needed. The program goes on while the card draws: triangles are collected in one
   of two pools of memory while the card works on the other; short runs share a pool (a picture
   with framebuffer objects takes about five), a texture that changes while the card may
   still read it gets a new place, and sdgl_present() shows the picture before the last one.
   If the card fails, what it has drawn is taken over and drawing goes on in
   software. The pixels in memory (fb, zb) are old while gpu_ahead is set. */
#include "SDOS/DRIVERS/GPU/RADEON.LIB/radeon_gl.h"
#define GPU_TRIANGLES 65536u
#define GPU_STATES 4096u
#define GPU_LEVELS 8192u
#define GPU_BINS (1u << 20)
#define GPU_PIXELS (2u << 20)     /* of the largest window */
#define GPU_LARGEST (4u << 20)   /* pixels of the largest texture, which can be drawn into */
#define GPU_BLOCKS 4096
#define GPU_RUNS 8              /* given to the card and not finished */
#define GPU_STARTS ((GPU_LARGEST / 64 + 1024) * 4)
static struct RadeonGl* gpu; static int gpu_ahead, soft_ahead;      /* soft_ahead: the pixels in memory are newer than the card's (glwide.h) */
static struct { uint32_t copy, levels, color, depth, textures; } at;
static struct { uint32_t batch, ticket; int busy, pool; } sets[GPU_RUNS], *to = sets;      /* to: being filled */
static struct { uint32_t params, starts, bins, tris, states; } pools[2], used; static int pool, unready;      /* used: how much of pools[pool] earlier runs have, in records */
static uint32_t colors[2], window_bytes /* of each of them and of the depth */, ended; static int leaving;                         /* batches up to ended are drawn */
static struct { uint32_t off, batch; int valid; } shown;                      /* the last picture given to sdgl_present() */
static struct { uint32_t off, size, batch; uint16_t slot; } old[GPU_LEVELS]; static int olds;      /* texture memory that a batch may still read */
static struct { uint32_t off, size; } gap[GPU_BLOCKS]; static int gaps;      /* free texture memory, in order */
static uint32_t (*bin)[2], *bin_out, *tile_count; static uint32_t bins, tris, states, epoch = 1; static int tiles_x, tiles_y;
static uint32_t now_state[16], last_state[16]; static int state_known;
static uint16_t free_slot[GPU_LEVELS]; static int free_slots;

#ifdef SDGL_TIMES
#include <stdio.h>
#define TALLY(x) (void)(x)
enum { P_OTHER, P_SIGHT, P_PLACE, P_REST, P_PAINT, P_SPLIT, P_GIVE, P_CARD, P_ALL }; enum { N_FACES, N_SEEN, N_PIECES, N_KEPT, N_LOOSE, N_ALL };
static struct { uint64_t t[P_ALL], mark; int in; unsigned n[N_ALL]; } steps_;
static inline int step_to(int k) { uint64_t t = __builtin_ia32_rdtsc(); steps_.t[steps_.in] += t - steps_.mark; steps_.mark = t; int was = steps_.in; steps_.in = k; return was; }
#define PART(k) (void)step_to(k)
#define PARTS_BEGIN() (steps_.mark = __builtin_ia32_rdtsc(), steps_.in = P_OTHER)
#define PARTS_COUNT(k, m) (steps_.n[k] += (unsigned)(m))
static struct { unsigned in, out; size_t bytes; struct { int w, h, n; } to[12]; } tally;
static void tally_to(int w, int h) { for (int i = 0; i < 12; i++) if (!tally.to[i].n || (tally.to[i].w == w && tally.to[i].h == h)) { tally.to[i].w = w; tally.to[i].h = h; tally.to[i].n++; return; } }
/* Who made the T_READ time: the function that asked and what it asked, times, cycles, the longest, bytes from the card. */
static struct Noted { const char *who, *what; unsigned n; uint64_t t, most; size_t bytes; } noted[24]; static size_t card_bytes;
static void note_read(const char* who, const char* what, uint64_t t, size_t n) { if (!t) return; int i = 0; while (i < 23 && noted[i].n && (noted[i].who != who || noted[i].what != what)) i++; struct Noted* e = &noted[i]; e->who = who; e->what = what; e->n++; e->t += t; if (t > e->most) e->most = t; e->bytes += n; }
#define NOTED(what, call) ({ uint64_t t_ = sdgl_time[T_READ]; size_t n_ = card_bytes; call; note_read(__func__, what, sdgl_time[T_READ] - t_, card_bytes - n_); })
#define NOTED_INT(what, call) ({ uint64_t t_ = sdgl_time[T_READ]; size_t n_ = card_bytes; int r_ = call; note_read(__func__, what, sdgl_time[T_READ] - t_, card_bytes - n_); r_; })
/* Per picture: textures sent and thrown out, free memory; and how often it was drawn into framebuffer objects of each size. */
void sdgl_tally(char* b, size_t n, int pictures) { uint32_t all = 0, big = 0; for (int i = 0; i < gaps; i++) { all += gap[i].size; if (gap[i].size > big) big = gap[i].size; } int o = snprintf(b, n, "GLT   sent %.1f textures, %.2f MB, thrown out %.1f; free %u MB, %u in one piece; drawn into", (double)tally.in / pictures, (double)tally.bytes / pictures / 1e6, (double)tally.out / pictures, all >> 20, big >> 20);
    for (int i = 0; i < 12 && tally.to[i].n && o < (int)n - 40; i++) o += snprintf(b + o, n - (size_t)o, " %dx%d:%.1f", tally.to[i].w, tally.to[i].h, (double)tally.to[i].n / pictures); o += snprintf(b + o, n - (size_t)o, "\n"); memset(&tally, 0, sizeof(tally));
    static const char* const name[P_ALL] = {"other", "sight", "place", "rest", "paint", "split", "give", "card"}, *const what[N_ALL] = {"faces", "seen", "pieces", "kept", "loose"};
    o += snprintf(b + o, n - (size_t)o, "GLT   parts, thousands of cycles:"); for (int i = 0; i < P_ALL && o < (int)n - 40; i++) o += snprintf(b + o, n - (size_t)o, " %s %u", name[i], (unsigned)(steps_.t[i] / 1000 / (unsigned)pictures));
    o += snprintf(b + o, n - (size_t)o, " |"); for (int i = 0; i < N_ALL && o < (int)n - 40; i++) o += snprintf(b + o, n - (size_t)o, " %s %u", what[i], steps_.n[i] / (unsigned)pictures); o += snprintf(b + o, n - (size_t)o, "\n"); memset(&steps_, 0, sizeof(steps_));
    for (int i = 0; i < 24 && noted[i].n && o < (int)n - 160; i++) o += snprintf(b + o, n - (size_t)o, "GLT   read: %s by %s %.2f times, %u thousand cycles, longest %u, %u KB\n", noted[i].what, noted[i].who, (double)noted[i].n / pictures, (unsigned)(noted[i].t / 1000 / (unsigned)pictures), (unsigned)(noted[i].most / 1000), (unsigned)(noted[i].bytes / 1024 / (unsigned)pictures)); memset(noted, 0, sizeof(noted)); }
#else
#define TALLY(x) ((void)0)
#define PART(k) ((void)0)
#define PARTS_BEGIN() ((void)0)
#define PARTS_COUNT(k, m) ((void)0)
#endif
static void gpu_leave(void);
/* glfbo.h: what belongs to the window while drawing goes elsewhere */
static struct { uint32_t* fb; float* zb; unsigned char* sb; int w, h, ahead, soft, nodraw, away; uint32_t color, depth; } window; static int fbo_used;
typedef struct Fbo Fbo;
static void fbo_leave(void); static void fbo_enter(void); static void fbo_rescue(void); static void fbo_to(Fbo* f); static Fbo* fbo_read(void); static int fbo_uses(const Level* l); static void fbo_oldest(Level** l, int* keep); static void fbo_forget_texture(const Tex* t);
void sdgl_card_lost(void) __attribute__((weak));  /* the window's part tells the user */
void sdgl_wait(void) __attribute__((weak));       /* lets other threads run */
static int closing;
static void to_card(uint32_t off, const void* from, size_t n) { memcpy((void*)(gpu->memory + off), from, n); }
/* Memory of the card is only quick to read in this way. off is a multiple of 16. */
__attribute__((target("sse4.1"))) static void from_card41(uint32_t off, void* to, size_t n) {
    typedef long long v2 __attribute__((vector_size(16))); char* o = to; volatile unsigned char* p = gpu->memory + off; __m128i x; _mm_mfence();
    for (; n >= 64; n -= 64, p += 64, o += 64) { __m128i a = (__m128i)__builtin_ia32_movntdqa((v2*)p), b = (__m128i)__builtin_ia32_movntdqa((v2*)(p + 16)), c = (__m128i)__builtin_ia32_movntdqa((v2*)(p + 32)), d = (__m128i)__builtin_ia32_movntdqa((v2*)(p + 48));
        _mm_storeu_si128((__m128i*)o, a); _mm_storeu_si128((__m128i*)(o + 16), b); _mm_storeu_si128((__m128i*)(o + 32), c); _mm_storeu_si128((__m128i*)(o + 48), d); }
    for (; n; n -= n < 16 ? n : 16, p += 16, o += 16) { x = (__m128i)__builtin_ia32_movntdqa((v2*)p); memcpy(o, &x, n < 16 ? n : 16); }
}
static void from_card(uint32_t off, void* to, size_t n) { TALLY(card_bytes += n); __builtin_cpu_init(); if (__builtin_cpu_supports("sse4.1")) from_card41(off, to, n); else { _mm_mfence(); memcpy(to, (const void*)(gpu->memory + off), n); } }

static uint32_t gpu_take(uint32_t n) {
    n = (n + 4095) & ~4095u;
    for (int i = 0; i < gaps; i++) if (gap[i].size >= n) { uint32_t o = gap[i].off; gap[i].off += n; gap[i].size -= n; if (!gap[i].size) { memmove(&gap[i], &gap[i + 1], (size_t)(gaps - i - 1) * sizeof(gap[0])); gaps--; } return o; }
    return 0;
}
static void gpu_give(uint32_t off, uint32_t n) {
    n = (n + 4095) & ~4095u; int i = 0; while (i < gaps && gap[i].off < off) i++;
    if (i && gap[i - 1].off + gap[i - 1].size == off) { gap[i - 1].size += n; if (i < gaps && off + n == gap[i].off) { gap[i - 1].size += gap[i].size; memmove(&gap[i], &gap[i + 1], (size_t)(gaps - i - 1) * sizeof(gap[0])); gaps--; } return; }
    if (i < gaps && off + n == gap[i].off) { gap[i].off = off; gap[i].size += n; return; }
    if (gaps == GPU_BLOCKS) return;                  /* lost until the program ends */
    memmove(&gap[i + 1], &gap[i], (size_t)(gaps - i) * sizeof(gap[0])); gap[i].off = off; gap[i].size = n; gaps++;
}
static int later(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
static void gpu_ended(uint32_t batch) {
    if (later(batch, ended)) ended = batch;
    int n = 0; for (int i = 0; i < olds; i++) if (later(old[i].batch, ended)) old[n++] = old[i]; else { gpu_give(old[i].off, old[i].size); free_slot[free_slots++] = old[i].slot; }
    olds = n;
}
/* 0: the card has drawn this set; 1: not yet; -1: it has failed. */
static int gpu_wait(int i, int wait) {
    if (!sets[i].busy) return 0;
    int was = sdgl_stage(T_WAIT), r; (void)was; struct timespec a = {0, 0}, b;
    for (;;) {
        r = gpu->done(gpu->state, sets[i].ticket); if (r || !wait) break;
        clock_gettime(CLOCK_MONOTONIC, &b); if (!a.tv_sec && !a.tv_nsec) a = b; if (b.tv_sec - a.tv_sec > 4) { r = -1; break; }
        if (sdgl_wait) sdgl_wait();
    }
    (void)sdgl_stage(was); if (r) { sets[i].busy = 0; if (r > 0) gpu_ended(sets[i].batch); }
    return r > 0 ? 0 : r < 0 ? -1 : 1;
}
/* Until everything up to a batch is drawn. */
static int gpu_until(uint32_t batch) {
    int bad = 0; for (int i = 0; i < GPU_RUNS; i++) if (sets[i].busy && !later(sets[i].batch, batch)) bad |= gpu_wait(i, 1);
    if (bad) gpu_leave();
    return bad;
}
static int gpu_idle(void) { return gpu_until(epoch); }
/* Before the first record of a run: its place in memory is free. */
static int gpu_ready(void) {
    if (to->busy && gpu_wait((int)(to - sets), 1)) return -1;
    int busy = 0; for (int i = 0; i < GPU_RUNS; i++) { if (sets[i].busy && sets[i].pool == pool && !used.params && gpu_wait(i, 1)) return -1; busy |= sets[i].busy; }
    if (!busy) memset(&used, 0, sizeof(used));
    unready = 0; return 0;
}
/* The card writes finished pictures into two places of our own memory, if its driver can do that:
   reading them out of its memory takes ten times as long. */
static struct { unsigned char* block; uint32_t* picture[2]; uint32_t off[2], ticket[2], batch[2]; int on, next, valid; } direct;
static void direct_off(void) { if (direct.block) { if (gpu && gpu->map) (void)gpu->map(gpu->state, 0, 0); } }
static void direct_size(void) {
    direct_off(); free(direct.block); memset(&direct, 0, sizeof(direct)); if (!gpu || !gpu->map || !gpu->send || !gpu->begin) return;
    size_t n = ((size_t)W * (size_t)H * 4 + 4095) & ~(size_t)4095; if (n * 2 > 16u << 20 || !(direct.block = malloc(n * 2 + 4096))) return;
    unsigned char* p = (unsigned char*)(((uintptr_t)direct.block + 4095) & ~(uintptr_t)4095); if (gpu->map(gpu->state, p, (unsigned)(n * 2))) return;
    for (int i = 0; i < 2; i++) { direct.picture[i] = (uint32_t*)(p + n * (size_t)i); direct.off[i] = (uint32_t)(n * (size_t)i); } direct.on = 1;
}
/* The picture at.color is on its way to place i; 0: yes. */
static int direct_send(int i, uint32_t batch) { direct.batch[i] = batch; return gpu->send(gpu->state, at.color, direct.off[i], (unsigned)W * (unsigned)H * 4, &direct.ticket[i]); }
static int direct_wait(int i) {
    struct timespec a = {0, 0}, b; int was = sdgl_stage(T_WAIT), r; (void)was;
    while (!(r = gpu->done(gpu->state, direct.ticket[i]))) { clock_gettime(CLOCK_MONOTONIC, &b); if (!a.tv_sec && !a.tv_nsec) a = b; if (b.tv_sec - a.tv_sec > 4) { r = -1; break; } if (sdgl_wait) sdgl_wait(); }
    (void)sdgl_stage(was); return r > 0 ? 0 : -1;
}
static void gpu_next(uint32_t n_starts, uint32_t n_bins, uint32_t n_tris, uint32_t n_states) {
    to->pool = pool; to = &sets[(to - sets + 1) % GPU_RUNS]; unready = 1;
    used.params++; used.starts += n_starts; used.bins += n_bins; used.tris += n_tris; used.states += n_states;
    if (used.params >= 64 || used.starts * 4 > GPU_STARTS || used.bins > GPU_BINS / 4 * 3 || used.tris > GPU_TRIANGLES / 4 * 3 || used.states > GPU_STATES / 4 * 3) { memset(&used, 0, sizeof(used)); pool = !pool; }
}
static void gpu_drop(void) { bins = tris = states = 0; state_known = 0; if (tile_count) memset(tile_count, 0, (size_t)(tiles_x * tiles_y + 1) * 4); }
static void gpu_restart(void) { gpu_drop(); epoch++; }
/* Has everything drawn that is waiting. 0: the card works on it (or nothing to do). */
static int gpu_flush(void) {
    if (!gpu || !tris) return 0;
    int n = tiles_x * tiles_y, was = sdgl_stage(T_SORT), bad; uint32_t sum = 0; (void)was; COUNT(1, tris); COUNT(2, bins); COUNT(3, 1);
    for (int i = 0; i <= n; i++) { uint32_t c = i < n ? tile_count[i] : 0; tile_count[i] = sum; sum += c; }
    uint32_t starts = pools[pool].starts + used.starts * 4, list = pools[pool].bins + used.bins * 4, params = pools[pool].params + used.params * 64, all_bins = bins, all_tris = tris, all_states = states;
    to_card(starts, tile_count, (size_t)(n + 1) * 4);
    for (uint32_t i = 0; i < bins; i++) bin_out[tile_count[bin[i][0]]++] = bin[i][1];
    to_card(list, bin_out, (size_t)bins * 4);
    uint32_t p[16] = {[RGL_P_WIDTH] = (uint32_t)W, [RGL_P_HEIGHT] = (uint32_t)H, [RGL_P_TILES_X] = (uint32_t)tiles_x, [RGL_P_STARTS] = starts, [RGL_P_BINS] = list, [RGL_P_TRIANGLES] = pools[pool].tris + used.tris * RGL_TRIANGLE_BYTES, [RGL_P_STATES] = pools[pool].states + used.states * RGL_STATE_BYTES, [RGL_P_LEVELS] = at.levels, [RGL_P_COLOR] = at.color, [RGL_P_DEPTH] = at.depth};
    to_card(params, p, sizeof(p)); _mm_sfence(); to->batch = epoch; gpu_restart(); (void)sdgl_stage(T_WAIT);
    if (gpu->begin && gpu->done) { bad = gpu->begin(gpu->state, params, (unsigned)tiles_x, (unsigned)tiles_y, &to->ticket); if (!bad) { to->busy = 1; gpu_next((uint32_t)n + 1, all_bins, all_tris, all_states); } }
    else { bad = gpu->raster(gpu->state, params, (unsigned)tiles_x, (unsigned)tiles_y); if (!bad) gpu_ended(to->batch); }
    (void)sdgl_stage(was);
    if (bad) { gpu_leave(); return -1; }
    return 0;
}
/* The picture (and the depth) in memory as the program expects it. */
static void gpu_look(int depth) {
    if (!gpu) return;
    if (gpu_flush() || (gpu_ahead && gpu_idle() && !leaving)) return;
    int was = sdgl_stage(T_READ); (void)was;
    if (gpu_ahead & 1 && at.color < gpu->size) from_card(at.color, fb, (size_t)W * (size_t)H * 4);
    if (depth && gpu_ahead & 2 && at.depth < gpu->size) from_card(at.depth, zb, (size_t)W * (size_t)H * 4);
    gpu_ahead &= depth ? 0 : 2; (void)sdgl_stage(was);
}
#ifdef SDGL_TIMES
#define gpu_look(d) NOTED("look", gpu_look(d))
#endif
/* For sdgl_present(): the picture before this one, if pictures come quickly, so that nobody waits long. */
static void gpu_present(void) {
    static struct timespec last; struct timespec t; if (!gpu || !gpu->begin || !(gpu_ahead & 1)) { shown.valid = 0; gpu_look(0); return; }
    clock_gettime(CLOCK_MONOTONIC, &t); double gap_ms = (double)(t.tv_sec - last.tv_sec) * 1e3 + (double)(t.tv_nsec - last.tv_nsec) / 1e6; last = t;
    if (gpu_flush()) return;
    if (direct.on) {
        int i = direct.next, look = gap_ms < 250 && direct.valid ? !i : i; if (direct_send(i, epoch - 1) || gpu_until(direct.batch[look]) || !gpu || direct_wait(look)) { gpu_leave(); return; }
        int was = sdgl_stage(T_READ); (void)was; memcpy(fb, direct.picture[look], (size_t)W * (size_t)H * 4); (void)sdgl_stage(was); direct.next = !i; direct.valid = 1; shown.valid = 0; fbo_used = 0; return;
    }
    if (gap_ms < 250 && shown.valid && shown.off != at.color) {
        if (gpu_until(shown.batch)) return;
        int was = sdgl_stage(T_READ); (void)was; from_card(shown.off, fb, (size_t)W * (size_t)H * 4); (void)sdgl_stage(was);
    } else { gpu_look(0); if (!gpu) return; }
    shown.off = at.color; shown.batch = epoch - 1; shown.valid = 1;
    /* Who draws elsewhere first often never clears the window. What it holds after this call is undefined, so go on in the other picture. */
    if (fbo_used) { at.color = colors[at.color == colors[0]]; gpu_ahead |= 1; fbo_used = 0; }
}
/* A texture in memory that glCopyTexSubImage2D changed on the card. */
unsigned sdgl_fetched;        /* for tests: levels that came from the card because the processor reads them */
static void gpu_fetch(Level* l) { if (gpu && l->stale) { l->stale = 0; sdgl_fetched++; if (!gpu_flush() && !gpu_idle() && gpu) { int was = sdgl_stage(T_READ); (void)was; from_card(l->off, l->px, (size_t)l->w * (size_t)l->h * 4); (void)sdgl_stage(was); } } }
#ifdef SDGL_TIMES
#define gpu_fetch(l) NOTED("fetch", gpu_fetch(l))
#endif
/* Shaders on the processor are about to read these units (by: glsl_units()): their textures come from the card if it has drawn into them.
   Only the kind that is read: Minecraft's clouds take a buffer from the unit where its block atlas, 22 MB that change in every picture, is still bound. */
static const uint8_t kind_dims[4] = {2, 1, 3, 4};      /* of cur[], curx[][0], [1], [2] */
static void fetch_units(const unsigned by[8]) {
    for (int u = 0; u < XU; u++) { Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i] && by[kind_dims[i]] >> u & 1) for (int l = 0; l < LEVELS; l++) gpu_fetch(&all[i]->level[l]); }
}
static void gpu_forget(Level* l) {
    if (gpu && l->slot) {
        uint32_t n = (uint32_t)(l->w * l->h * 4);
        if (later(l->used, ended)) { old[olds].off = l->off; old[olds].size = n; old[olds].batch = l->used; old[olds++].slot = l->slot; }
        else { gpu_give(l->off, n); free_slot[free_slots++] = l->slot; }
    }
    l->slot = 0; l->stale = 0;
}
static void gpu_changed(Level* l, int y, int h) { if (l->from >= l->to) { l->from = y; l->to = y + h; } else { if (y < l->from) l->from = y; if (y + h > l->to) l->to = y + h; } }
/* Texture memory is full and the card has nothing to do: the texture that was used the longest time ago
   leaves the card, and comes back when it is needed. 0: there is none. */
static int gpu_evict(void) {
    Level* l = 0; int keep = 0; gpu_ended(epoch - 1);
    for (int i = 0; i < 256; i++) for (Tex* t = table[i]; t; t = t->next) for (int k = 0; k < ALL_LEVELS(t); k++) { Level* x = ANY_LEVEL(t, k); if (x->slot && x->used != epoch && !fbo_uses(x) && (!l || later(l->used, x->used))) l = x; }
    fbo_oldest(&l, &keep); if (!l) return 0;
    if (l->stale && !keep) { from_card(l->off, l->px, (size_t)l->w * (size_t)l->h * 4); }
    TALLY(tally.out++); l->used = ended; gpu_forget(l); return 1;
}
/* 0: the card has the texture as it is now. */
static int gpu_level(Level* l) {
    if (l->slot && l->from >= l->to) { l->used = epoch; return 0; }
    if (l->slot && later(l->used, ended)) { if (l->used != epoch) for (int i = 0; i < GPU_RUNS; i++) (void)gpu_wait(i, 0); if (later(l->used, ended)) gpu_forget(l); } /* the old pixels are still needed */
    if (!l->slot) {
        uint32_t n = (uint32_t)(l->w * l->h * 4), o = free_slots ? gpu_take(n) : 0;
        if (!o && olds) { if (gpu_flush() || gpu_idle()) return -1; o = free_slots ? gpu_take(n) : 0; }
        while (!o) { if (gpu_flush() || gpu_idle()) return -1; if (!gpu_evict()) { gpu_leave(); return -1; } o = free_slots ? gpu_take(n) : 0; }
        l->off = o; l->slot = free_slot[--free_slots]; l->from = 0; l->to = l->h; uint32_t e[2] = {o, (uint32_t)l->w | (uint32_t)l->h << 16}; to_card(at.levels + l->slot * RGL_LEVEL_BYTES, e, 8);
    }
    int was = sdgl_stage(T_TEXTURE); (void)was; TALLY((tally.in++, tally.bytes += (size_t)(l->to - l->from) * (size_t)l->w * 4)); to_card(l->off + (uint32_t)(l->from * l->w * 4), l->px + l->from * l->w, (size_t)(l->to - l->from) * (size_t)l->w * 4); l->from = l->to = 0; l->used = epoch; (void)sdgl_stage(was); return 0;
}
static uint32_t gpu_factor(GLenum f) {
    switch (f) { case GL_ZERO: return RGL_ZERO; case GL_SRC_COLOR: return RGL_SRC_COLOR; case GL_ONE_MINUS_SRC_COLOR: return RGL_ONE_MINUS_SRC_COLOR; case GL_DST_COLOR: return RGL_DST_COLOR; case GL_ONE_MINUS_DST_COLOR: return RGL_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return RGL_SRC_ALPHA; case GL_ONE_MINUS_SRC_ALPHA: return RGL_ONE_MINUS_SRC_ALPHA; case GL_DST_ALPHA: return RGL_DST_ALPHA; case GL_ONE_MINUS_DST_ALPHA: return RGL_ONE_MINUS_DST_ALPHA; case GL_SRC_ALPHA_SATURATE: return RGL_SRC_ALPHA_SATURATE; }
    return RGL_ONE;
}
static uint32_t gpu_env(GLenum e) { return e == GL_REPLACE ? RGL_REPLACE : e == GL_DECAL ? RGL_DECAL : e == GL_ADD ? RGL_ADD : e == GL_BLEND ? RGL_BLEND : RGL_MODULATE; }
static uint32_t gpu_color(const float* c, float add) { uint32_t v = 0; for (int k = 0; k < 4; k++) v |= (uint32_t)(clamp01(c[k]) * 255 + add) << 8 * k; return v; }
/* After raster_state(): what the next triangles have in common. */
static void gpu_state(void) {
    if (!gpu) return;
    uint32_t f = 0, m = 0; int depth = s.depth && at.depth < gpu->size; for (int k = 0; k < 4; k++) if (writes(k)) m |= 0xffu << 8 * k;
    if (depth) f |= RGL_DEPTH; if (depth && s.dmask) f |= RGL_DEPTH_WRITE; if (s.blend) f |= RGL_BLENDING; if (s.alpha) f |= RGL_ALPHA; if (s.fog) f |= RGL_FOG;
    for (int u = 0; u < UNITS; u++) if (ras.t[u]) f |= RGL_TEXTURE0 << u | (uint32_t)(ras.t[u]->ws == GL_REPEAT) << (RGL_REPEAT_SHIFT + 2 * u) | (uint32_t)(ras.t[u]->wt == GL_REPEAT) << (RGL_REPEAT_SHIFT + 1 + 2 * u);
    if (easy.tint) f |= RGL_TINT; for (int u = 0; u < UNITS; u++) if (easy.alpha[u]) f |= (easy.alpha[u] == 1 ? RGL_KEEP_ALPHA0 : RGL_TAKE_ALPHA0) << u;
    memset(now_state, 0, sizeof(now_state)); if (easy.tint) now_state[RGL_S_TINT] = easy.color; now_state[RGL_S_FLAGS] = f; now_state[RGL_S_MASK] = m;
    now_state[RGL_S_FUNCS] = ((s.dfunc - GL_NEVER) & 7) | ((s.afunc - GL_NEVER) & 7) << 4 | gpu_env(s.env[easy.from[0]]) << 8 | gpu_env(s.env[easy.from[1]]) << 12;
    now_state[RGL_S_BLEND] = gpu_factor(s.bsrc) | gpu_factor(s.bdst) << 8 | gpu_factor(s.bsrca) << 16 | gpu_factor(s.bdsta) << 24;
    now_state[RGL_S_AREF] = (uint32_t)(s.aref * 255 + .5f); now_state[RGL_S_FOG] = gpu_color(s.fogc, .5f); now_state[RGL_S_ENV0] = gpu_color(s.envc[easy.from[0]], 0); now_state[RGL_S_ENV1] = gpu_color(s.envc[easy.from[1]], 0);
    now_state[RGL_S_FROM] = (uint32_t)ras.x0 | (uint32_t)ras.y0 << 16; now_state[RGL_S_TO] = (uint32_t)ras.x1 | (uint32_t)ras.y1 << 16;
}
/* The picture that was drawn in memory goes to the card. */
static void gpu_put(void) {
    soft_ahead = 0; if (gpu_idle() || !gpu) return;
    int was = sdgl_stage(T_READ); (void)was; if (at.color < gpu->size) to_card(at.color, fb, (size_t)W * (size_t)H * 4); if (at.depth < gpu->size) to_card(at.depth, zb, (size_t)W * (size_t)H * 4); (void)sdgl_stage(was);
}
#ifdef SDGL_TIMES
#define gpu_put() NOTED("put", gpu_put())
#endif
/* Before a record that goes to n tiles: there is room for it, and the card has now_state. 1: no card any more. */
static int gpu_room(uint32_t n) {
    if (soft_ahead) { gpu_put(); if (!gpu) return 1; }
    if (used.tris + tris == GPU_TRIANGLES || used.bins + bins + n > GPU_BINS || used.states + states == GPU_STATES) { if (gpu_flush()) return 1; }
    if (unready && gpu_ready()) { gpu_leave(); return 1; }
    if (!state_known || memcmp(now_state, last_state, sizeof(now_state))) { to_card(pools[pool].states + (used.states + states) * RGL_STATE_BYTES, now_state, sizeof(now_state)); memcpy(last_state, now_state, sizeof(now_state)); states++; state_known = 1; }
    return 0;
}
/* Puts a record in the tiles of a rectangle; e: edge functions a*x + b*y + c >= 0 in pixels, to leave out tiles of large ones. */
static void gpu_add(uint32_t* r, int x0, int y0, int x1, int y1, double (*e)[3]) {
    x0 >>= 3; y0 >>= 3; x1 = (x1 - 1) >> 3; y1 = (y1 - 1) >> 3; uint32_t n = (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1));
    if (gpu_room(n)) return;
    r[0] |= states - 1; to_card(pools[pool].tris + (used.tris + tris) * RGL_TRIANGLE_BYTES, r, RGL_TRIANGLE_BYTES);
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        if (e && n > 4) { int out = 0; for (int i = 0; i < 3; i++) out |= e[i][0] * (x * 8 + (e[i][0] > 0 ? 8 : 0)) + e[i][1] * (y * 8 + (e[i][1] > 0 ? 8 : 0)) + e[i][2] < 0; if (out) continue; }
        uint32_t t = (uint32_t)(y * tiles_x + x); bin[bins][0] = t; bin[bins++][1] = tris; tile_count[t]++;
    }
    tris++; gpu_ahead = 3;
}
/* The triangles of a filled polygon; how many of its corners - 2 the card has taken (or nobody needs to draw). */
static int gpu_polygon(const Scr* c, int n) {
    struct { int X, Y, far_off; float z, w, fog, st[4]; uint32_t color; } k[16];
    for (int i = 0; i < n; i++) {
        const float* a = c[i].a; float w = 1.f / a[A_W]; __m128 ww = _mm_set1_ps(w); k[i].far_off = fabsf(c[i].x) > 1e6f || fabsf(c[i].y) > 1e6f; if (k[i].far_off) continue;
        k[i].X = _mm_cvtss_si32(_mm_set_ss(c[i].x * 256)); k[i].Y = _mm_cvtss_si32(_mm_set_ss(c[i].y * 256)); k[i].z = c[i].z; k[i].w = a[A_W]; k[i].fog = a[A_FOG] * w; _mm_storeu_ps(k[i].st, _mm_mul_ps(_mm_loadu_ps(a + A_S0), ww));
        __m128i v = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a + A_R), ww), _mm_set1_ps(.5f))); v = _mm_packs_epi32(v, v); k[i].color = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v));
    }
    for (int i = 1; i + 1 < n; i++) {
        const Scr *p = &c[0], *q = &c[i], *r_ = &c[i + 1]; int o[3] = {0, i, i + 1}; float area = (q->x - p->x) * (r_->y - p->y) - (r_->x - p->x) * (q->y - p->y);
        if (!(area != 0) || !isfinite(area) || k[0].far_off || k[i].far_off || k[i + 1].far_off) continue;
        if (area < 0) { const Scr* t = q; q = r_; r_ = t; o[1] = i + 1; o[2] = i; area = -area; }
#define BOTH_ENDS(lo, hi, f) int lo = k[o[0]].f, hi = lo; if (k[o[1]].f < lo) lo = k[o[1]].f; else hi = k[o[1]].f; if (k[o[2]].f < lo) lo = k[o[2]].f; if (k[o[2]].f > hi) hi = k[o[2]].f
        BOTH_ENDS(top, end, Y); { int y0 = (top + 127) >> 8, y1 = ((end + 127) >> 8) + 1; if (y0 < ras.y0) y0 = ras.y0; if (y1 > ras.y1) y1 = ras.y1; if (y0 >= y1) continue; }
        float ia = 1.f / area, offset = 0;
        if (s.offset_fill) { float ex = q->x - p->x, ey = q->y - p->y, fx = r_->x - p->x, fy = r_->y - p->y, za = q->z - p->z, zq = r_->z - p->z, zx = (za * fy - zq * ey) * ia, zy = (zq * ex - za * fx) * ia, m = fabsf(zx) > fabsf(zy) ? fabsf(zx) : fabsf(zy); offset = m * s.factor + s.units * (1.f / 16777216.f); }
        for (int u = 0; u < UNITS; u++) if (ras.t[u]) { const float *a = k[o[0]].st + 2*u, *b = k[o[1]].st + 2*u, *d = k[o[2]].st + 2*u; choose_level(u, fabsf((b[0]-a[0]) * (d[1]-a[1]) - (d[0]-a[0]) * (b[1]-a[1])) * (float)LOW(ras.t[u])->w * (float)LOW(ras.t[u])->h * ia); }
        BOTH_ENDS(lo, hi, X); if (hi > 1 << 22 || lo < -(1 << 22) || end > 1 << 22 || top < -(1 << 22)) continue;
        for (int u = 0; u < UNITS; u++) if (ras.t[u] && gpu_level((Level*)ras.l[u])) return i - 1;
        if (ras.t[0] && ras.l[0]->used != epoch && gpu_level((Level*)ras.l[0])) return i - 1;  /* unit 1 made the first one wait no more */
        int x0 = lo >> 8, x1 = (hi >> 8) + 1, y0 = top >> 8, y1 = (end >> 8) + 1; if (x0 < ras.x0) x0 = ras.x0; if (y0 < ras.y0) y0 = ras.y0; if (x1 > ras.x1) x1 = ras.x1; if (y1 > ras.y1) y1 = ras.y1; if (x0 >= x1 || y0 >= y1) continue;
        union { uint32_t u[32]; int32_t i[32]; float f[32]; } r; r.u[0] = 0; r.u[1] = 0;
        for (int u = 0; u < UNITS; u++) if (ras.t[u]) { r.u[0] |= (uint32_t)(ras.lin[u] != 0) << (RGL_T_LINEAR_SHIFT + u); r.u[1] |= (uint32_t)ras.l[u]->slot << 16 * u; }
        for (int j = 0; j < 3; j++) { __typeof__(k[0])* a = &k[o[j]]; r.i[2 + j] = a->X; r.i[5 + j] = a->Y; r.f[8 + j] = a->z + offset; r.f[11 + j] = a->w; r.f[14 + j] = a->fog; r.u[17 + j] = a->color; r.f[20 + j] = a->st[0]; r.f[23 + j] = a->st[1]; r.f[26 + j] = a->st[2]; r.f[29 + j] = a->st[3]; }
        double e[3][3]; int large = (((x1 - 1) >> 3) - (x0 >> 3) + 1) * (((y1 - 1) >> 3) - (y0 >> 3) + 1) > 4;
        if (large) for (int a = 0; a < 3; a++) { int b = a == 2 ? 0 : a + 1; double Xa = k[o[a]].X, Ya = k[o[a]].Y, ax = k[o[b]].X - Xa, ay = k[o[b]].Y - Ya; e[a][0] = -ay * 256; e[a][1] = ax * 256; e[a][2] = ay * Xa - ax * Ya; }
        gpu_add(r.u, x0, y0, x1, y1, large ? e : 0); if (!gpu) return i - 1;
    }
    return n - 2;
}
static int gpu_clear(uint32_t color, int what) {
    if (!gpu) return 0;
    if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1 || !what) return 1;
    if (!ras.x0 && !ras.y0 && ras.x1 == W && ras.y1 == H && what == 3 && s.cmask[0] && s.cmask[1] && s.cmask[2] && writes(3)) { /* nobody will see what waits, and sdgl_present() may still need the last picture */
        gpu_drop(); soft_ahead = 0; if (shown.valid && shown.off == at.color) at.color = colors[at.color == colors[0]]; }
    gpu_state(); uint32_t r[32] = {RGL_T_CLEAR, (uint32_t)what, color, 0}; memcpy(&r[3], &s.cleard, 4); gpu_add(r, ras.x0, ras.y0, ras.x1, ras.y1, 0); return gpu != 0;
}
/* glCopyTexSubImage2D on the card, with a rectangle that lies in both; 1: done. */
static int gpu_copy(Level* l, int dx, int dy, int x, int y, int w, int h) {
    if (gpu && soft_ahead) gpu_put(); if (!gpu || gpu_level(l) || gpu_flush() || !gpu) return 0;
    uint32_t p[16] = {[RGL_C_FROM] = at.color + (uint32_t)(y * W + x) * 4, [RGL_C_FROM_STRIDE] = (uint32_t)W, [RGL_C_TO] = l->off + (uint32_t)(dy * l->w + dx) * 4, [RGL_C_TO_STRIDE] = (uint32_t)l->w, [RGL_C_WIDTH] = (uint32_t)w};
    to_card(at.copy, p, sizeof(p)); _mm_sfence(); if (gpu->copy(gpu->state, at.copy, (unsigned)(w + 63) / 64, (unsigned)h)) { gpu_leave(); return 0; }
    l->stale = 1; return 1;
}
static int gpu_size(void) {
    if (!gpu) return 0;
    if ((uint32_t)W * (uint32_t)H > GPU_PIXELS) { gpu_leave(); return -1; }
    int tx = (W + 7) / 8, ty = (H + 7) / 8; uint32_t* t = calloc(GPU_LARGEST / 64 + 1024, 4); if (!t) { gpu_leave(); return -1; }
    free(tile_count); tile_count = t; tiles_x = tx; tiles_y = ty; if (gpu_idle()) return -1;
    if (window_bytes) { gpu_give(colors[0], window_bytes); gpu_give(colors[1], window_bytes); gpu_give(at.depth, window_bytes); } window_bytes = (uint32_t)W * (uint32_t)H * 4;
    for (int i = 0; i < 3; i++) { uint32_t o; while (!(o = gpu_take(window_bytes))) if (!gpu_evict()) { window_bytes = 0; gpu_leave(); return -1; } *(i < 2 ? &colors[i] : &at.depth) = o; } at.color = colors[0]; direct_size(); gpu_restart(); gpu_ahead = soft_ahead = 0; shown.valid = 0;
    to_card(at.color, fb, (size_t)W * (size_t)H * 4); to_card(at.depth, zb, (size_t)W * (size_t)H * 4); return 0;
}
/* Back to software. The picture is read if the card still answers. */
static void gpu_leave(void) {
    struct RadeonGl* g = gpu; if (!g) return;
    if (leaving) return;
    leaving = 1; if (!gpu_flush() && fb) gpu_look(1);
    for (int i = 0; i < GPU_RUNS; i++) { (void)gpu_wait(i, 1); sets[i].busy = 0; } olds = 0; shown.valid = 0;
    for (int i = 0; i < 256; i++) for (Tex* t = table[i]; t; t = t->next) for (int k = 0; k < ALL_LEVELS(t); k++) { Level* l = ANY_LEVEL(t, k); if (l->stale) { from_card(l->off, l->px, (size_t)l->w * (size_t)l->h * 4); l->stale = 0; } l->slot = 0; l->from = 0; l->to = l->h; }
    fbo_rescue(); if (!closing && sdgl_card_lost) sdgl_card_lost();
    direct_off(); gpu = 0; gpu_ahead = soft_ahead = 0; g->close(g->state); leaving = 0; free(direct.block); memset(&direct, 0, sizeof(direct)); free(bin); free(bin_out); free(tile_count); bin = 0; bin_out = 0; tile_count = 0;
}
static int start_card(struct RadeonGl* g) {
    fbo_leave(); if (gpu) { closing = 1; gpu_leave(); closing = 0; }
    if (!g || g->version != 1) return -1;
    uint32_t o = (g->first + 65535) & ~65535u;
#define PLACE(f, n) do { f = o; o += ((uint32_t)(n) + 4095) & ~4095u; } while (0)
    for (int i = 0; i < 2; i++) { PLACE(pools[i].params, 64 * 64); PLACE(pools[i].starts, 2 * GPU_STARTS); PLACE(pools[i].states, GPU_STATES * RGL_STATE_BYTES); PLACE(pools[i].tris, GPU_TRIANGLES * RGL_TRIANGLE_BYTES); PLACE(pools[i].bins, GPU_BINS * 4); }
    memset(sets, 0, sizeof(sets)); memset(&used, 0, sizeof(used)); pool = unready = 0;
    PLACE(at.copy, 64); PLACE(at.levels, GPU_LEVELS * RGL_LEVEL_BYTES); at.textures = o; window_bytes = 0; to = sets; olds = 0; ended = epoch++; shown.valid = 0;
    if (o + (8u << 20) > g->size) return -1;
    bin = malloc((size_t)GPU_BINS * 8); bin_out = malloc((size_t)GPU_BINS * 4); if (!bin || !bin_out) { free(bin); free(bin_out); bin = 0; bin_out = 0; return -1; }
    gaps = 1; gap[0].off = o; gap[0].size = (g->size - o) & ~4095u; free_slots = 0; for (int i = GPU_LEVELS - 1; i > 0; i--) free_slot[free_slots++] = (uint16_t)i;
    gpu = g; return fb ? gpu_size() : 0;
}
int sdgl_device(struct RadeonGl* g) { int r = start_card(g); fbo_enter(); return r; }
int sdgl_on_card(void) { return gpu != 0; }
