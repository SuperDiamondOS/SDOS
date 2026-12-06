#include "viewer.h"
#include "../../../LIBS/KERNEL.LIB/user_home.h"

void mv_zero(void* p, usize n) {
    u8* b = p;
    for (usize i = 0; i < n; i++) b[i] = 0;
}

int mv_fail(struct MediaViewer* m, const char* reason) {
    m->state = MV_ERROR;
    m->message = reason;
    return -1;
}

int mv_path(const char* args, char* out, usize capacity) {
    usize n = 0;
    if (!args || !out || !capacity) return -1;
    while (*args == ' ' || *args == '\t') args++;
    int quoted = *args == '"';
    if (quoted) args++;
    while (*args && (quoted ? *args != '"' : *args != ' ' && *args != '\t')) {
        if ((u8)*args < 32U || *args == '"' || *args == ':' || n + 1 >= capacity)
            return -1;
        out[n++] = *args++;
    }
    if (quoted && *args++ != '"') return -1;
    while (*args == ' ' || *args == '\t') args++;
    if (*args || !n) return -1;
    out[n] = 0;
    return 0;
}

static int equal(const char* a, const char* b) {
    while (*a && *b) {
        char c = *a++;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != *b++) return 0;
    }
    return *a == *b;
}

enum MvKind mv_kind(const char* path) {
    const char* ext = "";
    for (const char* p = path; *p; p++) {
        if (*p == '/') ext = "";
        else if (*p == '.') ext = p + 1;
    }
    if (equal(ext, "png")) return MV_PNG;
    if (equal(ext, "jpg") || equal(ext, "jpeg")) return MV_JPG;
    if (equal(ext, "webp")) return MV_WEBP;
    if (equal(ext, "mov") || equal(ext, "mp4")) return MV_MOVIE;
    return MV_UNKNOWN;
}

void mv_fit(u32 sw, u32 sh, u32 bw, u32 bh, u32* w, u32* h) {
    *w = *h = 0;
    if (!sw || !sh || !bw || !bh || sw > 8192U || sh > 8192U ||
        bw > 8192U || bh > 8192U) return;
    *w = bw;
    *h = sh * bw / sw;
    if (*h > bh) { *h = bh; *w = sw * bh / sh; }
    if (!*w) *w = 1;
    if (!*h) *h = 1;
}

u32 mv_milliseconds(u32 ticks, u32 scale) {
    if (!scale || ticks / scale > 2147483U) return 0x7fffffffU;
    /* Avoid a 64-bit divide runtime dependency on i686. */
    unsigned long long remainder = (unsigned long long)(ticks % scale) * 1000U;
    u32 fraction = 0;
    for (int bit = 9; bit >= 0; bit--) {
        unsigned long long part = (unsigned long long)scale << bit;
        if (remainder >= part) { remainder -= part; fraction |= 1U << bit; }
    }
    return (ticks / scale) * 1000U + fraction;
}

int mv_read(struct MediaViewer* m, usize offset, void* data, usize size) {
    if (offset > m->file_size || size > m->file_size - offset)
        return mv_fail(m, "Invalid media: data range is outside the file.");
    for (usize at = 0; at < size;) {
        usize count = size - at, got = 0;
        if (count > 65536U) count = 65536U;
        u32 began = m->api->uptime_ms ? m->api->uptime_ms() : 0;
        int rc = m->api->fs_read_area(m->path, offset + at, (u8*)data + at, count, &got);
        if (m->api->uptime_ms) m->read_ms += m->api->uptime_ms() - began;
        m->read_bytes += got;
        if (rc || got != count)
            return mv_fail(m, "File I/O error: read failed or was short. No retry.");
        at += count;
        if (m->state == MV_LOADING) mv_progress(m, "Reading image from disk...", 0);
        if (m->api->yield) m->api->yield();
        if (m->api->desktop_start && m->api->desktop_start(DESKTOP_EXIT_PENDING) > 0)
            return mv_fail(m, "Opening cancelled: desktop is closing.");
    }
    return 0;
}

void mv_progress(struct MediaViewer* m, const char* message, int force) {
    m->message = message;
    u32 now = m->api->uptime_ms ? m->api->uptime_ms() : 0;
    if (m->options.progress && (force || (u32)(now - m->progress_ms) >= 100U)) {
        m->progress_ms = now;
        m->options.progress(m, m->options.context);
    }
}

int mv_library(struct MediaViewer* m, const char* path, const char* symbol,
               int version, int* handle) {
    *handle = m->api->lib_open(path);
    if (*handle <= 0) return -1;
    int (*get_version)(void) = (int (*)(void))m->api->lib_get_export(*handle, symbol);
    if (!get_version || get_version() != version) return -1;
    return 0;
}

void mv_open(struct MediaViewer* m, const struct KernelApi* api, const char* args) {
    mv_open_ex(m, api, args, 0);
}

void mv_open_ex(struct MediaViewer* m, const struct KernelApi* api, const char* args,
                const struct MvOpenOptions* options) {
    char path[512];
    mv_zero(m, sizeof(*m));
    m->api = api;
    m->load_started_ms = api->uptime_ms ? api->uptime_ms() : 0;
    m->options.width = 1920U; m->options.height = 1080U;
    if (options) {
        m->options = *options;
        if (!m->options.width || m->options.width > 1920U) m->options.width = 1920U;
        if (!m->options.height || m->options.height > 1080U) m->options.height = 1080U;
    }
    m->message = "Usage: MEDIAVIEW.BIN \"/path/to/image.png\" (local files only).";
    if (!api->mem_alloc || !api->mem_free || !api->fs_get_file_size ||
        !api->fs_read_area || !api->lib_open || !api->lib_get_export || !api->lib_close) {
        mv_fail(m, "Required filesystem, memory or library API unavailable."); return;
    }
    if (mv_path(args, path, sizeof(path)) ||
        sdos_expand_home_for(api, path, m->path, sizeof(m->path))) return;
    if (api->fs_get_file_size(m->path, &m->file_size)) {
        mv_fail(m, "File I/O error: cannot stat/open the local file."); return;
    }
    if (!m->file_size) { mv_fail(m, "Invalid media: the file is empty."); return; }
    m->kind = mv_kind(m->path);
    if (m->kind == MV_MOVIE) (void)mv_movie_open(m);
    else if (m->kind != MV_UNKNOWN) {
        m->state = MV_LOADING;
        mv_progress(m, "Reading image from disk...", 1);
        (void)mv_image_open(m);
    }
    else mv_fail(m, "Unsupported file type. Use PNG, JPG/JPEG, WEBP, MOV or MP4.");
}

void mv_close(struct MediaViewer* m) {
    const struct KernelApi* a = m->api;
    if (m->decoder && m->decoder_destroy) m->decoder_destroy(m->decoder);
    if (m->index && m->mp4) m->mp4->destroy(m->index);
    if (m->image_destroy) m->image_destroy(a, &m->bitmap);
    else {
        if (m->bitmap.pixels) a->mem_free(m->bitmap.pixels);
        if (m->bitmap.alpha) a->mem_free(m->bitmap.alpha);
    }
    if (m->image_lib > 0) a->lib_close(m->image_lib);
    if (m->h264_lib > 0) a->lib_close(m->h264_lib);
    if (m->mp4_lib > 0) a->lib_close(m->mp4_lib);
    mv_zero(m, sizeof(*m));
}
