#ifndef SDOS_RADEON_GL_H
#define SDOS_RADEON_GL_H
/* Between shaders/raster.cl, the driver (gl_device.c) and an OpenGL library: what lies in
   the card's memory. All offsets are bytes from the start of the driver's region. */
#define RGL_TILE 8U
#define RGL_TRIANGLE_BYTES 128U
#define RGL_STATE_BYTES 64U
#define RGL_LEVEL_BYTES 8U
/* words of a triangle: 0 state | flags, 1 texture level of unit 0 | of unit 1 << 16, 2-4 x and
   5-7 y of the corners in 1/256 pixel, 8-10 depth, 11-13 1/w, 14-16 fog (1: none), 17-19 RGBA,
   20-22 s and 23-25 t of unit 0, 26-28 and 29-31 of unit 1 (s and t not divided by w).
   A clear: 1 what (1 colour, 2 depth), 2 colour, 3 depth. Corners go around so that the
   inside is where every edge function is positive (as in gl.c). */
#define RGL_T_CLEAR 0x10000U
#define RGL_T_LINEAR_SHIFT 17
/* words of a state */
enum { RGL_S_FLAGS, RGL_S_FUNCS, RGL_S_BLEND, RGL_S_MASK, RGL_S_AREF, RGL_S_FOG, RGL_S_FROM, RGL_S_TO, RGL_S_ENV0, RGL_S_ENV1, RGL_S_TINT };
#define RGL_DEPTH 1U
#define RGL_DEPTH_WRITE 2U
#define RGL_BLENDING 4U
#define RGL_ALPHA 8U
#define RGL_FOG 16U
#define RGL_TEXTURE0 32U            /* and unit 1: 64 */
#define RGL_REPEAT_SHIFT 7          /* s0 t0 s1 t1 */
#define RGL_TINT 2048U              /* after unit 0: the colour of RGL_S_TINT, as much as its alpha says */
#define RGL_KEEP_ALPHA0 4096U       /* modulating leaves the alpha as it was; and unit 1: 8192 */
#define RGL_TAKE_ALPHA0 16384U      /* modulating takes the texture's alpha; and unit 1: 32768 */
/* RGL_S_FUNCS: depth function (GL_NEVER + 0..7) | alpha function << 4 | environment << 8, << 12 */
enum { RGL_MODULATE, RGL_REPLACE, RGL_DECAL, RGL_ADD, RGL_BLEND };
enum { RGL_ZERO, RGL_ONE, RGL_SRC_COLOR, RGL_ONE_MINUS_SRC_COLOR, RGL_DST_COLOR, RGL_ONE_MINUS_DST_COLOR, RGL_SRC_ALPHA, RGL_ONE_MINUS_SRC_ALPHA,
       RGL_DST_ALPHA, RGL_ONE_MINUS_DST_ALPHA, RGL_SRC_ALPHA_SATURATE };
/* words of the parameters of a picture, and of a copy */
enum { RGL_P_WIDTH, RGL_P_HEIGHT, RGL_P_TILES_X, RGL_P_STARTS, RGL_P_BINS, RGL_P_TRIANGLES, RGL_P_STATES, RGL_P_LEVELS, RGL_P_COLOR, RGL_P_DEPTH };
enum { RGL_C_FROM, RGL_C_FROM_STRIDE, RGL_C_TO, RGL_C_TO_STRIDE, RGL_C_WIDTH };

struct KernelApi;
struct RadeonHwReport;
struct RadeonGl;
/* Exports of the driver. Open fills version, size, first, memory and state; the functions
   come from lib_get_export, so that programs in ring 3 can call them. One user at a time. */
int radeon_gl_open(const struct KernelApi*,struct RadeonGl*,struct RadeonHwReport*,unsigned report_size);
int radeon_gl_raster(void* state,unsigned params,unsigned x,unsigned y);
int radeon_gl_copy(void* state,unsigned params,unsigned x,unsigned y);
int radeon_gl_begin(void* state,unsigned params,unsigned x,unsigned y,unsigned* ticket);
int radeon_gl_done(void* state,unsigned ticket);
int radeon_gl_close(void* state);
int radeon_gl_map(void* state,void* memory,unsigned bytes);
int radeon_gl_send(void* state,unsigned from,unsigned to,unsigned bytes,unsigned* ticket);

/* The card for an OpenGL library. memory is slow to read except in order. */
struct RadeonGl {
    unsigned version, size;                 /* 1; bytes of the region */
    unsigned first;                         /* the library may use first to size */
    volatile unsigned char* memory;
    void* state;
    /* Runs a shader for x times y groups and waits for its end; 0: done. */
    int (*raster)(void* state, unsigned params, unsigned x, unsigned y);
    int (*copy)(void* state, unsigned params, unsigned x, unsigned y);
    int (*close)(void* state);
    /* The same as raster without waiting; runs go one after the other. What a run reads must
       stay as it is until done says 1 (0: not yet, negative: the card has failed). These two
       may be 0. */
    int (*begin)(void* state, unsigned params, unsigned x, unsigned y, unsigned* ticket);
    int (*done)(void* state, unsigned ticket);
    /* Lets the card write into the program's memory (whole pages, at most 16 MiB; memory=0: no
       more). send copies bytes from the card's memory to that place in it; done tells when. Both
       may be 0, and map may fail: read the card's memory then. */
    int (*map)(void* state, void* memory, unsigned bytes);
    int (*send)(void* state, unsigned from, unsigned to, unsigned bytes, unsigned* ticket);
};
#endif
