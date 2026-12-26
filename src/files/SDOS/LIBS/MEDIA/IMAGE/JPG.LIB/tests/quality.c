#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
typedef int clockid_t;
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 0
#endif
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID 1
#endif
#endif
#include "../palette.h"
#ifdef JPG_BASELINE
#include "research/media-jpeg/before-jpg.c"
#else
static unsigned char observe_palette(unsigned, unsigned, unsigned);
#define media_palette observe_palette
#include "../jpg.c"
#undef media_palette
static unsigned char* raw_rgb;
static size_t raw_at, raw_capacity;
static unsigned char observe_palette(unsigned r, unsigned g, unsigned b) {
    if (raw_rgb) {
        assert(raw_at + 3U <= raw_capacity);
        raw_rgb[raw_at++] = (unsigned char)r;
        raw_rgb[raw_at++] = (unsigned char)g;
        raw_rgb[raw_at++] = (unsigned char)b;
    }
    return media_palette(r, g, b);
}
#endif

static usize allocated, peak;
static unsigned calls, fail_at, yields;
static double milliseconds(clockid_t clock) {
#ifdef _WIN32
    if (clock == CLOCK_PROCESS_CPUTIME_ID) {
        FILETIME created, exited, kernel, user;
        ULARGE_INTEGER k, u;
        assert(GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user));
        k.LowPart = kernel.dwLowDateTime; k.HighPart = kernel.dwHighDateTime;
        u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
        return (k.QuadPart + u.QuadPart) / 10000.0;
    }
    LARGE_INTEGER ticks, frequency;
    assert(QueryPerformanceCounter(&ticks) && QueryPerformanceFrequency(&frequency));
    return ticks.QuadPart * 1000.0 / frequency.QuadPart;
#else
    struct timespec t; assert(!clock_gettime(clock, &t));
    return t.tv_sec * 1000.0 + t.tv_nsec / 1000000.0;
#endif
}
static void* allocate(usize n) {
    if (++calls == fail_at) return 0;
    usize* p = malloc(n + 2 * sizeof(usize)); if (!p) return 0;
    p[0] = n; allocated += n; if (allocated > peak) peak = allocated;
    return p + 2;
}
static void release(void* ptr) {
    if (ptr) { usize* p = (usize*)ptr - 2; allocated -= p[0]; free(p); }
}
static u32 uptime(void) { return (u32)milliseconds(CLOCK_MONOTONIC); }
static void yield(void) { yields++; }
#ifndef JPG_BASELINE
static u32 fake_time;
static u32 frozen_clock(void) { return fake_time; }
static void slow_yield(void) { yields++; fake_time += 1000U; }
#endif

#ifndef JPG_BASELINE
static void unit_tests(void) {
    assert(media_palette(0,0,0) == 16 && media_palette(255,255,255) == 231);
    assert(media_palette(95,135,175) == 67 && media_palette(128,128,128) == 244);
    for (unsigned i = 16; i < 256; i++) {
        u8 rgb[3]; media_palette_rgb((u8)i, rgb);
        u8 actual[3]; media_palette_rgb(media_palette(rgb[0],rgb[1],rgb[2]), actual);
        for (unsigned c = 0; c < 3; c++) assert(rgb[c] == actual[c]);
    }
    u8 stripe[6000], row[720];
    for (unsigned x = 0; x < sizeof(stripe); x++) stripe[x] = x & 1U ? 255 : 0;
    filter_row(stripe, 6000, 1, row, 720);
    for (unsigned x = 0; x < sizeof(row); x++) assert(row[x] >= 122 && row[x] <= 133);
    filter_row(stripe, 6000, 1, row, 1); assert(row[0] == 128);
    u8 edge[2] = {0,255}; filter_row(edge, 2, 1, row, 4);
    assert(row[0] == 0 && row[1] == 64 && row[2] == 191 && row[3] == 255);
    filter_row(edge, 3, 2, row, 3);
    assert(row[0] == 0 && row[1] == 64 && row[2] == 191);
    puts("PASS exact display palette, grayscale precision, area shrink and centered chroma interpolation");
}
#endif

int main(int argc, char** argv) {
    assert(argc == 5); setvbuf(stdout, 0, _IONBF, 0);
#ifndef JPG_BASELINE
    unit_tests();
#endif
    double read_start = milliseconds(CLOCK_MONOTONIC);
    FILE* f = fopen(argv[1], "rb"); assert(f);
    assert(!fseek(f, 0, SEEK_END)); long length = ftell(f); assert(length > 0);
    rewind(f); u8* data = malloc((size_t)length); assert(data);
    assert(fread(data, 1, (size_t)length, f) == (size_t)length); assert(!fclose(f));
    double read_ms = milliseconds(CLOCK_MONOTONIC) - read_start;
    printf("HOST_READ bytes=%ld wall_ms=%.3f MiB_s=%.2f (host cache/filesystem, not guest disk)\n",
           length, read_ms, length / 1048.576 / read_ms);
    struct KernelApi api = {0}; api.mem_alloc = allocate; api.mem_free = release;
    api.uptime_ms = uptime; api.yield = yield;
    struct BrowserBitmap bitmap = {0};
    unsigned width = (unsigned)atoi(argv[3]), height = (unsigned)atoi(argv[4]);
    for (int i = 0; i < 3; i++) {
#ifndef JPG_BASELINE
        if (i == 2) {
            raw_capacity = (size_t)width * height * 3U;
            raw_rgb = malloc(raw_capacity); assert(raw_rgb); raw_at = 0;
        }
#endif
        calls = yields = 0; peak = 0;
        double wall = milliseconds(CLOCK_MONOTONIC), cpu = milliseconds(CLOCK_PROCESS_CPUTIME_ID);
        int rc = jpg_image_decode_scaled_impl(&api, data, (usize)length, width, height, &bitmap);
        cpu = milliseconds(CLOCK_PROCESS_CPUTIME_ID) - cpu;
        wall = milliseconds(CLOCK_MONOTONIC) - wall;
        assert(!rc);
        printf("DECODE run=%d size=%ux%u cpu_ms=%.3f wall_ms=%.3f yields=%u peak_KiB=%lu allocations=%u\n",
               i, bitmap.width, bitmap.height, cpu, wall, yields, (unsigned long)(peak / 1024), calls);
        if (i != 2) { jpg_image_destroy_impl(&api, &bitmap); assert(!allocated); }
    }
    f = fopen(argv[2], "wb"); assert(f);
    fprintf(f, "P6\n%u %u\n255\n", bitmap.width, bitmap.height);
    for (usize i = 0; i < (usize)bitmap.width * bitmap.height; i++) {
        u8 rgb[3]; media_palette_rgb(bitmap.pixels[i], rgb);
        assert(fwrite(rgb, 1, 3, f) == 3); assert(bitmap.alpha[i] == 255);
    }
    assert(!fclose(f));
#ifndef JPG_BASELINE
    char name[1024]; assert(snprintf(name, sizeof(name), "%s.rgb.ppm", argv[2]) < (int)sizeof(name));
    f = fopen(name, "wb"); assert(f);
    fprintf(f, "P6\n%u %u\n255\n", bitmap.width, bitmap.height);
    assert(raw_at == (size_t)bitmap.width * bitmap.height * 3U);
    assert(fwrite(raw_rgb, 1, raw_at, f) == raw_at && !fclose(f));
    free(raw_rgb); raw_rgb = 0;
#endif
    jpg_image_destroy_impl(&api, &bitmap); assert(!allocated);
#ifndef JPG_BASELINE
    if (getenv("JPG_BENCH_ONLY")) { free(data); return 0; }
    /* A scheduler delay must not itself trigger the next yield. */
    api.uptime_ms = frozen_clock; api.yield = slow_yield;
    yields = 0; fake_time = 0xfffffff0U;
    assert(!jpg_image_decode_scaled_impl(&api, data, (usize)length, width, height, &bitmap));
    assert(yields == 1); jpg_image_destroy_impl(&api, &bitmap); assert(!allocated);
    api.uptime_ms = 0; api.yield = yield; yields = 0;
    assert(!jpg_image_decode_scaled_impl(&api, data, (usize)length, 1, 1, &bitmap));
    assert(yields > 0); jpg_image_destroy_impl(&api, &bitmap); assert(!allocated);
    unsigned allocations = calls; if (allocations > 20) allocations = 20;
    for (fail_at = 1; fail_at <= allocations; fail_at++) {
        calls = 0;
        int rc = jpg_image_decode_scaled_impl(&api, data, (usize)length, 1, 1, &bitmap);
        if (rc) assert(rc == -6 && !bitmap.pixels && !bitmap.alpha);
        jpg_image_destroy_impl(&api, &bitmap); assert(!allocated);
    }
    puts("PASS yield time budget/wrap, no-clock fallback, failure cleanup and leak checks");
#endif
    free(data); return 0;
}
