#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../viewer.h"
#include "../../../../LIBS/KERNEL.LIB/file_associations.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#endif
#include "kernel_api.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static const char* h264_path;
static const char* webp_path;
static const char* jpg_path;
static const char* mp4_path;
static unsigned allocations, bytes, peak, reads, alloc_calls;
static int fail_alloc = -1, fail_read, short_read;
static u32 now;
static u32 read_delay;
static char fixture[1024];

void* kernel_api_mem_alloc(usize n) {
    if ((int)alloc_calls++ == fail_alloc) return 0;
    CHECK(n && n < 128U * 1024U * 1024U);
    u32* p = mmap(0, n + 16U, PROT_READ | PROT_WRITE | PROT_EXEC,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (p == MAP_FAILED) return 0;
    p[0] = (u32)n + 16U; p[1] = 0x4d565445;
    allocations++; bytes += p[0]; if (bytes > peak) peak = bytes;
    return p + 4;
}
void kernel_api_mem_free(void* p) {
    if (!p) return;
    u32* h = (u32*)p - 4;
    CHECK(h[1] == 0x4d565445 && allocations);
    allocations--; bytes -= h[0]; CHECK(!munmap(h, h[0]));
}
void* alloc64(usize n) { return kernel_api_mem_alloc(n); }
void free64(void* p) { kernel_api_mem_free(p); }
static const char* local(const char* path) {
    if (strstr(path, "H264.LIB")) return h264_path;
    if (strstr(path, "WEBP.LIB") && webp_path) return webp_path;
    if (strstr(path, "JPG.LIB") && jpg_path) return jpg_path;
    if (strstr(path, "MP4.LIB") && mp4_path) return mp4_path;
    if (!strcmp(path, "/SDOS/CONFIG/ASSOC.INI")) return "src/static_files/SDOS/CONFIG/ASSOC.INI";
    return path;
}
int fat32_get_file_size(const char* path, usize* size) {
    FILE* f = fopen(local(path), "rb"); if (!f) return -1;
    CHECK(!fseek(f, 0, SEEK_END)); *size = (usize)ftell(f); fclose(f); return 0;
}
int fat32_is_file(const char* path) { usize size; return !fat32_get_file_size(path, &size); }
int fat32_read_file(const char* path, void* dst, usize cap, usize* got) {
    FILE* f = fopen(local(path), "rb"); if (!f) return -1;
    *got = fread(dst, 1, cap, f); int rc = ferror(f); fclose(f); return rc ? -1 : 0;
}
static int read_area(const char* path, usize offset, void* dst, usize cap, usize* got) {
    reads++; *got = 0;
    now += read_delay;
    if (fail_read) return -1;
    FILE* f = fopen(path, "rb"); if (!f) return -1;
    CHECK(!fseek(f, (long)offset, SEEK_SET));
    *got = fread(dst, 1, short_read && cap ? cap - 1U : cap, f);
    int rc = ferror(f); fclose(f); return rc ? -1 : 0;
}
extern int png_image_api_impl(void), jpg_image_api_impl(void), mp4_media_api_impl(void);
extern int png_image_probe_impl(const u8*, usize), jpg_image_probe_impl(const u8*, usize);
extern int png_image_decode_scaled_impl(const struct KernelApi*, const u8*, usize, u32, u32, struct BrowserBitmap*);
extern int jpg_image_decode_scaled_impl(const struct KernelApi*, const u8*, usize, u32, u32, struct BrowserBitmap*);
extern void png_image_destroy_impl(const struct KernelApi*, struct BrowserBitmap*);
extern void jpg_image_destroy_impl(const struct KernelApi*, struct BrowserBitmap*);
extern const struct Mp4StreamApi* mp4_stream_api_impl(void);
extern int mp4_sample_to_annexb_impl(const u8*, usize, u8, u8*, usize, usize*);

/* Only the OS library binding is adapted: all codec implementations are real. */
static int library_open(const char* path) {
    if (strstr(path, "/PNG.LIB")) return 1001;
    if (strstr(path, "/JPG.LIB")) return jpg_path ? kernel_api_lib_open(path) : 1002;
    if (strstr(path, "/MP4.LIB")) return mp4_path ? kernel_api_lib_open(path) : 1003;
    if (strstr(path, "/H264.LIB")) return kernel_api_lib_open(path);
    if (strstr(path, "/WEBP.LIB") && webp_path) return kernel_api_lib_open(path);
    return -1;
}
static void* library_export(int h, const char* name) {
    if (h == 1001 || h == 1002) {
        if (!strcmp(name, "image_api")) return h == 1001 ? png_image_api_impl : jpg_image_api_impl;
        if (!strcmp(name, "image_probe")) return h == 1001 ? png_image_probe_impl : jpg_image_probe_impl;
        if (!strcmp(name, "image_decode_scaled")) return h == 1001 ? png_image_decode_scaled_impl : jpg_image_decode_scaled_impl;
        if (!strcmp(name, "image_destroy")) return h == 1001 ? png_image_destroy_impl : jpg_image_destroy_impl;
        return 0;
    }
    if (h == 1003) {
        if (!strcmp(name, "media_api")) return mp4_media_api_impl;
        if (!strcmp(name, "mp4_stream_api")) return mp4_stream_api_impl;
        if (!strcmp(name, "mp4_sample_to_annexb")) return mp4_sample_to_annexb_impl;
        return 0;
    }
    return kernel_api_lib_get_export(h, name);
}
static int library_close(int h) {
    return h == 1001 || h == 1002 || h == 1003 ? 0 : kernel_api_lib_close(h);
}
static u32 clock_ms(void) { return now; }
static struct KernelApi api;
static void open_fixture(struct MediaViewer* m, const char* name) {
    char path[1536]; snprintf(path, sizeof(path), "\"%s/%s\"", fixture, name);
    mv_open(m, &api, path);
}
static void closed(struct MediaViewer* m) { mv_close(m); CHECK(!allocations && !bytes); }

static void unit_tests(void) {
    char path[64]; u32 w, h;
    CHECK(!mv_path("  \"/sd/a b.PNG\" ", path, sizeof(path)));
    CHECK(!strcmp(path, "/sd/a b.PNG")); CHECK(mv_kind(path) == MV_PNG);
    CHECK(mv_kind("/a.jpg/b") == MV_UNKNOWN);
    CHECK(mv_path("\"unterminated", path, sizeof(path)));
    CHECK(mv_path("a.jpg b.png", path, sizeof(path)));
    CHECK(mv_path("https://example/a.png", path, sizeof(path)));
    CHECK(mv_path("abcdefgh", path, 4));
    mv_fit(1920, 1080, 640, 480, &w, &h); CHECK(w == 640 && h == 360);
    mv_fit(400, 800, 640, 480, &w, &h); CHECK(w == 240 && h == 480);
    mv_fit(0, 800, 640, 480, &w, &h); CHECK(!w && !h);
    CHECK(mv_milliseconds(5120, 10240) == 500);
    CHECK(mv_milliseconds(0xffffffffU, 0) == 0x7fffffffU);
    u8 bad[] = {0,0,0,16,'s','t','c','o',0,0,0,0,255,255,255,255};
    CHECK(!mv_metadata_valid(bad, sizeof(bad), 0));
    puts("PASS path parsing, aspect fit, timing and malformed metadata bounds");
}
static void image_tests(void) {
    struct MediaViewer m;
    const char* names[] = {"sample.PNG", "sample.jpg", "alpha.png"};
    for (unsigned i = 0; i < 3; i++) {
        open_fixture(&m, names[i]);
        if (m.state != MV_IMAGE) fprintf(stderr, "%s\n", m.message);
        CHECK(m.state == MV_IMAGE && m.bitmap.pixels && m.bitmap.alpha);
        CHECK(m.bitmap.width == (i == 2 ? 32U : 64U));
        CHECK(m.bitmap.pixels[0] == (i == 2 ? 46U : 196U));
        CHECK(m.bitmap.alpha[0] == (i == 2 ? 128U : 255U)); closed(&m);
    }
    const char* good[] = {"progressive.jpeg", "gray.jpg", "cmyk.jpg"};
    for (unsigned i = 0; i < 3; i++) {
        open_fixture(&m, good[i]); CHECK(m.state == MV_IMAGE && m.bitmap.width == 64 && m.bitmap.height == 48); closed(&m);
    }
    for (int i = 1; i <= 8; i++) {
        static const u8 expected[8][4] = {
            {196,46,21,226}, {46,196,226,21}, {226,21,46,196}, {21,226,196,46},
            {196,21,46,226}, {21,196,226,46}, {226,46,21,196}, {46,226,196,21}
        };
        char name[40]; snprintf(name, sizeof(name), "orientation-%d.jpg", i);
        open_fixture(&m, name); CHECK(m.state == MV_IMAGE);
        CHECK(m.bitmap.width == (i >= 5 ? 48U : 64U) && m.bitmap.height == (i >= 5 ? 64U : 48U));
        for (u32 corner = 0; corner < 4; corner++) {
            u32 x = (corner % 2 ? 3 : 1) * m.bitmap.width / 4;
            u32 y = (corner / 2 ? 3 : 1) * m.bitmap.height / 4;
            CHECK(m.bitmap.pixels[y * m.bitmap.width + x] == expected[i-1][corner]);
        }
        closed(&m);
    }
    const char* bad[] = {"missing.png", "broken.png", "empty.jpg", "truncated.jpg", "unsupported.jpg", "dimension-limit.jpg"};
    for (unsigned i = 0; i < 6; i++) {
        open_fixture(&m, bad[i]); CHECK(m.state == MV_ERROR);
        if (!i) CHECK(strstr(m.message, "File I/O"));
        if (i == 3) CHECK(strstr(m.message, "Invalid JPEG"));
        if (i == 4) CHECK(strstr(m.message, "Unsupported JPEG coding"));
        if (i == 5) CHECK(strstr(m.message, "safety limits"));
        closed(&m);
    }
    for (int failure = 0; failure < 2; failure++) {
        fail_read = !failure; short_read = failure; unsigned before = reads;
        open_fixture(&m, "sample.PNG"); CHECK(m.state == MV_ERROR && strstr(m.message, "File I/O"));
        for (int i = 0; i < 100; i++) CHECK(!mv_movie_step(&m, 1000));
        CHECK(reads == before + 1U); closed(&m);
    }
    fail_read = short_read = 0;
    for (int i = 0; i < 12; i++) {
        alloc_calls = 0; fail_alloc = i; open_fixture(&m, "sample.PNG"); closed(&m);
    }
    fail_alloc = -1;
    for (int i = 0; i < 12; i++) {
        alloc_calls = 0; fail_alloc = i; open_fixture(&m, "progressive.jpeg");
        if (m.state == MV_ERROR) CHECK(strstr(m.message, "memory") || (jpg_path && strstr(m.message, "unavailable")));
        closed(&m);
    }
    fail_alloc = -1;
    char camera[1536]; snprintf(camera, sizeof(camera), "%s/camera.jpg", fixture);
    if (fat32_is_file(camera)) {
        open_fixture(&m, "camera.jpg");
        if (m.state != MV_IMAGE) fprintf(stderr, "%s\n", m.message);
        CHECK(m.state == MV_IMAGE && m.bitmap.width == 720 && m.bitmap.height == 1080);
        char output[1536]; snprintf(output, sizeof(output), "%s/camera-decoded.ppm", fixture);
        FILE* file = fopen(output, "wb"); CHECK(file);
        fprintf(file, "P6\n%u %u\n255\n", m.bitmap.width, m.bitmap.height);
        for (usize i = 0; i < (usize)m.bitmap.width * m.bitmap.height; i++) {
            u8 rgb[3]; media_palette_rgb(m.bitmap.pixels[i], rgb);
            CHECK(fwrite(rgb, 1, 3, file) == 3);
        }
        fclose(file); closed(&m);
        printf("PASS real 6000x4000 camera JPEG -> oriented 720x1080; peak %u KiB\n", peak / 1024U);
    }
    puts("PASS real PNG/JPEG pixels/alpha; progressive, CMYK, grayscale, EXIF; short reads; OOM cleanup");
}

static unsigned read_progress, decode_progress;
static void progress(const struct MediaViewer* m, void* context) {
    CHECK(context == &read_progress && m->state == MV_LOADING);
    if (strstr(m->message, "Reading")) read_progress++;
    if (strstr(m->message, "Decoding")) {
        decode_progress++;
        CHECK(m->read_bytes == m->file_size && m->read_ms == 125U);
    }
}
static void image_progress_test(void) {
    struct MediaViewer m;
    char name[1536]; snprintf(name, sizeof(name), "\"%s/orientation-6.jpg\"", fixture);
    struct MvOpenOptions options = {24, 32, progress, &read_progress};
    read_delay = 125U; read_progress = decode_progress = 0;
    mv_open_ex(&m, &api, name, &options);
    CHECK(m.state == MV_IMAGE && m.bitmap.width == 24U && m.bitmap.height == 32U);
    CHECK(read_progress && decode_progress == 1 && m.read_ms == 125U);
    CHECK(strstr(m.message, "125 ms; decode/filter: 0 ms"));
    CHECK(m.read_bytes == m.file_size); closed(&m); read_delay = 0;
    puts("PASS viewport-sized decode, read/decode progress and independent I/O timing");
}

static sdos_image_decode_scaled_fn nested_decode;
static const u8* nested_input;
static usize nested_size;
static unsigned yield_checks;
static void nested_yield(void) {
    if (yield_checks++) return;
    struct BrowserBitmap bitmap;
    CHECK(nested_decode(&api, nested_input, nested_size, 64, 48, &bitmap) == -7);
    CHECK(!bitmap.pixels && !bitmap.alpha);
}
static void jpeg_reentry_test(void) {
    char name[1536]; snprintf(name, sizeof(name), "%s/progressive.jpeg", fixture);
    usize n, got;
    CHECK(!fat32_get_file_size(name, &n));
    u8* input = kernel_api_mem_alloc(n); CHECK(input);
    CHECK(!fat32_read_file(name, input, n, &got) && got == n);
    int handle = library_open("/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB"); CHECK(handle > 0);
    nested_decode = library_export(handle, "image_decode_scaled"); CHECK(nested_decode);
    sdos_image_destroy_fn destroy = library_export(handle, "image_destroy"); CHECK(destroy);
    nested_input = input; nested_size = n; yield_checks = 0; api.yield = nested_yield;
    struct BrowserBitmap bitmap;
    CHECK(!nested_decode(&api, input, n, 64, 48, &bitmap) && yield_checks);
    api.yield = 0; destroy(&api, &bitmap);
    library_close(handle); kernel_api_mem_free(input); CHECK(!allocations);
    puts("PASS JPEG yields and safely rejects concurrent/reentrant decode without allocator corruption");
}
static void webp_tests(void) {
    struct MediaViewer m;
    if (!webp_path) {
        open_fixture(&m, "sample.webp");
        CHECK(m.state == MV_ERROR && strstr(m.message, "WebP decoder unavailable")); closed(&m);
        puts("PASS missing-WebP-library diagnostic; SKIP real WebP (set WEBP_LIB to the port artifact)");
        return;
    }
    const char* names[] = {"sample.webp", "lossy.webp", "alpha.webp"};
    for (unsigned i = 0; i < 3; i++) {
        open_fixture(&m, names[i]);
        if (m.state != MV_IMAGE) fprintf(stderr, "%s\n", m.message);
        CHECK(m.state == MV_IMAGE && m.bitmap.pixels);
        CHECK(m.bitmap.width == (i == 2 ? 32U : 64U) && m.bitmap.height == (i == 2 ? 16U : 48U));
        CHECK(m.bitmap.pixels[0] == (i == 2 ? 46U : 196U));
        CHECK(i != 2 || (m.bitmap.alpha && m.bitmap.alpha[0] == 128U)); closed(&m);
    }
    open_fixture(&m, "broken.webp"); CHECK(m.state == MV_ERROR); closed(&m);
    puts("PASS real WEBP ELF: VP8 lossy, VP8L lossless, alpha, malformed input, allocation cleanup");
}
static void run_movie(struct MediaViewer* m) {
    for (unsigned step = 0; step < 1000U && m->state != MV_ENDED && m->state != MV_ERROR; step++) {
        now += 20; mv_movie_step(m, now);
    }
    if (m->state != MV_ENDED) fprintf(stderr, "%s\n", m->message);
    CHECK(m->state == MV_ENDED && m->output_frame == 5 && m->input_frame == 5);
    CHECK(m->bitmap.width == 64 && m->bitmap.height == 48);
}
static void movie_tests(void) {
    struct MediaViewer m;
    const char* good[] = {"sample.mov", "sample.mp4", "quicktime-aac.mov", "faststart.mov", "co64.mov", "extended.mov", "large-moov.mov"};
    for (unsigned i = 0; i < sizeof(good)/sizeof(*good); i++) {
        open_fixture(&m, good[i]); CHECK(m.state == MV_SCANNING);
        run_movie(&m);
        if (i >= 2) {
            struct Mp4AudioInfo audio; usize config_size = 0;
            CHECK(!m.mp4->audio_info(m.index, &audio));
            CHECK(audio.sample_rate == 44100 && audio.channels == 1 && audio.sample_count);
            CHECK(!m.mp4->config(m.index, 1, 0, 0, &config_size) && config_size >= 2);
        }
        mv_movie_restart(&m, now); CHECK(m.state == MV_PLAYING);
        mv_movie_toggle(&m, now); CHECK(m.state == MV_PAUSED);
        unsigned before = reads; mv_movie_step(&m, now + 1000); CHECK(reads == before);
        now += 1000; mv_movie_toggle(&m, now); run_movie(&m); closed(&m);
    }
    open_fixture(&m, "sample.mov");
    for (int i = 0; i < 100 && m.state == MV_SCANNING; i++) mv_movie_step(&m, now);
    CHECK(m.state == MV_PLAYING); fail_read = 1; unsigned before = reads;
    CHECK(mv_movie_step(&m, now) < 0 && strstr(m.message, "File I/O"));
    fail_read = 0;
    for (int i = 0; i < 100; i++) mv_movie_step(&m, now);
    mv_movie_restart(&m, now); CHECK(m.state == MV_ERROR && reads == before + 1U); closed(&m);
    const char* bad[] = {"unsupported.mov", "truncated.mov", "compressed.mov"};
    for (int i = 0; i < 3; i++) {
        open_fixture(&m, bad[i]);
        for (int n = 0; n < 100 && m.state != MV_ERROR; n++) mv_movie_step(&m, now);
        CHECK(m.state == MV_ERROR);
        if (i == 0) CHECK(strstr(m.message, "Unsupported video codec"));
        if (i == 2) CHECK(strstr(m.message, "compressed cmov"));
        closed(&m);
    }
    printf("PASS real H264 ELF: MOV/MP4 B-frames, drain, pause/replay, I/O stop; peak %u KiB\n", peak / 1024U);
}
static void real_movie_test(void) {
    const char* sample = "research/media-samples/SDTEST.MOV";
    if (!fat32_is_file(sample)) { puts("SKIP optional SDTEST.MOV fixture"); return; }
    struct MediaViewer m; mv_open(&m, &api, sample);
    CHECK(m.state == MV_SCANNING);
    for (unsigned step = 0; step < 3000U && m.state != MV_ENDED && m.state != MV_ERROR; step++) {
        now += 20U; mv_movie_step(&m, now);
    }
    if (m.state == MV_ERROR) fprintf(stderr, "%s\n", m.message);
    CHECK(m.state == MV_ENDED && m.bitmap.width == 640U && m.bitmap.height == 360U);
    CHECK(m.input_frame == m.video.sample_count && m.output_frame == m.video.sample_count);
    struct Mp4AudioInfo audio; CHECK(!m.mp4->audio_info(m.index, &audio));
    CHECK(audio.sample_rate && audio.channels && audio.sample_count);
    printf("PASS real SDTEST.MOV: %u frames, 640x360 H264, AAC indexed, MP4=%s, H264=ELF (video-only playback)\n",
           m.output_frame, mp4_path ? "ELF" : "source");
    closed(&m);
}
static int launches, gui_launch;
static int launch(const char* p, const char* args) {
    CHECK(!strcmp(p, "/SDOS/GUI/APPS/MEDIAVIEW.BIN"));
    CHECK(!strcmp(args, "\"/sd/my photo.PNG\"")); launches++; return 0;
}
static int spawn(const char* p, const char* args, int bg) { CHECK(bg); gui_launch++; return launch(p, args); }
static void association_tests(void) {
    api.run_bin_with_args = launch; api.proc_spawn = spawn;
    for (int gui = 0; gui < 2; gui++) {
        const char* extensions[] = {"PNG", "JPG", "jpeg", "webp", "MOV", "mp4"};
        for (unsigned i = 0; i < 6; i++) {
            char path[64], handler[512]; snprintf(path, sizeof(path), "/sd/test.%s", extensions[i]);
            CHECK(!assoc_get(&api, path, gui, handler));
            CHECK(!strcmp(handler, "/SDOS/GUI/APPS/MEDIAVIEW.BIN"));
        }
        CHECK(!assoc_launch(&api, "/sd/my photo.PNG", gui));
    }
    CHECK(launches == 2 && gui_launch == 1 && !allocations);
    puts("PASS all 12 static associations; GUI spawn and text invocation with quoted path");
}
extern void app_main(const struct KernelApi*);
static u8 window_back[640U * 480U], window_front[640U * 480U];
static unsigned connects, disconnects, presents, key_reads;
static int never_connect;
static char command_line[1536];
static int desktop(int operation) {
    if (operation == DESKTOP_CONNECT) { connects++; return never_connect ? 1 : 0; }
    if (operation == DESKTOP_DISCONNECT) disconnects++;
    return 0;
}
static int surface(struct GuiSurface* s) {
    s->back = window_back; s->front = window_front; s->width = 640; s->height = 480; return 0;
}
static void region(int x, int y, int w, int h) {
    CHECK(x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= 640 && y + h <= 480);
}
static void present(const u8* pixels, int stride) {
    CHECK(pixels == window_back && stride == 640);
    if (!presents) {
        unsigned error_pixels = 0, loading_pixels = 0;
        for (usize i = 0; i < sizeof(window_back); i++) {
            error_pixels += pixels[i] == 214U;
            loading_pixels += pixels[i] == 250U;
        }
        CHECK(!error_pixels && loading_pixels > 100U);
    }
    presents++;
}
static char read_key(void) { return ++key_reads == 4 ? 27 : 0; }
static int mouse(struct MouseState* state) { (void)state; return -1; }
static void yield(void) { now += 10; }
static const char* command(void) { return command_line; }
static void window_tests(void) {
    api.desktop_start = desktop; api.window_surface = surface; api.window_region = region; api.window_present = present;
    api.read_char_nonblock = read_key; api.mouse_get_state = mouse; api.yield = yield; api.get_command_line = command;
    snprintf(command_line, sizeof(command_line), "\"%s/sample.PNG\"", fixture);
    app_main(&api);
    CHECK(connects == 1 && disconnects == 1 && presents >= 2 && !allocations);
    unsigned red = 0;
    for (unsigned i = 0; i < sizeof(window_back); i++) red += window_back[i] == 196U;
    CHECK(red > 10000U);
    never_connect = 1; unsigned previous = connects;
    app_main(&api);
    CHECK(connects > previous && connects <= previous + 501U && disconnects == 2 && !allocations);
    puts("PASS app entry shows neutral loading (not an error), renders decoded pixels, disconnects, and bounds startup wait");
}
int main(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0);
    CHECK(argc == 3 || argc == 4 || argc == 6); snprintf(fixture, sizeof(fixture), "%s", argv[1]); h264_path = argv[2];
    webp_path = argc >= 4 && argv[3][0] ? argv[3] : 0;
    if (argc == 6) { jpg_path = argv[4]; mp4_path = argv[5]; }
    if (getenv("MV_MP4_LIB")) mp4_path = getenv("MV_MP4_LIB");
    api.mem_alloc = kernel_api_mem_alloc; api.mem_free = kernel_api_mem_free;
    api.fs_get_file_size = fat32_get_file_size; api.fs_read_file = fat32_read_file; api.fs_read_area = read_area;
    api.lib_open = library_open; api.lib_get_export = library_export; api.lib_close = library_close; api.uptime_ms = clock_ms;
    unit_tests(); image_tests(); image_progress_test(); jpeg_reentry_test(); webp_tests(); movie_tests();
    real_movie_test(); association_tests(); window_tests();
    puts("PASS Media Viewer focused tests"); return 0;
}
