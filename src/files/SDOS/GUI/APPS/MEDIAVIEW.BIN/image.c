#include "viewer.h"

static char* append(char* p, const char* text) {
    while (*text) *p++ = *text++;
    return p;
}
static char* number(char* p, u32 value) {
    char digits[10]; unsigned n = 0;
    do { digits[n++] = (char)('0' + value % 10U); value /= 10U; } while (value);
    while (n) *p++ = digits[--n];
    return p;
}
static void image_timing(struct MediaViewer* m) {
    if (!m->api->uptime_ms) { m->message = "Image - aspect fit. Timing API unavailable."; return; }
    u32 total = m->api->uptime_ms() - m->load_started_ms;
    char* p = append(m->timing, "Image. Read ");
    p = number(p, (u32)(m->read_bytes / 1024U)); p = append(p, " KiB: ");
    p = number(p, m->read_ms); p = append(p, " ms; decode/filter: ");
    p = number(p, m->decode_ms); p = append(p, " ms; total open: ");
    p = number(p, total); p = append(p, " ms (elapsed)."); *p = 0;
    m->message = m->timing;
}

static const char* decode_error(enum MvKind kind, int result) {
    if (kind == MV_JPG) {
        if (result == -4) return "JPEG exceeds safety limits: 16384 per side, 64 MP source, 256 MiB decoder memory.";
        if (result == -5) return "Unsupported JPEG coding: requires 8-bit Huffman baseline or progressive JPEG.";
        if (result == -6) return "Out of memory while decoding JPEG. Close other apps and retry.";
        if (result == -7) return "JPEG decoder is busy in another app. Retry when it finishes.";
        if (result == -1) return "JPEG decoder API is unavailable or invalid.";
        return "Invalid JPEG: malformed markers, truncated data, or corrupt compressed image.";
    }
    if (kind == MV_WEBP) {
        if (result == -5) return "Unsupported WebP feature: animated WebP is not supported.";
        if (result == -4) return "WebP exceeds decoder dimension or memory limits.";
        if (result == -6) return "Out of memory in WebP decoder.";
        if (result == -7) return "WebP decoder is busy in another viewer. No automatic retry.";
        return "WebP decode failed: invalid/truncated container or corrupt bitstream.";
    }
    return "Image decode failed: corrupt/unsupported, size limit, or low memory.";
}

int mv_image_open(struct MediaViewer* m) {
    const struct KernelApi* a = m->api;
    if (m->file_size > MV_IMAGE_LIMIT)
        return mv_fail(m, "Image exceeds the 16 MiB compressed-file limit.");
    u8* data = a->mem_alloc(m->file_size);
    if (!data) return mv_fail(m, "Out of memory while reading image.");
    if (mv_read(m, 0, data, m->file_size)) { a->mem_free(data); return -1; }
    const char* path = m->kind == MV_PNG ? "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB" :
                       m->kind == MV_JPG ? "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB" :
                                          "/SDOS/LIBS/MEDIA/IMAGE/WEBP.LIB";
    int rc = -1;
    if (mv_library(m, path, "image_api", SDOS_IMAGE_LIB_API, &m->image_lib)) {
        mv_fail(m, m->kind == MV_WEBP ?
            "WebP decoder unavailable: WEBP.LIB missing or incompatible." :
            "Decoder unavailable: image library missing or incompatible.");
    } else {
        sdos_image_probe_fn probe = (sdos_image_probe_fn)a->lib_get_export(m->image_lib, "image_probe");
        sdos_image_decode_scaled_fn decode = (sdos_image_decode_scaled_fn)a->lib_get_export(m->image_lib, "image_decode_scaled");
        m->image_destroy = (sdos_image_destroy_fn)a->lib_get_export(m->image_lib, "image_destroy");
        if (!probe || !decode || !m->image_destroy)
            mv_fail(m, "Decoder unavailable: image library exports are incomplete.");
        else if (!probe(data, m->file_size))
            mv_fail(m, "Invalid image: signature does not match the filename extension.");
        else {
            mv_progress(m, "Decoding and filtering image (file read complete)...", 1);
            u32 began = a->uptime_ms ? a->uptime_ms() : 0;
            int result = decode(a, data, m->file_size, m->options.width, m->options.height, &m->bitmap);
            if (a->uptime_ms) m->decode_ms = a->uptime_ms() - began;
            if (result) mv_fail(m, decode_error(m->kind, result));
            else if (!m->bitmap.pixels || !m->bitmap.width || !m->bitmap.height ||
                     m->bitmap.width > m->options.width || m->bitmap.height > m->options.height)
                mv_fail(m, "Decoder returned invalid image dimensions.");
            else { m->state = MV_IMAGE; image_timing(m); rc = 0; }
        }
    }
    if (rc) {
        if (m->image_destroy) m->image_destroy(a, &m->bitmap);
        else {
            if (m->bitmap.pixels) a->mem_free(m->bitmap.pixels);
            if (m->bitmap.alpha) a->mem_free(m->bitmap.alpha);
        }
        mv_zero(&m->bitmap, sizeof(m->bitmap));
    }
    a->mem_free(data);
    return rc;
}
