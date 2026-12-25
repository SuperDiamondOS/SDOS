/* The pixels of an OpenGL 1.x picture on GCN compute units, with the arithmetic of the
   software renderer (src_expansions/lwjgl/.../gl.c). One group of 64 lanes owns one tile
   of 8 x 8 pixels: it reads the tile, goes through the triangles listed for it in the
   order in which they were drawn, and writes the tile back. No locks are needed and
   blending is in order. Layout of the memory: radeon_gl.h. */
#include "../radeon_gl.h"
typedef unsigned u32;
typedef unsigned uint4 __attribute__((vector_size(16)));
#ifndef RASTER_HOST
#define KERNEL
/* s_load: the same value for all lanes, through the scalar cache. The compiler joins neighbours. */
u32 s_load(uint4, u32, u32) __asm__("llvm.amdgcn.s.buffer.load.i32");
u32 raw_load(uint4, u32, u32, u32) __asm__("llvm.amdgcn.raw.buffer.load.i32");
void raw_store(u32, uint4, u32, u32, u32) __asm__("llvm.amdgcn.raw.buffer.store.i32");
float rcp(float) __asm__("llvm.amdgcn.rcp.f32");
u32 mul24(u32, u32) __asm__("llvm.amdgcn.mul.u24.i32");
int smul24(int, int) __asm__("llvm.amdgcn.mul.i24.i32");
#else
#define mul24(a, b) ((u32)(a) * (u32)(b))
#define smul24(a, b) ((int)(a) * (int)(b))
#define rcp(x) (1.f / (x))
#endif
/* Multiplying numbers of at most 24 bits takes a quarter of the time of 32 bits. The compiler
   does that only where it sees the size: hence mul24 and the masks that change nothing. */
#define INLINE static inline __attribute__((always_inline))
typedef struct { u32 w[16]; } Words;
INLINE Words s_words(uint4 mem, u32 at) {
    Words r;
#define W(k) r.w[k] = s_load(mem, at + (k) * 4, 0);
    W(0) W(1) W(2) W(3) W(4) W(5) W(6) W(7) W(8) W(9) W(10) W(11) W(12) W(13) W(14) W(15)
#undef W
    return r;
}
INLINE float as_float(u32 v) { union { u32 u; float f; } x; x.u = v; return x.f; }
INLINE u32 as_uint(float v) { union { u32 u; float f; } x; x.f = v; return x.u; }
INLINE int clamp255(int v) { v = v < 0 ? 0 : v; return v > 255 ? 255 : v; }
INLINE int div255(int x) { x += 128; return (x + (x >> 8)) >> 8; }
INLINE int compare(u32 f, float a, float b) { /* f: bit 0 less, 1 equal, 2 greater, as GL_NEVER + f */
    return ((f & 1) && a < b) || ((f & 2) && a == b) || ((f & 4) && a > b);
}
INLINE int wrap(int i, int n, int repeat) {
    if (repeat) {
        if (!(n & (n - 1))) return i & (n - 1);
        i -= (int)__builtin_floorf((float)i / (float)n) * n; return i < 0 ? i + n : i >= n ? i - n : i;
    }
    i = i < 0 ? 0 : i; return i >= n ? n - 1 : i;
}
/* Four texels; ax and ay are 0 to 128. Two channels at a time from left to right. */
INLINE u32 mix4(u32 a, u32 b, u32 c, u32 d, int ax, int ay) {
    u32 l = (u32)ax & 255, r = (u32)(128 - ax) & 255, m = (u32)ay & 255, n = (u32)(128 - ay) & 255, two = 0xff00ff;
    u32 p = mul24(a & two, r) + mul24(b & two, l), q = mul24(c & two, r) + mul24(d & two, l), v = mul24(a >> 8 & two, r) + mul24(b >> 8 & two, l), w = mul24(c >> 8 & two, r) + mul24(d >> 8 & two, l);
    return (mul24(p & 0xffff, n) + mul24(q & 0xffff, m)) >> 14 | (mul24(v & 0xffff, n) + mul24(w & 0xffff, m)) >> 14 << 8 | (mul24(p >> 16, n) + mul24(q >> 16, m)) >> 14 << 16 | (mul24(v >> 16, n) + mul24(w >> 16, m)) >> 14 << 24;
}
INLINE u32 texel(uint4 mem, u32 at, u32 size, float u, float v, int rs, int rt, int linear) {
    int w = (int)(size & 0xffff), h = (int)(size >> 16);
    if (!linear) return raw_load(mem, at + (u32)((wrap((int)__builtin_floorf(v * (float)h), h, rt) & 0xffff) * w + wrap((int)__builtin_floorf(u * (float)w), w, rs)) * 4, 0, 0);
    float x = u * (float)w - .5f, y = v * (float)h - .5f, fx = __builtin_floorf(x), fy = __builtin_floorf(y); int ix = (int)fx, iy = (int)fy, ax = (int)((x - fx) * 128), ay = (int)((y - fy) * 128);
    int x0 = wrap(ix, w, rs), x1 = wrap(ix + 1, w, rs), y0 = (wrap(iy, h, rt) & 0xffff) * w, y1 = (wrap(iy + 1, h, rt) & 0xffff) * w;
    u32 a = raw_load(mem, at + (u32)(y0 + x0) * 4, 0, 0), b = raw_load(mem, at + (u32)(y0 + x1) * 4, 0, 0), c = raw_load(mem, at + (u32)(y1 + x0) * 4, 0, 0), d = raw_load(mem, at + (u32)(y1 + x1) * 4, 0, 0);
    return mix4(a, b, c, d, ax, ay);
}
INLINE int factor(u32 f, int sc, int sa, int dc, int da, int alpha) {
    switch (f) {
    case RGL_ZERO: return 0; case RGL_SRC_COLOR: return sc; case RGL_ONE_MINUS_SRC_COLOR: return 255 - sc; case RGL_DST_COLOR: return dc; case RGL_ONE_MINUS_DST_COLOR: return 255 - dc;
    case RGL_SRC_ALPHA: return sa; case RGL_ONE_MINUS_SRC_ALPHA: return 255 - sa; case RGL_DST_ALPHA: return da; case RGL_ONE_MINUS_DST_ALPHA: return 255 - da;
    case RGL_SRC_ALPHA_SATURATE: return alpha ? 255 : sa < 255 - da ? sa : 255 - da;
    } return 255;
}
INLINE int blend1(int s, int d, u32 fs, u32 fd, int sa, int da, int alpha) {
    int r = div255((int)(mul24(s, factor(fs, s, sa, d, da, alpha)) + mul24(d, factor(fd, s, sa, d, da, alpha)))); return r > 255 ? 255 : r;
}
/* One corner's 4 colour bytes, weighted. */
#define CHANNEL(k) ((float)(t[1] >> (k) & 255) * g0 + (float)(t[2] >> (k) & 255) * g1 + (float)(t[3] >> (k) & 255) * g2)

KERNEL void raster(uint4 mem, u32 params, u32 group_x, u32 group_y, u32 lane) {
    const Words P_ = s_words(mem, params);
#define P P_.w
    u32 tile = group_y * P[RGL_P_TILES_X] + group_x, from = s_load(mem, P[RGL_P_STARTS] + tile * 4, 0), to = s_load(mem, P[RGL_P_STARTS] + tile * 4 + 4, 0);
    if (from == to) return;
    int tx = (int)(group_x * 8), ty = (int)(group_y * 8), lx = (int)(lane & 7), ly = (int)(lane >> 3), x = tx + lx, y = ty + ly;
    if (x >= (int)P[RGL_P_WIDTH] || y >= (int)P[RGL_P_HEIGHT]) return;
    u32 pixel = ((u32)y * P[RGL_P_WIDTH] + (u32)x) * 4, color = raw_load(mem, P[RGL_P_COLOR] + pixel, 0, 0); float depth = as_float(raw_load(mem, P[RGL_P_DEPTH] + pixel, 0, 0));
    for (u32 n = from; n < to; n++) {
        u32 at = P[RGL_P_TRIANGLES] + s_load(mem, P[RGL_P_BINS] + n * 4, 0) * RGL_TRIANGLE_BYTES;
        const Words h_ = s_words(mem, at), S_ = s_words(mem, P[RGL_P_STATES] + (h_.w[0] & 0xffff) * RGL_STATE_BYTES), t_ = s_words(mem, at + 64);
#define h h_.w
#define S S_.w
#define t t_.w /* words 16 to 31; 17 to 19 are the colours */
        u32 flags = S[RGL_S_FLAGS], mask = S[RGL_S_MASK];
        int inside = x >= (int)(S[RGL_S_FROM] & 0xffff) && y >= (int)(S[RGL_S_FROM] >> 16) && x < (int)(S[RGL_S_TO] & 0xffff) && y < (int)(S[RGL_S_TO] >> 16);
        if (h[0] & RGL_T_CLEAR) {
            if (inside) { if (h[1] & 1) color = (h[2] & mask) | (color & ~mask); if (h[1] & 2) depth = as_float(h[3]); }
        } else {
            /* Edges in whole pixels from the tile's first one; the rounding is exact because steps are whole.
               a * b of up to 24 bits each in halves of 12 bits, only with values that all lanes share: the scalar
               unit does it. Far outside the sign is all that counts, so the upper part may stop at 2^14. */
            int X0 = (int)h[2], X1 = (int)h[3], X2 = (int)h[4], Y0 = (int)h[5], Y1 = (int)h[6], Y2 = (int)h[7], cx = tx * 256 + 128, cy = ty * 256 + 128, out = 0;
#define EDGE(xa, ya, xb, yb) do { int ax = (xb) - (xa), ay = (yb) - (ya), px = cx - (xa), py = cy - (ya), a0 = ax & 4095, a1 = ax >> 12, b0 = ay & 4095, b1 = ay >> 12, p0 = px & 4095, p1 = px >> 12, q0 = py & 4095, q1 = py >> 12; \
                int hi = a1 * q1 - b1 * p1, mid = a1 * q0 + a0 * q1 - b1 * p0 - b0 * p1, lo = a0 * q0 - b0 * p0 - (ay < 0 || (!ay && ax < 0) ? 0 : 1); hi = hi < -16384 ? -16384 : hi; hi = hi > 16384 ? 16384 : hi; \
                out |= hi * 65536 + mid * 16 + (lo >> 8) + smul24(ax, ly) - smul24(ay, lx); } while (0)
            EDGE(X0, Y0, X1, Y1); EDGE(X1, Y1, X2, Y2); EDGE(X2, Y2, X0, Y0); inside = inside & (out >= 0);
            if (inside) {
                float ex = (float)(X1 - X0), ey = (float)(Y1 - Y0), fx = (float)(X2 - X0), fy = (float)(Y2 - Y0), ia = rcp(ex * fy - fx * ey);
                float ox = (float)(x * 256 + 128 - X0), oy = (float)(y * 256 + 128 - Y0), b1 = (fy * ox - fx * oy) * ia, b2 = (ex * oy - ey * ox) * ia, z0 = as_float(h[8]);
                float z = z0 + (as_float(h[9]) - z0) * b1 + (as_float(h[10]) - z0) * b2;
                int seen = !(flags & RGL_DEPTH) || compare(S[RGL_S_FUNCS] & 7, z, depth);
                if (seen) {
                    float b0 = 1.f - b1 - b2, g0 = b0 * as_float(h[11]), g1 = b1 * as_float(h[12]), g2 = b2 * as_float(h[13]), w = rcp(g0 + g1 + g2); g0 *= w; g1 *= w; g2 *= w;
                    int r, g, b, a;
                    if (t[1] == t[2] && t[1] == t[3]) { r = (int)(t[1] & 255); g = (int)(t[1] >> 8 & 255); b = (int)(t[1] >> 16 & 255); a = (int)(t[1] >> 24); }
                    else { r = clamp255((int)(CHANNEL(0) + .5f)); g = clamp255((int)(CHANNEL(8) + .5f)); b = clamp255((int)(CHANNEL(16) + .5f)); a = clamp255((int)(CHANNEL(24) + .5f)); }
                    for (u32 u = 0; u < 2; u++) {
                        if (u && flags & RGL_TINT) { u32 k = S[RGL_S_TINT]; int m = (int)(k >> 24); r = div255((int)(mul24(r, 255 - m) + mul24(k & 255, m))); g = div255((int)(mul24(g, 255 - m) + mul24(k >> 8 & 255, m))); b = div255((int)(mul24(b, 255 - m) + mul24(k >> 16 & 255, m))); }
                        if (!(flags & (RGL_TEXTURE0 << u))) continue;
                        u32 slot = P[RGL_P_LEVELS] + (h[1] >> (16 * u) & 0xffff) * RGL_LEVEL_BYTES, o = s_load(mem, slot, 0), size = s_load(mem, slot + 4, 0), env = S[RGL_S_FUNCS] >> (8 + 4 * u) & 15;
                        float s0 = u ? as_float(t[10]) : as_float(t[4]), s1 = u ? as_float(t[11]) : as_float(t[5]), s2 = u ? as_float(t[12]) : as_float(t[6]), t0 = u ? as_float(t[13]) : as_float(t[7]), t1 = u ? as_float(t[14]) : as_float(t[8]), t2 = u ? as_float(t[15]) : as_float(t[9]);
                        u32 c = texel(mem, o, size, s0 * g0 + s1 * g1 + s2 * g2, t0 * g0 + t1 * g1 + t2 * g2, (flags >> (RGL_REPEAT_SHIFT + 2 * u) & 1) != 0, (flags >> (RGL_REPEAT_SHIFT + 1 + 2 * u) & 1) != 0, (h[0] >> (RGL_T_LINEAR_SHIFT + u) & 1) != 0);
                        int cr = (int)(c & 255), cg = (int)(c >> 8 & 255), cb = (int)(c >> 16 & 255), ca = (int)(c >> 24);
                        if (env == RGL_REPLACE) { r = cr; g = cg; b = cb; a = ca; }
                        else if (env == RGL_DECAL) { r = div255(cr * ca + r * (255 - ca)); g = div255(cg * ca + g * (255 - ca)); b = div255(cb * ca + b * (255 - ca)); }
                        else if (env == RGL_ADD) { r = clamp255(r + cr); g = clamp255(g + cg); b = clamp255(b + cb); a = div255(a * ca); }
                        else if (env == RGL_BLEND) { u32 k = S[RGL_S_ENV0 + u]; r = div255(r * (255 - cr) + (int)(k & 255) * cr); g = div255(g * (255 - cg) + (int)(k >> 8 & 255) * cg); b = div255(b * (255 - cb) + (int)(k >> 16 & 255) * cb); a = div255(a * ca); }
                        else { r = div255((int)mul24(r, cr)); g = div255((int)mul24(g, cg)); b = div255((int)mul24(b, cb)); a = flags & (RGL_TAKE_ALPHA0 << u) ? ca : flags & (RGL_KEEP_ALPHA0 << u) ? a : div255((int)mul24(a, ca)); }
                    }
                    if (!(flags & RGL_ALPHA) || compare(S[RGL_S_FUNCS] >> 4 & 7, (float)a, (float)S[RGL_S_AREF])) {
                        if (flags & RGL_FOG) {
                            int f = (int)((as_float(h[14]) * g0 + as_float(h[15]) * g1 + as_float(t[0]) * g2) * 256); f = (f < 0 ? 0 : f > 256 ? 256 : f); u32 k = S[RGL_S_FOG];
                            r = (int)((mul24(r, f) + mul24(k & 255, 256 - f)) >> 8); g = (int)((mul24(g, f) + mul24(k >> 8 & 255, 256 - f)) >> 8); b = (int)((mul24(b, f) + mul24(k >> 16 & 255, 256 - f)) >> 8);
                        }
                        if (flags & RGL_BLENDING) {
                            int dr = (int)(color & 255), dg = (int)(color >> 8 & 255), db = (int)(color >> 16 & 255), da = (int)(color >> 24); u32 k = S[RGL_S_BLEND], fs = k & 255, fd = k >> 8 & 255; int sa = a;
                            r = blend1(r, dr, fs, fd, sa, da, 0); g = blend1(g, dg, fs, fd, sa, da, 0); b = blend1(b, db, fs, fd, sa, da, 0); a = blend1(sa, da, k >> 16 & 255, k >> 24, sa, da, 1);
                        }
                        color = (((u32)r | (u32)g << 8 | (u32)b << 16 | (u32)a << 24) & mask) | (color & ~mask);
                        if ((flags & (RGL_DEPTH | RGL_DEPTH_WRITE)) == (RGL_DEPTH | RGL_DEPTH_WRITE)) depth = z;
                    }
                }
            }
        }
    }
    raw_store(color, mem, P[RGL_P_COLOR] + pixel, 0, 0); raw_store(as_uint(depth), mem, P[RGL_P_DEPTH] + pixel, 0, 0);
}

/* A part of the picture into a texture (glCopyTexSubImage2D). */
KERNEL void copy(uint4 mem, u32 params, u32 group_x, u32 group_y, u32 lane) {
    const Words P_ = s_words(mem, params); u32 x = group_x * 64 + lane; if (x >= P[RGL_C_WIDTH]) return;
    raw_store(raw_load(mem, P[RGL_C_FROM] + (group_y * P[RGL_C_FROM_STRIDE] + x) * 4, 0, 0), mem, P[RGL_C_TO] + (group_y * P[RGL_C_TO_STRIDE] + x) * 4, 0, 0);
}
