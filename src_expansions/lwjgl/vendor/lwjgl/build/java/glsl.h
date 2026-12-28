#ifndef SDOS_LWJGL_GLSL_H
#define SDOS_LWJGL_GLSL_H
/* A compiler for the OpenGL Shading Language 1.10 to 1.50 (and what
   programs use of 3.30: no switch, no row_major; int has 24 bits, uint 32), and a processor for its result that
   runs a shader for four vertices or 2 x 2 pixels at once. Knows nothing of the rest of gl.c. */
#include <emmintrin.h>
#include <stdint.h>
enum { GB_VOID, GB_FLOAT, GB_INT, GB_UINT, GB_BOOL, GB_1D, GB_2D, GB_3D, GB_CUBE, GB_1DS, GB_2DS, GB_BUF, GB_IBUF, GB_UBUF, GB_STRUCT };
typedef struct { uint8_t base, rows, cols; int16_t st; int array; } GlslType;      /* array 0: none; cols > 1: a matrix, column after column */
typedef struct { char* name; GlslType t; int off; } GlslField;
typedef struct { char* name; GlslField* f; int n, size; } GlslStruct;
typedef struct { char* name; GlslType t; int reg, builtin, flat, at, block, off; } GlslVar;     /* flat: not between the corners; at: layout(location), or -1; block: 1 + the uniform block it is in, off: its byte there */
typedef struct { char* name; int size; } GlslBlock;                                         /* as std140 lays it out */
typedef struct { int reg, from, base; } GlslPut;                                            /* the number at byte from goes to the register */
typedef struct { uint8_t op, n, ba, bb; int d, a, b, c; } GlslOp;
/* Every number is a float register with four lanes; int and truth values too. Only uint is kept as its 32 bits, but
   in attributes, varyings and outputs it is a float as well. */
typedef struct {
    int ok, stage; char* log; GlslOp* code; int ops, regs, statics;                 /* statics: constants, uniforms, inputs, outputs */
    GlslVar *uniform, *input, *output; int uniforms, inputs, outputs; GlslBlock* block; int blocks;
    struct { int reg; float v; } *constant; int constants;
    GlslStruct* st; int structs; uint8_t* used; int discards;                       /* used: static registers that are read */
    int snap, zeros; struct { int block, off; } zero[8];                            /* of glsl_simple() */
    int heat; GlslOp* fast; uint8_t* native; void* chunk;                           /* of glslx64.h: runs so far; code with parts of it translated */
} GlslShader;
enum { GLSL_VERTEX, GLSL_FRAGMENT };
/* mode: 1 to 3 dimensions or 4 (cube) | 8 with comparison | 16 at has a bias | 32 at has a level |
   64 rgba becomes the size of level at[3] | 128 at are whole texels; 5 dimensions: a buffer texture | 256 its numbers are wanted as uint; at: s t r, bias or level. */
typedef void (*GlslTexture)(void* user, int unit, int mode, const __m128* at, __m128* rgba);
GlslShader* glsl_compile(int stage, const char* text, const char* const* attributes);   /* never 0 unless memory is gone; log is always there */
/* A plainer shader for the usual case. It is right only while the whole numbers in uniform blocks that
   zero[] lists are 0. snap: a textureGrad() with the slopes of its varying became a texture() that
   has to be drawn with GL_NEAREST: whole texels, without the soft edges between them. */
GlslShader* glsl_simple(int stage, const char* text);
void glsl_free(GlslShader*);
int glsl_size(const GlslShader*, GlslType);                                         /* registers */
int glsl_puts(const GlslShader*, const GlslVar*, GlslPut*);                             /* a uniform in a block, number by number; how many there are */
/* lanes: which of the four count. Returns the lanes that have not been discarded. */
int glsl_run(const GlslShader*, __m128* regs, int lanes, GlslTexture, void* user);
/* The part of a shader that some static registers need at its end (wanted: one byte for each), for
   glsl_run() with the same registers. discards 0: nothing is discarded. once: gets what depends
   on uniforms only, to be run when they change, before the other; its results lie in registers
   behind the shader's own, or from "from" on. Both need ->regs registers and
   go to glsl_free(). 0: there are loops, use the whole shader. */
GlslShader* glsl_part(const GlslShader*, const uint8_t* wanted, int discards, int from, GlslShader** once);
int glsl_uses(const GlslShader*, int reg, int n);       /* does it read one of these registers? */
int glsl_linear(const GlslShader*, int in, int out);    /* are the four registers from out on sums of the three from in on, each times something that is the same for all vertices? 0: not known */
/* For a part from glsl_part() (once: its other half) that takes corners from buffer textures by gl_VertexID (the register id):
   inner makes some numbers of a corner from id, the texels and the registers key[] only; they get into the registers from
   "from" on, cuts says how many (GLSL_CUTS at most). outer makes the registers out[] of these. linear: there have to be three,
   and the four registers from out[0] on are sums of them. unit: the register with the
   sampler. Returns how many keys there are, 32 at most; -1: it is not made like that. */
enum { GLSL_CUTS = 16 };
int glsl_cut(const GlslShader*, const GlslShader* once, int id, const int* out, int outs, int linear, int from, GlslShader** inner, GlslShader** outer, int* unit, int* key, int* cuts);
/* The texture units it may read: a bit for each, all bits if that is not certain. Added to by[] for each kind of texture: 1 to 3
   dimensions, 4 a cube, 5 a buffer. One unit has a texture of every kind, and a shader reads one of them. */
void glsl_units(const GlslShader*, const __m128* regs, unsigned by[8]);
/* What a fragment shader makes of one texel T, if it is that plain: channel i is k + l * T[i] + m * T[3] + q * T[i] * T[3].
   regs: the registers as for glsl_run(), the same in all lanes; but those in in[] change from pixel to pixel, and are only
   allowed as the place in the texture: s and t come from in[u] and in[v]. mode, level: see GlslTexture. 0: it is something else. */
typedef struct { int unit, mode, u, v; float level, k[4], l[4], m[4], q[4]; } GlslTexel;
int glsl_texel(const GlslShader*, const __m128* regs, const int* in, int ins, int out, GlslTexel* to);
enum { GLSL_TEXTURES, GLSL_SLOPES, GLSL_DISCARDS, GLSL_ALL };
int glsl_count(const GlslShader*, int what);          /* instructions of a kind */
#endif
