#ifndef SDOS_DISPLAY_SURFACE_H
#define SDOS_DISPLAY_SURFACE_H
#include "types.h"
#define DISPLAY_SURFACE_ABI 1U
struct DisplaySurface {u32* pixels;u32 width,height,pitch;}; /* XRGB8888 */
typedef int (*display_present_fn)(u32 x,u32 y,u32 width,u32 height);
#endif
