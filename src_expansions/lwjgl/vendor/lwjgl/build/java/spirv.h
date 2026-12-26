#ifndef SDOS_SPIRV_H
#define SDOS_SPIRV_H
/* SPIR-V 1.0 to 1.6, as Vulkan's compilers make it for vertex and fragment shaders, to a shader
   in GLSL for glsl.c. */
#include <stddef.h>
#include <stdint.h>
/* What the text expects from outside. kind 0: the uniform block name { vec4 name_d[size / 16]; }
   with the bytes of a buffer; 1: a sampler; its image and its sampler may lie in two bindings. */
typedef struct { int kind, set, binding, index, set2, binding2, index2, size, push, storage; char name[48]; } SpirvThing;
typedef struct { uint32_t id, value; } SpirvSpec;                /* a specialisation constant */
typedef struct { char* text; SpirvThing* thing; int things; char error[160]; } SpirvText;
/* 1: done. 0: error says why. spirv_free() after both. */
int spirv_to_glsl(const uint32_t* words, size_t count, int fragment, const char* entry, const SpirvSpec* spec, int specs, SpirvText* out);
void spirv_free(SpirvText*);
#endif
