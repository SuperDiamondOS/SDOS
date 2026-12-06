#ifndef SDOS_BROWSER_IMAGE_H
#define SDOS_BROWSER_IMAGE_H

#include "user_api.h"

struct BrowserBitmap {
    u32 width;
    u32 height;
    u8* pixels;
    u8* alpha;
};

struct BrowserAnimation {
    u32 width;
    u32 height;
    u32 frame_count;
    u8* pixels;
    u8* alpha;
    u16* delay_cs;
};

int browser_png_decode(const struct KernelApi* api, const u8* data, usize size,
                       struct BrowserBitmap* out);
int browser_png_decode_scaled(const struct KernelApi* api, const u8* data,
                              usize size, u32 max_width, u32 max_height,
                              struct BrowserBitmap* out);
int browser_image_decode(const struct KernelApi* api, const u8* data, usize size,
                         struct BrowserBitmap* out);
int browser_gif_decode_animation(const struct KernelApi* api, const u8* data,
                                 usize size, struct BrowserAnimation* out);
void browser_bitmap_destroy(const struct KernelApi* api, struct BrowserBitmap* bitmap);
void browser_animation_destroy(const struct KernelApi* api,
                               struct BrowserAnimation* animation);

#endif
