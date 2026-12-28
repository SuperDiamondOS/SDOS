/* Textures that arrive compressed stay so (blocks) until a draw reads them: unpacked they are 4 to 8
   times as large, and games load many that they do not show for a long time. Only with SDGL_COLD.
     blocks and no px: waits; blocks and px: unpacked, px can be made again from the blocks;
     no blocks: a level like any other. level_of() makes one of the last kind, because its callers may
     write; level_raw() leaves it as it is. */
#ifndef COLD_KEEP
#define COLD_KEEP 256U        /* MiB of unpacked levels that may stay although nobody draws with them */
#endif
#define COLD_LEAST 4096       /* pixels: smaller levels are not worth it */
static size_t cold_warm;      /* bytes in px of levels that have blocks */
static int cold_levels, cold_picture = 1;
static size_t level_bytes(const Level* l) { return (size_t)l->w * (size_t)l->h * 4; }
static size_t block_bytes(int kind) { return kind < 3 || kind == 5 ? 8 : 16; }
static void cold_again(Level* l) { if (!l->px) return; gpu_forget(l); free(l->px); l->px = 0; l->from = l->to = 0; cold_warm -= level_bytes(l); }
static void cold_drop(Level* l) { if (!l->blocks) return; if (l->px) cold_warm -= level_bytes(l); free(l->blocks); l->blocks = 0; cold_levels--; }
static void cold_thaw(const Tex* t, Level* l) {
    if (!l->blocks || l->px || !(l->px = unblocked(l->kind, l->w, l->h, l->blocks))) return;
    size_t n = level_bytes(l) / 4; cold_warm += n * 4; l->stale = 0; l->from = 0; l->to = l->h;
    if (l->base != GL_RGBA || l->srgb || t->swizzled) for (size_t i = 0; i < n; i++) { uint32_t v = to_base(l->px[i], l->base); if (l->srgb) v = linear_light(v); l->px[i] = t->swizzled ? swizzled(v, t->swizzle) : v; }
}
static void cold_own(const Tex* t, Level* l) { cold_thaw(t, l); cold_drop(l); }
/* Before a draw: what the program reads. */
static void cold_units(void) {
    if (!cold_levels) return; unsigned by[8]; units_read(by);
    for (int u = 0; u < XU; u++) { Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i] && by[kind_dims[i]] >> u & 1) { Tex* t = all[i]; if (t->drawn == cold_picture) { if (!t->fresh) continue; } t->drawn = cold_picture; t->fresh = 0; for (int l = 0; l < ALL_LEVELS(t); l++) cold_thaw(t, ANY_LEVEL(t, l)); } }
}
/* After a picture: with too much unpacked, what was not drawn for the longest time waits again. */
static void cold_next(void) {
    cold_picture++; while (cold_warm >> 20 > COLD_KEEP || (!COLD_KEEP && cold_warm)) {
        Tex* old_ = 0; for (int i = 0; i < 256; i++) for (Tex* t = table[i]; t; t = t->next) if (t->drawn && t->drawn < cold_picture - 1 && (!old_ || t->drawn < old_->drawn)) for (int l = 0; l < ALL_LEVELS(t); l++) { const Level* e = ANY_LEVEL(t, l); if (e->blocks && e->px) { old_ = t; break; } }
        if (!old_) return; for (int l = 0; l < ALL_LEVELS(old_); l++) { Level* e = ANY_LEVEL(old_, l); if (e->blocks) cold_again(e); } old_->fresh = 1;
    }
}
static int cold_room(Level* l, int kind, unsigned char* blocks) { if (!blocks) return 0; if (l->blocks) { cold_again(l); cold_drop(l); } gpu_forget(l); free(l->px); l->px = 0; l->from = l->to = l->stale = 0; l->kind = (unsigned char)kind; l->blocks = blocks; cold_levels++; return 1; }
static Level* cold_level(GLenum target, int level, Tex** t, int* face) {
    if (level < 0 || level >= LEVELS || (target != GL_TEXTURE_2D && target - GL_TEXTURE_CUBE_MAP_POSITIVE_X >= 6)) return 0;
    if (!(*t = target_tex(target, face)) || ((*t)->make_mips && !level)) return 0; Level* l = level_raw(*t, *face, level, 1); return l && !fbo_uses(l) ? l : 0;
}
/* 1: the blocks are kept, 0: they have to be unpacked now. The sizes are checked already. */
static int cold_put(GLenum target, int level, int part, int x, int y, int kind, int light, int width, int h, size_t size, const unsigned char* p) {
    int face; Tex* t; Level* l = p ? cold_level(target, level, &t, &face) : 0; if (!l || !width || !h) return 0; size_t one = block_bytes(kind);
    if (part && l->blocks && l->kind == kind && x >= 0 && y >= 0 && x + width <= l->w && y + h <= l->h) {
        cold_again(l); size_t row = (size_t)(width + 3) / 4 * one, all = (size_t)(l->w + 3) / 4 * one;
        for (int j = 0; j < (h + 3) / 4; j++) memcpy(l->blocks + (size_t)(y / 4 + j) * all + (size_t)(x / 4) * one, p + (size_t)j * row, row); t->fresh = 1; return 1;
    }
    if (width * h < COLD_LEAST || (part && (x || y || width != l->w || h != l->h || l->d > 1 || l->base == GL_DEPTH_COMPONENT))) return 0;
    unsigned char* b = malloc(size); if (!b) return 0; memcpy(b, p, size); (void)cold_room(l, kind, b); t->fresh = 1;
    if (!part) { l->w = width; l->h = h; l->d = 1; l->base = kind == 1 ? GL_RGB : GL_RGBA; l->srgb = light; if (!level && !face) t->base = l->base; }
    return 1;
}
/* glTexStorage2D() made this level for blocks that come later, maybe in parts. */
static void cold_blank(GLenum target, int level, int kind) {
    int face; Tex* t; Level* l = kind ? cold_level(target, level, &t, &face) : 0; if (!l || !l->px || l->w * l->h < COLD_LEAST) return;
    if (cold_room(l, kind, calloc((size_t)((l->w + 3) / 4) * (size_t)((l->h + 3) / 4), block_bytes(kind)))) t->fresh = 1;
}
static Buf* buffers;      /* glwide.h */
/* MiB: levels with pixels, compressed ones, of the first those that have both, buffers */
void sdgl_memory(unsigned* v) {
    size_t n[4] = {0, 0, cold_warm, 0};
    for (int i = 0; i < 256; i++) for (Tex* t = table[i]; t; t = t->next) for (int l = 0; l < ALL_LEVELS(t); l++) { const Level* e = ANY_LEVEL(t, l); if (e->px) n[0] += level_bytes(e) * (size_t)(e->d ? e->d : 1); if (e->blocks) n[1] += (size_t)((e->w + 3) / 4) * (size_t)((e->h + 3) / 4) * block_bytes(e->kind); }
    for (Buf* b = buffers; b; b = b->next) n[3] += b->size; for (int i = 0; i < 4; i++) v[i] = (unsigned)(n[i] >> 20);
}