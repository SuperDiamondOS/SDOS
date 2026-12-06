#include "image_lib.h"

int png_image_api_impl(void) {
    return SDOS_IMAGE_LIB_API;
}

int png_image_probe_impl(const u8* data, usize size) {
    return data && size >= 8U && data[0] == 137U && data[1] == 'P' &&
           data[2] == 'N' && data[3] == 'G' && data[4] == 13U &&
           data[5] == 10U && data[6] == 26U && data[7] == 10U;
}

int png_image_decode_impl(const struct KernelApi* api, const u8* data,
                          usize size, struct BrowserBitmap* out) {
    if (!png_image_probe_impl(data, size)) return -2;
    return browser_png_decode(api, data, size, out);
}

int png_image_decode_scaled_impl(const struct KernelApi* api, const u8* data,
                                 usize size, u32 max_width, u32 max_height,
                                 struct BrowserBitmap* out) {
    if (!png_image_probe_impl(data, size)) return -2;
    return browser_png_decode_scaled(api, data, size, max_width, max_height, out);
}

void png_image_destroy_impl(const struct KernelApi* api,
                            struct BrowserBitmap* bitmap) {
    browser_bitmap_destroy(api, bitmap);
}
