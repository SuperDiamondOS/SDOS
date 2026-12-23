/* OpenGL 1.1 in software, with GL_ARB_multitexture (2 units), for LWJGL on SDOS.

   One context, used by one thread at a time (LWJGL sees to that). Everything drawn
   ends up in draw(): arrays, glBegin/glEnd and display lists. The picture is RGBA
   with row 0 at the bottom, as OpenGL has it; sdgl_pixels() hands it to the window.
   glgpu.h lets a graphics card fill the triangles.

   Not there (calls are accepted and do nothing): evaluators, selection and feedback,
   stencil, accumulation, stipple, texture coordinate generation, specular light. */
#include <emmintrin.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#include "sdgl.h"

#define UNITS 2
#define MAX_TEXTURE 2048
#define LEVELS 12
#define API __attribute__((visibility("default")))

typedef struct { float m[16]; } Mat;
typedef struct { float p[4], n[3], c[4], t[UNITS][2]; unsigned char own_color; } Vert;   /* as given */
enum { A_W, A_R, A_G, A_B, A_A, A_FOG, A_S0, A_T0, A_S1, A_T1, ATTRS };
typedef struct { float x, y, z, w, a[ATTRS]; } Out;                                      /* clip space */
typedef struct { int w, h; uint32_t* px; uint32_t off, used; int from, to, stale; uint16_t slot; } Level; /* from off on: glgpu.h */
typedef struct Tex { GLuint id; struct Tex* next; Level level[LEVELS]; GLenum min, mag, ws, wt; } Tex;
typedef struct { float ambient[4], diffuse[4], pos[4]; int on; } Light;
typedef struct {
    int blend, alpha, depth, cull, fog, light, scissor, normalize, offset_fill, color_material, tex2d[UNITS];
    GLenum bsrc, bdst, bsrca, bdsta, afunc, dfunc, cullface, front, shade, poly, fogmode, env[UNITS], cm_mode;
    GLboolean dmask, cmask[4];
    float aref, fogc[4], fogd, fogs, foge, clearc[4], cleard, lw, ps, factor, units, scene[4], m_amb[4], m_dif[4], m_emi[4], envc[UNITS][4];
    int vp[4], sc[4]; float near_, far_; Light l[8]; GLuint bound[UNITS]; GLenum mode; int unit; GLuint base;
    float color[4], normal[3], tc[UNITS][2];
} State;
typedef struct { int on, size, stride; GLenum type; const unsigned char* p; } Array;

static State s; static State attrib[16]; static int attribs;
static struct { Array v, n, c, t[UNITS]; int unit; } arr, carr[16]; static int carrs;
static Mat mv[64], pr[8], tx[UNITS][8]; static int mvi, pri, txi[UNITS];
static Tex* table[256]; static Tex* cur[UNITS]; static GLuint next_tex = 1; static GLenum error;
static uint32_t* fb; static float* zb; static int W, H;
static int up_align = 4, up_row, up_skipr, up_skipp, pk_align = 4, pk_row, pk_skipr, pk_skipp;
static Vert* batch; static int count, room; static GLenum prim; static int inside;

static void fail(GLenum e) { if (!error) error = e; }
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
typedef struct Op { struct Op* next; int code, n; union { float f[16]; int i[16]; } u; Vert v[]; } Op;
typedef struct List { GLuint id; struct List* next; Op *first, **last; } List;
static List* lists[1024]; static List* rec; static GLenum rec_mode; static GLuint next_list = 1, list_base; static int depth;
enum { O_DRAW, O_MATRIX, O_LOAD, O_PUSH, O_POP, O_MODE, O_ENABLE, O_BIND, O_COLOR, O_NORMAL, O_CALL, O_BLEND, O_ALPHA, O_DEPTH, O_DMASK,
       O_CMASK, O_SHADE, O_CULL, O_FRONT, O_LINE, O_POINT, O_FOG, O_LIGHT, O_MODEL, O_MATERIAL, O_CMAT, O_ENV, O_TEXPAR, O_CLEAR, O_CLEARC, O_CLEARD,
       O_VIEW, O_SCISSOR, O_OFFSET, O_POLY, O_PATTR, O_APOP, O_TC, O_UNIT, O_BASE, O_RANGE };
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
static void raster_state(void) {
    ras.x0 = 0; ras.y0 = 0; ras.x1 = W; ras.y1 = H;
    if (s.scissor) { int a = s.sc[0], b = s.sc[1], c = a + s.sc[2], d = b + s.sc[3]; if (a > 0) ras.x0 = a; if (b > 0) ras.y0 = b; if (c < W) ras.x1 = c; if (d < H) ras.y1 = d; }
    for (int u = 0; u < UNITS; u++) { ras.t[u] = s.tex2d[u] && cur[u] && cur[u]->level[0].px ? cur[u] : 0; ras.l[u] = ras.t[u] ? &cur[u]->level[0] : 0; }
}
/* Smaller copies of a texture for surfaces that are far away. */
static void choose_level(int u, float area_ratio) {
    Tex* t = ras.t[u]; int n = 0; ras.l[u] = &t->level[0]; ras.lin[u] = t->mag == GL_LINEAR;
    if (area_ratio <= 1) return;
    ras.lin[u] = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR;
    if (t->min == GL_NEAREST || t->min == GL_LINEAR) return;
    while (area_ratio > 2 && n + 1 < LEVELS && t->level[n + 1].px) { area_ratio /= 4; n++; }
    ras.l[u] = &t->level[n];
}
/* The usual cases of span(), with the same results: textures that multiply, "over" or no
   blending, all colours written. Colours are four 16-bit numbers. */
static int fast;
static void choose_span(void) {
    fast = s.cmask[0] && s.cmask[1] && s.cmask[2] && s.cmask[3] && (!s.depth || s.dfunc == GL_LEQUAL) && (!s.alpha || s.afunc == GL_GREATER);
    if (s.blend && !(s.bsrc == GL_SRC_ALPHA && s.bdst == GL_ONE_MINUS_SRC_ALPHA && ((s.bsrca == GL_ONE && s.bdsta == GL_ZERO) || (s.bsrca == GL_SRC_ALPHA && s.bdsta == GL_ONE_MINUS_SRC_ALPHA)))) fast = 0;
    for (int u = 0; u < UNITS; u++) if (ras.t[u] && s.env[u] != GL_MODULATE) fast = 0;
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
    int fog[3] = {(int)(s.fogc[0]*255 + .5f), (int)(s.fogc[1]*255 + .5f), (int)(s.fogc[2]*255 + .5f)}, all = s.cmask[0] && s.cmask[1] && s.cmask[2] && s.cmask[3];
    int aref = (int)(s.aref * 255 + .5f);
    for (int x = x0; x < x1; x++, c++, d++, z += dz) {
        if (!s.depth || (s.dfunc == GL_LEQUAL ? z <= *d : compare(s.dfunc, z, *d))) {
            float w = 1.f / a[A_W]; int v[4];
            for (int k = 0; k < 4; k++) { v[k] = (int)(a[A_R + k] * w + .5f); if (v[k] < 0) v[k] = 0; else if (v[k] > 255) v[k] = 255; }
            for (int u = 0; u < UNITS; u++) if (ras.t[u]) {
                uint32_t t = texel(ras.t[u], ras.l[u], a[A_S0 + 2*u] * w, a[A_T0 + 2*u] * w, ras.lin[u]); int ta = (int)(t >> 24);
                switch (s.env[u]) {
                case GL_REPLACE: for (int k = 0; k < 4; k++) v[k] = (int)(t >> 8*k & 255); break;
                case GL_DECAL: for (int k = 0; k < 3; k++) v[k] = div255((int)(t >> 8*k & 255) * ta + v[k] * (255 - ta)); break;
                case GL_ADD: for (int k = 0; k < 3; k++) { v[k] += (int)(t >> 8*k & 255); if (v[k] > 255) v[k] = 255; } v[3] = div255(v[3] * ta); break;
                case GL_BLEND: for (int k = 0; k < 3; k++) { int m = (int)(t >> 8*k & 255); v[k] = div255(v[k] * (255 - m) + (int)(s.envc[u][k] * 255) * m); } v[3] = div255(v[3] * ta); break;
                default: for (int k = 0; k < 4; k++) v[k] = div255(v[k] * (int)(t >> 8*k & 255));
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
                if (!all) { uint32_t m = (s.cmask[0] ? 0xffu : 0) | (s.cmask[1] ? 0xff00u : 0) | (s.cmask[2] ? 0xff0000u : 0) | (s.cmask[3] ? 0xff000000u : 0); n = (n & m) | (old & ~m); }
                *c = n; if (s.depth && s.dmask) *d = z;
            }
        }
        for (int k = 0; k < ATTRS; k++) a[k] += da[k];
    }
}

/* ---- triangles --------------------------------------------------------- */
typedef struct { float x, y, z, a[ATTRS]; } Scr;
static Scr to_screen(const Out* o) {
    Scr r; float i = 1.f / o->w; r.x = (o->x * i + 1) * .5f * (float)s.vp[2] + (float)s.vp[0]; r.y = (o->y * i + 1) * .5f * (float)s.vp[3] + (float)s.vp[1];
    r.z = (o->z * i + 1) * .5f * (s.far_ - s.near_) + s.near_; r.a[A_W] = i; for (int k = 1; k < ATTRS; k++) r.a[k] = o->a[k] * i; return r;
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
static void triangle(const Scr* p, const Scr* q, const Scr* r) {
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
        float ta = fabsf((s0[1]-s0[0]) * (t0[2]-t0[0]) - (s0[2]-s0[0]) * (t0[1]-t0[0])) * (float)ras.t[u]->level[0].w * (float)ras.t[u]->level[0].h; choose_level(u, ta * ia);
    }
    if (gpu && gpu_triangle(v, X, Y, zo)) return;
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
    quad_between(to_screen(&p), to_screen(&q), s.lw < 1 ? 1 : s.lw);
}
static void point(const Out* a) {
    for (int i = 0; i < 6; i++) if (plane(a, i) < 0) return;
    if (a->w <= 0) return;
    Scr p = to_screen(a), q = p; float w = s.ps < 1 ? 1 : s.ps; p.x -= w * .5f; q.x += w * .5f; quad_between(p, q, w);
}
static int outside(const Out* o) { return (o->x < -o->w) | (o->x > o->w) << 1 | (o->y < -o->w) << 2 | (o->y > o->w) << 3 | (o->z < -o->w) << 4 | (o->z > o->w) << 5; }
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
    for (int i = 1; i + 1 < n; i++) triangle(&c[0], &c[i], &c[i+1]);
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
    for (int u = 0; u < UNITS; u++) { t[0] = v->t[u][0]; t[1] = v->t[u][1]; t[2] = 0; t[3] = 1;
        if (ras.t[u] && plain_tx[u]) { c[0] = t[0]; c[1] = t[1]; } else if (ras.t[u]) { apply(&tx[u][txi[u]], t, c); if (c[3] != 0 && c[3] != 1) { c[0] /= c[3]; c[1] /= c[3]; } } else c[0] = c[1] = 0;
        o.a[A_S0+2*u] = c[0]; o.a[A_T0+2*u] = c[1]; }
#undef o
}
static Out* outs; static int outs_room;
static void draw_all(GLenum mode, const Vert* v, int n) {
    if (!fb || n <= 0) return;
    if (n > outs_room) { Out* o = realloc(outs, (size_t)n * sizeof(Out)); if (!o) { fail(GL_OUT_OF_MEMORY); return; } outs = o; outs_room = n; }
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return;
    choose_span(); gpu_state(); both = mul(&pr[pri], &mv[mvi]); for (int u = 0; u < UNITS; u++) plain_tx[u] = !memcmp(&tx[u][txi[u]], &identity, sizeof(Mat));
    for (int i = 0; i < n; i++) position(&v[i], &outs[i]);
    if (mode == GL_QUADS || mode == GL_TRIANGLES) {       /* most of a scene faces away or lies outside */
        int k = mode == GL_QUADS ? 4 : 3;
        for (int i = 0; i + k <= n; i += k) if (!hidden(&outs[i], k)) { for (int j = i; j < i + k; j++) attributes(&v[j], &outs[j]); polygon(&outs[i], k); }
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
static void draw(GLenum mode, const Vert* v, int n) { int was = sdgl_stage(T_DRAW); draw_all(mode, v, n); COUNT(0, n); (void)was; (void)sdgl_stage(was); }
static Vert* add(void) {
    if (count == room) { int r = room ? room * 2 : 4096; Vert* b = realloc(batch, (size_t)r * sizeof(Vert)); if (!b) { fail(GL_OUT_OF_MEMORY); return 0; } batch = b; room = r; }
    return &batch[count++];
}
static void finish(GLenum mode) {
    if (rec) { Op* o = record(O_DRAW, count); if (o) { o->u.i[0] = (int)mode; memcpy(o->v, batch, (size_t)count * sizeof(Vert)); } }
    if (!rec || rec_mode == GL_COMPILE_AND_EXECUTE) draw(mode, batch, count);
    count = 0;
}
static int color_given;     /* since the list began: vertices without one take the colour at the time of the call */
static void vertex(float x, float y, float z, float w) {
    if (!inside) return;
    Vert* v = add(); if (!v) return;
    v->p[0] = x; v->p[1] = y; v->p[2] = z; v->p[3] = w; memcpy(v->n, s.normal, 12); memcpy(v->c, s.color, 16); memcpy(v->t, s.tc, sizeof(v->t)); v->own_color = !rec || color_given;
}
API void glBegin(GLenum mode) { if (inside) { fail(GL_INVALID_OPERATION); return; } prim = mode; inside = 1; count = 0; }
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
static void coord(int u, float a, float b) { if (u < 0 || u >= UNITS) return; float t[2] = {a, b}; if (rec && !inside) put(O_TC, u, 2, t); s.tc[u][0] = a; s.tc[u][1] = b; }
API void glTexCoord1f(GLfloat a) { coord(0, a, 0); }
API void glTexCoord1d(GLdouble a) { coord(0, (float)a, 0); }
API void glTexCoord2f(GLfloat a, GLfloat b) { coord(0, a, b); }
API void glTexCoord2d(GLdouble a, GLdouble b) { coord(0, (float)a, (float)b); }
API void glTexCoord3f(GLfloat a, GLfloat b, GLfloat c) { (void)c; coord(0, a, b); }
API void glTexCoord3d(GLdouble a, GLdouble b, GLdouble c) { (void)c; coord(0, (float)a, (float)b); }
API void glTexCoord4f(GLfloat a, GLfloat b, GLfloat c, GLfloat d) { (void)c; if (d != 0) coord(0, a / d, b / d); }
API void glTexCoord4d(GLdouble a, GLdouble b, GLdouble c, GLdouble d) { glTexCoord4f((float)a, (float)b, (float)c, (float)d); }
API void glMultiTexCoord2fARB(GLenum u, GLfloat a, GLfloat b) { coord((int)(u - GL_TEXTURE0), a, b); }
API void glMultiTexCoord2dARB(GLenum u, GLdouble a, GLdouble b) { coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord2iARB(GLenum u, GLint a, GLint b) { coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord2sARB(GLenum u, GLshort a, GLshort b) { coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord1fARB(GLenum u, GLfloat a) { coord((int)(u - GL_TEXTURE0), a, 0); }
API void glMultiTexCoord1dARB(GLenum u, GLdouble a) { coord((int)(u - GL_TEXTURE0), (float)a, 0); }
API void glMultiTexCoord1iARB(GLenum u, GLint a) { coord((int)(u - GL_TEXTURE0), (float)a, 0); }
API void glMultiTexCoord1sARB(GLenum u, GLshort a) { coord((int)(u - GL_TEXTURE0), (float)a, 0); }
API void glMultiTexCoord3fARB(GLenum u, GLfloat a, GLfloat b, GLfloat c) { (void)c; coord((int)(u - GL_TEXTURE0), a, b); }
API void glMultiTexCoord3dARB(GLenum u, GLdouble a, GLdouble b, GLdouble c) { (void)c; coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord3iARB(GLenum u, GLint a, GLint b, GLint c) { (void)c; coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord3sARB(GLenum u, GLshort a, GLshort b, GLshort c) { (void)c; coord((int)(u - GL_TEXTURE0), (float)a, (float)b); }
API void glMultiTexCoord4fARB(GLenum u, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { (void)c; if (d != 0) coord((int)(u - GL_TEXTURE0), a / d, b / d); }
API void glMultiTexCoord4dARB(GLenum u, GLdouble a, GLdouble b, GLdouble c, GLdouble d) { glMultiTexCoord4fARB(u, (float)a, (float)b, (float)c, (float)d); }
API void glMultiTexCoord4iARB(GLenum u, GLint a, GLint b, GLint c, GLint d) { glMultiTexCoord4fARB(u, (float)a, (float)b, (float)c, (float)d); }
API void glMultiTexCoord4sARB(GLenum u, GLshort a, GLshort b, GLshort c, GLshort d) { glMultiTexCoord4fARB(u, a, b, c, d); }

/* ---- vertex arrays ----------------------------------------------------- */
static int type_size(GLenum t) { switch (t) { case GL_BYTE: case GL_UNSIGNED_BYTE: return 1; case GL_SHORT: case GL_UNSIGNED_SHORT: return 2; case GL_DOUBLE: return 8; } return 4; }
static void fetch(const Array* a, int i, float* o, int unit_range) {
    const unsigned char* p = a->p + (ptrdiff_t)i * (a->stride ? a->stride : a->size * type_size(a->type));
    for (int k = 0; k < a->size && k < 4; k++) switch (a->type) {
        case GL_FLOAT: { float f; memcpy(&f, p + 4*k, 4); o[k] = f; break; } case GL_DOUBLE: { double f; memcpy(&f, p + 8*k, 8); o[k] = (float)f; break; }
        case GL_UNSIGNED_BYTE: o[k] = unit_range ? p[k] / 255.f : p[k]; break; case GL_BYTE: o[k] = unit_range ? (float)(signed char)p[k] / 127.f : (float)(signed char)p[k]; break;
        case GL_SHORT: { short f; memcpy(&f, p + 2*k, 2); o[k] = unit_range ? (float)f / 32767.f : (float)f; break; } case GL_UNSIGNED_SHORT: { unsigned short f; memcpy(&f, p + 2*k, 2); o[k] = unit_range ? f / 65535.f : f; break; }
        case GL_INT: { int f; memcpy(&f, p + 4*k, 4); o[k] = unit_range ? (float)f / 2147483647.f : (float)f; break; } case GL_UNSIGNED_INT: { unsigned f; memcpy(&f, p + 4*k, 4); o[k] = unit_range ? (float)f / 4294967295.f : (float)f; break; }
    }
}
static void element(int i) {
    Vert* v = add(); if (!v) return;
    v->p[0] = v->p[1] = v->p[2] = 0; v->p[3] = 1; memcpy(v->n, s.normal, 12); memcpy(v->c, s.color, 16); memcpy(v->t, s.tc, sizeof(v->t)); v->own_color = !rec || color_given;
    fetch(&arr.v, i, v->p, 0); if (arr.n.on) fetch(&arr.n, i, v->n, 1); if (arr.c.on) { v->c[3] = 1; fetch(&arr.c, i, v->c, 1); v->own_color = 1; }
    for (int u = 0; u < UNITS; u++) if (arr.t[u].on) { float t[4] = {0, 0, 0, 1}; fetch(&arr.t[u], i, t, 0); v->t[u][0] = t[0]; v->t[u][1] = t[1]; }
}
API void glDrawArrays(GLenum mode, GLint first, GLsizei n) {
    if (n < 0) { fail(GL_INVALID_VALUE); return; } if (!arr.v.on || inside) return;
    count = 0; for (int i = 0; i < n; i++) element(first + i); finish(mode);
}
API void glDrawElements(GLenum mode, GLsizei n, GLenum type, const void* p) {
    if (n < 0) { fail(GL_INVALID_VALUE); return; } if (!arr.v.on || inside || !p) return;
    count = 0; for (int i = 0; i < n; i++) element(type == GL_UNSIGNED_BYTE ? ((const GLubyte*)p)[i] : type == GL_UNSIGNED_SHORT ? ((const GLushort*)p)[i] : (int)((const GLuint*)p)[i]); finish(mode);
}
API void glArrayElement(GLint i) { if (inside && arr.v.on) element(i); }
static void set(Array* a, int size, GLenum type, int stride, const void* p) { if (stride < 0 || size < 1 || size > 4) { fail(GL_INVALID_VALUE); return; } a->size = size; a->type = type; a->stride = stride; a->p = p; }
API void glVertexPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.v, n, t, st, p); }
API void glNormalPointer(GLenum t, GLsizei st, const void* p) { set(&arr.n, 3, t, st, p); }
API void glColorPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.c, n, t, st, p); }
API void glTexCoordPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.t[arr.unit], n, t, st, p); }
static void client(GLenum a, int on) { switch (a) { case GL_VERTEX_ARRAY: arr.v.on = on; break; case GL_NORMAL_ARRAY: arr.n.on = on; break; case GL_COLOR_ARRAY: arr.c.on = on; break; case GL_TEXTURE_COORD_ARRAY: arr.t[arr.unit].on = on; break; } }
API void glEnableClientState(GLenum a) { client(a, 1); }
API void glDisableClientState(GLenum a) { client(a, 0); }
API void glClientActiveTextureARB(GLenum u) { if (u - GL_TEXTURE0 < UNITS) arr.unit = (int)(u - GL_TEXTURE0); else fail(GL_INVALID_ENUM); }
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
    case GL_COLOR_MATERIAL: return &s.color_material; case GL_TEXTURE_2D: return &s.tex2d[s.unit]; }
    return c >= GL_LIGHT0 && c < GL_LIGHT0 + 8 ? &s.l[c - GL_LIGHT0].on : 0;
}
static void able(GLenum c, int on) { REC_I(O_ENABLE, on, (int)c); int* f = flag(c); if (f) *f = on; }
API void glEnable(GLenum c) { able(c, 1); }
API void glDisable(GLenum c) { able(c, 0); }
API GLboolean glIsEnabled(GLenum c) { int* f = flag(c); if (f) return *f != 0; return c == GL_VERTEX_ARRAY ? arr.v.on : c == GL_NORMAL_ARRAY ? arr.n.on : c == GL_COLOR_ARRAY ? arr.c.on : c == GL_TEXTURE_COORD_ARRAY ? arr.t[arr.unit].on : 0; }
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
    switch (p) { case GL_FOG_COLOR: for (int k = 0; k < 4; k++) s.fogc[k] = clamp01(f[k]); break; case GL_FOG_MODE: s.fogmode = (GLenum)f[0]; break; case GL_FOG_DENSITY: s.fogd = f[0]; break; case GL_FOG_START: s.fogs = f[0]; break; case GL_FOG_END: s.foge = f[0]; break; }
}
API void glFogf(GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glFogfv(p, f); }
API void glFogi(GLenum p, GLint v) { glFogf(p, (float)v); }
API void glFogiv(GLenum p, const GLint* v) { float f[4]; for (int k = 0; k < (p == GL_FOG_COLOR ? 4 : 1); k++) f[k] = p == GL_FOG_COLOR ? (float)v[k] / 2147483647.f : (float)v[k]; glFogfv(p, f); }
API void glLightfv(GLenum l, GLenum p, const GLfloat* v) {
    int i = (int)(l - GL_LIGHT0); if (i < 0 || i > 7) { fail(GL_INVALID_ENUM); return; } if (p != GL_AMBIENT && p != GL_DIFFUSE && p != GL_POSITION) return;
    if (put(O_LIGHT, i << 16 | (int)p, 4, v)) return;
    if (p == GL_AMBIENT) memcpy(s.l[i].ambient, v, 16); else if (p == GL_DIFFUSE) memcpy(s.l[i].diffuse, v, 16); else apply(&mv[mvi], v, s.l[i].pos);
}
API void glLightModelfv(GLenum p, const GLfloat* v) { if (p != GL_LIGHT_MODEL_AMBIENT) return; if (put(O_MODEL, (int)p, 4, v)) return; memcpy(s.scene, v, 16); }
API void glMaterialfv(GLenum face, GLenum p, const GLfloat* v) {
    if (face == GL_BACK || (p != GL_AMBIENT && p != GL_DIFFUSE && p != GL_AMBIENT_AND_DIFFUSE && p != GL_EMISSION)) return;
    if (put(O_MATERIAL, (int)p, 4, v)) return;
    if (p == GL_AMBIENT || p == GL_AMBIENT_AND_DIFFUSE) memcpy(s.m_amb, v, 16); if (p == GL_DIFFUSE || p == GL_AMBIENT_AND_DIFFUSE) memcpy(s.m_dif, v, 16); if (p == GL_EMISSION) memcpy(s.m_emi, v, 16);
}
API void glColorMaterial(GLenum face, GLenum m) { REC_I(O_CMAT, 0, (int)face, (int)m); s.cm_mode = m; }
API void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { REC_F(O_CLEARC, 0, r, g, b, a); s.clearc[0] = clamp01(r); s.clearc[1] = clamp01(g); s.clearc[2] = clamp01(b); s.clearc[3] = clamp01(a); }
API void glClearDepth(GLdouble d) { REC_F(O_CLEARD, 0, (float)d); s.cleard = clamp01((float)d); }
static void fill(void* to, int n, uint32_t v) {
    char* p = to; __m128i k = _mm_set1_epi32((int)v); for (; n >= 4; n -= 4, p += 16) _mm_storeu_si128((__m128i*)p, k);
    for (; n > 0; n--, p += 4) memcpy(p, &v, 4);
}
API void glClear(GLbitfield m) {
    REC_I(O_CLEAR, 0, (int)m); if (!fb) return;
    raster_state(); uint32_t c = 0, keep = 0; for (int k = 0; k < 4; k++) { c |= (uint32_t)(s.clearc[k] * 255 + .5f) << 8*k; if (!s.cmask[k]) keep |= 0xffu << 8*k; }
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
    if (m & GL_CURRENT_BIT) { TAKE(color); TAKE(normal); TAKE(tc); } if (m & GL_VIEWPORT_BIT) { TAKE(vp); TAKE(near_); TAKE(far_); } if (m & GL_TRANSFORM_BIT) TAKE(mode);
    if (m & GL_COLOR_BUFFER_BIT) { TAKE(bsrc); TAKE(bdst); TAKE(bsrca); TAKE(bdsta); TAKE(afunc); TAKE(aref); TAKE(cmask); TAKE(clearc); } if (e || m & GL_COLOR_BUFFER_BIT) { TAKE(blend); TAKE(alpha); }
    if (m & GL_DEPTH_BUFFER_BIT) { TAKE(dfunc); TAKE(dmask); TAKE(cleard); } if (e || m & GL_DEPTH_BUFFER_BIT) TAKE(depth);
    if (m & GL_POLYGON_BIT) { TAKE(cullface); TAKE(front); TAKE(poly); TAKE(factor); TAKE(units); } if (e || m & GL_POLYGON_BIT) { TAKE(cull); TAKE(offset_fill); }
    if (m & GL_FOG_BIT) { TAKE(fogmode); TAKE(fogc); TAKE(fogd); TAKE(fogs); TAKE(foge); } if (e || m & GL_FOG_BIT) TAKE(fog);
    if (m & GL_LIGHTING_BIT) { TAKE(shade); TAKE(cm_mode); TAKE(scene); TAKE(m_amb); TAKE(m_dif); TAKE(m_emi); TAKE(l); } if (e || m & GL_LIGHTING_BIT) { TAKE(light); TAKE(color_material); for (int i = 0; i < 8; i++) TAKE(l[i].on); }
    if (m & GL_SCISSOR_BIT) TAKE(sc); if (e || m & GL_SCISSOR_BIT) TAKE(scissor); if (m & GL_LINE_BIT) TAKE(lw); if (m & GL_POINT_BIT) TAKE(ps); if (e) TAKE(normalize);
    if (m & GL_TEXTURE_BIT) { TAKE(bound); TAKE(unit); TAKE(env); TAKE(envc); } if (e || m & GL_TEXTURE_BIT) TAKE(tex2d);
    s = n; rebind();
}

/* ---- textures ---------------------------------------------------------- */
static Tex* texture(GLuint id, int make) {
    Tex** p = &table[id & 255]; while (*p && (*p)->id != id) p = &(*p)->next;
    if (!*p && make && (*p = calloc(1, sizeof(Tex)))) { Tex* t = *p; t->id = id; t->min = GL_NEAREST_MIPMAP_LINEAR; t->mag = GL_LINEAR; t->ws = t->wt = GL_REPEAT; }
    return *p;
}
static void rebind(void) { for (int u = 0; u < UNITS; u++) cur[u] = texture(s.bound[u], 1); }
API void glGenTextures(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) { while (!next_tex || texture(next_tex, 0)) next_tex++; id[i] = next_tex++; } }
API void glBindTexture(GLenum target, GLuint id) { REC_I(O_BIND, 0, (int)target, (int)id); if (target != GL_TEXTURE_2D) return; s.bound[s.unit] = id; cur[s.unit] = texture(id, 1); }
API void glDeleteTextures(GLsizei n, const GLuint* id) {
    for (int i = 0; i < n; i++) { if (!id[i]) continue; Tex** p = &table[id[i] & 255]; while (*p && (*p)->id != id[i]) p = &(*p)->next;
        if (*p) { Tex* t = *p; *p = t->next; for (int l = 0; l < LEVELS; l++) { gpu_forget(&t->level[l]); free(t->level[l].px); } free(t); } for (int u = 0; u < UNITS; u++) if (s.bound[u] == id[i]) s.bound[u] = 0; }
    rebind();
}
API GLboolean glIsTexture(GLuint id) { return id && texture(id, 0) != 0; }
API void glActiveTextureARB(GLenum u) { REC_I(O_UNIT, 0, (int)u); if (u - GL_TEXTURE0 < UNITS) s.unit = (int)(u - GL_TEXTURE0); else fail(GL_INVALID_ENUM); }
API void glTexParameteri(GLenum target, GLenum p, GLint v) {
    REC_I(O_TEXPAR, 0, (int)target, (int)p, v); Tex* t = cur[s.unit]; if (target != GL_TEXTURE_2D || !t) return;
    switch (p) { case GL_TEXTURE_MIN_FILTER: t->min = (GLenum)v; break; case GL_TEXTURE_MAG_FILTER: t->mag = (GLenum)v; break; case GL_TEXTURE_WRAP_S: t->ws = (GLenum)v; break; case GL_TEXTURE_WRAP_T: t->wt = (GLenum)v; break; }
}
API void glTexParameterf(GLenum t, GLenum p, GLfloat v) { glTexParameteri(t, p, (GLint)v); }
API void glTexParameteriv(GLenum t, GLenum p, const GLint* v) { if (p != GL_TEXTURE_BORDER_COLOR) glTexParameteri(t, p, *v); }
API void glTexParameterfv(GLenum t, GLenum p, const GLfloat* v) { if (p != GL_TEXTURE_BORDER_COLOR) glTexParameteri(t, p, (GLint)*v); }
API void glTexEnvfv(GLenum target, GLenum p, const GLfloat* v) {
    if (target != GL_TEXTURE_ENV || (p != GL_TEXTURE_ENV_MODE && p != GL_TEXTURE_ENV_COLOR)) return;
    float f[4] = {v[0], p == GL_TEXTURE_ENV_COLOR ? v[1] : 0, p == GL_TEXTURE_ENV_COLOR ? v[2] : 0, p == GL_TEXTURE_ENV_COLOR ? v[3] : 0}; if (put(O_ENV, (int)p, 4, f)) return;
    if (p == GL_TEXTURE_ENV_MODE) s.env[s.unit] = (GLenum)f[0]; else for (int k = 0; k < 4; k++) s.envc[s.unit][k] = clamp01(f[k]);
}
API void glTexEnvf(GLenum t, GLenum p, GLfloat v) { float f[4] = {v, 0, 0, 0}; glTexEnvfv(t, p, f); }
API void glTexEnvi(GLenum t, GLenum p, GLint v) { glTexEnvf(t, p, (float)v); }

static int parts(GLenum f) { switch (f) { case GL_RGBA: case GL_BGRA: return 4; case GL_RGB: case GL_BGR: return 3; case GL_LUMINANCE_ALPHA: return 2; } return 1; }
static int packed(GLenum t) { return t == GL_UNSIGNED_INT_8_8_8_8 || t == GL_UNSIGNED_INT_8_8_8_8_REV; }
static size_t row_bytes(int w, GLenum f, GLenum t, int row, int align) { size_t n = (size_t)(row ? row : w) * (size_t)(packed(t) ? 4 : parts(f) * type_size(t)); return (n + (size_t)align - 1) / (size_t)align * (size_t)align; }
static uint32_t read_pixel(const unsigned char* p, GLenum f, GLenum t) {
    unsigned c[4] = {0, 0, 0, 255}; int n = parts(f);
    if (packed(t)) { uint32_t v; memcpy(&v, p, 4); for (int k = 0; k < 4; k++) c[k] = t == GL_UNSIGNED_INT_8_8_8_8 ? v >> (24 - 8*k) & 255 : v >> 8*k & 255; }
    else for (int k = 0; k < n; k++) { if (t == GL_UNSIGNED_BYTE || t == GL_BYTE) c[k] = p[k]; else if (t == GL_FLOAT) { float x; memcpy(&x, p + 4*k, 4); c[k] = (unsigned)(clamp01(x) * 255 + .5f); } else if (t == GL_UNSIGNED_SHORT) c[k] = p[2*k+1]; else c[k] = p[4*k+3]; }
    switch (f) { case GL_BGRA: case GL_BGR: { unsigned x = c[0]; c[0] = c[2]; c[2] = x; break; } case GL_LUMINANCE: c[1] = c[2] = c[0]; break; case GL_LUMINANCE_ALPHA: c[3] = c[1]; c[1] = c[2] = c[0]; break;
        case GL_ALPHA: c[3] = c[0]; c[0] = c[1] = c[2] = 0; break; case GL_RED: c[1] = c[2] = 0; break; }
    return c[0] | c[1] << 8 | c[2] << 16 | c[3] << 24;
}
static void write_pixel(unsigned char* p, uint32_t v, GLenum f, GLenum t) {
    unsigned c[4] = {v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24}; int n = parts(f);
    if (f == GL_BGRA || f == GL_BGR) { unsigned x = c[0]; c[0] = c[2]; c[2] = x; } else if (f == GL_ALPHA) c[0] = c[3]; else if (f == GL_LUMINANCE_ALPHA) c[1] = c[3];
    if (packed(t)) { uint32_t o = 0; for (int k = 0; k < 4; k++) o |= c[k] << (t == GL_UNSIGNED_INT_8_8_8_8 ? 24 - 8*k : 8*k); memcpy(p, &o, 4); return; }
    for (int k = 0; k < n; k++) { if (t == GL_FLOAT) { float x = (float)c[k] / 255.f; memcpy(p + 4*k, &x, 4); } else if (type_size(t) == 1) p[k] = (unsigned char)c[k]; else { memset(p + type_size(t)*k, (int)c[k], (size_t)type_size(t)); } }
}
static void upload(Level* l, int x, int y, int w, int h, GLenum f, GLenum t, const void* data, int opaque) {
    if (!data || w <= 0 || h <= 0) return;
    gpu_fetch(l); gpu_changed(l, y, h);
    size_t row = row_bytes(w, f, t, up_row, up_align), px = packed(t) ? 4 : (size_t)(parts(f) * type_size(t)); const unsigned char* p = (const unsigned char*)data + (size_t)up_skipr * row + (size_t)up_skipp * px;
    for (int j = 0; j < h; j++, p += row) for (int i = 0; i < w; i++) l->px[(y + j) * l->w + x + i] = read_pixel(p + (size_t)i * px, f, t) | (opaque ? 0xff000000u : 0);
}
static Level proxy;
API void glTexImage2D(GLenum target, GLint level, GLint inner, GLsizei w, GLsizei h, GLint border, GLenum f, GLenum t, const void* data) {
    (void)border; int ok = level >= 0 && level < LEVELS && w >= 0 && h >= 0 && w <= MAX_TEXTURE && h <= MAX_TEXTURE;
    if (target == GL_PROXY_TEXTURE_2D) { proxy.w = ok ? w : 0; proxy.h = ok ? h : 0; return; }
    Tex* x = cur[s.unit]; if (!ok || target != GL_TEXTURE_2D || !x) { fail(GL_INVALID_VALUE); return; }
    Level* l = &x->level[level]; if (l->w != w || l->h != h || !l->px) { gpu_forget(l); l->from = l->to = 0; free(l->px); l->px = w && h ? calloc((size_t)w * (size_t)h, 4) : 0; l->w = l->px ? w : 0; l->h = l->px ? h : 0; if (w && h && !l->px) { fail(GL_OUT_OF_MEMORY); return; } }
    if (l->px) upload(l, 0, 0, w, h, f, t, data, inner == 3 || inner == GL_RGB || inner == GL_RGB8);
}
API void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, const void* data) {
    Tex* q = cur[s.unit]; if (target != GL_TEXTURE_2D || !q || level < 0 || level >= LEVELS) { fail(GL_INVALID_VALUE); return; } Level* l = &q->level[level];
    if (!l->px || x < 0 || y < 0 || w < 0 || h < 0 || x + w > l->w || y + h > l->h) { fail(GL_INVALID_VALUE); return; } upload(l, x, y, w, h, f, t, data, 0);
}
API void glCopyTexSubImage2D(GLenum target, GLint level, GLint dx, GLint dy, GLint x, GLint y, GLsizei w, GLsizei h) {
    Tex* q = cur[s.unit]; if (target != GL_TEXTURE_2D || !q || level < 0 || level >= LEVELS || !q->level[level].px || !fb) return; Level* l = &q->level[level];
    if (gpu) {
        int a = 0, b = 0, c = w, d = h; if (a < -x) a = -x; if (a < -dx) a = -dx; if (b < -y) b = -y; if (b < -dy) b = -dy; if (c > W - x) c = W - x; if (c > l->w - dx) c = l->w - dx; if (d > H - y) d = H - y; if (d > l->h - dy) d = l->h - dy;
        if (a >= c || b >= d || gpu_copy(l, dx + a, dy + b, x + a, y + b, c - a, d - b)) return;
    }
    gpu_changed(l, 0, l->h); for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x+i >= 0 && x+i < W && y+j >= 0 && y+j < H && dx+i >= 0 && dx+i < l->w && dy+j >= 0 && dy+j < l->h) l->px[(dy+j) * l->w + dx+i] = fb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)];
}
API void glCopyTexImage2D(GLenum target, GLint level, GLenum inner, GLint x, GLint y, GLsizei w, GLsizei h, GLint border) { glTexImage2D(target, level, (GLint)inner, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, 0); glCopyTexSubImage2D(target, level, 0, 0, x, y, w, h); }
static void download(const uint32_t* px, int stride, int w, int h, GLenum f, GLenum t, void* out) {
    size_t row = row_bytes(w, f, t, pk_row, pk_align), n = packed(t) ? 4 : (size_t)(parts(f) * type_size(t)); unsigned char* p = (unsigned char*)out + (size_t)pk_skipr * row + (size_t)pk_skipp * n;
    for (int j = 0; j < h; j++, p += row) for (int i = 0; i < w; i++) write_pixel(p + (size_t)i * n, px[(ptrdiff_t)j * stride + i], f, t);
}
API void glGetTexImage(GLenum target, GLint level, GLenum f, GLenum t, void* out) { Tex* x = cur[s.unit]; if (target == GL_TEXTURE_2D && x && level >= 0 && level < LEVELS && x->level[level].px && out) { gpu_fetch(&x->level[level]); download(x->level[level].px, x->level[level].w, x->level[level].w, x->level[level].h, f, t, out); } }
API void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void* out) {
    if (!fb || !out || w <= 0 || h <= 0) return;
    gpu_look(f == GL_DEPTH_COMPONENT);
    if (f == GL_DEPTH_COMPONENT) { size_t row = row_bytes(w, f, t, pk_row, pk_align); for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { float d = x+i >= 0 && x+i < W && y+j >= 0 && y+j < H ? zb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)] : 1; if (t == GL_FLOAT) memcpy((char*)out + (size_t)j * row + (size_t)i * 4, &d, 4); } return; }
    uint32_t* line_ = malloc((size_t)w * 4); if (!line_) { fail(GL_OUT_OF_MEMORY); return; } size_t row = row_bytes(w, f, t, pk_row, pk_align);
    for (int j = 0; j < h; j++) { for (int i = 0; i < w; i++) line_[i] = x+i >= 0 && x+i < W && y+j >= 0 && y+j < H ? fb[(size_t)(y+j) * (size_t)W + (size_t)(x+i)] : 0; download(line_, w, w, 1, f, t, (char*)out + (size_t)j * row); }
    free(line_);
}
API void glPixelStorei(GLenum p, GLint v) {
    switch (p) { case GL_UNPACK_ALIGNMENT: up_align = v; break; case GL_UNPACK_ROW_LENGTH: up_row = v; break; case GL_UNPACK_SKIP_ROWS: up_skipr = v; break; case GL_UNPACK_SKIP_PIXELS: up_skipp = v; break;
    case GL_PACK_ALIGNMENT: pk_align = v; break; case GL_PACK_ROW_LENGTH: pk_row = v; break; case GL_PACK_SKIP_ROWS: pk_skipr = v; break; case GL_PACK_SKIP_PIXELS: pk_skipp = v; break; }
}
API void glPixelStoref(GLenum p, GLfloat v) { glPixelStorei(p, (GLint)v); }

/* ---- lists ------------------------------------------------------------- */
static List** find(GLuint id) { List** p = &lists[id & 1023]; while (*p && (*p)->id != id) p = &(*p)->next; return p; }
static void empty(List* l) { for (Op* o = l->first; o;) { Op* n = o->next; free(o); o = n; } l->first = 0; l->last = &l->first; }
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
    if (rec_mode == GL_COMPILE) { memcpy(s.color, before.color, 16); memcpy(s.normal, before.normal, 12); memcpy(s.tc, before.tc, sizeof(s.tc)); }
}
API void glCallList(GLuint id) {
    REC_I(O_CALL, 0, (int)id); List* l = *find(id); if (!l || depth >= 64) return;
    List* was = rec; rec = 0; depth++;      /* what a list does is not recorded again */
    for (Op* o = l->first; o; o = o->next) { const float* f = o->u.f; const int* i = o->u.i; const GLenum* e = (const GLenum*)i;
        switch (o->code) {
        case O_DRAW: draw(e[0], o->v, o->n); break; case O_MATRIX: glMultMatrixf(f); break; case O_LOAD: glLoadMatrixf(f); break; case O_PUSH: glPushMatrix(); break; case O_POP: glPopMatrix(); break;
        case O_MODE: glMatrixMode(e[0]); break; case O_ENABLE: able(e[0], o->n); break; case O_BIND: glBindTexture(e[0], e[1]); break; case O_COLOR: memcpy(s.color, f, 16); break; case O_NORMAL: memcpy(s.normal, f, 12); break;
        case O_CALL: glCallList(e[0]); break; case O_BLEND: glBlendFuncSeparateEXT(e[0], e[1], e[2], e[3]); break; case O_ALPHA: glAlphaFunc((GLenum)o->n, f[0]); break; case O_DEPTH: glDepthFunc(e[0]); break; case O_DMASK: glDepthMask((GLboolean)i[0]); break;
        case O_CMASK: glColorMask((GLboolean)i[0], (GLboolean)i[1], (GLboolean)i[2], (GLboolean)i[3]); break; case O_SHADE: glShadeModel(e[0]); break; case O_CULL: glCullFace(e[0]); break; case O_FRONT: glFrontFace(e[0]); break;
        case O_LINE: glLineWidth(f[0]); break; case O_POINT: glPointSize(f[0]); break; case O_FOG: glFogfv((GLenum)o->n, f); break; case O_LIGHT: glLightfv(GL_LIGHT0 + (GLenum)(o->n >> 16), (GLenum)(o->n & 0xffff), f); break;
        case O_MODEL: glLightModelfv((GLenum)o->n, f); break; case O_MATERIAL: glMaterialfv(GL_FRONT, (GLenum)o->n, f); break; case O_CMAT: glColorMaterial(e[0], e[1]); break; case O_ENV: glTexEnvfv(GL_TEXTURE_ENV, (GLenum)o->n, f); break;
        case O_TEXPAR: glTexParameteri(e[0], e[1], i[2]); break; case O_CLEAR: glClear(e[0]); break; case O_CLEARC: glClearColor(f[0], f[1], f[2], f[3]); break; case O_CLEARD: glClearDepth(f[0]); break; case O_VIEW: glViewport(i[0], i[1], i[2], i[3]); break;
        case O_SCISSOR: glScissor(i[0], i[1], i[2], i[3]); break; case O_OFFSET: glPolygonOffset(f[0], f[1]); break; case O_POLY: glPolygonMode(e[0], e[1]); break; case O_PATTR: glPushAttrib(e[0]); break; case O_APOP: glPopAttrib(); break;
        case O_TC: s.tc[o->n][0] = f[0]; s.tc[o->n][1] = f[1]; break; case O_UNIT: glActiveTextureARB(e[0]); break; case O_BASE: list_base = e[0]; break; case O_RANGE: glDepthRange(f[0], f[1]); break;
        } }
    depth--; rec = was;
}
API void glListBase(GLuint b) { REC_I(O_BASE, 0, (int)b); list_base = b; }
API void glCallLists(GLsizei n, GLenum t, const void* p) {
    const unsigned char* b = p;
    for (int i = 0; i < n; i++) { GLuint id = t == GL_BYTE ? (GLuint)(signed char)b[i] : t == GL_UNSIGNED_BYTE ? b[i] : t == GL_SHORT ? (GLuint)((const short*)p)[i] : t == GL_UNSIGNED_SHORT ? ((const unsigned short*)p)[i] : ((const GLuint*)p)[i]; glCallList(list_base + id); }
}

/* ---- questions --------------------------------------------------------- */
API GLenum glGetError(void) { GLenum e = error; error = 0; return e; }
API const GLubyte* glGetString(GLenum n) {
    switch (n) { case GL_VENDOR: return (const GLubyte*)"SDOS"; case GL_RENDERER: return (const GLubyte*)(gpu ? "SDOS on AMD Radeon" : "SDOS software renderer"); case GL_VERSION: return (const GLubyte*)"1.1 SDOS";
        case GL_EXTENSIONS: return (const GLubyte*)"GL_ARB_multitexture GL_EXT_blend_func_separate GL_EXT_bgra GL_EXT_texture_edge_clamp GL_EXT_rescale_normal"; }
    fail(GL_INVALID_ENUM); return 0;
}
static int values(GLenum p, double* o) {
#define GIVE(n, x) do { for (int k_ = 0; k_ < (n); k_++) o[k_] = (double)(x); return n; } while (0)
    switch (p) {
    case GL_MODELVIEW_MATRIX: GIVE(16, mv[mvi].m[k_]); case GL_PROJECTION_MATRIX: GIVE(16, pr[pri].m[k_]); case GL_TEXTURE_MATRIX: GIVE(16, tx[s.unit][txi[s.unit]].m[k_]); case GL_VIEWPORT: GIVE(4, s.vp[k_]); case GL_SCISSOR_BOX: GIVE(4, s.sc[k_]);
    case GL_CURRENT_COLOR: GIVE(4, s.color[k_]); case GL_CURRENT_NORMAL: GIVE(3, s.normal[k_]); case GL_FOG_COLOR: GIVE(4, s.fogc[k_]); case GL_COLOR_CLEAR_VALUE: GIVE(4, s.clearc[k_]); case GL_COLOR_WRITEMASK: GIVE(4, s.cmask[k_]); case GL_LIGHT_MODEL_AMBIENT: GIVE(4, s.scene[k_]);
    case GL_MAX_VIEWPORT_DIMS: GIVE(2, 4096); case GL_DEPTH_RANGE: GIVE(2, k_ ? s.far_ : s.near_); case GL_POLYGON_MODE: GIVE(2, s.poly); case GL_MAX_TEXTURE_SIZE: GIVE(1, MAX_TEXTURE); case GL_MAX_TEXTURE_UNITS_ARB: GIVE(1, UNITS); case GL_MAX_LIGHTS: GIVE(1, 8);
    case GL_MAX_MODELVIEW_STACK_DEPTH: GIVE(1, 64); case GL_MAX_PROJECTION_STACK_DEPTH: case GL_MAX_TEXTURE_STACK_DEPTH: GIVE(1, 8); case GL_MAX_LIST_NESTING: GIVE(1, 64); case GL_MAX_ATTRIB_STACK_DEPTH: case GL_MAX_CLIENT_ATTRIB_STACK_DEPTH: GIVE(1, 16);
    case GL_MATRIX_MODE: GIVE(1, s.mode); case GL_MODELVIEW_STACK_DEPTH: GIVE(1, mvi + 1); case GL_PROJECTION_STACK_DEPTH: GIVE(1, pri + 1); case GL_TEXTURE_STACK_DEPTH: GIVE(1, txi[s.unit] + 1); case GL_TEXTURE_BINDING_2D: GIVE(1, s.bound[s.unit]);
    case GL_ACTIVE_TEXTURE_ARB: GIVE(1, GL_TEXTURE0 + s.unit); case GL_CLIENT_ACTIVE_TEXTURE_ARB: GIVE(1, GL_TEXTURE0 + arr.unit); case GL_DEPTH_FUNC: GIVE(1, s.dfunc); case GL_DEPTH_WRITEMASK: GIVE(1, s.dmask); case GL_DEPTH_CLEAR_VALUE: GIVE(1, s.cleard);
    case GL_BLEND_SRC: GIVE(1, s.bsrc); case GL_BLEND_DST: GIVE(1, s.bdst); case GL_ALPHA_TEST_FUNC: GIVE(1, s.afunc); case GL_ALPHA_TEST_REF: GIVE(1, s.aref); case GL_SHADE_MODEL: GIVE(1, s.shade); case GL_CULL_FACE_MODE: GIVE(1, s.cullface); case GL_FRONT_FACE: GIVE(1, s.front);
    case GL_FOG_MODE: GIVE(1, s.fogmode); case GL_FOG_DENSITY: GIVE(1, s.fogd); case GL_FOG_START: GIVE(1, s.fogs); case GL_FOG_END: GIVE(1, s.foge); case GL_LINE_WIDTH: GIVE(1, s.lw); case GL_POINT_SIZE: GIVE(1, s.ps); case GL_LIST_INDEX: GIVE(1, rec ? building.id : 0); case GL_LIST_BASE: GIVE(1, list_base);
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: GIVE(1, 8); case GL_DEPTH_BITS: GIVE(1, 24); case GL_DOUBLEBUFFER: case GL_RGBA_MODE: GIVE(1, 1); case GL_UNPACK_ALIGNMENT: GIVE(1, up_align); case GL_PACK_ALIGNMENT: GIVE(1, pk_align);
    case GL_DRAW_BUFFER: case GL_READ_BUFFER: GIVE(1, GL_BACK); case GL_RENDER_MODE: GIVE(1, GL_RENDER); case GL_ATTRIB_STACK_DEPTH: GIVE(1, attribs); case GL_CLIENT_ATTRIB_STACK_DEPTH: GIVE(1, carrs);
    }
    int* f = flag(p); o[0] = f ? *f : 0; return 1;
}
static int unit_range(GLenum p) { return p == GL_CURRENT_COLOR || p == GL_FOG_COLOR || p == GL_COLOR_CLEAR_VALUE || p == GL_LIGHT_MODEL_AMBIENT || p == GL_CURRENT_NORMAL || p == GL_DEPTH_RANGE || p == GL_DEPTH_CLEAR_VALUE || p == GL_ALPHA_TEST_REF; }
API void glGetFloatv(GLenum p, GLfloat* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = (float)o[i]; }
API void glGetDoublev(GLenum p, GLdouble* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = o[i]; }
API void glGetIntegerv(GLenum p, GLint* v) { double o[16]; int n = values(p, o), u = unit_range(p); for (int i = 0; i < n; i++) v[i] = (GLint)(u ? o[i] * 2147483647. : o[i] < 0 ? o[i] - .5 : o[i] + .5); }
API void glGetBooleanv(GLenum p, GLboolean* v) { double o[16]; int n = values(p, o); for (int i = 0; i < n; i++) v[i] = o[i] != 0; }
API void glGetPointerv(GLenum p, void** v) { *v = (void*)(p == GL_VERTEX_ARRAY_POINTER ? arr.v.p : p == GL_NORMAL_ARRAY_POINTER ? arr.n.p : p == GL_COLOR_ARRAY_POINTER ? arr.c.p : p == GL_TEXTURE_COORD_ARRAY_POINTER ? arr.t[arr.unit].p : 0); }
API void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum p, GLint* v) {
    const Level* l = target == GL_PROXY_TEXTURE_2D ? &proxy : cur[s.unit] && level >= 0 && level < LEVELS ? &cur[s.unit]->level[level] : 0;
    switch (p) { case GL_TEXTURE_WIDTH: *v = l ? l->w : 0; break; case GL_TEXTURE_HEIGHT: *v = l ? l->h : 0; break; case GL_TEXTURE_INTERNAL_FORMAT: *v = GL_RGBA8; break; case GL_TEXTURE_BORDER: *v = 0; break; default: *v = 8; }
}
API void glGetTexLevelParameterfv(GLenum t, GLint l, GLenum p, GLfloat* v) { GLint i; glGetTexLevelParameteriv(t, l, p, &i); *v = (float)i; }
API void glGetTexParameteriv(GLenum target, GLenum p, GLint* v) { (void)target; const Tex* t = cur[s.unit]; if (!t) return; *v = (GLint)(p == GL_TEXTURE_MIN_FILTER ? t->min : p == GL_TEXTURE_MAG_FILTER ? t->mag : p == GL_TEXTURE_WRAP_S ? t->ws : p == GL_TEXTURE_WRAP_T ? t->wt : 0); }
API void glGetTexParameterfv(GLenum t, GLenum p, GLfloat* v) { GLint i = 0; glGetTexParameteriv(t, p, &i); *v = (float)i; }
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
    int changed = w != W || h != H || !fb; if (changed) { uint32_t* f = calloc((size_t)w * (size_t)h, 4); float* z = malloc((size_t)w * (size_t)h * 4); if (!f || !z) { free(f); free(z); return -1; }
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) z[i] = 1; gpu_look(0); if (gpu) gpu_restart(); free(fb); free(zb); fb = f; zb = z; W = w; H = h; if (gpu) gpu_size(); }
    if (started) return 0;
    started = 1; mv[0] = pr[0] = identity; for (int u = 0; u < UNITS; u++) { tx[u][0] = identity; s.env[u] = GL_MODULATE; }
    s.bsrc = s.bsrca = GL_ONE; s.bdst = s.bdsta = GL_ZERO; s.afunc = GL_ALWAYS; s.dfunc = GL_LESS; s.cullface = GL_BACK; s.front = GL_CCW; s.shade = GL_SMOOTH; s.poly = GL_FILL; s.fogmode = GL_EXP; s.cm_mode = GL_AMBIENT_AND_DIFFUSE; s.mode = GL_MODELVIEW;
    s.dmask = 1; for (int k = 0; k < 4; k++) { s.cmask[k] = 1; s.color[k] = 1; s.scene[k] = k == 3 ? 1 : .2f; s.m_amb[k] = k == 3 ? 1 : .2f; s.m_dif[k] = k == 3 ? 1 : .8f; } s.m_emi[3] = 1;
    s.fogd = 1; s.foge = 1; s.cleard = 1; s.lw = s.ps = 1; s.far_ = 1; s.normal[2] = 1; for (int k = 0; k < 4; k++) s.l[0].diffuse[k] = 1; for (int i = 0; i < 8; i++) { s.l[i].pos[2] = 1; s.l[i].ambient[3] = 1; }
    s.vp[2] = s.sc[2] = w; s.vp[3] = s.sc[3] = h; rebind(); return 0;
}
const uint32_t* sdgl_pixels(int* w, int* h) { gpu_look(0); *w = W; *h = H; return fb; }
