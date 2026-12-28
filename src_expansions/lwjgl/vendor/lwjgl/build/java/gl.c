/* OpenGL 2.1 in software for LWJGL on SDOS. This file has the quick way for what old games
   draw: two textures, fog, simple light. All the rest is in glwide.h, shaders in glsl.c,
   framebuffer objects in glfbo.h.

   One context, used by one thread at a time (LWJGL sees to that). Everything drawn
   ends up in draw(): arrays, glBegin/glEnd and display lists. The picture is RGBA
   with row 0 at the bottom, as OpenGL has it; sdgl_pixels() hands it to the window.
   glgpu.h lets a graphics card fill the triangles of the quick way.

   Not there (nop.c: calls are accepted and do nothing): evaluators, selection and feedback,
   accumulation, stipple. */
#include <emmintrin.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#include "sdgl.h"

#define UNITS 2     /* textures of the quick way; easy.from says which units they are */
#define VU 3        /* texture coordinates in Vert */
#ifndef XU
#define XU 4        /* of all */
#endif
#ifndef MAX_TEXTURE
#define MAX_TEXTURE 2048
#endif
#define LEVELS 12
#define API __attribute__((visibility("default")))

typedef struct { float m[16]; } Mat;
typedef struct { float p[4], n[3], c[4], t[VU][2]; unsigned char own_color; } Vert;   /* as given */
enum { A_W, A_R, A_G, A_B, A_A, A_FOG, A_S0, A_T0, A_S1, A_T1, ATTRS };
typedef struct { float x, y, z, w, a[ATTRS]; } Out;                                      /* clip space */
typedef struct { float tc[XU][4], sec[4], fog, at[16][4]; int id; } Extra;                       /* of a vertex, when it has more than Vert holds */
typedef struct { int w, h, d; GLenum base; int srgb; uint32_t* px; uint32_t off, used; int from, to, stale; uint16_t slot; unsigned char kind, half, *blocks; } Level; /* from off on: glgpu.h */
/* more: the other five sides of a cube. A depth texture has floats in px. */
typedef struct Tex { GLuint id; struct Tex* next; Level level[LEVELS]; GLenum min, mag, ws, wt, wr, base, cmpfunc, dmode; int cmp, make_mips; float border[4], lodmin, lodmax, ownbias, bias; Level* more; struct Buf* buf; GLenum bufform; int low, most; unsigned char swizzle[4]; int swizzled, drawn, fresh; } Tex;     /* buf: a buffer texture; low, most: GL_TEXTURE_BASE_LEVEL, GL_TEXTURE_MAX_LEVEL */
#define ALL_LEVELS(t) ((t)->more ? 6 * LEVELS : LEVELS)          /* with the other sides of a cube */
#define ANY_LEVEL(t, k) ((k) < LEVELS ? &(t)->level[k] : &(t)->more[(k) - LEVELS])
#define LOW(t) (&(t)->level[(t)->low])     /* what a shader sees as level 0 */
static int last_level(const Tex* t) { int n = t->low; while (n + 1 < LEVELS && n < t->most && t->level[n + 1].px) n++; return n - t->low; }
typedef struct { float ambient[4], diffuse[4], pos[4], specular[4], dir[3], exponent, cutoff, att[3]; int on; } Light;
typedef struct { GLenum func; int ref; GLuint mask, wmask; GLenum fail, zfail, zpass; } Sten;
typedef struct { GLenum f[2], src[2][3], op[2][3]; float scale[2]; } Comb;                /* colour, alpha */
typedef struct { GLenum mode; float obj[4], eye[4]; } Gen;
typedef struct {
    int blend, alpha, depth, cull, fog, light, scissor, normalize, offset_fill, color_material, tex2d[XU];
    GLenum bsrc, bdst, bsrca, bdsta, afunc, dfunc, cullface, front, shade, poly, fogmode, env[XU], cm_mode;
    GLboolean dmask, cmask[4];
    float aref, fogc[4], fogd, fogs, foge, clearc[4], cleard, lw, ps, factor, units, scene[4], m_amb[4], m_dif[4], m_emi[4], envc[XU][4];
    int vp[4], sc[4]; float near_, far_; Light l[8]; GLuint bound[XU]; GLenum mode; int unit; GLuint base;
    float color[4], normal[3], tc[XU][4];
    /* for glwide.h only */
    int stencil, logic, colorsum, sprite, psize_on, ptwoside, twoside, localviewer, sepspec, nodraw, clipon, clearst, texx[XU][3], genon[XU], replace[XU], rvalid; Sten sten[2]; Comb comb[XU]; Gen gen[XU][4]; GLuint boundx[XU][4];
    GLenum logicop, beq[2], fogsrc, pcorner; float bconst[4], lodbias[XU], clipp[6][4], pmin, pmax, pfade, patt[3], m_spec[4], shine, sec[4], fogat, at[16][4], rpos[4], rcolor[4];
} State;
typedef struct Buf { GLuint id; struct Buf* next; unsigned char* data; size_t size, full; GLenum usage, mapped; struct Faces* faces; int row; GLenum rowtype; uint32_t *when, age; } Buf;       /* full: as large as it was made; size: what of it has memory (hold()); row: so many of its numbers are 0 1 2 2 3 0, 4 5 6 6 7 4 ...; -1: not all; when: of each 64 KiB, the time of the last change, if glfetch.h wants to know; age: since when */
typedef struct { int on, size, stride; GLenum type; const unsigned char* p; Buf* buf; } Array;      /* with buf, p is a distance */

static State s; static State attrib[16]; static int attribs;
static struct { Array v, n, c, t[XU], sec, fog; int unit; } arr, carr[16]; static int carrs;
static struct { Array a; int unit, div, place, rel, vs, vd; Buf* vb; size_t vo; } attr[16]; static int attr_on;      /* glVertexAttribPointer; unit: 1 for normalized; place (+ 1) and rel: glVertexAttribBinding (gl4.h), whose places are vb, vo, vs, vd */
static Buf *array_buf, *index_buf, *pack_buf, *unpack_buf, *other_buf[6]; static struct { Buf* buf; size_t at, n; } block_buf[32];     /* glBindBufferRange(GL_UNIFORM_BUFFER) */
static int instance, first_instance, base_vertex, restart_on; static GLuint restart_at;                /* gl3.h */
#define ELEMENT(k, i) (!attr[k].div ? (i) : attr[k].div == 0x7fffffff ? 0 : first_instance + instance / attr[k].div)     /* of attribute k for vertex i */
static void vao_forget(const Buf* b); static int quick_draw(GLenum mode, int n, GLenum type, const void* index, int base); int sdgl_costs_on;      /* 1: what draws cost, 2: also the text of the programs */
static void cost_add(uint64_t t, uint64_t px, int n, int quick_); static uint64_t samples;
static int quick_try(GLenum mode, int n, GLenum type, const void* index, int base) { if (!sdgl_costs_on) return quick_draw(mode, n, type, index, base); uint64_t t = __builtin_ia32_rdtsc(), px = samples; int done = quick_draw(mode, n, type, index, base); if (done) cost_add(t, samples - px, n, 1); return done; }
    
static Mat mv[64], pr[8], tx[XU][8]; static int mvi, pri, txi[XU];
static Tex* table[256]; static Tex *cur[XU], *curx[XU][4];                                /* curx: 1D, 3D, cube, buffer */ static GLuint next_tex = 1; static GLenum error;
static uint32_t* fb; static float* zb; static unsigned char* sb; static int W, H;     /* where drawing goes; sb: the stencil, once it is used */
static int no_target, opaque;                                 /* glfbo.h: nothing can be drawn now; alpha stays 1 */
/* Level.half: the program thinks that this picture is twice as wide and high (glfbo.h); view: .5 while one is drawn to. */
int sdgl_half; static float view = 1; static void all_there(Level* l);
#define FULL_W(l) ((l)->w << (l)->half)
#define FULL_H(l) ((l)->h << (l)->half)
#define VP(k) ((float)s.vp[k] * view)
static int up_align = 4, up_row, up_skipr, up_skipp, pk_align = 4, pk_row, pk_skipr, pk_skipp;
static Vert* batch; static Extra* xbatch; static int extras, xroom, count, room; static GLenum prim; static int inside;

static void fail(GLenum e) { if (!error) error = e; }
static int writes(int k) { return s.cmask[k] && !(k == 3 && opaque); }
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* ---- matrices ---------------------------------------------------------- */
static const Mat identity = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
static Mat mul(const Mat* a, const Mat* b) {
    Mat r;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++)
        r.m[c*4+i] = a->m[i]*b->m[c*4] + a->m[4+i]*b->m[c*4+1] + a->m[8+i]*b->m[c*4+2] + a->m[12+i]*b->m[c*4+3];
    return r;
}
static void apply(const Mat* m, const float* v, float* o) {
    for (int i = 0; i < 4; i++) o[i] = m->m[i]*v[0] + m->m[4+i]*v[1] + m->m[8+i]*v[2] + m->m[12+i]*v[3];
}
static Mat* top(void) { return s.mode == GL_PROJECTION ? &pr[pri] : s.mode == GL_TEXTURE ? &tx[s.unit][txi[s.unit]] : &mv[mvi]; }

/* ---- display lists ----------------------------------------------------- */
typedef struct Op { struct Op* next; int code, n; union { float f[16]; int i[16]; } u; void (*call)(const int*); Extra* x; Vert v[]; } Op;
typedef struct List { GLuint id; struct List* next; Op *first, **last; } List;
static List* lists[1024]; static List* rec; static GLenum rec_mode; static GLuint next_list = 1, list_base; static int depth;
enum { O_DRAW, O_MATRIX, O_LOAD, O_PUSH, O_POP, O_MODE, O_ENABLE, O_BIND, O_COLOR, O_NORMAL, O_CALL, O_BLEND, O_ALPHA, O_DEPTH, O_DMASK,
       O_CMASK, O_SHADE, O_CULL, O_FRONT, O_LINE, O_POINT, O_FOG, O_LIGHT, O_MODEL, O_MATERIAL, O_CMAT, O_ENV, O_TEXPAR, O_CLEAR, O_CLEARC, O_CLEARD,
       O_VIEW, O_SCISSOR, O_OFFSET, O_POLY, O_PATTR, O_APOP, O_TC, O_UNIT, O_BASE, O_RANGE, O_FUNCTION };
static Op* record(int code, int n) {
    Op* o = calloc(1, sizeof(Op) + (size_t)n * sizeof(Vert)); if (!o) { fail(GL_OUT_OF_MEMORY); return 0; }
    o->code = code; o->n = n; *rec->last = o; rec->last = &o->next; return o;
}
/* Puts a call with up to 16 numbers in the list that is being made; true: do not run it now. */
static int put(int code, int kind, int n, const void* data) {
    if (!rec) return 0;
    Op* o = record(code, 0); if (o) { o->n = kind; memcpy(o->u.f, data, (size_t)n * 4); }
    return rec_mode == GL_COMPILE;
}
/* The same for a function that takes its numbers from an array. */
static int put_call(void (*f)(const int*), int n, const int* data) { if (!put(O_FUNCTION, 0, n, data)) { if (rec) ((Op*)((char*)rec->last - offsetof(Op, next)))->call = f; return 0; } ((Op*)((char*)rec->last - offsetof(Op, next)))->call = f; return 1; }
static int bits(float f) { int i; memcpy(&i, &f, 4); return i; }
#define LISTED(f, ...) do { int a_[] = {__VA_ARGS__}; if (put_call(r_##f, sizeof(a_)/4, a_)) return; } while (0)
#define REC_I(code, kind, ...) do { int a_[] = {__VA_ARGS__}; if (put(code, kind, sizeof(a_)/4, a_)) return; } while (0)
#define REC_F(code, kind, ...) do { float a_[] = {__VA_ARGS__}; if (put(code, kind, sizeof(a_)/4, a_)) return; } while (0)

/* ---- pixels ------------------------------------------------------------ */
static int blend_factor(GLenum f, int sc, int sa, int dc, int da, int alpha) {
    switch (f) {
    case GL_ZERO: return 0; case GL_ONE: return 255; case GL_SRC_COLOR: return sc; case GL_ONE_MINUS_SRC_COLOR: return 255 - sc;
    case GL_DST_COLOR: return dc; case GL_ONE_MINUS_DST_COLOR: return 255 - dc; case GL_SRC_ALPHA: return sa; case GL_ONE_MINUS_SRC_ALPHA: return 255 - sa;
    case GL_DST_ALPHA: return da; case GL_ONE_MINUS_DST_ALPHA: return 255 - da; case GL_SRC_ALPHA_SATURATE: return alpha ? 255 : sa < 255 - da ? sa : 255 - da;
    } return 255;
}
static int div255(int x) { x += 128; return (x + (x >> 8)) >> 8; }
static int compare(GLenum f, float a, float b) {
    switch (f) { case GL_NEVER: return 0; case GL_LESS: return a < b; case GL_EQUAL: return a == b; case GL_LEQUAL: return a <= b;
                 case GL_GREATER: return a > b; case GL_NOTEQUAL: return a != b; case GL_GEQUAL: return a >= b; } return 1;
}
static int wrap(int i, int n, GLenum mode) {
    if (mode == GL_REPEAT) { if (!(n & (n - 1))) return i & (n - 1); i %= n; return i < 0 ? i + n : i; }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}
static uint32_t texel(const Tex* t, const Level* l, float u, float v, int linear) {
    if (!linear) return l->px[wrap((int)floorf(v * (float)l->h), l->h, t->wt) * l->w + wrap((int)floorf(u * (float)l->w), l->w, t->ws)];
    float x = u * (float)l->w - .5f, y = v * (float)l->h - .5f, fx = floorf(x), fy = floorf(y); int ix = (int)fx, iy = (int)fy;
    int ax = (int)((x - fx) * 128), ay = (int)((y - fy) * 128), x0 = wrap(ix, l->w, t->ws), x1 = wrap(ix + 1, l->w, t->ws);
    const uint32_t *r0 = l->px + wrap(iy, l->h, t->wt) * l->w, *r1 = l->px + wrap(iy + 1, l->h, t->wt) * l->w; uint32_t out = 0;
    for (int k = 0; k < 32; k += 8) {
        int a = (int)(r0[x0] >> k & 255) * (128 - ax) + (int)(r0[x1] >> k & 255) * ax, b = (int)(r1[x0] >> k & 255) * (128 - ax) + (int)(r1[x1] >> k & 255) * ax;
        out |= (uint32_t)((a * (128 - ay) + b * ay) >> 14) << k;
    }
    return out;
}

typedef struct { Tex* t[UNITS]; const Level* l[UNITS]; int lin[UNITS]; int x0, x1, y0, y1; } Raster;
static Raster ras;
/* What combiners do that this way of drawing can do too: textures that multiply, the alpha
   (1: as it was, 2: the texture's), and between them a tint: color, as much as its alpha says.
   overlay: the tint comes from a texture at unit 1, for each: a colour for every triangle. */
static struct { int tint, alpha[UNITS], from[UNITS], overlay, each; uint32_t color; } easy = {.from = {0, 1}};
static void raster_state(void) {
    ras.x0 = 0; ras.y0 = 0; ras.x1 = W; ras.y1 = H;
    if (s.scissor) { int a = s.sc[0], b = s.sc[1], c = a + s.sc[2], d = b + s.sc[3]; if (view < 1) { a >>= 1; b >>= 1; c = (c + 1) >> 1; d = (d + 1) >> 1; } if (a > 0) ras.x0 = a; if (b > 0) ras.y0 = b; if (c < W) ras.x1 = c; if (d < H) ras.y1 = d; }
    for (int u = 0; u < UNITS; u++) { int k = easy.from[u]; ras.t[u] = s.tex2d[k] && cur[k] && LOW(cur[k])->px ? cur[k] : 0; ras.l[u] = ras.t[u] ? LOW(cur[k]) : 0; }
}
/* Smaller copies of a texture for surfaces that are far away. */
static struct { const Level* l; int linear; } given;        /* by a shader (glquick.h) */
static void choose_level(int u, float area_ratio) {
    if (given.l && !u) { ras.l[0] = given.l; ras.lin[0] = given.linear; return; } Tex* t = ras.t[u]; int n = 0; ras.l[u] = LOW(t); ras.lin[u] = t->mag == GL_LINEAR;
    if (area_ratio <= 1) return;
    ras.lin[u] = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR;
    if (t->min == GL_NEAREST || t->min == GL_LINEAR) return;
    int last = last_level(t); while (area_ratio > 2 && n < last) { area_ratio /= 4; n++; }
    ras.l[u] = LOW(t) + n;
}
/* The usual cases of span(), with the same results: textures that multiply, "over" or no
   blending, all colours written. Colours are four 16-bit numbers. */
static int fast;
static void choose_span(void) {
    fast = s.cmask[0] && s.cmask[1] && s.cmask[2] && writes(3) && (!s.depth || s.dfunc == GL_LEQUAL) && (!s.alpha || s.afunc == GL_GREATER);
    if (s.blend && !(s.bsrc == GL_SRC_ALPHA && s.bdst == GL_ONE_MINUS_SRC_ALPHA && ((s.bsrca == GL_ONE && s.bdsta == GL_ZERO) || (s.bsrca == GL_SRC_ALPHA && s.bdsta == GL_ONE_MINUS_SRC_ALPHA)))) fast = 0;
    for (int u = 0; u < UNITS; u++) { GLenum e = s.env[easy.from[u]]; if (ras.t[u] && ((e != GL_MODULATE && e != GL_COMBINE) || easy.alpha[u])) fast = 0; }
    if (easy.tint) fast = 0;
}
static inline __m128i div255x(__m128i x) { x = _mm_add_epi16(x, _mm_set1_epi16(128)); return _mm_srli_epi16(_mm_add_epi16(x, _mm_srli_epi16(x, 8)), 8); }
static inline int wrap_at(int i, int n, int mask, int repeat) { return repeat && mask ? i & mask : wrap(i, n, repeat ? GL_REPEAT : GL_CLAMP); }
static void span_fast(int y, int x0, int x1, float z, float dz, const float* a, const float* da) {
    uint32_t* c = fb + (size_t)y * (size_t)W + x0; float* d = zb + (size_t)y * (size_t)W + x0; const __m128i zero = _mm_setzero_si128();
    const Level* l[UNITS]; int mx[UNITS], my[UNITS], rx[UNITS], ry[UNITS]; float half[4] = {0}, size[4] = {0}; int textures = 0;
    for (int u = 0; u < UNITS; u++) { l[u] = ras.t[u] ? ras.l[u] : 0; if (!l[u]) continue;
        int w = l[u]->w, h = l[u]->h; textures = 1; mx[u] = w & (w - 1) ? 0 : w - 1; my[u] = h & (h - 1) ? 0 : h - 1; rx[u] = ras.t[u]->ws == GL_REPEAT; ry[u] = ras.t[u]->wt == GL_REPEAT;
        if (rx[u] && w == 1) mx[u] = 0; if (ry[u] && h == 1) my[u] = 0;
        size[2*u] = (float)w; size[2*u+1] = (float)h; if (ras.lin[u]) half[2*u] = half[2*u+1] = .5f; }
    __m128 col = _mm_loadu_ps(a + A_R), dcol = _mm_loadu_ps(da + A_R), tc = _mm_loadu_ps(a + A_S0), dtc = _mm_loadu_ps(da + A_S0), sz = _mm_loadu_ps(size), hf = _mm_loadu_ps(half);
    float q = a[A_W], dq = da[A_W], f = a[A_FOG], df = da[A_FOG]; int aref = s.alpha ? (int)(s.aref * 255 + .5f) : -1, depth = s.depth, write = s.depth && s.dmask, over = s.bsrca == GL_SRC_ALPHA;
    __m128i fogc = _mm_set_epi16(0, 0, 0, 0, 0, (short)(s.fogc[2]*255 + .5f), (short)(s.fogc[1]*255 + .5f), (short)(s.fogc[0]*255 + .5f));
    for (int x = x0; x < x1; x++, c++, d++, z += dz, q += dq, f += df, col = _mm_add_ps(col, dcol), tc = _mm_add_ps(tc, dtc)) {
        if (depth && !(z <= *d)) continue;
        float w = 1.f / q; __m128 ww = _mm_set1_ps(w);
        __m128i v = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(col, ww), _mm_set1_ps(.5f)));
        v = _mm_unpacklo_epi8(_mm_packus_epi16(_mm_packs_epi32(v, v), zero), zero);
        if (textures) {
            __m128 st = _mm_sub_ps(_mm_mul_ps(_mm_mul_ps(tc, ww), sz), hf); __m128i it = _mm_cvttps_epi32(st); it = _mm_add_epi32(it, _mm_castps_si128(_mm_cmplt_ps(st, _mm_cvtepi32_ps(it))));
            int at[4]; _mm_storeu_si128((__m128i*)at, it);
            for (int u = 0; u < UNITS; u++) if (l[u]) {
                const Level* e = l[u]; int i = at[2*u], j = at[2*u+1]; __m128i t; const uint32_t* r0 = e->px + wrap_at(j, e->h, my[u], ry[u]) * e->w; int i0 = wrap_at(i, e->w, mx[u], rx[u]);
                if (!ras.lin[u]) t = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)r0[i0]), zero);
                else {
                    float st4[4]; _mm_storeu_ps(st4, st); int ax = (int)((st4[2*u] - (float)i) * 128), ay = (int)((st4[2*u+1] - (float)j) * 128), i1 = wrap_at(i + 1, e->w, mx[u], rx[u]);
                    const uint32_t* r1 = e->px + wrap_at(j + 1, e->h, my[u], ry[u]) * e->w;
                    __m128i p = _mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)r0[i0]), _mm_cvtsi32_si128((int)r0[i1])), zero), b = _mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)r1[i0]), _mm_cvtsi32_si128((int)r1[i1])), zero);
                    p = _mm_madd_epi16(p, _mm_set1_epi32(((128 - ax) * (128 - ay)) | (ax * (128 - ay)) << 16)); b = _mm_madd_epi16(b, _mm_set1_epi32(((128 - ax) * ay) | (ax * ay) << 16));
                    t = _mm_srli_epi32(_mm_add_epi32(p, b), 14); t = _mm_packs_epi32(t, t);
                }
                v = div255x(_mm_mullo_epi16(v, t));
            }
        }
        int sa = _mm_extract_epi16(v, 3); if (sa <= aref) continue;
        if (s.fog) { int g = (int)(f * w * 256); if (g < 0) g = 0; if (g > 256) g = 256; __m128i k = _mm_set1_epi16((short)g), n = _mm_set1_epi16((short)(256 - g)); k = _mm_insert_epi16(k, 256, 3); v = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(v, k), _mm_mullo_epi16(fogc, n)), 8); }
        if (s.blend && sa != 255) {
            __m128i o = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)*c), zero), k = _mm_set1_epi16((short)sa), n = _mm_set1_epi16((short)(255 - sa));
            v = div255x(_mm_add_epi16(_mm_mullo_epi16(v, k), _mm_mullo_epi16(o, n))); if (!over) v = _mm_insert_epi16(v, sa, 3);
        }
        *c = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v)); if (write) *d = z;
    }
}
static void span(int y, int x0, int x1, float z, float dz, float* a, const float* da) {
    if (fast) { span_fast(y, x0, x1, z, dz, a, da); return; }
    uint32_t* c = fb + (size_t)y * (size_t)W + x0; float* d = zb + (size_t)y * (size_t)W + x0;
    int fog[3] = {(int)(s.fogc[0]*255 + .5f), (int)(s.fogc[1]*255 + .5f), (int)(s.fogc[2]*255 + .5f)}, all = s.cmask[0] && s.cmask[1] && s.cmask[2] && writes(3);
    int aref = (int)(s.aref * 255 + .5f);
    for (int x = x0; x < x1; x++, c++, d++, z += dz) {
        if (!s.depth || (s.dfunc == GL_LEQUAL ? z <= *d : compare(s.dfunc, z, *d))) {
            float w = 1.f / a[A_W]; int v[4];
            for (int k = 0; k < 4; k++) { v[k] = (int)(a[A_R + k] * w + .5f); if (v[k] < 0) v[k] = 0; else if (v[k] > 255) v[k] = 255; }
            for (int u = 0; u < UNITS; u++) {
                if (u && easy.tint) { int m = (int)(easy.color >> 24); for (int k = 0; k < 3; k++) v[k] = div255(v[k] * (255 - m) + (int)(easy.color >> 8*k & 255) * m); }
                if (!ras.t[u]) continue;
                uint32_t t = texel(ras.t[u], ras.l[u], a[A_S0 + 2*u] * w, a[A_T0 + 2*u] * w, ras.lin[u]); int ta = (int)(t >> 24);
                switch (s.env[easy.from[u]]) {
                case GL_REPLACE: for (int k = 0; k < 4; k++) v[k] = (int)(t >> 8*k & 255); break;
                case GL_DECAL: for (int k = 0; k < 3; k++) v[k] = div255((int)(t >> 8*k & 255) * ta + v[k] * (255 - ta)); break;
                case GL_ADD: for (int k = 0; k < 3; k++) { v[k] += (int)(t >> 8*k & 255); if (v[k] > 255) v[k] = 255; } v[3] = div255(v[3] * ta); break;
                case GL_BLEND: for (int k = 0; k < 3; k++) { int m = (int)(t >> 8*k & 255); v[k] = div255(v[k] * (255 - m) + (int)(s.envc[easy.from[u]][k] * 255) * m); } v[3] = div255(v[3] * ta); break;
                default: { int a_ = v[3]; for (int k = 0; k < 4; k++) v[k] = div255(v[k] * (int)(t >> 8*k & 255)); if (easy.alpha[u]) v[3] = easy.alpha[u] == 1 ? a_ : ta; }
                }
            }
            if (!s.alpha || (s.afunc == GL_GREATER ? v[3] > aref : compare(s.afunc, (float)v[3], (float)aref))) {
                if (s.fog) { int f = (int)(a[A_FOG] * w * 256); if (f < 0) f = 0; if (f > 256) f = 256; for (int k = 0; k < 3; k++) v[k] = (v[k] * f + fog[k] * (256 - f)) >> 8; }
                uint32_t old = *c;
                if (s.blend) {
                    int o[4] = {(int)(old & 255), (int)(old >> 8 & 255), (int)(old >> 16 & 255), (int)(old >> 24)}, sa = v[3];
                    if (s.bsrc == GL_SRC_ALPHA && s.bdst == GL_ONE_MINUS_SRC_ALPHA) for (int k = 0; k < 3; k++) v[k] = div255(v[k] * sa + o[k] * (255 - sa));
                    else for (int k = 0; k < 3; k++) { int r = div255(v[k] * blend_factor(s.bsrc, v[k], sa, o[k], o[3], 0) + o[k] * blend_factor(s.bdst, v[k], sa, o[k], o[3], 0)); v[k] = r > 255 ? 255 : r; }
                    int r = div255(sa * blend_factor(s.bsrca, sa, sa, o[3], o[3], 1) + o[3] * blend_factor(s.bdsta, sa, sa, o[3], o[3], 1)); v[3] = r > 255 ? 255 : r;
                }
                uint32_t n = (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16 | (uint32_t)v[3] << 24;
                if (!all) { uint32_t m = (s.cmask[0] ? 0xffu : 0) | (s.cmask[1] ? 0xff00u : 0) | (s.cmask[2] ? 0xff0000u : 0) | (writes(3) ? 0xff000000u : 0); n = (n & m) | (old & ~m); }
                *c = n; if (s.depth && s.dmask) *d = z;
            }
        }
        for (int k = 0; k < ATTRS; k++) a[k] += da[k];
    }
}

/* ---- triangles --------------------------------------------------------- */
typedef struct { float x, y, z, a[ATTRS]; } Scr;
static Scr to_screen(const Out* o) {
    Scr r; float i = 1.f / o->w; r.x = (o->x * i + 1) * .5f * VP(2) + VP(0); r.y = (o->y * i + 1) * .5f * VP(3) + VP(1);
    r.z = (o->z * i + 1) * .5f * (s.far_ - s.near_) + s.near_; __m128 q = _mm_set1_ps(i); r.a[A_W] = i; _mm_storeu_ps(r.a + 1, _mm_mul_ps(_mm_loadu_ps(o->a + 1), q)); _mm_storeu_ps(r.a + 5, _mm_mul_ps(_mm_loadu_ps(o->a + 5), q)); r.a[A_T1] = o->a[A_T1] * i; return r;
}
/* Where the time goes (with -DSDGL_TIMES): one stage at a time, the others stand still meanwhile. */
#ifdef SDGL_TIMES
uint64_t sdgl_time[8], sdgl_count[4]; static uint64_t time_mark; static int time_in;
int sdgl_stage(int n) { uint64_t t = __builtin_ia32_rdtsc(); if (time_mark) sdgl_time[time_in] += t - time_mark; time_mark = t; int old = time_in; time_in = n; return old; }
#define COUNT(k, n) (sdgl_count[k] += (uint64_t)(n))
#else
#define sdgl_stage(n) 0
#define COUNT(k, n) ((void)0)
#endif
enum { T_REST, T_DRAW, T_SORT, T_WAIT, T_READ, T_TEXTURE, T_SHOW };
#include "glgpu.h"
/* Exact for the sizes that triangle() lets through as "small". */
static inline int64_t down_small(int64_t a, int64_t b) { double q = (double)a / (double)b; int64_t i = (int64_t)q; return i - ((double)i > q); }
static int64_t down(int64_t a, int64_t b) { int64_t q = a / b; return q * b > a ? q - 1 : q; }   /* b > 0 */
static int flat_triangle(const Scr* p, const int64_t* X, const int64_t* Y, int y0, int y1, const float* dx, const float* dy, float z, int level_z);      /* glwide.h */
static void triangle(const Scr* p, const Scr* q, const Scr* r) {
    if (gpu) { Scr t[3] = {*p, *q, *r}; if (gpu_polygon(t, 3)) return; }
    float area = (q->x - p->x) * (r->y - p->y) - (r->x - p->x) * (q->y - p->y);
    if (!(area != 0) || !isfinite(area)) return;
    if (area < 0) { const Scr* t = q; q = r; r = t; area = -area; }
    const Scr* v[3] = {p, q, r}; int64_t X[3], Y[3];
    for (int i = 0; i < 3; i++) { if (fabsf(v[i]->x) > 1e6f || fabsf(v[i]->y) > 1e6f) return; X[i] = lrintf(v[i]->x * 256); Y[i] = lrintf(v[i]->y * 256); }
    int small = 1; for (int i = 0; i < 3; i++) if (fabsf(v[i]->x) > 4096 || fabsf(v[i]->y) > 4096) small = 0;
    int64_t lo = Y[0], hi = Y[0]; for (int i = 1; i < 3; i++) { if (Y[i] < lo) lo = Y[i]; if (Y[i] > hi) hi = Y[i]; }
    int y0 = (int)down(lo + 127, 256), y1 = (int)down(hi + 127, 256) + 1; if (y0 < ras.y0) y0 = ras.y0; if (y1 > ras.y1) y1 = ras.y1; if (y0 >= y1) return;
    /* Every value is a plane over the screen: value at p plus slopes. */
    float ia = 1.f / area, ex = q->x - p->x, ey = q->y - p->y, fx = r->x - p->x, fy = r->y - p->y, dx[ATTRS], dy[ATTRS];
    for (int k = 0; k < ATTRS; k++) { float a = q->a[k] - p->a[k], b = r->a[k] - p->a[k]; dx[k] = (a * fy - b * ey) * ia; dy[k] = (b * ex - a * fx) * ia; }
    float za = q->z - p->z, zq = r->z - p->z, zx = (za * fy - zq * ey) * ia, zy = (zq * ex - za * fx) * ia, zo = 0;
    if (s.offset_fill) { float m = fabsf(zx) > fabsf(zy) ? fabsf(zx) : fabsf(zy); zo = m * s.factor + s.units * (1.f / 16777216.f); }
    for (int u = 0; u < UNITS; u++) if (ras.t[u]) {
        float s0[3], t0[3]; for (int i = 0; i < 3; i++) { float w = 1.f / v[i]->a[A_W]; s0[i] = v[i]->a[A_S0+2*u] * w; t0[i] = v[i]->a[A_T0+2*u] * w; }
        float ta = fabsf((s0[1]-s0[0]) * (t0[2]-t0[0]) - (s0[2]-s0[0]) * (t0[1]-t0[0])) * (float)LOW(ras.t[u])->w * (float)LOW(ras.t[u])->h; choose_level(u, ta * ia);
    }
    if (fast && flat_triangle(p, X, Y, y0, y1, dx, dy, p->z + zo, zx == 0 && zy == 0)) return;
    for (int y = y0; y < y1; y++) {
        int64_t left = ras.x0, right = ras.x1 - 1, cy = ((int64_t)y << 8) + 128;
        for (int i = 0; i < 3 && left <= right; i++) {
            int j = i == 2 ? 0 : i + 1; int64_t ax = X[j] - X[i], ay = Y[j] - Y[i];
            /* inside: ax*(cy-Yi) - ay*(cx-Xi) > 0, or = 0 on a left or top edge */
            int64_t e = ax * (cy - Y[i]) + ay * X[i] - (ay < 0 || (!ay && ax < 0) ? 0 : 1);      /* e - ay*cx >= 0 */
            if (!ay) { if (e < 0) right = left - 1; continue; }
            if (ay > 0) { int64_t m = ((small ? down_small(e, ay) : down(e, ay)) - 128) >> 8; if (m < right) right = m; }
            else { int64_t m = -(((small ? down_small(e, -ay) : down(e, -ay)) + 128) >> 8); if (m > left) left = m; }
        }
        if (left > right) continue;
        float a[ATTRS], ox = (float)left + .5f - p->x, oy = (float)y + .5f - p->y;
        for (int k = 0; k < ATTRS; k++) a[k] = p->a[k] + dx[k] * ox + dy[k] * oy;
        span(y, (int)left, (int)right + 1, p->z + zx * ox + zy * oy + zo, zx, a, dx);
    }
}
static float plane(const Out* o, int i) { switch (i) { case 0: return o->w + o->x; case 1: return o->w - o->x; case 2: return o->w + o->y; case 3: return o->w - o->y; case 4: return o->w + o->z; } return o->w - o->z; }
static Out between(const Out* a, const Out* b, float t) {
    Out r; float *x = &r.x; const float *p = &a->x, *q = &b->x; for (size_t i = 0; i < sizeof(Out) / 4; i++) x[i] = p[i] + (q[i] - p[i]) * t; return r;
}
static int clip(Out* v, int n) {
    Out t[16];
    for (int p = 0; p < 6; p++) {
        int out = 0, m = 0; for (int i = 0; i < n; i++) out |= plane(&v[i], p) < 0;
        if (!out) continue;
        for (int i = 0; i < n; i++) { const Out *a = &v[i], *b = &v[i + 1 == n ? 0 : i + 1]; float da = plane(a, p), db = plane(b, p);
            if (da >= 0) t[m++] = *a;
            if ((da >= 0) != (db >= 0)) t[m++] = between(a, b, da / (da - db)); }
        if (m < 3) return 0;
        memcpy(v, t, (size_t)m * sizeof(Out)); n = m;
    }
    return n;
}
static void quad_between(Scr a, Scr b, float width) {
    float x = b.x - a.x, y = b.y - a.y, l = sqrtf(x*x + y*y); if (l < 1e-6f) { x = 1; y = 0; l = 1; }
    float nx = -y / l * width * .5f, ny = x / l * width * .5f; Scr c = a, d = b;
    a.x += nx; a.y += ny; c.x -= nx; c.y -= ny; b.x += nx; b.y += ny; d.x -= nx; d.y -= ny; triangle(&a, &c, &b); triangle(&b, &c, &d);
}
static void line(const Out* a, const Out* b) {
    Out p = *a, q = *b;
    for (int i = 0; i < 6; i++) { float da = plane(&p, i), db = plane(&q, i); if (da < 0 && db < 0) return; if (da < 0) p = between(&p, &q, da / (da - db)); else if (db < 0) q = between(&p, &q, da / (da - db)); }
    if (p.w <= 0 || q.w <= 0) return;
    quad_between(to_screen(&p), to_screen(&q), s.lw * view < 1 ? 1 : s.lw * view);
}
static void point(const Out* a) {
    for (int i = 0; i < 6; i++) if (plane(a, i) < 0) return;
    if (a->w <= 0) return;
    Scr p = to_screen(a), q = p; float w = s.ps * view < 1 ? 1 : s.ps * view; p.x -= w * .5f; q.x += w * .5f; quad_between(p, q, w);
}
static inline int outside(const Out* o) { __m128 v = _mm_loadu_ps(&o->x), w = _mm_shuffle_ps(v, v, 0xff); return (_mm_movemask_ps(_mm_cmplt_ps(v, _mm_xor_ps(w, _mm_set1_ps(-0.f)))) & 7) | (_mm_movemask_ps(_mm_cmpgt_ps(v, w)) & 7) << 3; }
/* Orientation from the clip coordinates, so that it also holds behind the eye. */
static int is_front(const Out* t, int n) {
    float area = 0; for (int i = 1; i + 1 < n; i++) { const Out *a = &t[0], *b = &t[i], *d = &t[i+1];
        area += a->x * (b->y * d->w - d->y * b->w) - b->x * (a->y * d->w - d->y * a->w) + d->x * (a->y * b->w - b->y * a->w); }
    return (area > 0) == (s.front == GL_CCW);
}
static int culled(const Out* t, int n) { return s.cull && (s.cullface == GL_FRONT_AND_BACK || (s.cullface == GL_FRONT) == is_front(t, n)); }
/* Needs only the positions. */
static int hidden(const Out* t, int n) { int all = 63; for (int i = 0; i < n; i++) all &= outside(&t[i]); return all || culled(t, n); }
static void polygon(const Out* v, int n) {      /* 3 or 4 corners, last one gives the flat colour */
    Out t[16]; Scr c[16]; memcpy(t, v, (size_t)n * sizeof(Out));
    if (s.shade == GL_FLAT) for (int i = 0; i < n; i++) memcpy(t[i].a + A_R, v[n-1].a + A_R, 16);
    if (s.cull || s.poly != GL_FILL) {
        if (culled(t, n)) return;
        if (s.poly == GL_LINE) { for (int i = 0; i < n; i++) line(&t[i], &t[i + 1 == n ? 0 : i + 1]); return; }
        if (s.poly == GL_POINT) { for (int i = 0; i < n; i++) point(&t[i]); return; }
    }
    int any = 0; for (int i = 0; i < n; i++) any |= outside(&t[i]); if (any) n = clip(t, n); if (n < 3) return;
    for (int i = 0; i < n; i++) { if (t[i].w <= 0) return; c[i] = to_screen(&t[i]); }
    for (int i = gpu ? gpu_polygon(c, n) + 1 : 1; i + 1 < n; i++) triangle(&c[0], &c[i], &c[i+1]);
}

/* ---- vertices ---------------------------------------------------------- */
static void shade_vertex(const Vert* v, const float* eye, const float* color, Out* o) {
    if (!s.light) { for (int k = 0; k < 4; k++) o->a[A_R+k] = clamp01(color[k]) * 255; return; }
    const float *m = mv[mvi].m, *n = v->n; float e[3];
    /* Normals use the inverse transposed matrix: its rows are the cross products of the columns. */
    float a = m[5]*m[10] - m[6]*m[9], b = m[6]*m[8] - m[4]*m[10], c = m[4]*m[9] - m[5]*m[8], det = m[0]*a + m[1]*b + m[2]*c; if (det == 0) det = 1;
    e[0] = (a*n[0] + (m[2]*m[9] - m[1]*m[10])*n[1] + (m[1]*m[6] - m[2]*m[5])*n[2]) / det;
    e[1] = (b*n[0] + (m[0]*m[10] - m[2]*m[8])*n[1] + (m[2]*m[4] - m[0]*m[6])*n[2]) / det;
    e[2] = (c*n[0] + (m[1]*m[8] - m[0]*m[9])*n[1] + (m[0]*m[5] - m[1]*m[4])*n[2]) / det;
    if (s.normalize) { float l = sqrtf(e[0]*e[0] + e[1]*e[1] + e[2]*e[2]); if (l > 0) { e[0] /= l; e[1] /= l; e[2] /= l; } }
    const float* amb = s.color_material && s.cm_mode != GL_DIFFUSE && s.cm_mode != GL_EMISSION ? color : s.m_amb;
    const float* dif = s.color_material && s.cm_mode != GL_AMBIENT && s.cm_mode != GL_EMISSION ? color : s.m_dif; float r[3];
    for (int k = 0; k < 3; k++) r[k] = s.m_emi[k] + amb[k] * s.scene[k];
    for (int i = 0; i < 8; i++) if (s.l[i].on) {
        const Light* l = &s.l[i]; float d[3] = {l->pos[0], l->pos[1], l->pos[2]}; if (l->pos[3] != 0) for (int k = 0; k < 3; k++) d[k] = d[k] / l->pos[3] - eye[k];
        float q = sqrtf(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]), dot = q > 0 ? (d[0]*e[0] + d[1]*e[1] + d[2]*e[2]) / q : 0; if (dot < 0) dot = 0;
        for (int k = 0; k < 3; k++) r[k] += l->ambient[k] * amb[k] + dot * l->diffuse[k] * dif[k];
    }
    for (int k = 0; k < 3; k++) o->a[A_R+k] = clamp01(r[k]) * 255;
    o->a[A_A] = clamp01(dif[3]) * 255;
}
static Mat both; static int plain_tx[UNITS];       /* set by draw() */
static void position(const Vert* v, Out* o) {
    const float *m = both.m, *p = v->p;
    _mm_storeu_ps(&o->x, _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(m), _mm_set1_ps(p[0])), _mm_mul_ps(_mm_loadu_ps(m + 4), _mm_set1_ps(p[1]))),
                                    _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(m + 8), _mm_set1_ps(p[2])), _mm_mul_ps(_mm_loadu_ps(m + 12), _mm_set1_ps(p[3])))));
}
static void attributes(const Vert* v, Out* to) {
    float eye[4] = {0}, t[4], c[4]; if (s.light || s.fog) apply(&mv[mvi], v->p, eye); to->a[A_W] = 1;
    shade_vertex(v, eye, v->own_color ? v->c : s.color, to); to->a[A_FOG] = 1;
#define o (*to)
    if (s.fog) { float z = fabsf(eye[2]), f = s.fogmode == GL_LINEAR ? (s.foge - z) / (s.foge - s.fogs) : s.fogmode == GL_EXP ? expf(-s.fogd * z) : expf(-(s.fogd * z) * (s.fogd * z)); o.a[A_FOG] = clamp01(f); }
    for (int u = 0; u < UNITS; u++) { int f = easy.from[u]; t[0] = v->t[f][0]; t[1] = v->t[f][1]; t[2] = 0; t[3] = 1;
        if (ras.t[u] && plain_tx[u]) { c[0] = t[0]; c[1] = t[1]; } else if (ras.t[u]) { apply(&tx[f][txi[f]], t, c); if (c[3] != 0 && c[3] != 1) { c[0] /= c[3]; c[1] /= c[3]; } } else c[0] = c[1] = 0;
        o.a[A_S0+2*u] = c[0]; o.a[A_T0+2*u] = c[1]; }
#undef o
}
static Out* outs; static int outs_room;
static int wide_needed(GLenum mode, const Vert* v, int n); static int is_overlay(void); static void overlay_at(const Vert* v); static void wide_draw(GLenum mode, const Vert* v, const Extra* x, int n);
static int prepare(void) {
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 0;
    choose_span(); gpu_state(); both = mul(&pr[pri], &mv[mvi]); for (int u = 0; u < UNITS; u++) { int f = easy.from[u]; plain_tx[u] = !memcmp(&tx[f][txi[f]], &identity, sizeof(Mat)); } return 1;
}
static void draw_all(GLenum mode, const Vert* v, const Extra* x, int n) {
    if (!fb || n <= 0) return;
    if (wide_needed(mode, v, n)) { wide_draw(mode, v, x, n); return; }
    if (n > outs_room) { Out* o = realloc(outs, (size_t)n * sizeof(Out)); if (!o) { fail(GL_OUT_OF_MEMORY); return; } outs = o; outs_room = n; }
    if (!prepare()) return;
    for (int i = 0; i < n; i++) position(&v[i], &outs[i]);
    if (mode == GL_QUADS || mode == GL_TRIANGLES) {       /* most of a scene faces away or lies outside */
        int k = mode == GL_QUADS ? 4 : 3;
        for (int i = 0; i + k <= n; i += k) if (!hidden(&outs[i], k)) { if (easy.each) { overlay_at(&v[i]); now_state[RGL_S_TINT] = easy.color; } for (int j = i; j < i + k; j++) attributes(&v[j], &outs[j]); polygon(&outs[i], k); }
        return;
    }
    for (int i = 0; i < n; i++) attributes(&v[i], &outs[i]);
    const Out* o = outs; Out q[4];
#define THREE(a, b, c) do { q[0] = o[a]; q[1] = o[b]; q[2] = o[c]; polygon(q, 3); } while (0)
    switch (mode) {
    case GL_POINTS: for (int i = 0; i < n; i++) point(&o[i]); break;
    case GL_LINES: for (int i = 0; i + 1 < n; i += 2) line(&o[i], &o[i+1]); break;
    case GL_LINE_STRIP: case GL_LINE_LOOP: for (int i = 0; i + 1 < n; i++) line(&o[i], &o[i+1]); if (mode == GL_LINE_LOOP && n > 2) line(&o[n-1], &o[0]); break;

    case GL_TRIANGLE_STRIP: for (int i = 0; i + 2 < n; i++) { if (i & 1) THREE(i+1, i, i+2); else THREE(i, i+1, i+2); } break;
    case GL_TRIANGLE_FAN: case GL_POLYGON: for (int i = 1; i + 1 < n; i++) THREE(0, i, i+1); break;
    case GL_QUAD_STRIP: for (int i = 0; i + 3 < n; i += 2) { q[0] = o[i]; q[1] = o[i+1]; q[2] = o[i+3]; q[3] = o[i+2]; polygon(q, 4); } break;
    default: fail(GL_INVALID_ENUM);
    }
}
static void draw(GLenum mode, const Vert* v, const Extra* x, int n) { if (no_target) { fail(GL_INVALID_FRAMEBUFFER_OPERATION); return; } int was = sdgl_stage(T_DRAW); draw_all(mode, v, x, n); COUNT(0, n); (void)was; (void)sdgl_stage(was); }
static void fill_extra(Extra* x) { memcpy(x->tc, s.tc, sizeof(x->tc)); memcpy(x->sec, s.sec, 16); x->fog = s.fogat; memcpy(x->at, s.at, sizeof(x->at)); }
static int extra_room(void) { int r = xroom ? xroom * 2 : 1024; while (r <= count) r *= 2; Extra* x = realloc(xbatch, (size_t)r * sizeof(Extra)); if (!x) { fail(GL_OUT_OF_MEMORY); return 0; } xbatch = x; xroom = r; return 1; }
/* From here on the vertices of this glBegin differ in more than Vert holds. */
static void start_extra(void) {
    if (count >= xroom && !extra_room()) return;
    for (int i = 0; i < count; i++) { fill_extra(&xbatch[i]); for (int u = 0; u < VU; u++) { float* t = xbatch[i].tc[u]; t[0] = batch[i].t[u][0]; t[1] = batch[i].t[u][1]; t[2] = 0; t[3] = 1; } } extras = 1;
}
static Vert* add(void) {
    if (count == room) { int r = room ? room * 2 : 4096; Vert* b = realloc(batch, (size_t)r * sizeof(Vert)); if (!b) { fail(GL_OUT_OF_MEMORY); return 0; } batch = b; room = r; }
    if (extras) { if (count >= xroom && !extra_room()) return 0; fill_extra(&xbatch[count]); }
    return &batch[count++];
}
static void finish(GLenum mode) {
    if (rec) { Op* o = record(O_DRAW, count); if (o) { o->u.i[0] = (int)mode; memcpy(o->v, batch, (size_t)count * sizeof(Vert)); if (extras && count) { if ((o->x = malloc((size_t)count * sizeof(Extra)))) memcpy(o->x, xbatch, (size_t)count * sizeof(Extra)); else fail(GL_OUT_OF_MEMORY); } } }
    if (!rec || rec_mode == GL_COMPILE_AND_EXECUTE) draw(mode, batch, extras ? xbatch : 0, count);
    count = extras = 0;
}
static int color_given;     /* since the list began: vertices without one take the colour at the time of the call */
static void present(Vert* v) {
    memcpy(v->n, s.normal, 12); memcpy(v->c, s.color, 16); v->own_color = !rec || color_given;
    for (int u = 0; u < VU; u++) { const float* t = s.tc[u]; if (t[3] == 1 || t[3] == 0) { v->t[u][0] = t[0]; v->t[u][1] = t[1]; } else { v->t[u][0] = t[0] / t[3]; v->t[u][1] = t[1] / t[3]; } }
}
static void vertex(float x, float y, float z, float w) {
    if (!inside) return;
    Vert* v = add(); if (!v) return;
    v->p[0] = x; v->p[1] = y; v->p[2] = z; v->p[3] = w; present(v);
}
API void glBegin(GLenum mode) { if (inside) { fail(GL_INVALID_OPERATION); return; } prim = mode; inside = 1; count = extras = 0; }
API void glEnd(void) { if (!inside) { fail(GL_INVALID_OPERATION); return; } inside = 0; finish(prim); }
API void glVertex2f(GLfloat x, GLfloat y) { vertex(x, y, 0, 1); }
API void glVertex2d(GLdouble x, GLdouble y) { vertex((float)x, (float)y, 0, 1); }
API void glVertex2i(GLint x, GLint y) { vertex((float)x, (float)y, 0, 1); }
API void glVertex3f(GLfloat x, GLfloat y, GLfloat z) { vertex(x, y, z, 1); }
API void glVertex3d(GLdouble x, GLdouble y, GLdouble z) { vertex((float)x, (float)y, (float)z, 1); }
API void glVertex3i(GLint x, GLint y, GLint z) { vertex((float)x, (float)y, (float)z, 1); }
API void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w) { vertex(x, y, z, w); }
API void glVertex4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w) { vertex((float)x, (float)y, (float)z, (float)w); }
API void glVertex4i(GLint x, GLint y, GLint z, GLint w) { vertex((float)x, (float)y, (float)z, (float)w); }

/* Current colour, normal and texture coordinates change while a list is made, too:
   the vertices after them need them. Outside glBegin they are also put in the list. */
static void color(float r, float g, float b, float a) {
    float c[4] = {r, g, b, a};
    if (rec) { color_given = 1; if (!inside) put(O_COLOR, 0, 4, c); }
    memcpy(s.color, c, 16);
}
API void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { color(r, g, b, a); }
API void glColor3f(GLfloat r, GLfloat g, GLfloat b) { color(r, g, b, 1); }
API void glColor4d(GLdouble r, GLdouble g, GLdouble b, GLdouble a) { color((float)r, (float)g, (float)b, (float)a); }
API void glColor3d(GLdouble r, GLdouble g, GLdouble b) { color((float)r, (float)g, (float)b, 1); }
API void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { color(r / 255.f, g / 255.f, b / 255.f, a / 255.f); }
API void glColor3ub(GLubyte r, GLubyte g, GLubyte b) { color(r / 255.f, g / 255.f, b / 255.f, 1); }
API void glColor4b(GLbyte r, GLbyte g, GLbyte b, GLbyte a) { color((float)(2*r+1) / 255.f, (float)(2*g+1) / 255.f, (float)(2*b+1) / 255.f, (float)(2*a+1) / 255.f); }
API void glColor3b(GLbyte r, GLbyte g, GLbyte b) { glColor4b(r, g, b, 127); }
static void normal(float x, float y, float z) { float n[3] = {x, y, z}; if (rec && !inside) put(O_NORMAL, 0, 3, n); memcpy(s.normal, n, 12); }
API void glNormal3f(GLfloat x, GLfloat y, GLfloat z) { normal(x, y, z); }
API void glNormal3d(GLdouble x, GLdouble y, GLdouble z) { normal((float)x, (float)y, (float)z); }
API void glNormal3b(GLbyte x, GLbyte y, GLbyte z) { normal((float)x / 127.f, (float)y / 127.f, (float)z / 127.f); }
API void glNormal3i(GLint x, GLint y, GLint z) { normal((float)x / 2147483647.f, (float)y / 2147483647.f, (float)z / 2147483647.f); }
static void coord(GLenum unit, float a, float b, float c, float d) {
    unsigned u = unit - GL_TEXTURE0; if (u >= XU) return; float t[4] = {a, b, c, d}; if (rec && !inside) put(O_TC, (int)u, 4, t);
    if (inside && !extras && (u >= VU || c != 0 || d != 1)) start_extra(); memcpy(s.tc[u], t, 16);
}
#define COORDS(x, t) \
    API void glTexCoord1##x(t a) { coord(GL_TEXTURE0, (float)a, 0, 0, 1); } API void glTexCoord2##x(t a, t b) { coord(GL_TEXTURE0, (float)a, (float)b, 0, 1); } \
    API void glTexCoord3##x(t a, t b, t c) { coord(GL_TEXTURE0, (float)a, (float)b, (float)c, 1); } API void glTexCoord4##x(t a, t b, t c, t d) { coord(GL_TEXTURE0, (float)a, (float)b, (float)c, (float)d); }
#define UNIT_COORDS(x, t) \
    API void glMultiTexCoord1##x##ARB(GLenum u, t a) { coord(u, (float)a, 0, 0, 1); } API void glMultiTexCoord2##x##ARB(GLenum u, t a, t b) { coord(u, (float)a, (float)b, 0, 1); } \
    API void glMultiTexCoord3##x##ARB(GLenum u, t a, t b, t c) { coord(u, (float)a, (float)b, (float)c, 1); } API void glMultiTexCoord4##x##ARB(GLenum u, t a, t b, t c, t d) { coord(u, (float)a, (float)b, (float)c, (float)d); }
COORDS(f, GLfloat) COORDS(d, GLdouble) UNIT_COORDS(f, GLfloat) UNIT_COORDS(d, GLdouble) UNIT_COORDS(i, GLint) UNIT_COORDS(s, GLshort)

/* ---- vertex arrays ----------------------------------------------------- */
static int type_size(GLenum t) { switch (t) { case GL_BYTE: case GL_UNSIGNED_BYTE: return 1; case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: return 2; case GL_DOUBLE: return 8; } return 4; }
static void fetch(const Array* a, int i, float* o, int unit_range) {
    int bytes = a->size * type_size(a->type); const unsigned char* p = a->p + (ptrdiff_t)i * (a->stride ? a->stride : bytes);
    if (a->buf) { size_t at_ = (size_t)p; if (!a->buf->data || at_ > a->buf->size || a->buf->size - at_ < (size_t)bytes) return; p = a->buf->data + at_; } else if (!a->p) return;
    for (int k = 0; k < a->size && k < 4; k++) switch (a->type) {
        case GL_FLOAT: { float f; memcpy(&f, p + 4*k, 4); o[k] = f; break; } case GL_DOUBLE: { double f; memcpy(&f, p + 8*k, 8); o[k] = (float)f; break; }
        case GL_UNSIGNED_BYTE: o[k] = unit_range ? p[k] / 255.f : p[k]; break; case GL_BYTE: o[k] = unit_range ? (float)(signed char)p[k] / 127.f : (float)(signed char)p[k]; break;
        case GL_SHORT: { short f; memcpy(&f, p + 2*k, 2); o[k] = unit_range ? (float)f / 32767.f : (float)f; break; } case GL_UNSIGNED_SHORT: { unsigned short f; memcpy(&f, p + 2*k, 2); o[k] = unit_range ? f / 65535.f : f; break; }
        case GL_INT: { int f; memcpy(&f, p + 4*k, 4); o[k] = unit_range ? (float)f / 2147483647.f : (float)f; break; } case GL_UNSIGNED_INT: { unsigned f; memcpy(&f, p + 4*k, 4); o[k] = unit_range ? (float)f / 4294967295.f : (float)f; break; }
    }
}
static void extra_element(int i, Extra* x);
static int program_on(void);
static void extra_arrays(void) { int more = attr_on || program_on() || arr.sec.on || arr.fog.on; for (int u = 0; u < XU; u++) more |= arr.t[u].on && (u >= VU || arr.t[u].size > 2); if (more && !extras) start_extra(); }
static void read_element(int i, Vert* v) {
    v->p[0] = v->p[1] = v->p[2] = 0; v->p[3] = 1; present(v);
    if (attr_on & 1) fetch(&attr[0].a, i, v->p, attr[0].unit); else fetch(&arr.v, i, v->p, 0); if (arr.n.on) fetch(&arr.n, i, v->n, 1); if (arr.c.on) { v->c[3] = 1; fetch(&arr.c, i, v->c, 1); v->own_color = 1; }
    for (int u = 0; u < VU; u++) if (arr.t[u].on) { float t[4] = {0, 0, 0, 1}; fetch(&arr.t[u], i, t, 0); if (t[3] != 0 && t[3] != 1) { t[0] /= t[3]; t[1] /= t[3]; } v->t[u][0] = t[0]; v->t[u][1] = t[1]; }
}
static void element(int i) {
    Vert* v = add(); if (!v) return;
    if (extras) extra_element(i, &xbatch[count - 1]);
    read_element(i, v);
}
/* Are elements first to first + n - 1 all there? */
static int covers(const Array* a, int first, int n) {
    if (!a->on) return 1; if (!a->buf) return a->p != 0;
    size_t bytes = (size_t)(a->size * type_size(a->type)), step = a->stride ? (size_t)a->stride : bytes, at_ = (size_t)a->p, size = a->buf->data ? a->buf->size : 0;
    return first >= 0 && at_ <= size && bytes <= size - at_ && (size_t)(first + (n - 1)) <= (size - at_ - bytes) / step;
}
#include "glfaces.h"
/* Scenery: most of it faces away or lies outside, and only its places are read. 0: not for this way. */
static int draw_direct(GLenum mode, int first, int n) {
    int k = mode == GL_QUADS ? 4 : 3; const Array* a = &arr.v;
    if ((mode != GL_QUADS && mode != GL_TRIANGLES) || rec || attr_on || arr.sec.on || arr.fog.on || !a->on || a->size != 3 || a->type != GL_FLOAT || n < k || first > 0x7fffffff - n || !fb || no_target) return 0;
    if (!covers(a, first, n) || !covers(&arr.n, first, n) || !covers(&arr.c, first, n)) return 0;
    for (int u = 0; u < XU; u++) if (!covers(&arr.t[u], first, n) || (arr.t[u].on && (u >= VU || arr.t[u].size > 2))) return 0;
    if (is_overlay() || wide_needed(mode, 0, 0)) return 0;
    int was = sdgl_stage(T_DRAW); (void)was; COUNT(0, n); if (!prepare()) { (void)sdgl_stage(was); return 1; }
    const unsigned char* p = (a->buf ? a->buf->data + (size_t)a->p : a->p) + (ptrdiff_t)first * (a->stride ? a->stride : 12); int step = a->stride ? a->stride : 12;
    __m128 m0 = _mm_loadu_ps(both.m), m1 = _mm_loadu_ps(both.m + 4), m2 = _mm_loadu_ps(both.m + 8), m3 = _mm_loadu_ps(both.m + 12);
    Loader l; int easy_corners = loader(&l, first); struct Faces* faces = a->buf && !a->buf->mapped ? faces_of(a->buf, p, step, k, n / k) : 0; View view; if (faces) look_from(&view);
    for (int i = 0, seen = 255; i + k <= n; i += k) {
        if (faces) { int f = i / k; if (!(f & 7)) seen = in_sight(faces, f >> 3, &view); if (!(seen >> (f & 7))) { i = ((f | 7) * k); continue; } if (!(seen >> (f & 7) & 1)) continue; }
        const unsigned char* at_ = p + (ptrdiff_t)i * step; Out q[4]; for (int j = 0; j < k; j++, at_ += step) { float f[3]; memcpy(f, at_, 12); _mm_storeu_ps(&q[j].x, _mm_add_ps(_mm_add_ps(_mm_mul_ps(m0, _mm_set1_ps(f[0])), _mm_mul_ps(m1, _mm_set1_ps(f[1]))), _mm_add_ps(_mm_mul_ps(m2, _mm_set1_ps(f[2])), m3))); }
        if (hidden(q, k)) continue;
        for (int j = 0; j < k; j++) { if (easy_corners) load_corner(&l, i + j, p + (ptrdiff_t)(i + j) * step, &q[j]); else { Vert v; read_element(first + i + j, &v); attributes(&v, &q[j]); } } polygon(q, k);
    }
    (void)sdgl_stage(was); return 1;
}
static int samplers_in(void); static void samplers_out(int* in);
#define SAMPLERS int sam_ __attribute__((cleanup(samplers_out))) = samplers_in(); (void)sam_       /* gl3.h */
API void glDrawArrays(GLenum mode, GLint first, GLsizei n) {
    if (n < 0) { fail(GL_INVALID_VALUE); return; } if ((!arr.v.on && !(attr_on & 1) && !program_on()) || inside) return;
    SAMPLERS; if (quick_try(mode, n, 0, 0, first) || draw_direct(mode, first, n)) return;
    count = extras = 0; extra_arrays(); for (int i = 0; i < n; i++) element(first + i); finish(mode);
}
static int hold(Buf* b, size_t end);
API void glDrawElements(GLenum mode, GLsizei n, GLenum type, const void* p) {
    if (n < 0) { fail(GL_INVALID_VALUE); return; } if ((!arr.v.on && !(attr_on & 1) && !program_on()) || inside) return; const void* given = p;
    if (index_buf) { size_t at_ = (size_t)p; if (!index_buf->data || at_ > index_buf->full || (index_buf->full - at_) / (size_t)type_size(type) < (size_t)n) { fail(GL_INVALID_OPERATION); return; } if (!hold(index_buf, at_ + (size_t)n * (size_t)type_size(type))) return; p = index_buf->data + at_; } else if (!p) return;
#define NUMBER(i) (type == GL_UNSIGNED_BYTE ? ((const GLubyte*)p)[i] : type == GL_UNSIGNED_SHORT ? ((const GLushort*)p)[i] : ((const GLuint*)p)[i])
    if (restart_on) { int from = 0; restart_on = 0; for (int i = 0; i <= n; i++) if (i == n || NUMBER(i) == restart_at) { if (i > from) glDrawElements(mode, i - from, type, (const char*)given + (size_t)from * (size_t)type_size(type)); from = i + 1; } restart_on = 1; return; }
    SAMPLERS; if (quick_try(mode, n, type, p, base_vertex)) return;
    count = extras = 0; extra_arrays(); for (int i = 0; i < n; i++) element(base_vertex + (int)NUMBER(i)); finish(mode);
}
API void glArrayElement(GLint i) { if (inside && (arr.v.on || attr_on & 1)) { extra_arrays(); element(i); } }
static void set(Array* a, int size, GLenum type, int stride, const void* p) { if (stride < 0 || size < 1 || size > 4) { fail(GL_INVALID_VALUE); return; } a->size = size; a->type = type; a->stride = stride; a->p = p; a->buf = array_buf; }
API void glVertexPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.v, n, t, st, p); }
API void glNormalPointer(GLenum t, GLsizei st, const void* p) { set(&arr.n, 3, t, st, p); }
API void glColorPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.c, n, t, st, p); }
API void glTexCoordPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.t[arr.unit], n, t, st, p); }
static void client(GLenum a, int on) { switch (a) { case GL_VERTEX_ARRAY: arr.v.on = on; break; case GL_NORMAL_ARRAY: arr.n.on = on; break; case GL_COLOR_ARRAY: arr.c.on = on; break; case GL_TEXTURE_COORD_ARRAY: arr.t[arr.unit].on = on; break; case GL_SECONDARY_COLOR_ARRAY: arr.sec.on = on; break; case GL_FOG_COORDINATE_ARRAY: arr.fog.on = on; break; } }
API void glEnableClientState(GLenum a) { client(a, 1); }
API void glDisableClientState(GLenum a) { client(a, 0); }
API void glClientActiveTextureARB(GLenum u) { if (u - GL_TEXTURE0 < XU) arr.unit = (int)(u - GL_TEXTURE0); else fail(GL_INVALID_ENUM); }
API void glPushClientAttrib(GLbitfield m) { (void)m; if (carrs < 16) memcpy(&carr[carrs++], &arr, sizeof(arr)); else fail(GL_STACK_OVERFLOW); }
API void glPopClientAttrib(void) { if (carrs) memcpy(&arr, &carr[--carrs], sizeof(arr)); else fail(GL_STACK_UNDERFLOW); }

/* ---- matrix calls ------------------------------------------------------ */
static void times(const Mat* m) { if (put(O_MATRIX, 0, 16, m->m)) return; Mat* t = top(); *t = mul(t, m); }
API void glMatrixMode(GLenum m) { REC_I(O_MODE, 0, (int)m); if (m != GL_MODELVIEW && m != GL_PROJECTION && m != GL_TEXTURE) { fail(GL_INVALID_ENUM); return; } s.mode = m; }
API void glLoadMatrixf(const GLfloat* m) { if (put(O_LOAD, 0, 16, m)) return; memcpy(top(), m, 64); }
API void glLoadIdentity(void) { glLoadMatrixf(identity.m); }
API void glLoadMatrixd(const GLdouble* m) { float f[16]; for (int i = 0; i < 16; i++) f[i] = (float)m[i]; glLoadMatrixf(f); }
API void glMultMatrixf(const GLfloat* m) { Mat t; memcpy(&t, m, 64); times(&t); }
API void glMultMatrixd(const GLdouble* m) { Mat t; for (int i = 0; i < 16; i++) t.m[i] = (float)m[i]; times(&t); }
API void glTranslatef(GLfloat x, GLfloat y, GLfloat z) { Mat t = identity; t.m[12] = x; t.m[13] = y; t.m[14] = z; times(&t); }
API void glTranslated(GLdouble x, GLdouble y, GLdouble z) { glTranslatef((float)x, (float)y, (float)z); }
API void glScalef(GLfloat x, GLfloat y, GLfloat z) { Mat t = identity; t.m[0] = x; t.m[5] = y; t.m[10] = z; times(&t); }
API void glScaled(GLdouble x, GLdouble y, GLdouble z) { glScalef((float)x, (float)y, (float)z); }
API void glRotatef(GLfloat deg, GLfloat x, GLfloat y, GLfloat z) {
    float l = sqrtf(x*x + y*y + z*z), a = deg * 0.017453292519943295f, c = cosf(a), n = sinf(a), k = 1 - c; if (l == 0) return; x /= l; y /= l; z /= l;
    Mat t = {{x*x*k+c, y*x*k+z*n, x*z*k-y*n, 0, x*y*k-z*n, y*y*k+c, y*z*k+x*n, 0, x*z*k+y*n, y*z*k-x*n, z*z*k+c, 0, 0, 0, 0, 1}}; times(&t);
}
API void glRotated(GLdouble a, GLdouble x, GLdouble y, GLdouble z) { glRotatef((float)a, (float)x, (float)y, (float)z); }
API void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f) {
    if (l == r || b == t || n == f) { fail(GL_INVALID_VALUE); return; }
    Mat m = identity; m.m[0] = (float)(2/(r-l)); m.m[5] = (float)(2/(t-b)); m.m[10] = (float)(-2/(f-n)); m.m[12] = (float)(-(r+l)/(r-l)); m.m[13] = (float)(-(t+b)/(t-b)); m.m[14] = (float)(-(f+n)/(f-n)); times(&m);
}
API void glFrustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f) {
    if (l == r || b == t || n <= 0 || f <= 0 || n == f) { fail(GL_INVALID_VALUE); return; }
    Mat m = {{(float)(2*n/(r-l)), 0, 0, 0, 0, (float)(2*n/(t-b)), 0, 0, (float)((r+l)/(r-l)), (float)((t+b)/(t-b)), (float)(-(f+n)/(f-n)), -1, 0, 0, (float)(-2*f*n/(f-n)), 0}}; times(&m);
}
API void glPushMatrix(void) {
    REC_I(O_PUSH, 0, 0);
    if (s.mode == GL_PROJECTION) { if (pri < 7) { pr[pri+1] = pr[pri]; pri++; return; } } else if (s.mode == GL_TEXTURE) { int* i = &txi[s.unit]; if (*i < 7) { tx[s.unit][*i+1] = tx[s.unit][*i]; ++*i; return; } }
    else if (mvi < 63) { mv[mvi+1] = mv[mvi]; mvi++; return; }
    fail(GL_STACK_OVERFLOW);
}
API void glPopMatrix(void) { REC_I(O_POP, 0, 0); int* i = s.mode == GL_PROJECTION ? &pri : s.mode == GL_TEXTURE ? &txi[s.unit] : &mvi; if (*i) --*i; else fail(GL_STACK_UNDERFLOW); }

/* ---- state ------------------------------------------------------------- */
static int* flag(GLenum c) {
    switch (c) { case GL_BLEND: return &s.blend; case GL_ALPHA_TEST: return &s.alpha; case GL_DEPTH_TEST: return &s.depth; case GL_CULL_FACE: return &s.cull; case GL_FOG: return &s.fog;
    case GL_LIGHTING: return &s.light; case GL_SCISSOR_TEST: return &s.scissor; case GL_NORMALIZE: case 0x803A /* GL_RESCALE_NORMAL */: return &s.normalize; case GL_POLYGON_OFFSET_FILL: return &s.offset_fill;
    case GL_COLOR_MATERIAL: return &s.color_material; case GL_TEXTURE_2D: return &s.tex2d[s.unit];
    case GL_TEXTURE_1D: return &s.texx[s.unit][0]; case GL_TEXTURE_3D: return &s.texx[s.unit][1]; case GL_TEXTURE_CUBE_MAP: return &s.texx[s.unit][2]; case GL_STENCIL_TEST: return &s.stencil; case GL_COLOR_LOGIC_OP: return &s.logic; case GL_COLOR_SUM: return &s.colorsum;
    case GL_POINT_SPRITE: return &s.sprite; case GL_VERTEX_PROGRAM_POINT_SIZE: return &s.psize_on; case GL_VERTEX_PROGRAM_TWO_SIDE: return &s.ptwoside; }
    return c >= GL_LIGHT0 && c < GL_LIGHT0 + 8 ? &s.l[c - GL_LIGHT0].on : 0;
}
static int* flag_bit(GLenum c, int* b) { if (c - GL_CLIP_PLANE0 < 6) { *b = 1 << (c - GL_CLIP_PLANE0); return &s.clipon; } if (c - GL_TEXTURE_GEN_S < 4) { *b = 1 << (c - GL_TEXTURE_GEN_S); return &s.genon[s.unit]; } return 0; }
static void able(GLenum c, int on) { REC_I(O_ENABLE, on, (int)c); if (c == GL_PRIMITIVE_RESTART) { restart_on = on; return; } int* f = flag(c); if (f) *f = on; int b; if ((f = flag_bit(c, &b))) *f = on ? *f | b : *f & ~b; }
API void glEnable(GLenum c) { able(c, 1); }
API void glDisable(GLenum c) { able(c, 0); }
API GLboolean glIsEnabled(GLenum c) { int b, *f = flag(c); if (f) return *f != 0; if ((f = flag_bit(c, &b))) return (*f & b) != 0; return c == GL_SECONDARY_COLOR_ARRAY ? arr.sec.on : c == GL_FOG_COORDINATE_ARRAY ? arr.fog.on : c == GL_VERTEX_ARRAY ? arr.v.on : c == GL_NORMAL_ARRAY ? arr.n.on : c == GL_COLOR_ARRAY ? arr.c.on : c == GL_TEXTURE_COORD_ARRAY ? arr.t[arr.unit].on : 0; }
API void glBlendFuncSeparateEXT(GLenum a, GLenum b, GLenum c, GLenum d) { REC_I(O_BLEND, 0, (int)a, (int)b, (int)c, (int)d); s.bsrc = a; s.bdst = b; s.bsrca = c; s.bdsta = d; }
API void glBlendFunc(GLenum a, GLenum b) { glBlendFuncSeparateEXT(a, b, a, b); }
API void glAlphaFunc(GLenum f, GLfloat r) { REC_F(O_ALPHA, (int)f, r); s.afunc = f; s.aref = clamp01(r); }
API void glDepthFunc(GLenum f) { REC_I(O_DEPTH, 0, (int)f); s.dfunc = f; }
API void glDepthMask(GLboolean on) { REC_I(O_DMASK, 0, on); s.dmask = on; }
API void glDepthRange(GLdouble n, GLdouble f) { REC_F(O_RANGE, 0, (float)n, (float)f); s.near_ = clamp01((float)n); s.far_ = clamp01((float)f); }
API void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { REC_I(O_CMASK, 0, r, g, b, a); s.cmask[0] = r; s.cmask[1] = g; s.cmask[2] = b; s.cmask[3] = a; }
API void glShadeModel(GLenum m) { REC_I(O_SHADE, 0, (int)m); s.shade = m; }
API void glCullFace(GLenum m) { REC_I(O_CULL, 0, (int)m); s.cullface = m; }
API void glFrontFace(GLenum m) { REC_I(O_FRONT, 0, (int)m); s.front = m; }
API void glLineWidth(GLfloat w) { REC_F(O_LINE, 0, w); if (w <= 0) { fail(GL_INVALID_VALUE); return; } s.lw = w; }
API void glPointSize(GLfloat w) { REC_F(O_POINT, 0, w); if (w <= 0) { fail(GL_INVALID_VALUE); return; } s.ps = w; }
API void glPolygonOffset(GLfloat f, GLfloat u) { REC_F(O_OFFSET, 0, f, u); s.factor = f; s.units = u; }
API void glPolygonMode(GLenum face, GLenum m) { REC_I(O_POLY, 0, (int)face, (int)m); s.poly = m; }
API void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { REC_I(O_VIEW, 0, x, y, w, h); if (w < 0 || h < 0) { fail(GL_INVALID_VALUE); return; } s.vp[0] = x; s.vp[1] = y; s.vp[2] = w; s.vp[3] = h; }
API void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { REC_I(O_SCISSOR, 0, x, y, w, h); if (w < 0 || h < 0) { fail(GL_INVALID_VALUE); return; } s.sc[0] = x; s.sc[1] = y; s.sc[2] = w; s.sc[3] = h; }
API void glFogfv(GLenum p, const GLfloat* v) {
    float f[4] = {v[0], p == GL_FOG_COLOR ? v[1] : 0, p == GL_FOG_COLOR ? v[2] : 0, p == GL_FOG_COLOR ? v[3] : 0}; if (put(O_FOG, (int)p, 4, f)) return;
    switch (p) { case GL_FOG_COLOR: for (int k = 0; k < 4; k++) s.fogc[k] = clamp01(f[k]); break; case GL_FOG_MODE: s.fogmode = (GLenum)f[0]; break; case GL_FOG_DENSITY: s.fogd = f[0]; break; case GL_FOG_START: s.fogs = f[0]; break; case GL_FOG_END: s.foge = f[0]; break; case GL_FOG_COORDINATE_SOURCE: s.fogsrc = (GLenum)f[0]; break; }
}
API void glFogf(GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glFogfv(p, f); }
API void glFogi(GLenum p, GLint v) { glFogf(p, (float)v); }
API void glFogiv(GLenum p, const GLint* v) { float f[4]; for (int k = 0; k < (p == GL_FOG_COLOR ? 4 : 1); k++) f[k] = p == GL_FOG_COLOR ? (float)v[k] / 2147483647.f : (float)v[k]; glFogfv(p, f); }
static int light_numbers(GLenum p) { return p == GL_SPOT_DIRECTION ? 3 : p == GL_AMBIENT || p == GL_DIFFUSE || p == GL_SPECULAR || p == GL_POSITION || p == GL_EMISSION || p == GL_AMBIENT_AND_DIFFUSE || p == GL_LIGHT_MODEL_AMBIENT ? 4 : 1; }
API void glLightfv(GLenum l, GLenum p, const GLfloat* v) {
    int i = (int)(l - GL_LIGHT0); if (i < 0 || i > 7) { fail(GL_INVALID_ENUM); return; } float f[4] = {0}; memcpy(f, v, (size_t)light_numbers(p) * 4);
    if (put(O_LIGHT, i << 16 | (int)p, 4, f)) return; Light* q = &s.l[i];
    switch (p) { case GL_AMBIENT: memcpy(q->ambient, f, 16); break; case GL_DIFFUSE: memcpy(q->diffuse, f, 16); break; case GL_SPECULAR: memcpy(q->specular, f, 16); break; case GL_POSITION: apply(&mv[mvi], f, q->pos); break; case GL_SPOT_DIRECTION: { float d[4]; f[3] = 0; apply(&mv[mvi], f, d); memcpy(q->dir, d, 12); break; }
    case GL_SPOT_EXPONENT: q->exponent = f[0]; break; case GL_SPOT_CUTOFF: q->cutoff = f[0]; break; case GL_CONSTANT_ATTENUATION: q->att[0] = f[0]; break; case GL_LINEAR_ATTENUATION: q->att[1] = f[0]; break; case GL_QUADRATIC_ATTENUATION: q->att[2] = f[0]; break; default: fail(GL_INVALID_ENUM); }
}
API void glLightModelfv(GLenum p, const GLfloat* v) {
    float f[4] = {0}; memcpy(f, v, (size_t)light_numbers(p) * 4); if (put(O_MODEL, (int)p, 4, f)) return;
    switch (p) { case GL_LIGHT_MODEL_AMBIENT: memcpy(s.scene, f, 16); break; case GL_LIGHT_MODEL_LOCAL_VIEWER: s.localviewer = f[0] != 0; break; case GL_LIGHT_MODEL_TWO_SIDE: s.twoside = f[0] != 0; break; case GL_LIGHT_MODEL_COLOR_CONTROL: s.sepspec = (GLenum)f[0] == GL_SEPARATE_SPECULAR_COLOR; break; }
}
API void glMaterialfv(GLenum face, GLenum p, const GLfloat* v) {
    if (face == GL_BACK) return; float f[4] = {0}; memcpy(f, v, (size_t)light_numbers(p) * 4); if (put(O_MATERIAL, (int)p, 4, f)) return;
    if (p == GL_AMBIENT || p == GL_AMBIENT_AND_DIFFUSE) memcpy(s.m_amb, f, 16); if (p == GL_DIFFUSE || p == GL_AMBIENT_AND_DIFFUSE) memcpy(s.m_dif, f, 16); if (p == GL_EMISSION) memcpy(s.m_emi, f, 16); if (p == GL_SPECULAR) memcpy(s.m_spec, f, 16); if (p == GL_SHININESS) s.shine = f[0];
}
static void numbers(GLenum p, const GLint* v, float* f) { int n = light_numbers(p); for (int i = 0; i < 4; i++) f[i] = i >= n ? 0 : n == 4 && p != GL_POSITION ? (float)v[i] / 2147483647.f : (float)v[i]; }
API void glLightf(GLenum l, GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glLightfv(l, p, f); }
API void glLighti(GLenum l, GLenum p, GLint v) { glLightf(l, p, (float)v); }
API void glLightiv(GLenum l, GLenum p, const GLint* v) { float f[4]; numbers(p, v, f); glLightfv(l, p, f); }
API void glLightModelf(GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glLightModelfv(p, f); }
API void glLightModeli(GLenum p, GLint v) { glLightModelf(p, (float)v); }
API void glLightModeliv(GLenum p, const GLint* v) { float f[4]; numbers(p, v, f); glLightModelfv(p, f); }
API void glMaterialf(GLenum c, GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glMaterialfv(c, p, f); }
API void glMateriali(GLenum c, GLenum p, GLint v) { glMaterialf(c, p, (float)v); }
API void glMaterialiv(GLenum c, GLenum p, const GLint* v) { float f[4]; numbers(p, v, f); glMaterialfv(c, p, f); }
API void glGetLightfv(GLenum l, GLenum p, GLfloat* v) { if (l - GL_LIGHT0 > 7) { fail(GL_INVALID_ENUM); return; } const Light* q = &s.l[l - GL_LIGHT0]; memcpy(v, p == GL_AMBIENT ? q->ambient : p == GL_DIFFUSE ? q->diffuse : p == GL_SPECULAR ? q->specular : p == GL_POSITION ? q->pos : p == GL_SPOT_DIRECTION ? q->dir : p == GL_SPOT_EXPONENT ? &q->exponent : p == GL_SPOT_CUTOFF ? &q->cutoff : &q->att[p == GL_LINEAR_ATTENUATION ? 1 : p == GL_QUADRATIC_ATTENUATION ? 2 : 0], (size_t)light_numbers(p) * 4); }
API void glGetLightiv(GLenum l, GLenum p, GLint* v) { float f[4]; glGetLightfv(l, p, f); for (int i = 0; i < light_numbers(p); i++) v[i] = (GLint)(light_numbers(p) == 4 && p != GL_POSITION ? f[i] * 2147483647.f : f[i]); }
API void glGetMaterialfv(GLenum face, GLenum p, GLfloat* v) { (void)face; memcpy(v, p == GL_AMBIENT ? s.m_amb : p == GL_DIFFUSE ? s.m_dif : p == GL_SPECULAR ? s.m_spec : p == GL_EMISSION ? s.m_emi : &s.shine, (size_t)light_numbers(p) * 4); }
API void glGetMaterialiv(GLenum face, GLenum p, GLint* v) { float f[4]; glGetMaterialfv(face, p, f); for (int i = 0; i < light_numbers(p); i++) v[i] = (GLint)(light_numbers(p) == 4 ? f[i] * 2147483647.f : f[i]); }
API void glColorMaterial(GLenum face, GLenum m) { REC_I(O_CMAT, 0, (int)face, (int)m); s.cm_mode = m; }
API void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { REC_F(O_CLEARC, 0, r, g, b, a); s.clearc[0] = clamp01(r); s.clearc[1] = clamp01(g); s.clearc[2] = clamp01(b); s.clearc[3] = clamp01(a); }
API void glClearDepth(GLdouble d) { REC_F(O_CLEARD, 0, (float)d); s.cleard = clamp01((float)d); }
static void fill(void* to, int n, uint32_t v) {
    char* p = to; __m128i k = _mm_set1_epi32((int)v); for (; n >= 4; n -= 4, p += 16) _mm_storeu_si128((__m128i*)p, k);
    for (; n > 0; n--, p += 4) memcpy(p, &v, 4);
}
static void clear_stencil(void);
API void glClear(GLbitfield m) {
    REC_I(O_CLEAR, 0, (int)m); if (!fb) return; if (no_target) { fail(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    raster_state(); uint32_t c = 0, keep = 0; for (int k = 0; k < 4; k++) { c |= (uint32_t)(s.clearc[k] * 255 + .5f) << 8*k; if (!writes(k)) keep |= 0xffu << 8*k; }
    if (m & GL_STENCIL_BUFFER_BIT) clear_stencil();
    if (gpu_clear(c, (m & GL_COLOR_BUFFER_BIT ? 1 : 0) | (m & GL_DEPTH_BUFFER_BIT && s.dmask ? 2 : 0))) return;
    for (int y = ras.y0; y < ras.y1; y++) {
        uint32_t* p = fb + (size_t)y * (size_t)W; float* d = zb + (size_t)y * (size_t)W;
        if (m & GL_COLOR_BUFFER_BIT) { if (!keep) fill(p + ras.x0, ras.x1 - ras.x0, c); else for (int x = ras.x0; x < ras.x1; x++) p[x] = (c & ~keep) | (p[x] & keep); }
        if (m & GL_DEPTH_BUFFER_BIT && s.dmask) { uint32_t z; memcpy(&z, &s.cleard, 4); fill(d + ras.x0, ras.x1 - ras.x0, z); }
    }
}
/* All state is kept whatever the mask says; what the mask leaves out is put back from the present. */
API void glPushAttrib(GLbitfield m) { REC_I(O_PATTR, 0, (int)m); if (attribs == 16) { fail(GL_STACK_OVERFLOW); return; } s.base = m; attrib[attribs++] = s; }
static void rebind(void);
API void glPopAttrib(void) {
    REC_I(O_APOP, 0, 0); if (!attribs) { fail(GL_STACK_UNDERFLOW); return; }
    State o = attrib[--attribs], n = s; GLbitfield m = o.base; int e = (m & GL_ENABLE_BIT) != 0;
#define TAKE(f) memcpy(&n.f, &o.f, sizeof(n.f))
    if (m & GL_CURRENT_BIT) { TAKE(color); TAKE(normal); TAKE(tc); TAKE(sec); TAKE(fogat); TAKE(at); TAKE(rpos); TAKE(rcolor); TAKE(rvalid); } if (m & GL_VIEWPORT_BIT) { TAKE(vp); TAKE(near_); TAKE(far_); } if (m & GL_TRANSFORM_BIT) { TAKE(mode); TAKE(clipp); } if (e || m & GL_TRANSFORM_BIT) TAKE(clipon);
    if (m & GL_COLOR_BUFFER_BIT) { TAKE(bsrc); TAKE(bdst); TAKE(bsrca); TAKE(bdsta); TAKE(afunc); TAKE(aref); TAKE(cmask); TAKE(clearc); TAKE(beq); TAKE(bconst); TAKE(logicop); TAKE(nodraw); } if (e || m & GL_COLOR_BUFFER_BIT) { TAKE(blend); TAKE(alpha); TAKE(logic); }
    if (m & GL_STENCIL_BUFFER_BIT) { TAKE(sten); TAKE(clearst); } if (e || m & GL_STENCIL_BUFFER_BIT) TAKE(stencil); if (e) { TAKE(psize_on); TAKE(ptwoside); }
    if (m & GL_DEPTH_BUFFER_BIT) { TAKE(dfunc); TAKE(dmask); TAKE(cleard); } if (e || m & GL_DEPTH_BUFFER_BIT) TAKE(depth);
    if (m & GL_POLYGON_BIT) { TAKE(cullface); TAKE(front); TAKE(poly); TAKE(factor); TAKE(units); } if (e || m & GL_POLYGON_BIT) { TAKE(cull); TAKE(offset_fill); }
    if (m & GL_FOG_BIT) { TAKE(fogmode); TAKE(fogc); TAKE(fogd); TAKE(fogs); TAKE(foge); TAKE(fogsrc); } if (e || m & GL_FOG_BIT) { TAKE(fog); TAKE(colorsum); }
    if (m & GL_LIGHTING_BIT) { TAKE(shade); TAKE(cm_mode); TAKE(scene); TAKE(m_amb); TAKE(m_dif); TAKE(m_emi); TAKE(l); TAKE(m_spec); TAKE(shine); TAKE(twoside); TAKE(localviewer); TAKE(sepspec); } if (e || m & GL_LIGHTING_BIT) { TAKE(light); TAKE(color_material); for (int i = 0; i < 8; i++) TAKE(l[i].on); }
    if (m & GL_SCISSOR_BIT) TAKE(sc); if (e || m & GL_SCISSOR_BIT) TAKE(scissor); if (m & GL_LINE_BIT) TAKE(lw); if (m & GL_POINT_BIT) { TAKE(ps); TAKE(pmin); TAKE(pmax); TAKE(pfade); TAKE(patt); TAKE(pcorner); TAKE(replace); } if (e || m & GL_POINT_BIT) TAKE(sprite); if (e) TAKE(normalize);
    if (m & GL_TEXTURE_BIT) { TAKE(bound); TAKE(boundx); TAKE(unit); TAKE(env); TAKE(envc); TAKE(comb); TAKE(gen); TAKE(lodbias); } if (e || m & GL_TEXTURE_BIT) { TAKE(tex2d); TAKE(texx); TAKE(genon); }
    s = n; rebind();
}

/* ---- textures ---------------------------------------------------------- */
static Tex* texture(GLuint id, int make) {
    Tex** p = &table[id & 255]; while (*p && (*p)->id != id) p = &(*p)->next;
    if (!*p && make && (*p = calloc(1, sizeof(Tex)))) { Tex* t = *p; t->id = id; t->min = GL_NEAREST_MIPMAP_LINEAR; t->mag = GL_LINEAR; t->ws = t->wt = t->wr = GL_REPEAT; t->cmpfunc = GL_LEQUAL; t->dmode = GL_LUMINANCE; t->lodmin = -1000; t->lodmax = 1000; t->most = 1000; }
    return *p;
}
/* Texture 0 is another one for each kind. */
static GLuint own_id(GLuint id, int kind) { return id ? id : 0xfffffff0u + (GLuint)kind; }
static void rebind(void) { for (int u = 0; u < XU; u++) { cur[u] = texture(s.bound[u], 1); for (int k = 0; k < 4; k++) curx[u][k] = texture(own_id(s.boundx[u][k], k), 1); } }
static int kind_of(GLenum t) { return t == GL_TEXTURE_1D ? 0 : t == GL_TEXTURE_3D ? 1 : t == GL_TEXTURE_CUBE_MAP || t - GL_TEXTURE_CUBE_MAP_POSITIVE_X < 6 ? 2 : t == GL_TEXTURE_BUFFER ? 3 : -1; }
static Tex* target_tex(GLenum t, int* face) { *face = 0; if (t == GL_TEXTURE_2D) return cur[s.unit]; int k = kind_of(t); if (k < 0) return 0; if (t - GL_TEXTURE_CUBE_MAP_POSITIVE_X < 6) *face = (int)(t - GL_TEXTURE_CUBE_MAP_POSITIVE_X); return curx[s.unit][k]; }
/* Compressed textures that wait: glcold.h */
#ifdef SDGL_COLD
static void cold_own(const Tex* t, Level* l), cold_drop(Level* l), cold_units(void), cold_next(void);
#else
#define cold_own(t, l) ((void)0)
#define cold_drop(l) ((void)0)
#define cold_next() ((void)0)
#endif
static Level* level_raw(Tex* t, int face, int level, int make) { if (!face) return &t->level[level]; if (!t->more && make) t->more = calloc(5 * LEVELS, sizeof(Level)); return t->more ? &t->more[(face - 1) * LEVELS + level] : 0; }
static Level* level_of(Tex* t, int face, int level, int make) { Level* l = level_raw(t, face, level, make); if (l && l->blocks) cold_own(t, l); return l; }
API void glGenTextures(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) { while (!next_tex || texture(next_tex, 0)) next_tex++; id[i] = next_tex++; } }
API void glBindTexture(GLenum target, GLuint id) { REC_I(O_BIND, 0, (int)target, (int)id); if (target != GL_TEXTURE_2D) { int k = kind_of(target); if (k < 0) { fail(GL_INVALID_ENUM); return; } s.boundx[s.unit][k] = id; curx[s.unit][k] = texture(own_id(id, k), 1); return; } s.bound[s.unit] = id; cur[s.unit] = texture(id, 1); }
API void glDeleteTextures(GLsizei n, const GLuint* id) {
    for (int i = 0; i < n; i++) { const Tex* t = id[i] ? texture(id[i], 0) : 0; if (t) fbo_forget_texture(t); }
    for (int i = 0; i < n; i++) { if (!id[i]) continue; Tex** p = &table[id[i] & 255]; while (*p && (*p)->id != id[i]) p = &(*p)->next;
        if (*p) { Tex* t = *p; *p = t->next; for (int l = 0; l < LEVELS; l++) { gpu_forget(&t->level[l]); cold_drop(&t->level[l]); free(t->level[l].px); } if (t->more) for (int l = 0; l < 5 * LEVELS; l++) { gpu_forget(&t->more[l]); cold_drop(&t->more[l]); free(t->more[l].px); } free(t->more); free(t); } for (int u = 0; u < XU; u++) { if (s.bound[u] == id[i]) s.bound[u] = 0; for (int k = 0; k < 4; k++) if (s.boundx[u][k] == id[i]) s.boundx[u][k] = 0; } }
    rebind();
}
API GLboolean glIsTexture(GLuint id) { return id && texture(id, 0) != 0; }
API void glActiveTextureARB(GLenum u) { REC_I(O_UNIT, 0, (int)u); if (u - GL_TEXTURE0 < XU) s.unit = (int)(u - GL_TEXTURE0); else fail(GL_INVALID_ENUM); }
static void swizzle(GLenum target, int from, int n, const GLint* v);
API void glTexParameteri(GLenum target, GLenum p, GLint v) {
    if (p - GL_TEXTURE_SWIZZLE_R < 4) { swizzle(target, (int)(p - GL_TEXTURE_SWIZZLE_R), 1, &v); return; }
    REC_I(O_TEXPAR, 0, (int)target, (int)p, v); int face; Tex* t = target_tex(target, &face); if (!t) return;
    switch (p) { case GL_TEXTURE_MIN_FILTER: t->min = (GLenum)v; break; case GL_TEXTURE_MAG_FILTER: t->mag = (GLenum)v; break; case GL_TEXTURE_WRAP_S: t->ws = (GLenum)v; break; case GL_TEXTURE_WRAP_T: t->wt = (GLenum)v; break; case GL_TEXTURE_WRAP_R: t->wr = (GLenum)v; break;
    case GL_TEXTURE_COMPARE_MODE: t->cmp = v == GL_COMPARE_R_TO_TEXTURE; break; case GL_TEXTURE_COMPARE_FUNC: t->cmpfunc = (GLenum)v; break; case GL_DEPTH_TEXTURE_MODE: t->dmode = (GLenum)v; break; case GL_GENERATE_MIPMAP: t->make_mips = v != 0; break;
    case GL_TEXTURE_BASE_LEVEL: if (v < 0) fail(GL_INVALID_VALUE); else t->low = v < LEVELS ? v : LEVELS - 1; break; case GL_TEXTURE_MAX_LEVEL: if (v < 0) fail(GL_INVALID_VALUE); else t->most = v; break; }
}
static void r_tex_number(const int* i);
static void tex_number(GLenum target, GLenum p, const float* v) { int a[] = {(int)target, (int)p, bits(v[0]), bits(v[1]), bits(v[2]), bits(v[3])}, face; if (put_call(r_tex_number, 6, a)) return; Tex* t = target_tex(target, &face); if (!t) return; if (p == GL_TEXTURE_BORDER_COLOR) memcpy(t->border, v, 16); else if (p == GL_TEXTURE_MIN_LOD) t->lodmin = v[0]; else if (p == GL_TEXTURE_MAX_LOD) t->lodmax = v[0]; else if (p == GL_TEXTURE_LOD_BIAS) t->ownbias = v[0]; }
static void r_tex_number(const int* i) { tex_number((GLenum)i[0], (GLenum)i[1], (const float*)i + 2); }
API void glTexParameterf(GLenum t, GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; if (p == GL_TEXTURE_MIN_LOD || p == GL_TEXTURE_MAX_LOD || p == GL_TEXTURE_LOD_BIAS) tex_number(t, p, f); else glTexParameteri(t, p, (GLint)v); }
API void glTexParameteriv(GLenum t, GLenum p, const GLint* v) { if (p == GL_TEXTURE_SWIZZLE_RGBA) { swizzle(t, 0, 4, v); return; } if (p != GL_TEXTURE_BORDER_COLOR) glTexParameteri(t, p, *v); else { float f[4]; for (int i = 0; i < 4; i++) f[i] = clamp01((float)v[i] / 2147483647.f); tex_number(t, p, f); } }
API void glTexParameterfv(GLenum t, GLenum p, const GLfloat* v) { if (p != GL_TEXTURE_BORDER_COLOR) glTexParameterf(t, p, *v); else { float f[4]; for (int i = 0; i < 4; i++) f[i] = clamp01(v[i]); tex_number(t, p, f); } }
static int combiner(GLenum p, float v);
API void glTexEnvfv(GLenum target, GLenum p, const GLfloat* v) {
    if (target != GL_TEXTURE_ENV && target != GL_TEXTURE_FILTER_CONTROL && target != GL_POINT_SPRITE) { fail(GL_INVALID_ENUM); return; }
    float f[4] = {v[0], p == GL_TEXTURE_ENV_COLOR ? v[1] : 0, p == GL_TEXTURE_ENV_COLOR ? v[2] : 0, p == GL_TEXTURE_ENV_COLOR ? v[3] : 0}; if (put(O_ENV, (int)p, 4, f)) return;
    if (p == GL_TEXTURE_ENV_MODE) s.env[s.unit] = (GLenum)f[0]; else if (p == GL_TEXTURE_LOD_BIAS) s.lodbias[s.unit] = f[0]; else if (p == GL_COORD_REPLACE) s.replace[s.unit] = f[0] != 0; else if (p != GL_TEXTURE_ENV_COLOR) { if (!combiner(p, f[0])) fail(GL_INVALID_ENUM); } else for (int k = 0; k < 4; k++) s.envc[s.unit][k] = clamp01(f[k]);
}
API void glTexEnvf(GLenum t, GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glTexEnvfv(t, p, f); }
API void glTexEnvi(GLenum t, GLenum p, GLint v) { glTexEnvf(t, p, (float)v); }
API void glTexEnviv(GLenum t, GLenum p, const GLint* v) { float f[4] = {(float)v[0], 0, 0, 0}; if (p == GL_TEXTURE_ENV_COLOR) for (int i = 0; i < 4; i++) f[i] = (float)v[i] / 2147483647.f; glTexEnvfv(t, p, f); }

static int parts(GLenum f) { switch (f) { case GL_RGBA: case GL_BGRA: return 4; case GL_RGB: case GL_BGR: return 3; case GL_LUMINANCE_ALPHA: case GL_RG: return 2; } return 1; }
/* Bytes of a type that holds a whole pixel, or 0. */
static const struct { GLenum t; signed char bytes, turned, n[4]; } packs[] = {{GL_UNSIGNED_INT_8_8_8_8, 4, 0, {8,8,8,8}}, {GL_UNSIGNED_INT_8_8_8_8_REV, 4, 1, {8,8,8,8}}, {GL_UNSIGNED_BYTE_3_3_2, 1, 0, {3,3,2,0}}, {GL_UNSIGNED_BYTE_2_3_3_REV, 1, 1, {3,3,2,0}}, {GL_UNSIGNED_SHORT_5_6_5, 2, 0, {5,6,5,0}}, {GL_UNSIGNED_SHORT_5_6_5_REV, 2, 1, {5,6,5,0}},
    {GL_UNSIGNED_SHORT_4_4_4_4, 2, 0, {4,4,4,4}}, {GL_UNSIGNED_SHORT_4_4_4_4_REV, 2, 1, {4,4,4,4}}, {GL_UNSIGNED_SHORT_5_5_5_1, 2, 0, {5,5,5,1}}, {GL_UNSIGNED_SHORT_1_5_5_5_REV, 2, 1, {5,5,5,1}}, {GL_UNSIGNED_INT_10_10_10_2, 4, 0, {10,10,10,2}}, {GL_UNSIGNED_INT_2_10_10_10_REV, 4, 1, {10,10,10,2}}};
static int pack_of(GLenum t) { if (t == GL_UNSIGNED_BYTE || t == GL_FLOAT) return -1; for (int i = 0; i < 12; i++) if (packs[i].t == t) return i; return -1; }
static int packed(GLenum t) { int i = pack_of(t); return i < 0 ? 0 : packs[i].bytes; }
static size_t pixel_bytes(GLenum f, GLenum t) { int p = packed(t); return (size_t)(p ? p : parts(f) * type_size(t)); }
static size_t row_bytes(int w, GLenum f, GLenum t, int row, int align) { size_t n = (size_t)(row ? row : w) * pixel_bytes(f, t); return (n + (size_t)align - 1) / (size_t)align * (size_t)align; }
/* R, G, B, A bytes; of a depth the bits of a float. */
static uint32_t read_pixel(const unsigned char* p, GLenum f, GLenum t) {
    unsigned c[4] = {0, 0, 0, 255}; int n = parts(f), q = pack_of(t);
    if (f == GL_DEPTH_COMPONENT) { float d = 0; switch (t) { case GL_FLOAT: memcpy(&d, p, 4); break; case GL_UNSIGNED_BYTE: d = *p / 255.f; break; case GL_UNSIGNED_SHORT: { unsigned short x; memcpy(&x, p, 2); d = x / 65535.f; break; } case GL_UNSIGNED_INT: { uint32_t x; memcpy(&x, p, 4); d = (float)(x / 4294967295.); break; } } d = clamp01(d); uint32_t v; memcpy(&v, &d, 4); return v; }
    if (q >= 0) { uint32_t v = 0; memcpy(&v, p, (size_t)packs[q].bytes); int at_ = packs[q].turned ? 0 : 8 * packs[q].bytes; for (int k = 0; k < 4 && packs[q].n[k]; k++) { int b = packs[q].n[k]; if (!packs[q].turned) at_ -= b; uint32_t m = (1u << b) - 1, x = v >> at_ & m; c[k] = b == 8 ? x : (x * 255 + m / 2) / m; if (packs[q].turned) at_ += b; } }
    else for (int k = 0; k < n; k++) { if (t == GL_UNSIGNED_BYTE || t == GL_BYTE) c[k] = p[k]; else if (t == GL_FLOAT) { float x; memcpy(&x, p + 4*k, 4); c[k] = (unsigned)(clamp01(x) * 255 + .5f); } else if (t == GL_HALF_FLOAT) { unsigned short x; memcpy(&x, p + 2*k, 2); uint32_t m = (uint32_t)(x & 0x7fff) << 13; float y; memcpy(&y, &m, 4); c[k] = x & 0x8000 ? 0 : (unsigned)(clamp01(y * 0x1p112f) * 255 + .5f); } else if (type_size(t) == 2) c[k] = p[2*k+1]; else c[k] = p[4*k+3]; }
    switch (f) { case GL_BGRA: case GL_BGR: { unsigned x = c[0]; c[0] = c[2]; c[2] = x; break; } case GL_LUMINANCE: c[1] = c[2] = c[0]; break; case GL_LUMINANCE_ALPHA: c[3] = c[1]; c[1] = c[2] = c[0]; break;
        case GL_ALPHA: c[3] = c[0]; c[0] = c[1] = c[2] = 0; break; case GL_RED: c[1] = c[2] = 0; break; case GL_RG: c[2] = 0; c[3] = 255; break; case GL_GREEN: c[1] = c[0]; c[0] = c[2] = 0; break; case GL_BLUE: c[2] = c[0]; c[0] = c[1] = 0; break; }
    return c[0] | c[1] << 8 | c[2] << 16 | c[3] << 24;
}
/* What a texture keeps of a pixel, by the format the program asked for. */
static GLenum base_of(int i) {
    switch (i) { case 1: case GL_LUMINANCE: case GL_LUMINANCE4: case GL_LUMINANCE8: case GL_LUMINANCE12: case GL_LUMINANCE16: case GL_SLUMINANCE: case GL_SLUMINANCE8: case GL_COMPRESSED_LUMINANCE: return GL_LUMINANCE;
    case 2: case GL_LUMINANCE_ALPHA: case GL_LUMINANCE4_ALPHA4: case GL_LUMINANCE6_ALPHA2: case GL_LUMINANCE8_ALPHA8: case GL_LUMINANCE12_ALPHA4: case GL_LUMINANCE12_ALPHA12: case GL_LUMINANCE16_ALPHA16: case GL_SLUMINANCE_ALPHA: case GL_SLUMINANCE8_ALPHA8: case GL_COMPRESSED_LUMINANCE_ALPHA: return GL_LUMINANCE_ALPHA;
    case 3: case GL_RGB: case GL_R3_G3_B2: case GL_RGB4: case GL_RGB5: case GL_RGB8: case GL_RGB10: case GL_RGB12: case GL_RGB16: case GL_SRGB: case GL_SRGB8: case GL_COMPRESSED_RGB: return GL_RGB;
    case GL_ALPHA: case GL_ALPHA4: case GL_ALPHA8: case GL_ALPHA12: case GL_ALPHA16: case GL_COMPRESSED_ALPHA: return GL_ALPHA; case GL_INTENSITY: case GL_INTENSITY4: case GL_INTENSITY8: case GL_INTENSITY12: case GL_INTENSITY16: case GL_COMPRESSED_INTENSITY: return GL_INTENSITY;
    case GL_DEPTH_COMPONENT: case GL_DEPTH_COMPONENT16: case GL_DEPTH_COMPONENT24: case GL_DEPTH_COMPONENT32:
    case GL_DEPTH_COMPONENT32F: case GL_DEPTH_STENCIL: case GL_DEPTH24_STENCIL8: case GL_DEPTH32F_STENCIL8: return GL_DEPTH_COMPONENT; } return GL_RGBA;
}
static int is_srgb(int i) { return i == GL_SRGB || i == GL_SRGB8 || i == GL_SRGB_ALPHA || i == GL_SRGB8_ALPHA8 || i == GL_SLUMINANCE || i == GL_SLUMINANCE8 || i == GL_SLUMINANCE_ALPHA || i == GL_SLUMINANCE8_ALPHA8; }
static uint32_t to_base(uint32_t v, GLenum b) { switch (b) { case GL_RGB: return v | 0xff000000u; case GL_LUMINANCE: return (v & 255) * 0x10101u | 0xff000000u; case GL_LUMINANCE_ALPHA: return (v & 255) * 0x10101u | (v & 0xff000000u); case GL_ALPHA: return v & 0xff000000u; case GL_INTENSITY: return (v & 255) * 0x1010101u; } return v; }
static uint32_t linear_light(uint32_t v) { static unsigned char t[256]; if (!t[255]) for (int i = 0; i < 256; i++) { float x = (float)i / 255.f; t[i] = (unsigned char)((x <= .04045f ? x / 12.92f : powf((x + .055f) / 1.055f, 2.4f)) * 255 + .5f); } return (v & 0xff000000u) | t[v & 255] | (uint32_t)t[v >> 8 & 255] << 8 | (uint32_t)t[v >> 16 & 255] << 16; }
static void write_pixel(unsigned char* p, uint32_t v, GLenum f, GLenum t) {
    unsigned c[4] = {v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24}; int n = parts(f);
    if (f == GL_BGRA || f == GL_BGR) { unsigned x = c[0]; c[0] = c[2]; c[2] = x; } else if (f == GL_ALPHA) c[0] = c[3]; else if (f == GL_LUMINANCE_ALPHA) c[1] = c[3]; else if (f == GL_GREEN) c[0] = c[1]; else if (f == GL_BLUE) c[0] = c[2];
    int q = pack_of(t); if (q >= 0) { uint32_t o = 0; int at_ = packs[q].turned ? 0 : 8 * packs[q].bytes; for (int k = 0; k < 4 && packs[q].n[k]; k++) { int b = packs[q].n[k]; if (!packs[q].turned) at_ -= b; o |= (c[k] * ((1u << b) - 1) + 127) / 255 << at_; if (packs[q].turned) at_ += b; } memcpy(p, &o, (size_t)packs[q].bytes); return; }
    for (int k = 0; k < n; k++) { if (t == GL_FLOAT) { float x = (float)c[k] / 255.f; memcpy(p + 4*k, &x, 4); } else if (type_size(t) == 1) p[k] = (unsigned char)c[k]; else { memset(p + type_size(t)*k, (int)c[k], (size_t)type_size(t)); } }
}
static const void* unpacked(const void* p) { if (!unpack_buf) return p; (void)hold(unpack_buf, unpack_buf->full); return unpack_buf->data && (size_t)p < unpack_buf->size ? unpack_buf->data + (size_t)p : 0; }     /* data may come from a buffer */
static void* packed_to(void* p) { if (!pack_buf) return p; buf_changed(pack_buf); (void)hold(pack_buf, pack_buf->full); return pack_buf->data && (size_t)p < pack_buf->size ? pack_buf->data + (size_t)p : 0; }
static int up_rows, up_images;
/* GL_TEXTURE_SWIZZLE: the pixels themselves change places when they arrive (up_tex), so nothing that reads
   them has to know. 0: as it is, 1 to 4: red to alpha, 5: 0, 6: 1. */
static const Tex* up_tex;
static uint32_t swizzled(uint32_t v, const unsigned char* q) { uint32_t o = 0; for (int k = 0; k < 4; k++) { int c = q[k] ? q[k] - 1 : k; o |= (c < 4 ? v >> 8 * c & 255 : c == 5 ? 255u : 0u) << 8 * k; } return o; }
static void swizzle(GLenum target, int from, int n, const GLint* v) {
    int face; Tex* t = target_tex(target, &face); if (!t) { fail(GL_INVALID_ENUM); return; } unsigned char was[4], step[4] = {0}; memcpy(was, t->swizzle, 4);
    for (int i = 0; i < n; i++) { int k = from + i, c = v[i] == GL_ZERO ? 5 : v[i] == GL_ONE ? 6 : v[i] >= GL_RED && v[i] <= GL_ALPHA ? v[i] - GL_RED + 1 : 0; if (!c) { fail(GL_INVALID_ENUM); return; } t->swizzle[k] = (unsigned char)(c == k + 1 ? 0 : c); }
    t->swizzled = t->swizzle[0] | t->swizzle[1] | t->swizzle[2] | t->swizzle[3]; if (!memcmp(was, t->swizzle, 4)) return;
    for (int k = 0; k < 4; k++) if (t->swizzle[k] != was[k]) step[k] = t->swizzle[k];      /* what is there already */
    for (int f = 0; f < (target == GL_TEXTURE_CUBE_MAP ? 6 : 1); f++) for (int i = 0; i < LEVELS; i++) { Level* l = level_raw(t, f, i, 0); if (l && l->blocks && !l->px) continue; if (l && l->blocks) l = level_of(t, f, i, 0); if (!l || !l->px || l->base == GL_DEPTH_COMPONENT) continue; gpu_fetch(l); gpu_changed(l, 0, l->h); size_t all = (size_t)l->w * (size_t)l->h * (size_t)(l->d ? l->d : 1); for (size_t x = 0; x < all; x++) l->px[x] = swizzled(l->px[x], step); }
}
static void upload_any(Level* l, int x, int y, int z, int w, int h, int d, GLenum f, GLenum t, const void* data) {
    if (!data || w <= 0 || h <= 0 || d <= 0) return;
    if ((f == GL_DEPTH_COMPONENT) != (l->base == GL_DEPTH_COMPONENT)) { fail(GL_INVALID_OPERATION); return; }
    size_t row = row_bytes(w, f, t, up_row, up_align), px = pixel_bytes(f, t), image = row * (size_t)(up_rows ? up_rows : h); const unsigned char* start = (const unsigned char*)data + (size_t)up_images * (d > 1 ? image : 0) + (size_t)up_skipr * row + (size_t)up_skipp * px;
    if (unpack_buf && start + image * (size_t)(d - 1) + row * (size_t)(h - 1) + (size_t)w * px > unpack_buf->data + unpack_buf->size) { fail(GL_INVALID_OPERATION); return; }
    gpu_fetch(l); gpu_changed(l, y, h);
    for (int k = 0; k < d; k++) for (int j = 0; j < h; j++) { const unsigned char* p = start + (size_t)k * image + (size_t)j * row; uint32_t* o = l->px + ((size_t)(z + k) * (size_t)l->h + (size_t)(y + j)) * (size_t)l->w + x; for (int i = 0; i < w; i++) { uint32_t v = to_base(read_pixel(p + (size_t)i * px, f, t), l->base); if (l->srgb) v = linear_light(v); o[i] = up_tex && up_tex->swizzled && l->base != GL_DEPTH_COMPONENT ? swizzled(v, up_tex->swizzle) : v; } }
}
/* GL_GENERATE_MIPMAP */
static void mipmaps(Tex* t, int face, int level) {
    if (!t->make_mips || level) return;
    for (int k = 1; k < LEVELS; k++) {
        Level *a = level_of(t, face, k - 1, 1), *b = level_of(t, face, k, 1); if (!a || !b || !a->px || (a->w <= 1 && a->h <= 1 && a->d <= 1)) return;
        int w = a->w > 1 ? a->w / 2 : 1, h = a->h > 1 ? a->h / 2 : 1, d = a->d > 1 ? a->d / 2 : 1; if (b->w != w || b->h != h || b->d != d || !b->px) { gpu_forget(b); free(b->px); if (!(b->px = calloc((size_t)w * (size_t)h * (size_t)d, 4))) { b->w = b->h = b->d = 0; fail(GL_OUT_OF_MEMORY); return; } b->w = w; b->h = h; b->d = d; }
        gpu_fetch(a); b->base = a->base; b->srgb = a->srgb; b->stale = 0; b->from = b->to = 0; gpu_changed(b, 0, h);
        for (int z = 0; z < d; z++) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            unsigned c[4] = {0}; float f = 0; for (int i = 0; i < 8; i++) { int ax = 2 * x + (i & 1), ay = 2 * y + (i >> 1 & 1), az = 2 * z + (i >> 2); if (ax >= a->w) ax = a->w - 1; if (ay >= a->h) ay = a->h - 1; if (az >= a->d) az = a->d ? a->d - 1 : 0; uint32_t v = a->px[((size_t)az * (size_t)a->h + (size_t)ay) * (size_t)a->w + (size_t)ax]; if (a->base == GL_DEPTH_COMPONENT) { float g; memcpy(&g, &v, 4); f += g / 8; } else for (int j = 0; j < 4; j++) c[j] += v >> 8 * j & 255; }
            uint32_t v; if (a->base == GL_DEPTH_COMPONENT) memcpy(&v, &f, 4); else v = (c[0] + 4) / 8 | (c[1] + 4) / 8 << 8 | (c[2] + 4) / 8 << 16 | (c[3] + 4) / 8 << 24; b->px[((size_t)z * (size_t)h + (size_t)y) * (size_t)w + (size_t)x] = v;
        }
    }
}
static Level proxy;
static void image_any(GLenum target, int level, int inner, int w, int h, int d, GLenum f, GLenum t, const void* data, int proxy_); static void sub_any(GLenum target, int level, int x, int y, int z, int w, int h, int d, GLenum f, GLenum t, const void* data); static void copy_any(GLenum target, int level, int dx, int dy, int dz, int x, int y, int w, int h);
API void glTexImage2D(GLenum target, GLint level, GLint inner, GLsizei w, GLsizei h, GLint border, GLenum f, GLenum t, const void* data) { (void)border; image_any(target, level, inner, w, h, 1, f, t, data, target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_CUBE_MAP); }
API void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, const void* data) { sub_any(target, level, x, y, 0, w, h, 1, f, t, data); }
API void glCopyTexSubImage2D(GLenum target, GLint level, GLint dx, GLint dy, GLint x, GLint y, GLsizei w, GLsizei h) {
    Tex* q = cur[s.unit]; if (level < 0 || level >= LEVELS) { fail(GL_INVALID_VALUE); return; } if (target != GL_TEXTURE_2D || !q || !fb || q->level[level].base != GL_RGBA || q->make_mips) { copy_any(target, level, dx, dy, 0, x, y, w, h); return; }
    Level* l = level_of(q, 0, level, 0); if (!l->px) return; all_there(l); Fbo* back = fbo_read(); if (no_target) { fbo_to(back); return; }
    if (gpu) {
        int a = 0, b = 0, c = w, d = h; if (a < -x) a = -x; if (a < -dx) a = -dx; if (b < -y) b = -y; if (b < -dy) b = -dy; if (c > W - x) c = W - x; if (c > l->w - dx) c = l->w - dx; if (d > H - y) d = H - y; if (d > l->h - dy) d = l->h - dy;
        if (a >= c || b >= d || gpu_copy(l, dx + a, dy + b, x + a, y + b, c - a, d - b)) { fbo_to(back); return; }
    }
    gpu_changed(l, 0, l->h); for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x+i >= 0 && x+i < W && y+j >= 0 && y+j < H && dx+i >= 0 && dx+i < l->w && dy+j >= 0 && dy+j < l->h) l->px[(dy+j) * l->w + dx+i] = fb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)];
    fbo_to(back);
}
API void glCopyTexImage2D(GLenum target, GLint level, GLenum inner, GLint x, GLint y, GLsizei w, GLsizei h, GLint border) { (void)border; image_any(target, level, (GLint)inner, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, 0, 0); glCopyTexSubImage2D(target, level, 0, 0, x, y, w, h); }
static void download(const uint32_t* px, int stride, int w, int h, GLenum f, GLenum t, void* out) {
    size_t row = row_bytes(w, f, t, pk_row, pk_align), n = pixel_bytes(f, t); unsigned char* p = (unsigned char*)out + (size_t)pk_skipr * row + (size_t)pk_skipp * n;
    for (int j = 0; j < h; j++, p += row) for (int i = 0; i < w; i++) write_pixel(p + (size_t)i * n, px[(ptrdiff_t)j * stride + i], f, t);
}
static void depth_out(float d, GLenum t, unsigned char* p) { if (t == GL_FLOAT) memcpy(p, &d, 4); else if (type_size(t) == 1) *p = (unsigned char)(d * 255 + .5f); else if (type_size(t) == 2) { unsigned short v = (unsigned short)(d * 65535 + .5f); memcpy(p, &v, 2); } else { uint32_t v = (uint32_t)((double)d * (t == GL_INT ? 2147483647. : 4294967295.)); memcpy(p, &v, 4); } }
API void glGetTexImage(GLenum target, GLint level, GLenum f, GLenum t, void* out) {
    int face; Tex* x = target_tex(target, &face); Level* l = x && level >= 0 && level < LEVELS ? level_of(x, face, level, 0) : 0; if (!l || !l->px || !(out = packed_to(out))) return; all_there(l); int in = fbo_uses(l); if (in) fbo_leave(); gpu_fetch(l); if (in) fbo_enter(); size_t row = row_bytes(l->w, f, t, pk_row, pk_align);
    for (int z = 0; z < (l->d ? l->d : 1); z++) { const uint32_t* px = l->px + (size_t)z * (size_t)l->h * (size_t)l->w; unsigned char* p = (unsigned char*)out + (size_t)z * row * (size_t)l->h; if (l->base != GL_DEPTH_COMPONENT) download(px, l->w, l->w, l->h, f, t, p); else for (int j = 0; j < l->h; j++) for (int i = 0; i < l->w; i++) { float d; memcpy(&d, &px[j * l->w + i], 4); depth_out(d, t, p + (size_t)j * row + (size_t)i * (size_t)type_size(t)); } }
}
static void read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void* out) {
    if (!fb || w <= 0 || h <= 0 || !(out = packed_to(out))) return;
    if (f == GL_STENCIL_INDEX) { size_t row = row_bytes(w, f, t, pk_row, pk_align); if (type_size(t) == 1) for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) ((unsigned char*)out)[(size_t)j * row + (size_t)i] = sb && x+i >= 0 && x+i < W && y+j >= 0 && y+j < H ? sb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)] : 0; return; }
    gpu_look(f == GL_DEPTH_COMPONENT);
    if (f == GL_DEPTH_COMPONENT) { size_t row = row_bytes(w, f, t, pk_row, pk_align); for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { float d = x+i >= 0 && x+i < W && y+j >= 0 && y+j < H ? zb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)] : 1; depth_out(d, t, (unsigned char*)out + (size_t)j * row + (size_t)i * (size_t)type_size(t)); } return; }
    uint32_t* line_ = malloc((size_t)w * 4); if (!line_) { fail(GL_OUT_OF_MEMORY); return; } size_t row = row_bytes(w, f, t, pk_row, pk_align);
    for (int j = 0; j < h; j++) { for (int i = 0; i < w; i++) line_[i] = x+i >= 0 && x+i < W && y+j >= 0 && y+j < H ? fb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)] : 0; download(line_, w, w, 1, f, t, (char*)out + (size_t)j * row); }
    free(line_);
}
API void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void* out) { Fbo* back = fbo_read(); if (no_target) fail(GL_INVALID_FRAMEBUFFER_OPERATION); else read_pixels(x, y, w, h, f, t, out); fbo_to(back); }
API void glPixelStorei(GLenum p, GLint v) {
    switch (p) { case GL_UNPACK_ALIGNMENT: up_align = v; break; case GL_UNPACK_ROW_LENGTH: up_row = v; break; case GL_UNPACK_SKIP_ROWS: up_skipr = v; break; case GL_UNPACK_SKIP_PIXELS: up_skipp = v; break; case GL_UNPACK_IMAGE_HEIGHT: up_rows = v; break; case GL_UNPACK_SKIP_IMAGES: up_images = v; break;
    case GL_PACK_ALIGNMENT: pk_align = v; break; case GL_PACK_ROW_LENGTH: pk_row = v; break; case GL_PACK_SKIP_ROWS: pk_skipr = v; break; case GL_PACK_SKIP_PIXELS: pk_skipp = v; break; }
}
API void glPixelStoref(GLenum p, GLfloat v) { glPixelStorei(p, (GLint)v); }

/* ---- lists ------------------------------------------------------------- */
static List** find(GLuint id) { List** p = &lists[id & 1023]; while (*p && (*p)->id != id) p = &(*p)->next; return p; }
static void empty(List* l) { for (Op* o = l->first; o;) { Op* n = o->next; free(o->x); free(o); o = n; } l->first = 0; l->last = &l->first; }
/* Programs may also choose numbers themselves, up to the very last one: skip those in use. */
API GLuint glGenLists(GLsizei n) {
    if (n <= 0) return 0;
    if (!next_list || next_list > 0xffffffffu - (GLuint)n) next_list = 1;
    for (GLuint i = 0; i < (GLuint)n; i++) if (*find(next_list + i)) { next_list += i + 1; i = (GLuint)-1; if (next_list > 0xffffffffu - (GLuint)n) return 0; }
    GLuint id = next_list; next_list += (GLuint)n; return id;
}
API GLboolean glIsList(GLuint id) { return *find(id) != 0; }
API void glDeleteLists(GLuint id, GLsizei n) { for (GLsizei i = 0; i < n; i++) { List **p = find(id + (GLuint)i), *l = *p; if (l) { *p = l->next; empty(l); free(l); } } }
static List building;       /* the old list stays until the new one is complete */
static State before;
API void glNewList(GLuint id, GLenum mode) { if (rec || !id) { fail(GL_INVALID_OPERATION); return; } building.id = id; building.first = 0; building.last = &building.first; rec_mode = mode; before = s; color_given = 0; rec = &building; }
API void glEndList(void) {
    if (!rec) { fail(GL_INVALID_OPERATION); return; } rec = 0; List** p = find(building.id); if (!*p) *p = calloc(1, sizeof(List)); if (!*p) { fail(GL_OUT_OF_MEMORY); return; }
    List* l = *p; l->id = building.id; empty(l); l->first = building.first; l->last = building.first ? building.last : &l->first;
    if (rec_mode == GL_COMPILE) { memcpy(s.color, before.color, 16); memcpy(s.normal, before.normal, 12); memcpy(s.tc, before.tc, sizeof(s.tc)); memcpy(s.sec, before.sec, 16); s.fogat = before.fogat; memcpy(s.at, before.at, sizeof(s.at)); }
}
API void glCallList(GLuint id) {
    REC_I(O_CALL, 0, (int)id); List* l = *find(id); if (!l || depth >= 64) return;
    List* was = rec; rec = 0; depth++;      /* what a list does is not recorded again */
    for (Op* o = l->first; o; o = o->next) { const float* f = o->u.f; const int* i = o->u.i; const GLenum* e = (const GLenum*)i;
        switch (o->code) {
        case O_DRAW: draw(e[0], o->v, o->x, o->n); break; case O_FUNCTION: o->call(i); break; case O_MATRIX: glMultMatrixf(f); break; case O_LOAD: glLoadMatrixf(f); break; case O_PUSH: glPushMatrix(); break; case O_POP: glPopMatrix(); break;
        case O_MODE: glMatrixMode(e[0]); break; case O_ENABLE: able(e[0], o->n); break; case O_BIND: glBindTexture(e[0], e[1]); break; case O_COLOR: memcpy(s.color, f, 16); break; case O_NORMAL: memcpy(s.normal, f, 12); break;
        case O_CALL: glCallList(e[0]); break; case O_BLEND: glBlendFuncSeparateEXT(e[0], e[1], e[2], e[3]); break; case O_ALPHA: glAlphaFunc((GLenum)o->n, f[0]); break; case O_DEPTH: glDepthFunc(e[0]); break; case O_DMASK: glDepthMask((GLboolean)i[0]); break;
        case O_CMASK: glColorMask((GLboolean)i[0], (GLboolean)i[1], (GLboolean)i[2], (GLboolean)i[3]); break; case O_SHADE: glShadeModel(e[0]); break; case O_CULL: glCullFace(e[0]); break; case O_FRONT: glFrontFace(e[0]); break;
        case O_LINE: glLineWidth(f[0]); break; case O_POINT: glPointSize(f[0]); break; case O_FOG: glFogfv((GLenum)o->n, f); break; case O_LIGHT: glLightfv(GL_LIGHT0 + (GLenum)(o->n >> 16), (GLenum)(o->n & 0xffff), f); break;
        case O_MODEL: glLightModelfv((GLenum)o->n, f); break; case O_MATERIAL: glMaterialfv(GL_FRONT, (GLenum)o->n, f); break; case O_CMAT: glColorMaterial(e[0], e[1]); break; case O_ENV: glTexEnvfv(GL_TEXTURE_ENV, (GLenum)o->n, f); break;
        case O_TEXPAR: glTexParameteri(e[0], e[1], i[2]); break; case O_CLEAR: glClear(e[0]); break; case O_CLEARC: glClearColor(f[0], f[1], f[2], f[3]); break; case O_CLEARD: glClearDepth(f[0]); break; case O_VIEW: glViewport(i[0], i[1], i[2], i[3]); break;
        case O_SCISSOR: glScissor(i[0], i[1], i[2], i[3]); break; case O_OFFSET: glPolygonOffset(f[0], f[1]); break; case O_POLY: glPolygonMode(e[0], e[1]); break; case O_PATTR: glPushAttrib(e[0]); break; case O_APOP: glPopAttrib(); break;
        case O_TC: memcpy(s.tc[o->n], f, 16); break; case O_UNIT: glActiveTextureARB(e[0]); break; case O_BASE: list_base = e[0]; break; case O_RANGE: glDepthRange(f[0], f[1]); break;
        } }
    depth--; rec = was;
}
API void glListBase(GLuint b) { REC_I(O_BASE, 0, (int)b); list_base = b; }
API void glCallLists(GLsizei n, GLenum t, const void* p) {
    const unsigned char* b = p;
    for (int i = 0; i < n; i++) { GLuint id = t == GL_BYTE ? (GLuint)(signed char)b[i] : t == GL_UNSIGNED_BYTE ? b[i] : t == GL_SHORT ? (GLuint)((const short*)p)[i] : t == GL_UNSIGNED_SHORT ? ((const unsigned short*)p)[i] : ((const GLuint*)p)[i]; glCallList(list_base + id); }
}

#include "glwide.h"
#include "glfbo.h"
#include "gl3.h"
#include "gl4.h"
#include "glquick.h"
#include "glinner.h"
static int program_on(void) { return program != 0; }

/* ---- questions --------------------------------------------------------- */
API GLenum glGetError(void) { GLenum e = error; error = 0; return e; }
#define EXTENSIONS "GL_ARB_multitexture GL_EXT_blend_func_separate GL_EXT_bgra GL_EXT_texture_edge_clamp GL_EXT_rescale_normal GL_ARB_texture_env_add GL_ARB_texture_env_combine GL_ARB_texture_env_crossbar GL_ARB_texture_env_dot3 GL_EXT_texture_env_add GL_EXT_texture_env_combine " \
            "GL_ARB_texture_cube_map GL_EXT_texture_cube_map GL_ARB_texture_border_clamp GL_ARB_texture_mirrored_repeat GL_ARB_texture_non_power_of_two GL_ARB_depth_texture GL_ARB_shadow GL_ARB_point_sprite GL_EXT_stencil_wrap GL_EXT_texture_lod_bias GL_EXT_packed_pixels GL_EXT_texture_sRGB GL_SGIS_generate_mipmap GL_ARB_shading_language_100 GL_ARB_framebuffer_object GL_EXT_framebuffer_object GL_EXT_framebuffer_blit GL_EXT_texture_compression_s3tc GL_EXT_texture_compression_dxt1"
#define GL4_PARTS " GL_ARB_base_instance GL_ARB_draw_indirect GL_ARB_multi_draw_indirect GL_ARB_texture_storage GL_ARB_vertex_attrib_binding GL_ARB_texture_swizzle GL_EXT_texture_swizzle GL_ARB_explicit_attrib_location GL_ARB_texture_compression_rgtc GL_ARB_half_float_pixel"      /* gl4.h */
API const GLubyte* glGetString(GLenum n) {
    switch (n) { case GL_VENDOR: return (const GLubyte*)"SDOS"; case GL_RENDERER: return (const GLubyte*)(gpu ? "SDOS on AMD Radeon" : "SDOS software renderer"); case GL_VERSION: return (const GLubyte*)(gl_major > 2 ? gl_minor > 2 ? "3.3 SDOS" : "3.2 SDOS" : "2.1 SDOS"); case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte*)(gl_major > 2 ? gl_minor > 2 ? "3.30 SDOS" : "1.50 SDOS" : "1.20 SDOS");
        case GL_EXTENSIONS: return (const GLubyte*)(gl_major > 2 ? EXTENSIONS GL4_PARTS : EXTENSIONS); }
    fail(GL_INVALID_ENUM); return 0;
}
static int values(GLenum p, double* o) {
#define GIVE(n, x) do { for (int k_ = 0; k_ < (n); k_++) o[k_] = (double)(x); return n; } while (0)
    switch (p) {
    case GL_MODELVIEW_MATRIX: GIVE(16, mv[mvi].m[k_]); case GL_PROJECTION_MATRIX: GIVE(16, pr[pri].m[k_]); case GL_TEXTURE_MATRIX: GIVE(16, tx[s.unit][txi[s.unit]].m[k_]); case GL_VIEWPORT: GIVE(4, s.vp[k_]); case GL_SCISSOR_BOX: GIVE(4, s.sc[k_]);
    case GL_CURRENT_COLOR: GIVE(4, s.color[k_]); case GL_CURRENT_NORMAL: GIVE(3, s.normal[k_]); case GL_FOG_COLOR: GIVE(4, s.fogc[k_]); case GL_COLOR_CLEAR_VALUE: GIVE(4, s.clearc[k_]); case GL_COLOR_WRITEMASK: GIVE(4, s.cmask[k_]); case GL_LIGHT_MODEL_AMBIENT: GIVE(4, s.scene[k_]);
    case GL_MAX_VIEWPORT_DIMS: GIVE(2, 4096); case GL_DEPTH_RANGE: GIVE(2, k_ ? s.far_ : s.near_); case GL_POLYGON_MODE: GIVE(2, s.poly); case GL_MAX_TEXTURE_SIZE: GIVE(1, MAX_TEXTURE); case GL_MAX_TEXTURE_UNITS_ARB: GIVE(1, XU); case GL_MAX_LIGHTS: GIVE(1, 8);
    case GL_MAX_3D_TEXTURE_SIZE: GIVE(1, 256); case GL_MAX_CUBE_MAP_TEXTURE_SIZE: GIVE(1, MAX_TEXTURE); case GL_MAX_TEXTURE_COORDS: case GL_MAX_TEXTURE_IMAGE_UNITS: case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS: case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: GIVE(1, XU); case GL_MAX_VERTEX_ATTRIBS: GIVE(1, 16); case GL_MAX_VARYING_FLOATS: GIVE(1, 64);
    case GL_MAX_VERTEX_UNIFORM_COMPONENTS: case GL_MAX_FRAGMENT_UNIFORM_COMPONENTS: GIVE(1, 4096); case GL_MAX_DRAW_BUFFERS: GIVE(1, 1); case GL_MAX_CLIP_PLANES: GIVE(1, 6); case GL_MAX_ELEMENTS_VERTICES: case GL_MAX_ELEMENTS_INDICES: GIVE(1, 65536); case GL_MAX_TEXTURE_LOD_BIAS: GIVE(1, 16);
    case GL_CURRENT_PROGRAM: GIVE(1, program ? program->id : 0); case GL_ARRAY_BUFFER_BINDING: GIVE(1, array_buf ? array_buf->id : 0); case GL_ELEMENT_ARRAY_BUFFER_BINDING: GIVE(1, index_buf ? index_buf->id : 0); case GL_PIXEL_PACK_BUFFER_BINDING: GIVE(1, pack_buf ? pack_buf->id : 0); case GL_PIXEL_UNPACK_BUFFER_BINDING: GIVE(1, unpack_buf ? unpack_buf->id : 0);
    case GL_VERTEX_ARRAY_BUFFER_BINDING: GIVE(1, arr.v.buf ? arr.v.buf->id : 0); case GL_NORMAL_ARRAY_BUFFER_BINDING: GIVE(1, arr.n.buf ? arr.n.buf->id : 0); case GL_COLOR_ARRAY_BUFFER_BINDING: GIVE(1, arr.c.buf ? arr.c.buf->id : 0); case GL_TEXTURE_COORD_ARRAY_BUFFER_BINDING: GIVE(1, arr.t[arr.unit].buf ? arr.t[arr.unit].buf->id : 0);
    case GL_TEXTURE_BINDING_1D: GIVE(1, s.boundx[s.unit][0]); case GL_TEXTURE_BINDING_3D: GIVE(1, s.boundx[s.unit][1]); case GL_TEXTURE_BINDING_CUBE_MAP: GIVE(1, s.boundx[s.unit][2]); case GL_TEXTURE_BINDING_BUFFER: GIVE(1, s.boundx[s.unit][3]); case GL_SAMPLER_BINDING: GIVE(1, unit_sampler[s.unit] ? unit_sampler[s.unit]->id : 0);
    case GL_STENCIL_FUNC: GIVE(1, s.sten[0].func); case GL_STENCIL_REF: GIVE(1, s.sten[0].ref); case GL_STENCIL_VALUE_MASK: GIVE(1, s.sten[0].mask); case GL_STENCIL_WRITEMASK: GIVE(1, s.sten[0].wmask); case GL_STENCIL_FAIL: GIVE(1, s.sten[0].fail); case GL_STENCIL_PASS_DEPTH_FAIL: GIVE(1, s.sten[0].zfail); case GL_STENCIL_PASS_DEPTH_PASS: GIVE(1, s.sten[0].zpass);
    case GL_STENCIL_BACK_FUNC: GIVE(1, s.sten[1].func); case GL_STENCIL_BACK_REF: GIVE(1, s.sten[1].ref); case GL_STENCIL_BACK_VALUE_MASK: GIVE(1, s.sten[1].mask); case GL_STENCIL_BACK_WRITEMASK: GIVE(1, s.sten[1].wmask); case GL_STENCIL_BACK_FAIL: GIVE(1, s.sten[1].fail); case GL_STENCIL_BACK_PASS_DEPTH_FAIL: GIVE(1, s.sten[1].zfail); case GL_STENCIL_BACK_PASS_DEPTH_PASS: GIVE(1, s.sten[1].zpass);
    case GL_STENCIL_BITS: GIVE(1, 8); case GL_STENCIL_CLEAR_VALUE: GIVE(1, s.clearst); case GL_LOGIC_OP_MODE: GIVE(1, s.logicop); case GL_BLEND_EQUATION: GIVE(1, s.beq[0]); case GL_BLEND_EQUATION_ALPHA: GIVE(1, s.beq[1]); case GL_BLEND_COLOR: GIVE(4, s.bconst[k_]);
    case GL_BLEND_SRC_RGB: GIVE(1, s.bsrc); case GL_BLEND_DST_RGB: GIVE(1, s.bdst); case GL_BLEND_SRC_ALPHA: GIVE(1, s.bsrca); case GL_BLEND_DST_ALPHA: GIVE(1, s.bdsta); case GL_CURRENT_SECONDARY_COLOR: GIVE(4, k_ == 3 ? 1 : s.sec[k_]); case GL_CURRENT_FOG_COORDINATE: GIVE(1, s.fogat); case GL_CURRENT_TEXTURE_COORDS: GIVE(4, s.tc[s.unit][k_]); case GL_FOG_COORDINATE_SOURCE: GIVE(1, s.fogsrc);
    case GL_CURRENT_RASTER_POSITION: GIVE(4, s.rpos[k_]); case GL_CURRENT_RASTER_POSITION_VALID: GIVE(1, s.rvalid); case GL_CURRENT_RASTER_COLOR: GIVE(4, s.rcolor[k_]); case GL_POINT_SIZE_MIN: GIVE(1, s.pmin); case GL_POINT_SIZE_MAX: GIVE(1, s.pmax); case GL_POINT_FADE_THRESHOLD_SIZE: GIVE(1, s.pfade); case GL_POINT_DISTANCE_ATTENUATION: GIVE(3, s.patt[k_]);
    case GL_SMOOTH_POINT_SIZE_RANGE: case GL_ALIASED_POINT_SIZE_RANGE: case GL_SMOOTH_LINE_WIDTH_RANGE: case GL_ALIASED_LINE_WIDTH_RANGE: GIVE(2, k_ ? 64 : 1); case GL_SMOOTH_POINT_SIZE_GRANULARITY: case GL_SMOOTH_LINE_WIDTH_GRANULARITY: GIVE(1, 1); case GL_POLYGON_OFFSET_FACTOR: GIVE(1, s.factor); case GL_POLYGON_OFFSET_UNITS: GIVE(1, s.units);
    case GL_TRANSPOSE_MODELVIEW_MATRIX: { Mat a = turned(&mv[mvi]); GIVE(16, a.m[k_]); } case GL_TRANSPOSE_PROJECTION_MATRIX: { Mat a = turned(&pr[pri]); GIVE(16, a.m[k_]); } case GL_TRANSPOSE_TEXTURE_MATRIX: { Mat a = turned(&tx[s.unit][txi[s.unit]]); GIVE(16, a.m[k_]); }
    case GL_MAX_MODELVIEW_STACK_DEPTH: GIVE(1, 64); case GL_MAX_PROJECTION_STACK_DEPTH: case GL_MAX_TEXTURE_STACK_DEPTH: GIVE(1, 8); case GL_MAX_LIST_NESTING: GIVE(1, 64); case GL_MAX_ATTRIB_STACK_DEPTH: case GL_MAX_CLIENT_ATTRIB_STACK_DEPTH: GIVE(1, 16);
    case GL_FRAMEBUFFER_BINDING: GIVE(1, drawing ? drawing->id : 0); case GL_READ_FRAMEBUFFER_BINDING: GIVE(1, reading ? reading->id : 0); case GL_RENDERBUFFER_BINDING: GIVE(1, cur_rb ? cur_rb->id : 0); case GL_MAX_RENDERBUFFER_SIZE: GIVE(1, MAX_TEXTURE); case GL_MAX_COLOR_ATTACHMENTS: GIVE(1, 1); case GL_MAX_SAMPLES: GIVE(1, 0);
    case GL_MAJOR_VERSION: GIVE(1, gl_major); case GL_MINOR_VERSION: GIVE(1, gl_minor); case GL_NUM_EXTENSIONS: GIVE(1, extension(-1, 0, 0)); case GL_CONTEXT_FLAGS: GIVE(1, 0); case GL_CONTEXT_PROFILE_MASK: GIVE(1, gl_major > 2 ? GL_CONTEXT_CORE_PROFILE_BIT : 0); case GL_VERTEX_ARRAY_BINDING: GIVE(1, vao->id);
    case GL_COPY_READ_BUFFER: GIVE(1, other_buf[0] ? other_buf[0]->id : 0); case GL_COPY_WRITE_BUFFER: GIVE(1, other_buf[1] ? other_buf[1]->id : 0); case GL_UNIFORM_BUFFER_BINDING: GIVE(1, other_buf[2] ? other_buf[2]->id : 0); case GL_DRAW_INDIRECT_BUFFER_BINDING: GIVE(1, other_buf[5] ? other_buf[5]->id : 0); case GL_MAX_VERTEX_ATTRIB_BINDINGS: GIVE(1, 16); case GL_MAX_VERTEX_ATTRIB_RELATIVE_OFFSET: GIVE(1, 2047); case GL_PRIMITIVE_RESTART: GIVE(1, restart_on); case GL_PRIMITIVE_RESTART_INDEX: GIVE(1, restart_at);
    case GL_MAX_VERTEX_OUTPUT_COMPONENTS: case GL_MAX_FRAGMENT_INPUT_COMPONENTS: GIVE(1, 64); case GL_MAX_VERTEX_UNIFORM_VECTORS: case GL_MAX_FRAGMENT_UNIFORM_VECTORS: GIVE(1, 1024); case GL_MAX_ARRAY_TEXTURE_LAYERS: GIVE(1, 0); case GL_MAX_TEXTURE_BUFFER_SIZE: GIVE(1, 1 << 24); case GL_MAX_VERTEX_UNIFORM_BLOCKS: case GL_MAX_FRAGMENT_UNIFORM_BLOCKS: GIVE(1, 16); case GL_MAX_UNIFORM_BUFFER_BINDINGS: case GL_MAX_COMBINED_UNIFORM_BLOCKS: GIVE(1, 32); case GL_MAX_UNIFORM_BLOCK_SIZE: GIVE(1, 65536); case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT: GIVE(1, 16); case GL_PROVOKING_VERTEX: GIVE(1, GL_LAST_VERTEX_CONVENTION);
    case GL_MATRIX_MODE: GIVE(1, s.mode); case GL_MODELVIEW_STACK_DEPTH: GIVE(1, mvi + 1); case GL_PROJECTION_STACK_DEPTH: GIVE(1, pri + 1); case GL_TEXTURE_STACK_DEPTH: GIVE(1, txi[s.unit] + 1); case GL_TEXTURE_BINDING_2D: GIVE(1, s.bound[s.unit]);
    case GL_ACTIVE_TEXTURE_ARB: GIVE(1, GL_TEXTURE0 + s.unit); case GL_CLIENT_ACTIVE_TEXTURE_ARB: GIVE(1, GL_TEXTURE0 + arr.unit); case GL_DEPTH_FUNC: GIVE(1, s.dfunc); case GL_DEPTH_WRITEMASK: GIVE(1, s.dmask); case GL_DEPTH_CLEAR_VALUE: GIVE(1, s.cleard);
    case GL_BLEND_SRC: GIVE(1, s.bsrc); case GL_BLEND_DST: GIVE(1, s.bdst); case GL_ALPHA_TEST_FUNC: GIVE(1, s.afunc); case GL_ALPHA_TEST_REF: GIVE(1, s.aref); case GL_SHADE_MODEL: GIVE(1, s.shade); case GL_CULL_FACE_MODE: GIVE(1, s.cullface); case GL_FRONT_FACE: GIVE(1, s.front);
    case GL_FOG_MODE: GIVE(1, s.fogmode); case GL_FOG_DENSITY: GIVE(1, s.fogd); case GL_FOG_START: GIVE(1, s.fogs); case GL_FOG_END: GIVE(1, s.foge); case GL_LINE_WIDTH: GIVE(1, s.lw); case GL_POINT_SIZE: GIVE(1, s.ps); case GL_LIST_INDEX: GIVE(1, rec ? building.id : 0); case GL_LIST_BASE: GIVE(1, list_base);
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: GIVE(1, 8); case GL_DEPTH_BITS: GIVE(1, 24); case GL_DOUBLEBUFFER: case GL_RGBA_MODE: GIVE(1, 1); case GL_UNPACK_ALIGNMENT: GIVE(1, up_align); case GL_PACK_ALIGNMENT: GIVE(1, pk_align);
    case GL_DRAW_BUFFER: case GL_READ_BUFFER: GIVE(1, s.nodraw ? GL_NONE : GL_BACK); case GL_DRAW_BUFFER0: GIVE(1, s.nodraw ? GL_NONE : GL_BACK); case GL_RENDER_MODE: GIVE(1, GL_RENDER); case GL_ATTRIB_STACK_DEPTH: GIVE(1, attribs); case GL_CLIENT_ATTRIB_STACK_DEPTH: GIVE(1, carrs);
    }
    o[0] = glIsEnabled(p); return 1;
}
static int unit_range(GLenum p) { return p == GL_CURRENT_COLOR || p == GL_FOG_COLOR || p == GL_COLOR_CLEAR_VALUE || p == GL_LIGHT_MODEL_AMBIENT || p == GL_CURRENT_NORMAL || p == GL_DEPTH_RANGE || p == GL_DEPTH_CLEAR_VALUE || p == GL_ALPHA_TEST_REF || p == GL_BLEND_COLOR || p == GL_CURRENT_SECONDARY_COLOR || p == GL_CURRENT_RASTER_COLOR; }
API void glGetFloatv(GLenum p, GLfloat* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = (float)o[i]; }
API void glGetDoublev(GLenum p, GLdouble* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = o[i]; }
API void glGetIntegerv(GLenum p, GLint* v) { double o[16]; int n = values(p, o), u = unit_range(p); for (int i = 0; i < n; i++) v[i] = (GLint)(u ? o[i] * 2147483647. : o[i] < 0 ? o[i] - .5 : o[i] + .5); }
API void glGetBooleanv(GLenum p, GLboolean* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = o[i] != 0; }
API void glGetPointerv(GLenum p, void** v) { *v = (void*)(p == GL_VERTEX_ARRAY_POINTER ? arr.v.p : p == GL_NORMAL_ARRAY_POINTER ? arr.n.p : p == GL_COLOR_ARRAY_POINTER ? arr.c.p : p == GL_TEXTURE_COORD_ARRAY_POINTER ? arr.t[arr.unit].p : p == GL_SECONDARY_COLOR_ARRAY_POINTER ? arr.sec.p : p == GL_FOG_COORDINATE_ARRAY_POINTER ? arr.fog.p : 0); }
API void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum p, GLint* v) {
    int face; Tex* x = target_tex(target, &face); const Level* l = target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_1D || target == GL_PROXY_TEXTURE_3D || target == GL_PROXY_TEXTURE_CUBE_MAP ? &proxy : x && level >= 0 && level < LEVELS ? level_raw(x, face, level, 0) : 0;
    switch (p) { case GL_TEXTURE_WIDTH: *v = l ? FULL_W(l) : 0; break; case GL_TEXTURE_HEIGHT: *v = l ? FULL_H(l) : 0; break; case GL_TEXTURE_DEPTH: *v = l ? l->d : 0; break; case GL_TEXTURE_COMPRESSED: *v = 0; break; case GL_TEXTURE_INTERNAL_FORMAT: *v = (GLint)(l && l->base && l->base != GL_RGBA ? l->base : GL_RGBA8); break; case GL_TEXTURE_BORDER: *v = 0; break; default: *v = 8; }
}
API void glGetTexLevelParameterfv(GLenum t, GLint l, GLenum p, GLfloat* v) { GLint i; glGetTexLevelParameteriv(t, l, p, &i); *v = (float)i; }
API void glGetTexParameteriv(GLenum target, GLenum p, GLint* v) { int face; const Tex* t = target_tex(target, &face); if (!t) return; *v = (GLint)(p == GL_TEXTURE_WRAP_R ? t->wr : p == GL_TEXTURE_COMPARE_MODE ? (t->cmp ? GL_COMPARE_R_TO_TEXTURE : GL_NONE) : p == GL_TEXTURE_COMPARE_FUNC ? t->cmpfunc : p == GL_DEPTH_TEXTURE_MODE ? t->dmode : p == GL_GENERATE_MIPMAP ? (GLenum)t->make_mips : p == GL_TEXTURE_MIN_FILTER ? t->min : p == GL_TEXTURE_MAG_FILTER ? t->mag : p == GL_TEXTURE_WRAP_S ? t->ws : p == GL_TEXTURE_WRAP_T ? t->wt : p == GL_TEXTURE_BASE_LEVEL ? (GLenum)t->low : p == GL_TEXTURE_MAX_LEVEL ? (GLenum)t->most : 0); }
API void glGetTexParameterfv(GLenum t, GLenum p, GLfloat* v) { int face; const Tex* x = target_tex(t, &face); if (x && p == GL_TEXTURE_BORDER_COLOR) { memcpy(v, x->border, 16); return; } if (x && (p == GL_TEXTURE_MIN_LOD || p == GL_TEXTURE_MAX_LOD || p == GL_TEXTURE_LOD_BIAS)) { *v = p == GL_TEXTURE_MIN_LOD ? x->lodmin : p == GL_TEXTURE_MAX_LOD ? x->lodmax : x->ownbias; return; } GLint i = 0; glGetTexParameteriv(t, p, &i); *v = (float)i; }
API GLint glRenderMode(GLenum m) { if (m != GL_RENDER) fail(GL_INVALID_OPERATION); return 0; }
API GLboolean glAreTexturesResident(GLsizei n, const GLuint* t, GLboolean* r) { (void)n; (void)t; (void)r; return 1; }
API void glRectf(GLfloat a, GLfloat b, GLfloat c, GLfloat d) { glBegin(GL_QUADS); glVertex2f(a, b); glVertex2f(c, b); glVertex2f(c, d); glVertex2f(a, d); glEnd(); }
API void glRectd(GLdouble a, GLdouble b, GLdouble c, GLdouble d) { glRectf((float)a, (float)b, (float)c, (float)d); }
API void glRecti(GLint a, GLint b, GLint c, GLint d) { glRectf((float)a, (float)b, (float)c, (float)d); }
API void glFlush(void) {}
API void glFinish(void) {}

/* ---- the window's side (sdgl.h) ----------------------------------------- */
int sdgl_resize(int w, int h) {
    static int started;
    if (w < 1 || h < 1 || w > 4096 || h > 4096) return -1;
    fbo_leave();
    int changed = w != W || h != H || !fb; if (changed) { uint32_t* f = calloc((size_t)w * (size_t)h, 4); float* z = malloc((size_t)w * (size_t)h * 4); if (!f || !z) { free(f); free(z); return -1; }
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) z[i] = 1; gpu_look(0); if (gpu) gpu_restart(); free(fb); free(zb); free(sb); sb = 0; fb = f; zb = z; W = w; H = h; if (gpu) gpu_size(); }
    fbo_enter(); if (started) return 0;
    started = 1; mv[0] = pr[0] = identity; for (int u = 0; u < XU; u++) {
        tx[u][0] = identity; s.env[u] = GL_MODULATE; s.tc[u][3] = 1; Comb* c = &s.comb[u]; for (int k = 0; k < 2; k++) { c->f[k] = GL_MODULATE; c->scale[k] = 1; c->src[k][0] = GL_TEXTURE; c->src[k][1] = GL_PREVIOUS; c->src[k][2] = GL_CONSTANT; for (int i = 0; i < 3; i++) c->op[k][i] = k || i == 2 ? GL_SRC_ALPHA : GL_SRC_COLOR; }
        for (int k = 0; k < 4; k++) { s.gen[u][k].mode = GL_EYE_LINEAR; if (k < 2) s.gen[u][k].obj[k] = s.gen[u][k].eye[k] = 1; } }
    for (int i = 0; i < 2; i++) { s.sten[i].func = GL_ALWAYS; s.sten[i].mask = s.sten[i].wmask = ~0u; s.sten[i].fail = s.sten[i].zfail = s.sten[i].zpass = GL_KEEP; s.beq[i] = GL_FUNC_ADD; } s.logicop = GL_COPY; s.fogsrc = GL_FRAGMENT_DEPTH; s.pcorner = GL_UPPER_LEFT; s.pmax = 64; s.pfade = 1; s.patt[0] = 1; s.m_spec[3] = 1;
    for (int i = 0; i < 16; i++) s.at[i][3] = 1; s.rpos[3] = 1; s.rvalid = 1; for (int i = 0; i < 4; i++) s.rcolor[i] = 1;
    s.bsrc = s.bsrca = GL_ONE; s.bdst = s.bdsta = GL_ZERO; s.afunc = GL_ALWAYS; s.dfunc = GL_LESS; s.cullface = GL_BACK; s.front = GL_CCW; s.shade = GL_SMOOTH; s.poly = GL_FILL; s.fogmode = GL_EXP; s.cm_mode = GL_AMBIENT_AND_DIFFUSE; s.mode = GL_MODELVIEW;
    s.dmask = 1; for (int k = 0; k < 4; k++) { s.cmask[k] = 1; s.color[k] = 1; s.scene[k] = k == 3 ? 1 : .2f; s.m_amb[k] = k == 3 ? 1 : .2f; s.m_dif[k] = k == 3 ? 1 : .8f; } s.m_emi[3] = 1;
    s.fogd = 1; s.foge = 1; s.cleard = 1; s.lw = s.ps = 1; s.far_ = 1; s.normal[2] = 1; for (int k = 0; k < 4; k++) s.l[0].diffuse[k] = 1; for (int i = 0; i < 8; i++) { s.l[i].pos[2] = 1; s.l[i].ambient[3] = 1; s.l[i].cutoff = 180; s.l[i].att[0] = 1; s.l[i].dir[2] = -1; for (int k = 0; k < 4; k++) s.l[i].specular[k] = !i || k == 3; }
    s.vp[2] = s.sc[2] = w; s.vp[3] = s.sc[3] = h; rebind(); return 0;
}
const uint32_t* sdgl_pixels(int* w, int* h) { fbo_leave(); gpu_look(0); const uint32_t* p = fb; *w = W; *h = H; fbo_enter(); return p; }
#ifdef SDGL_TIMES
#define gpu_present() NOTED("present", gpu_present())
#endif
const uint32_t* sdgl_present(int* w, int* h) { fbo_leave(); gpu_present(); cold_next(); const uint32_t* p = fb; *w = W; *h = H; fbo_enter(); return p; }
const uint32_t* sdgl_shown(int* w, int* h) { *w = window.away ? window.w : W; *h = window.away ? window.h : H; return window.away ? window.fb : fb; }
