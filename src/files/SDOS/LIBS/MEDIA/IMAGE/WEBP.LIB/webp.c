#include "image_lib.h"
#include "src/webp/decode.h"
#include <stddef.h>
#include <stdint.h>

#define WEBP_INPUT_LIMIT (16U * 1024U * 1024U)
#define WEBP_DIM_LIMIT 4096U
#define WEBP_PIXEL_LIMIT 4194304U
#define WEBP_MEMORY_LIMIT (64U * 1024U * 1024U)

/* libwebp has process-global DSP initialization and no allocator context.
 * Serialize rather than allowing a second caller to replace the KernelApi. */
static volatile u32 busy;
static const struct KernelApi* allocator;
static usize live_bytes;
static int allocation_error;
union Allocation {
    struct {
        union Allocation* next;
        union Allocation* previous;
        usize bytes;
    } info;
    uint64_t alignment[4];
};
static union Allocation* allocations;

void* sdos_webp_memcpy(void* dst, const void* src, size_t size) {
    u8* d = dst;
    const u8* s = src;
    while (size--) *d++ = *s++;
    return dst;
}

void* sdos_webp_memset(void* dst, int value, size_t size) {
    u8* d = dst;
    while (size--) *d++ = (u8)value;
    return dst;
}

void* sdos_webp_memmove(void* dst, const void* src, size_t size) {
    u8* d = dst;
    const u8* s = src;
    if ((uintptr_t)d < (uintptr_t)s) return sdos_webp_memcpy(dst, src, size);
    while (size) { --size; d[size] = s[size]; }
    return dst;
}

int sdos_webp_memcmp(const void* a, const void* b, size_t size) {
    const u8* x = a;
    const u8* y = b;
    while (size--) { if (*x != *y) return (int)*x - (int)*y; ++x; ++y; }
    return 0;
}

int sdos_webp_abs(int value) { return value < 0 ? -value : value; }

void* sdos_webp_malloc(size_t size) {
    union Allocation* block;
    if (!allocator) return 0;
    if (size > WEBP_MEMORY_LIMIT - sizeof(*block) ||
        size + sizeof(*block) > WEBP_MEMORY_LIMIT - live_bytes) {
        allocation_error = -4;
        return 0;
    }
    block = allocator->mem_alloc((usize)size + sizeof(*block));
    if (!block) { allocation_error = -6; return 0; }
    block->info.bytes = (usize)size + sizeof(*block);
    block->info.previous = 0;
    block->info.next = allocations;
    if (allocations) allocations->info.previous = block;
    allocations = block;
    live_bytes += block->info.bytes;
    return block + 1;
}

void* sdos_webp_calloc(size_t count, size_t size) {
    void* memory;
    if (size && count > WEBP_MEMORY_LIMIT / size) {
        allocation_error = -4;
        return 0;
    }
    memory = sdos_webp_malloc(count * size);
    if (memory) sdos_webp_memset(memory, 0, count * size);
    return memory;
}

void sdos_webp_free(void* memory) {
    union Allocation* block;
    if (!memory) return;
    block = (union Allocation*)memory - 1;
    if (block->info.previous) block->info.previous->info.next = block->info.next;
    else allocations = block->info.next;
    if (block->info.next) block->info.next->info.previous = block->info.previous;
    live_bytes -= block->info.bytes;
    allocator->mem_free(block);
}

static u32 le32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u32 le24(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16);
}

static int tag(const u8* p, const char* text) {
    return p[0] == text[0] && p[1] == text[1] && p[2] == text[2] && p[3] == text[3];
}

static int dimensions(u32 width, u32 height) {
    return width && height && width <= WEBP_DIM_LIMIT && height <= WEBP_DIM_LIMIT &&
           width <= WEBP_PIXEL_LIMIT / height;
}

int webp_image_api_impl(void) { return SDOS_IMAGE_LIB_API; }

int webp_image_probe_impl(const u8* data, usize size) {
    return data && size >= 20U && size <= WEBP_INPUT_LIMIT &&
           tag(data, "RIFF") && tag(data + 8U, "WEBP") &&
           le32(data + 4U) == size - 8U;
}

static int container(const u8* data, usize size) {
    usize at = 12U;
    u32 images = 0U, chunks = 0U;
    if (size > WEBP_INPUT_LIMIT) return -4;
    if (!webp_image_probe_impl(data, size)) return -2;
    while (at < size) {
        u32 length;
        const u8* payload;
        if (++chunks > 4096U) return -4;
        if (size - at < 8U) return -2;
        length = le32(data + at + 4U);
        if (length > size - at - 8U) return -2;
        payload = data + at + 8U;
        if (tag(data + at, "VP8X")) {
            if (at != 12U || length != 10U || (payload[0] & 0xC1U) ||
                payload[1] || payload[2] || payload[3]) return -2;
            if (!dimensions(le24(payload + 4U) + 1U, le24(payload + 7U) + 1U)) return -4;
            if (payload[0] & 2U) return -5;
        } else if (tag(data + at, "ANIM") || tag(data + at, "ANMF")) {
            return -5;
        } else if (tag(data + at, "VP8 ") || tag(data + at, "VP8L")) {
            if (++images != 1U) return -2;
        }
        at += 8U + length;
        if (length & 1U) {
            if (at == size || data[at] != 0U) return -2;
            ++at;
        }
    }
    return images == 1U ? 0 : -2;
}

void webp_image_destroy_impl(const struct KernelApi* api, struct BrowserBitmap* bitmap) {
    if (!api || !api->mem_free || !bitmap) return;
    if (bitmap->pixels) api->mem_free(bitmap->pixels);
    if (bitmap->alpha) api->mem_free(bitmap->alpha);
    sdos_webp_memset(bitmap, 0, sizeof(*bitmap));
}

int webp_image_decode_scaled_impl(const struct KernelApi* api, const u8* data,
                                 usize size, u32 max_width, u32 max_height,
                                 struct BrowserBitmap* out) {
    WebPDecoderConfig config;
    VP8StatusCode status;
    u32 width, height, output_width, output_height, y;
    usize pixels;
    u8* rgba = 0;
    int result;
    if (!out) return -1;
    sdos_webp_memset(out, 0, sizeof(*out));
    if (!api || !api->mem_alloc || !api->mem_free) return -1;
    result = container(data, size);
    if (result) return result;
    if (__sync_lock_test_and_set(&busy, 1U)) return -7;
    allocator = api;
    allocation_error = 0;
    live_bytes = 0U;
    allocations = 0;
    sdos_webp_memset(&config, 0, sizeof(config));
    result = -3;
    if (!WebPInitDecoderConfig(&config)) goto finished;
    status = WebPGetFeatures(data, size, &config.input);
    if (status != VP8_STATUS_OK) goto finished;
    if (config.input.has_animation) { result = -5; goto finished; }
    width = (u32)config.input.width;
    height = (u32)config.input.height;
    if (!dimensions(width, height)) { result = -4; goto finished; }
    output_width = width;
    output_height = height;
    if (max_width && output_width > max_width) {
        output_height = height * max_width / width;
        output_width = max_width;
        if (!output_height) output_height = 1U;
    }
    if (max_height && output_height > max_height) {
        output_width = output_width * max_height / output_height;
        output_height = max_height;
        if (!output_width) output_width = 1U;
    }
    rgba = sdos_webp_malloc((usize)width * height * 4U);
    if (!rgba) goto finished;
    config.output.colorspace = MODE_RGBA;
    config.output.is_external_memory = 1;
    config.output.u.RGBA.rgba = rgba;
    config.output.u.RGBA.stride = (int)(width * 4U);
    config.output.u.RGBA.size = (usize)width * height * 4U;
    /* Single-shot still decoding, with the official default filtering. */
    status = WebPDecode(data, size, &config);
    if (status != VP8_STATUS_OK) goto finished;
    pixels = (usize)output_width * output_height;
    if (pixels * 2U > WEBP_MEMORY_LIMIT - live_bytes) { result = -4; goto finished; }
    out->pixels = api->mem_alloc(pixels);
    out->alpha = api->mem_alloc(pixels);
    if (!out->pixels || !out->alpha) { result = -6; goto finished; }
    for (y = 0U; y < output_height; ++y) {
        u32 x, sy = y * height / output_height;
        for (x = 0U; x < output_width; ++x) {
            const u8* p = rgba + ((usize)sy * width + x * width / output_width) * 4U;
            usize at = (usize)y * output_width + x;
            out->pixels[at] = (u8)(16U + 36U * ((p[0] * 5U + 127U) / 255U) +
                                      6U * ((p[1] * 5U + 127U) / 255U) +
                                           ((p[2] * 5U + 127U) / 255U));
            out->alpha[at] = p[3];
        }
        if (api->yield && (y + 1U) % 32U == 0U) api->yield();
    }
    out->width = output_width;
    out->height = output_height;
    result = 0;
finished:
    WebPFreeDecBuffer(&config.output);
    /* Also makes OOM exits leak-free if an upstream failure leaves scratch. */
    while (allocations) sdos_webp_free(allocations + 1);
    if (allocation_error) result = allocation_error;
    allocator = 0;
    if (result) webp_image_destroy_impl(api, out);
    __sync_lock_release(&busy);
    return result;
}

int webp_image_decode_impl(const struct KernelApi* api, const u8* data,
                          usize size, struct BrowserBitmap* out) {
    return webp_image_decode_scaled_impl(api, data, size, 0U, 0U, out);
}
