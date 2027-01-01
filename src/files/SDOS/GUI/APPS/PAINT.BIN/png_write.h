#ifndef SDOS_PAINT_PNG_WRITE_H
#define SDOS_PAINT_PNG_WRITE_H
#include "../../../LIBS/KERNEL.LIB/user_api.h"

/* Room that is enough for every picture of this size. */
usize png_write_bound(u32 width, u32 height);
/* Writes a PNG with the 256 colours of SDOS to out (png_write_bound() bytes) and
   returns its size. Nothing is lost: each pixel keeps its colour number. */
usize png_write(const u8* pixels, u32 width, u32 height, u8* out);
#endif
