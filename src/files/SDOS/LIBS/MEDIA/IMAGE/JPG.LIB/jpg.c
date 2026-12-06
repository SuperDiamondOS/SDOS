#include "image_lib.h"
#include <stddef.h>
#include "palette.h"

#define JPG_DIM_LIMIT 16384U
#define JPG_PIXEL_LIMIT (64U * 1024U * 1024U)
#define JPG_OUTPUT_LIMIT (8U * 1024U * 1024U)
#define JPG_MEMORY_LIMIT (256U * 1024U * 1024U)

/* stb's allocator has no context argument. Never let a concurrent decoder
 * replace the active API while the first decoder is yielding. */
static volatile u32 busy;
static const struct KernelApi* allocator;
static usize live_bytes;
static int allocation_error;
static u32 last_yield, progress_calls;
union Allocation { usize bytes; unsigned long long alignment[2]; };

static void* jpg_memset(void* p, int c, size_t n) {
    u8* d = p;
    while (n--) *d++ = (u8)c;
    return p;
}
static void* jpg_memcpy(void* p, const void* q, size_t n) {
    u8* d = p; const u8* s = q;
    while (n--) *d++ = *s++;
    return p;
}
static void* jpg_alloc(size_t n) {
    union Allocation* p;
    if (n > JPG_MEMORY_LIMIT - sizeof(*p) ||
        n + sizeof(*p) > JPG_MEMORY_LIMIT - live_bytes) {
        allocation_error = -4; return 0;
    }
    p = allocator->mem_alloc(n + sizeof(*p));
    if (!p) { allocation_error = -6; return 0; }
    p->bytes = n + sizeof(*p); live_bytes += p->bytes;
    return p + 1;
}
static void jpg_free(void* v) {
    if (v) {
        union Allocation* p = (union Allocation*)v - 1;
        live_bytes -= p->bytes; allocator->mem_free(p);
    }
}
static void jpg_progress(void) {
    if (!allocator->yield) return;
    u32 now = allocator->uptime_ms ? allocator->uptime_ms() : 0;
    if (progress_calls++ && (allocator->uptime_ms ? (u32)(now - last_yield) < 8U :
                            (progress_calls & 15U) != 0)) return;
    allocator->yield();
    /* Charge only work time, not time spent off-CPU, to the next slice. */
    last_yield = allocator->uptime_ms ? allocator->uptime_ms() : 0;
}

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_FREESTANDING
#define STBI_MAX_DIMENSIONS JPG_DIM_LIMIT
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(n) jpg_alloc(n)
#define STBI_FREE(p) jpg_free(p)
#define STBI_REALLOC_SIZED(p,old,n) ((void)(p), (void)(old), (void)(n), (void*)0)
#define STBI_JPEG_PROGRESS() jpg_progress()
#define memcpy jpg_memcpy
#define memset jpg_memset
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../../../../../../../vendor/stb/stb_image.h"
#pragma GCC diagnostic pop
#undef memcpy
#undef memset

static u16 be16(const u8* p) { return (u16)((u16)p[0] << 8) | p[1]; }
static u16 ex16(const u8* p, int le) { return le ? (u16)(p[0] | p[1] << 8) : be16(p); }
static u32 ex32(const u8* p, int le) {
    return le ? (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24 :
                (u32)p[3] | (u32)p[2] << 8 | (u32)p[1] << 16 | (u32)p[0] << 24;
}

static unsigned exif_orientation(const u8* p, usize n) {
    if (n < 14 || p[0] != 'E' || p[1] != 'x' || p[2] != 'i' ||
        p[3] != 'f' || p[4] || p[5]) return 0;
    p += 6; n -= 6;
    int le = p[0] == 'I' && p[1] == 'I';
    if ((!le && (p[0] != 'M' || p[1] != 'M')) || ex16(p + 2, le) != 42) return 0;
    u32 off = ex32(p + 4, le);
    if (off > n - 2) return 0;
    u16 count = ex16(p + off, le);
    if (count > (n - off - 2) / 12) return 0;
    for (u32 i = 0; i < count; i++) {
        const u8* entry = p + off + 2 + i * 12;
        if (ex16(entry, le) == 274 && ex16(entry + 2, le) == 3 && ex32(entry + 4, le) == 1) {
            unsigned o = ex16(entry + 8, le);
            return o >= 1 && o <= 8 ? o : 0;
        }
    }
    return 0;
}

/* Validate segment boundaries, including every progressive scan, before
 * invoking stb (which otherwise tolerates a few truncated JPEG variants). */
static int inspect(const u8* data, usize size, u32* width, u32* height, unsigned* orientation) {
    usize at = 2, checkpoint = at;
    int frame = 0, scan = 0, entropy = 0;
    *orientation = 1;
    while (at < size) {
        if (at - checkpoint >= 65536U) { checkpoint = at; jpg_progress(); }
        if (entropy && data[at] != 255) { at++; continue; }
        if (data[at++] != 255) return -3;
        while (at < size && data[at] == 255) at++;
        if (at >= size) return -3;
        u8 marker = data[at++];
        if (entropy && (!marker || (marker >= 0xd0 && marker <= 0xd7))) continue;
        entropy = 0;
        if (marker == 0xd9) return frame && scan ? 0 : -3;
        if (marker == 0x01) continue;
        if (!marker || marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7) || size - at < 2) return -3;
        u16 len = be16(data + at);
        if (len < 2 || len > size - at) return -3;
        const u8* p = data + at + 2;
        usize n = len - 2;
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            if (n < 6 || frame) return -3;
            if (marker != 0xc0 && marker != 0xc1 && marker != 0xc2) return -5;
            if (p[0] != 8 || (p[5] != 1 && p[5] != 3 && p[5] != 4)) return -5;
            if (n != 6U + 3U * p[5]) return -3;
            *height = be16(p + 1); *width = be16(p + 3);
            if (!*width || !*height) return -3;
            if (*width > JPG_DIM_LIMIT || *height > JPG_DIM_LIMIT || *width > JPG_PIXEL_LIMIT / *height) return -4;
            frame = 1;
        } else if (marker == 0xe1) {
            unsigned exif = exif_orientation(p, n);
            if (exif) *orientation = exif;
        }
        else if (marker == 0xda) {
            if (!frame || n < 4) return -3;
            entropy = scan = 1;
        } else if (marker == 0xcc) return -5;
        at += len;
    }
    return -3;
}

int jpg_image_api_impl(void) { return SDOS_IMAGE_LIB_API; }
int jpg_image_probe_impl(const u8* data, usize size) {
    return data && size >= 4 && data[0] == 255 && data[1] == 0xd8;
}
int jpg_image_is_jfif_impl(const u8* data, usize size) {
    return jpg_image_probe_impl(data, size) && size >= 11 && data[2] == 255 && data[3] == 0xe0 &&
        be16(data + 4) >= 7 && data[6] == 'J' && data[7] == 'F' && data[8] == 'I' && data[9] == 'F' && !data[10];
}
void jpg_image_destroy_impl(const struct KernelApi* api, struct BrowserBitmap* b) {
    if (!api || !api->mem_free || !b) return;
    if (b->pixels) api->mem_free(b->pixels);
    if (b->alpha) api->mem_free(b->alpha);
    jpg_memset(b, 0, sizeof(*b));
}

/* Integer area weights sum to the source extent, so even a 16384-pixel
 * reduction fits in u32. Upsampled chroma uses centered linear interpolation. */
static void linear_span(u32 at, u32 extent, u32 unit, u32 dest,
                        u32* first, u32* last, u32* weight) {
    u32 source = (extent + unit - 1U) / unit;
    u32 center = (2U * at + 1U) * extent;
    u32 denom = 2U * dest * unit;
    int pos = (int)((center / denom) * 256U + (center % denom) * 256U / denom) - 128;
    if (pos < 0) pos = 0;
    if ((u32)pos > (source - 1U) * 256U) pos = (int)((source - 1U) * 256U);
    *first = (u32)pos / 256U; *last = *first + (*first + 1U < source);
    *weight = (u32)pos & 255U;
}
static void filter_row(const u8* src, u32 extent, u32 unit, u8* dst, u32 dw) {
    u32 denom = dw * unit;
    if (extent == denom) { jpg_memcpy(dst, src, dw); return; }
    for (u32 x = 0; x < dw; x++) {
        if (extent < denom) {
            u32 a, b, weight; linear_span(x, extent, unit, dw, &a, &b, &weight);
            dst[x] = (u8)((src[a] * (256U - weight) + src[b] * weight + 128U) / 256U);
        } else {
            u32 left = x * extent, right = left + extent, sum = 0;
            for (u32 sx = left / denom; sx <= (right - 1U) / denom; sx++) {
                u32 lo = sx * denom > left ? sx * denom : left;
                u32 hi = (sx + 1U) * denom < right ? (sx + 1U) * denom : right;
                sum += src[sx] * (hi - lo);
            }
            dst[x] = (u8)((sum + extent / 2U) / extent);
        }
    }
}
static void filter_component(const stbi__jpeg* j, unsigned c, u8* dst,
                             u32 dw, u32 dh, u8* row, u32* sums) {
    /* Preserve the sampling ratio at odd image edges: a final half chroma
     * sample must not stretch the entire plane to the rounded-up width. */
    u32 ew = j->s->img_x * (u32)j->img_comp[c].h, eh = j->s->img_y * (u32)j->img_comp[c].v;
    u32 uw = (u32)j->img_h_max, uh = (u32)j->img_v_max, denom = dh * uh;
    u32 cached = ~0U, channels = (u32)j->s->img_n;
    for (u32 y = 0; y < dh; y++) {
        u32 first, last, fraction = 0, left = y * eh, right = left + eh;
        u32 total = eh >= denom ? eh : 256U;
        if (eh >= denom) { first = left / denom; last = (right - 1U) / denom; }
        else linear_span(y, eh, uh, dh, &first, &last, &fraction);
        jpg_memset(sums, 0, (usize)dw * sizeof(*sums));
        for (u32 sy = first; sy <= last; sy++) {
            if (cached != sy) {
                filter_row(j->img_comp[c].data + (usize)sy * j->img_comp[c].w2, ew, uw, row, dw);
                cached = sy;
                if (!(sy & 31U)) jpg_progress();
            }
            u32 weight;
            if (eh >= denom) {
                u32 lo = sy * denom > left ? sy * denom : left;
                u32 hi = (sy + 1U) * denom < right ? (sy + 1U) * denom : right;
                weight = hi - lo;
            } else weight = first == last ? 256U : sy == first ? 256U - fraction : fraction;
            for (u32 x = 0; x < dw; x++) sums[x] += row[x] * weight;
        }
        for (u32 x = 0; x < dw; x++)
            dst[((usize)y * dw + x) * channels + c] = (u8)((sums[x] + total / 2U) / total);
    }
}
static void rgb_pixel(const stbi__jpeg* j, const u8* c, u8* rgb) {
    if (j->s->img_n == 1) rgb[0] = rgb[1] = rgb[2] = c[0];
    else if (j->s->img_n == 3 && (j->rgb == 3 || (!j->app14_color_transform && !j->jfif))) {
        rgb[0] = c[0]; rgb[1] = c[1]; rgb[2] = c[2];
    } else if (j->s->img_n == 4 && !j->app14_color_transform) {
        for (int k = 0; k < 3; k++) rgb[k] = stbi__blinn_8x8(c[k], c[3]);
    } else {
        j->YCbCr_to_RGB_kernel(rgb, c, c + 1, c + 2, 1, 4);
        if (j->s->img_n == 4 && j->app14_color_transform == 2)
            for (int k = 0; k < 3; k++) rgb[k] = stbi__blinn_8x8((u8)(255 - rgb[k]), c[3]);
    }
}

int jpg_image_decode_scaled_impl(const struct KernelApi* api, const u8* data,
                                 usize size, u32 max_width, u32 max_height, struct BrowserBitmap* out) {
    stbi__context context;
    stbi__jpeg* jpeg = 0;
    u8* scaled = 0;
    u8* row = 0;
    u32* sums = 0;
    u32 width = 0, height = 0, ow, oh, dw, dh;
    unsigned orientation = 1;
    int result;
    if (!out) return -1;
    jpg_memset(out, 0, sizeof(*out));
    if (!api || !api->mem_alloc || !api->mem_free) return -1;
    if (!jpg_image_probe_impl(data, size)) return -2;
    if (size > 0x7fffffffU) return -4;
    if (__sync_lock_test_and_set(&busy, 1U)) return -7;
    allocator = api; live_bytes = 0; allocation_error = 0;
    last_yield = progress_calls = 0;
    result = inspect(data, size, &width, &height, &orientation);
    if (result) goto done;
    dw = orientation >= 5 ? height : width; dh = orientation >= 5 ? width : height;
    ow = dw; oh = dh;
    if (max_width && ow > max_width) { oh = dh * max_width / dw; ow = max_width; if (!oh) oh = 1; }
    if (max_height && oh > max_height) { ow = ow * max_height / oh; oh = max_height; if (!ow) ow = 1; }
    if (ow > JPG_OUTPUT_LIMIT / oh) { result = -4; goto done; }
    jpeg = jpg_alloc(sizeof(*jpeg));
    if (!jpeg) { result = allocation_error; goto done; }
    jpg_memset(jpeg, 0, sizeof(*jpeg));
    jpg_memset(&context, 0, sizeof(context));
    stbi__start_mem(&context, data, (int)size);
    jpeg->s = &context; stbi__setup_jpeg(jpeg);
    if (!stbi__decode_jpeg_image(jpeg)) { result = allocation_error ? allocation_error : -3; goto done; }
    u32 tw = orientation >= 5 ? oh : ow, th = orientation >= 5 ? ow : oh;
    scaled = jpg_alloc((usize)tw * th * context.img_n);
    row = jpg_alloc(tw); sums = jpg_alloc((usize)tw * sizeof(*sums));
    if (!scaled || !row || !sums) { result = allocation_error; goto done; }
    for (unsigned c = 0; c < (unsigned)context.img_n; c++)
        filter_component(jpeg, c, scaled, tw, th, row, sums);
    out->pixels = api->mem_alloc((usize)ow * oh);
    out->alpha = api->mem_alloc((usize)ow * oh);
    if (!out->pixels || !out->alpha) { result = -6; goto done; }
    for (u32 y = 0; y < oh; y++) {
        if (!(y % 16U)) jpg_progress();
        for (u32 x = 0; x < ow; x++) {
            u32 sx = x, sy = y;
            switch (orientation) {
                case 2: sx = tw - 1 - x; break;
                case 3: sx = tw - 1 - x; sy = th - 1 - y; break;
                case 4: sy = th - 1 - y; break;
                case 5: sx = y; sy = x; break;
                case 6: sx = y; sy = th - 1 - x; break;
                case 7: sx = tw - 1 - y; sy = th - 1 - x; break;
                case 8: sx = tw - 1 - y; sy = x; break;
            }
            usize at = (usize)y * ow + x;
            u8 rgb[4]; rgb_pixel(jpeg, scaled + ((usize)sy * tw + sx) * context.img_n, rgb);
            out->pixels[at] = media_palette(rgb[0], rgb[1], rgb[2]); out->alpha[at] = 255;
        }
    }
    out->width = ow; out->height = oh; result = 0;
done:
    jpg_free(sums); jpg_free(row); jpg_free(scaled);
    if (jpeg) { stbi__cleanup_jpeg(jpeg); jpg_free(jpeg); }
    if (result) jpg_image_destroy_impl(api, out);
    allocator = 0;
    __sync_lock_release(&busy);
    return result;
}

int jpg_image_decode_impl(const struct KernelApi* api, const u8* data, usize size, struct BrowserBitmap* out) {
    return jpg_image_decode_scaled_impl(api, data, size, 0, 0, out);
}
