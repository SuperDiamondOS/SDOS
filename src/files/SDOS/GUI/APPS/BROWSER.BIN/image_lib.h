#ifndef SDOS_IMAGE_LIB_H
#define SDOS_IMAGE_LIB_H

#include "browser_image.h"

#define SDOS_IMAGE_LIB_API 1

typedef int (*sdos_image_probe_fn)(const u8* data, usize size);
typedef int (*sdos_image_decode_fn)(const struct KernelApi* api,
                                    const u8* data, usize size,
                                    struct BrowserBitmap* out);
typedef int (*sdos_image_decode_scaled_fn)(const struct KernelApi* api,
                                           const u8* data, usize size,
                                           u32 max_width, u32 max_height,
                                           struct BrowserBitmap* out);
typedef void (*sdos_image_destroy_fn)(const struct KernelApi* api,
                                      struct BrowserBitmap* bitmap);

#endif
