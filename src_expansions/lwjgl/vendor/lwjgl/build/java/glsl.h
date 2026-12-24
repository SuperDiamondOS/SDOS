#ifndef SDOS_LWJGL_GLSL_H
#define SDOS_LWJGL_GLSL_H
/* A compiler for the OpenGL Shading Language 1.10 to 1.50 (and what
   programs use of 3.30: no uniform blocks, no switch, whole numbers have 24 bits), and a processor for its result that
   runs a shader for four vertices or 2 x 2 pixels at once. Knows nothing of the rest of gl.c. */
#include <emmintrin.h>
#include <stdint.h>
enum { GB_VOID, GB_FLOAT, GB_INT, GB_BOOL, GB_1D, GB_2D, GB_3D, GB_CUBE, GB_1DS, GB_2DS, GB_STRUCT };
typedef struct { uint8_t base, rows, cols; int16_t st; int array; } GlslType;      /* array 0: none; cols > 1: a matrix, column after column */
typedef struct { char* name; GlslType t; int off; } GlslField;
typedef struct { char* name; GlslField* f; int n, size; } GlslStruct;
typedef struct { char* name; GlslType t; int reg, builtin, flat, at; } GlslVar;                 /* flat: not between the corners; at: layout(location), or -1 */
typedef struct { uint8_t op, n, ba, bb; int d, a, b, c; } GlslOp;
/* Every number is a float register with four lanes; whole numbers and truth values too. */
typedef struct {
    int ok, stage; char* log; GlslOp* code; int ops, regs, statics;                 /* statics: constants, uniforms, inputs, outputs */
    GlslVar *uniform, *input, *output; int uniforms, inputs, outputs;
    struct { int reg; float v; } *constant; int constants;
    GlslStruct* st; int structs; uint8_t* used; int discards;                       /* used: static registers that are read */
} GlslShader;
enum { GLSL_VERTEX, GLSL_FRAGMENT };
/* mode: 1 to 3 dimensions or 4 (cube) | 8 with comparison | 16 at has a bias | 32 at has a level |
   64 rgba becomes the size of level at[3] | 128 at are whole texels; at: s t r, bias or level. */
typedef void (*GlslTexture)(void* user, int unit, int mode, const __m128* at, __m128* rgba);
GlslShader* glsl_compile(int stage, const char* text, const char* const* attributes);   /* never 0 unless memory is gone; log is always there */
void glsl_free(GlslShader*);
int glsl_size(const GlslShader*, GlslType);                                         /* registers */
/* lanes: which of the four count. Returns the lanes that have not been discarded. */
int glsl_run(const GlslShader*, __m128* regs, int lanes, GlslTexture, void* user);
#endif
