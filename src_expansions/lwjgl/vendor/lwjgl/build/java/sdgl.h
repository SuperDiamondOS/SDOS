#ifndef SDOS_LWJGL_SDGL_H
#define SDOS_LWJGL_SDGL_H
#include <stdint.h>
/* The window's side of gl.c. */
int sdgl_resize(int width, int height);                 /* also starts the renderer; 0: done */
const uint32_t* sdgl_pixels(int* width, int* height);   /* R, G, B, A bytes, bottom row first */
/* A graphics card that fills triangles from now on, or 0 for none. It is closed when it fails. 0: done. */
struct RadeonGl;
int sdgl_device(struct RadeonGl* card);
int sdgl_on_card(void);
#endif
