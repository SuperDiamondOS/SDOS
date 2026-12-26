#ifndef SDOS_SDVK_H
#define SDOS_SDVK_H
/* Vulkan for SDOS (vulkan.c): on the OpenGL of gl.c, so with its Radeon or its software. */
#include <stddef.h>
#include <stdint.h>
/* All functions of Vulkan, by name; the instance may be 0. */
typedef void (*SdvkFunction)(void);
SdvkFunction sdvk_get(const char* name);
/* A window to show pictures in: a VkSurfaceKHR. size tells its present size, show puts OpenGL's picture into it. 0: no memory. */
uint64_t sdvk_surface(void* window, void (*size)(void* window, int* w, int* h), void (*show)(void* window));

/* from gl.c (glinner.h) */
int sdgl_buffer_at(unsigned id, void* data, size_t size, int shared);
void sdgl_buffer_changed(unsigned id);
void sdgl_buffer_wrote(unsigned id, size_t at, size_t n);
uint32_t* sdgl_texels(unsigned id, int face, int level, int change, int y, int h);
void sdgl_draw(unsigned mode, int n, unsigned type, size_t at, int base, int first_instance, int instances);
int sdgl_units(void);
int sdgl_largest(void);
#endif
