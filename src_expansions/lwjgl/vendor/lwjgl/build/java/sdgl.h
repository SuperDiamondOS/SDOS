#ifndef SDOS_LWJGL_SDGL_H
#define SDOS_LWJGL_SDGL_H
#include <stdint.h>
/* The window's side of gl.c. */
int sdgl_resize(int width, int height);                 /* also starts the renderer; 0: done */
const uint32_t* sdgl_pixels(int* width, int* height);   /* R, G, B, A bytes, bottom row first */
#endif
