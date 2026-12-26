/* LWJGL on SDOS: the window, keyboard, mouse and sound behind Display, Keyboard,
   Mouse and AL, and the loaders of the built-in OpenGL (gl.c) and OpenAL (al.c). */
#ifndef SDWIN_ONLY      /* only the window, for a program without Java */
#include <jni.h>
#endif
#include <stdio.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "SDOS/GUI/CORE/GUI.BIN/gui_common.h"
#include "SDOS/LIBS/KERNEL.LIB/desktop_api.h"
#include "SDOS/GUI/CORE/GUI.BIN/display_settings.h"
#include "sdal.h"
#include "sdgl.h"
#include "sdwin.h"
#include "SDOS/DRIVERS/GPU/RADEON.LIB/radeon.h"
#include "SDOS/DRIVERS/GPU/RADEON.LIB/radeon_gl.h"

const struct KernelApi* __sdos_kernel(void);
void* dlsym(void*, const char*);

#ifndef SDWIN_ONLY
/* ---- loaders ------------------------------------------------------------------- */
void* extgl_GetProcAddress(const char* name) { return strncmp(name, "gl", 2) ? 0 : dlsym(0, name); }
int extgl_Open(JNIEnv* env) { (void)env; return 1; }
void extgl_Close(void) {}
void* extal_GetProcAddress(const char* name) { return strncmp(name, "al", 2) ? 0 : dlsym(0, name); }
void extal_LoadLibrary(JNIEnv* env, jstring path) { (void)env; (void)path; }
void extal_UnloadLibrary(void) {}

JNIEXPORT jint JNICALL Java_org_lwjgl_DefaultSysImplementation_getJNIVersion(JNIEnv* env, jobject self) { (void)env; (void)self; return 19; } /* as SdosSys wants it */

/* ---- sound --------------------------------------------------------------------- */
static pthread_t player; static volatile int playing; static int speakers;
static void* play(void* unused) {
    enum { CHUNK = 512, AHEAD = SDAL_RATE / 12 }; short pcm[8 * CHUNK]; const struct KernelApi* k = __sdos_kernel(); (void)unused;
    while (playing) {
        usize room = k->audio_writable_frames ? k->audio_writable_frames() : CHUNK, queued = k->audio_buffered_frames ? k->audio_buffered_frames() : 0;
        if (k->audio_poll) k->audio_poll();
        if (room < CHUNK || queued > AHEAD) { usleep(4000); continue; }
        sdal_mix(pcm, CHUNK); if (k->audio_write(pcm, CHUNK) < 0) usleep(20000);
    }
    return 0;
}
int sdal_start(void) {
    const struct KernelApi* k = __sdos_kernel();
    if (!k->audio_open || !k->audio_write) return 0;
    /* The driver knows what is connected; it refuses more than that. */
    for (speakers = 8; k->audio_open(SDAL_RATE, (u8)speakers, 16) < 0; speakers -= 2) if (speakers == 2) return 0;
    sdal_speakers(speakers);
    playing = 1; if (!pthread_create(&player, 0, play, 0)) return 1;
    playing = 0; k->audio_stop(); return 0;
}
void sdal_stop(void) { if (playing) { playing = 0; pthread_join(player, 0); __sdos_kernel()->audio_stop(); } }

#endif
/* ---- window -------------------------------------------------------------------- */
enum { SIDE = 4, TOP = 17, BOTTOM = 5 };
static struct {
    const struct KernelApi* k; struct GuiCanvas c; struct GuiWindowFrame f; char title[64];
    int open, w, h, times /* 2: each pixel is four on the screen */, bare, close, dragging, dx, dy, grabbed, painted, framed; u8 buttons;
    u32* exact; /* 0xffRRGGBB pixels of the window; 0: this SDOS only has 256 colours */
} win;
static u8 shade[16][256]; /* position in a 4x4 pattern, 8-bit colour -> level 0..5 */

static void make_shades(void) {
    /* The levels of SDOS' colour cube, and an ordered pattern between two of them. */
    static const u8 level[6] = {0, 95, 135, 175, 215, 255}, bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    for (int p = 0; p < 16; p++) for (int v = 0; v < 256; v++) {
        int i = 0; while (i < 4 && v >= level[i + 1]) i++;
        shade[p][v] = (u8)(i + ((v - level[i]) * 32 > (level[i + 1] - level[i]) * (2 * bayer[p] + 1)));
    }
}
void sdwin_title(const char* s) { win.framed = 0; int n = 0; for (; s && s[n] && n < (int)sizeof(win.title) - 1; n++) win.title[n] = s[n]; win.title[n] = 0; }
/* The desktop was started for this program's window: back to the text terminal when the
   program ends, unless other programs have windows by then. Not when a window closes:
   games close and open theirs to change its size. */
static void back_to_text(void) {
    const struct KernelApi* k = __sdos_kernel();
    if (k->desktop_start(DESKTOP_STATUS) <= 0 || k->desktop_start(DESKTOP_WINDOW_COUNT) > win.open) return;
    if (!k->desktop_start(DESKTOP_CONNECT)) k->desktop_start(DESKTOP_REQUEST_TEXT);
    k->desktop_start(DESKTOP_DISCONNECT);
}
/* The same when Java gives up with abort(), which skips the functions of atexit. */
static void card_off(void); void sdwin_close(void);
static void aborted(int s) { signal(s, SIG_DFL); card_off(); sdwin_close(); back_to_text(); }
int sdwin_open(int w, int h, const char* title) {
    const struct KernelApi* k = win.k = __sdos_kernel(); int rc = 1;
    if (win.open) return 0;
    if (!k->window_surface || !k->window_present || !k->desktop_start || !k->proc_list || !k->yield) return 0;
    static int first = 1; int started = first && k->desktop_start(DESKTOP_STATUS) <= 0; first = 0;
    for (int tries = 0; tries < 10000 && rc > 0; tries++) { rc = k->desktop_start(DESKTOP_CONNECT); if (rc > 0) k->yield(); }
    if (rc) { k->desktop_start(DESKTOP_DISCONNECT); return 0; }
    int vw = 640, vh = 480; gui_load_resolution(k, &vw, &vh);
    struct DeskRect size = {0}; int fits;
    if (k->desktop_control && !k->desktop_control(DESK_SURFACE_SIZE, &size, sizeof(size))) { /* a surface that fits; else the usual one */
        fits = size.w >= 1024 && w * 2 == size.w && h * 2 == size.h;
        int fw = w + 2 * SIDE < 96 ? 96 : w + 2 * SIDE, fh = h + TOP + BOTTOM < 64 ? 64 : h + TOP + BOTTOM;
        if (!fits && fw <= size.w && fh <= size.h) { size.w = fw; size.h = fh; }
        size.x = size.y = 0; k->desktop_control(DESK_SURFACE_SIZE, &size, sizeof(size));
    }
    gui_canvas_init(&win.c, k, vw, vh);
    if (!win.c.managed) { gui_canvas_close(&win.c); k->desktop_start(DESKTOP_DISCONNECT); return 0; }
    sdwin_title(title); make_shades(); win.w = w; win.h = h; win.times = win.c.view_w >= 1024 && w * 2 == win.c.view_w && h * 2 == win.c.view_h ? 2 : 1; w *= win.times; h *= win.times; win.close = win.dragging = win.grabbed = win.painted = 0; win.buttons = 0;
    win.bare = w + 2 * SIDE > win.c.view_w || h + TOP + BOTTOM > win.c.view_h; /* no room for a frame: the whole screen */
    gui_window_init_centered(&win.f, &win.c, 6, 12, 160, 120, win.title, 16, 24);
    win.f.w = win.bare ? win.c.view_w : w + 2 * SIDE; win.f.h = win.bare ? win.c.view_h : h + TOP + BOTTOM;
    win.f.x = (win.c.view_w - win.f.w) / 2; win.f.y = (win.c.view_h - win.f.h) / 2;
    struct DeskSurface32 s; win.exact = win.c.screen_w == win.c.view_w && win.c.screen_h == win.c.view_h && !k->desktop_control(DESK_SURFACE32, &s, sizeof(s)) && s.width == win.c.screen_w && s.height == win.c.screen_h ? s.pixels : 0;
    if (k->keyboard_capture) k->keyboard_capture(1);
    if (started) { atexit(back_to_text); signal(SIGABRT, aborted); }
    win.framed = 0; win.open = 1; return 1;
}
void sdwin_close(void) {
    if (!win.open) return;
    const struct KernelApi* k = win.k; int pointer = 0; win.open = 0;
    if (k->desktop_control) k->desktop_control(DESK_POINTER_LOCK, &pointer, sizeof(pointer));
    if (k->keyboard_capture) k->keyboard_capture(0);
    gui_canvas_close(&win.c); int manager = k->desktop_start(DESKTOP_DISCONNECT);
    if (manager > 0) for (;;) { /* the desktop that was started for this window ends first */
        struct ProcessInfo p; int live = 0;
        for (usize i = 0; k->proc_list(i, &p) > 0; i++) live |= p.pid == manager;
        if (!live) break;
        k->yield();
    }
}
static void origin(int* x, int* y) { *x = win.bare ? (win.c.view_w - win.w * win.times) / 2 : win.f.x + SIDE; *y = win.bare ? (win.c.view_h - win.h * win.times) / 2 : win.f.y + TOP; }
/* A row for the screen: red and blue change places, and each pixel comes once or twice. */
static void to_screen(u32* out, const uint32_t* in, int n, int twice) {
    typedef uint32_t v4 __attribute__((vector_size(16), aligned(4))); const v4 full = {0xff000000u, 0xff000000u, 0xff000000u, 0xff000000u}, low = {255, 255, 255, 255}, mid = {0xff00, 0xff00, 0xff00, 0xff00}; int x = 0;
    for (; x + 4 <= n; x += 4) { v4 p = *(const v4*)(in + x); p = full | (p & low) << 16 | (p & mid) | (p >> 16 & low); if (!twice) { *(v4*)(out + x) = p; continue; }
        *(v4*)(out + 2 * x) = (v4){p[0], p[0], p[1], p[1]}; *(v4*)(out + 2 * x + 4) = (v4){p[2], p[2], p[3], p[3]}; }
    for (; x < n; x++) { u32 p = 0xff000000u | (in[x] & 255) << 16 | (in[x] & 0xff00) | (in[x] >> 16 & 255); if (twice) out[2 * x] = out[2 * x + 1] = p; else out[x] = p; }
}
/* Shows what OpenGL has drawn, or the last picture again. */
static void show(int again) {
    int w, h, x0, y0; const uint32_t* px = again ? sdgl_shown(&w, &h) : sdgl_present(&w, &h); struct GuiCanvas* c = &win.c;
    static int last_x, last_y; origin(&x0, &y0);
    if (win.exact) {
        if (!win.framed || x0 != last_x || y0 != last_y) { /* the frame, only when it changes */
            memset(win.exact, 0, (size_t)c->screen_w * (size_t)c->screen_h * 4);
            gui_clear(c, win.bare ? 0 : 17); if (!win.bare) gui_window_draw_frame(c, &win.f);
            gui_present(c); win.framed = 1; last_x = x0; last_y = y0;
        }
        if (win.times == 2) {                 /* the whole screen */
            win.painted = 1; if (!px || x0 < 0 || y0 < 0 || x0 + 2 * w > c->screen_w || y0 + 2 * h > c->screen_h) return;
            for (int y = 0; y < h; y++) { u32* out = win.exact + (size_t)(y0 + 2 * y) * (size_t)c->screen_w + x0; to_screen(out, px + (size_t)(h - 1 - y) * (size_t)w, w, 1); memcpy(out + c->screen_w, out, (size_t)w * 8); }
            struct DeskRect all = {x0, y0, 2 * w, 2 * h}; win.k->desktop_control(DESK_PRESENT32, &all, sizeof(all)); return;
        }
        int from = x0 < 0 ? -x0 : 0, to = x0 + w > c->screen_w ? c->screen_w - x0 : w, top = y0 < 0 ? -y0 : 0, end = y0 + h > c->screen_h ? c->screen_h - y0 : h;
        win.painted = 1; if (!px || from >= to || top >= end) return;
        for (int y = top; y < end; y++) {
            const uint32_t* in = px + (size_t)(h - 1 - y) * (size_t)w + from; u32* out = win.exact + (size_t)(y0 + y) * (size_t)c->screen_w + x0 + from; int n = to - from;
            to_screen(out, in, n, 0);
        }
        struct DeskRect part = {x0 + from, y0 + top, to - from, end - top}; win.k->desktop_control(DESK_PRESENT32, &part, sizeof(part)); return;
    }
    gui_clear(c, win.bare ? 0 : 17); if (!win.bare) gui_window_draw_frame(c, &win.f);
    const int t = win.times; for (int y = 0; px && y < h * t; y++) {
        int sy = y0 + y; if (sy < 0 || sy >= c->screen_h) continue;
        const uint32_t* in = px + (size_t)(h - 1 - y / t) * (size_t)w; u8* out = c->fb + (size_t)sy * (size_t)c->screen_w;
        int from = x0 < 0 ? -x0 : 0, to = w * t; if (x0 + to > c->screen_w) to = c->screen_w - x0;
        const u8 (*row)[256] = (const u8(*)[256])&shade[(y & 3) * 4];
        for (int x = from; x < to; x++) { uint32_t p = in[x / t]; const u8* s = row[x & 3]; out[x0 + x] = (u8)(16 + s[p & 255] * 36 + s[p >> 8 & 255] * 6 + s[p >> 16 & 255]); }
    }
    gui_present(c); win.painted = 1;
}
void sdgl_wait(void) { __sdos_kernel()->yield(); }
void sdgl_card_lost(void) { __sdos_kernel()->print("OpenGL: the Radeon has failed or is full, drawing in software\n"); }
#ifdef SDGL_TIMES
extern uint64_t sdgl_time[8], sdgl_count[4]; extern unsigned sdgl_wide; int sdgl_stage(int); extern struct SdglSlow { unsigned id, vs, fs, n, w, h, blend, corners; uint64_t t; } sdgl_slows[16];
void sdgl_tally(char*, size_t, int);
static void times(void) {
    static int n; static struct timespec then; if (++n < 40) return;
    static const char* const name[7] = {"rest", "draw", "sort", "wait", "read", "texture", "show"}; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); char b[256]; int o = 0; uint64_t all = 0;
    double ms = ((double)(t.tv_sec - then.tv_sec) * 1e3 + (double)(t.tv_nsec - then.tv_nsec) / 1e6) / n; for (int i = 0; i < 7; i++) all += sdgl_time[i];
    o = snprintf(b, sizeof(b), "GLT %.1f ms:", ms); for (int i = 0; i < 7; i++) { o += snprintf(b + o, sizeof(b) - (size_t)o, " %s %.1f", name[i], all ? ms * (double)sdgl_time[i] / (double)all : 0); sdgl_time[i] = 0; }
    snprintf(b + o, sizeof(b) - (size_t)o, " | vertices %d triangles %d tiles %d runs %.1f slow %.1f\n", (int)(sdgl_count[0] / (unsigned)n), (int)(sdgl_count[1] / (unsigned)n), (int)(sdgl_count[2] / (unsigned)n), (double)sdgl_count[3] / n, (double)sdgl_wide / n); sdgl_wide = 0;
    for (int i = 0; i < 4; i++) sdgl_count[i] = 0; if (then.tv_sec) __sdos_kernel()->print(b);
    for (int i = 0; i < 16; i++) { struct SdglSlow* e = &sdgl_slows[i]; if (e->n && then.tv_sec) { snprintf(b, sizeof(b), "GLT   slow: program %u (%u + %u letters) %.1f times, %.2f ms, %u corners in %ux%u, blend %x\n", e->id, e->vs, e->fs, (double)e->n / n, all ? ms * (double)e->t / (double)all : 0, e->corners, e->w, e->h, e->blend); __sdos_kernel()->print(b); } memset(e, 0, sizeof(*e)); }
    static char m[4000]; sdgl_tally(m, sizeof(m), n); if (then.tv_sec) __sdos_kernel()->print(m); then = t; n = 0;
}
void sdwin_swap(void) { if (win.open) { int was = sdgl_stage(6); show(0); times(); sdgl_stage(was); } }
#else
void sdwin_swap(void) { if (win.open) show(0); }
#endif
/* Triangles are filled by a graphics card that SDOS can use, else by the processor. */
int sdwin_software; /* set before the first surface: leave the card alone */
static int with_card; static void card_off(void) { if (with_card) sdgl_device(0); with_card = 0; }
static void find_card(void) {
    static struct RadeonGl card; static struct RadeonHwReport report; static int tried; const struct KernelApi* k = __sdos_kernel(); if (tried || sdwin_software) return; tried = 1;
    int lib = k->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB"); if (lib <= 0) return;
    int (*open)(const struct KernelApi*, struct RadeonGl*, struct RadeonHwReport*, unsigned) = k->lib_get_export(lib, "radeon_gl_open");
    card.raster = k->lib_get_export(lib, "radeon_gl_raster"); card.copy = k->lib_get_export(lib, "radeon_gl_copy"); card.close = k->lib_get_export(lib, "radeon_gl_close");
    card.begin = k->lib_get_export(lib, "radeon_gl_begin"); card.done = k->lib_get_export(lib, "radeon_gl_done"); card.map = k->lib_get_export(lib, "radeon_gl_map"); card.send = k->lib_get_export(lib, "radeon_gl_send");
    if (open && card.raster && card.copy && card.close && !open(k, &card, &report, sizeof(report))) {
        if (!sdgl_device(&card)) { with_card = 1; atexit(card_off); k->print("OpenGL: drawing with the AMD Radeon\n"); return; }
        card.close(card.state);
    }
    if (report.pci.found) { k->print("OpenGL: drawing in software ("); k->print(report.stage); k->print(")\n"); }
    k->lib_close(lib);
}
int sdwin_surface(int w, int h) { find_card(); return sdgl_resize(w, h) == 0; }
int sdwin_close_requested(void) { int r = win.close; win.close = 0; return r; }
void sdwin_place(int* x, int* y) { *x = *y = 0; if (win.open) origin(x, y); }
/* Before the desktop's first start the screen has the small mode of the text terminal. The
   size it will get: the saved one, else that of the panel (display_settings_bootstrap). */
static void coming_size(const struct KernelApi* k, const struct MonitorLayout* now, int* w, int* h) {
    struct DisplaySettingsFile f; usize n = 0; struct MonitorPrimaryInfo p;
    if (k->monitor_control(MONITOR_PRIMARY_INFO, &p, sizeof(p)) || p.flags & PRIMARY_CAP_NATIVE) return;
    if (!k->fs_read_file(DISPLAY_SETTINGS_PATH, &f, sizeof(f), &n) && n == sizeof(f) && f.magic == 0x53444953U && f.version == 1 && f.layout.count <= MONITOR_MAX) {
        for (u32 i = 0; i < f.layout.count; i++) if (f.layout.outputs[i].key == now->outputs[0].key && f.layout.outputs[i].width >= 320 && f.layout.outputs[i].height >= 200) { *w = f.layout.outputs[i].width; *h = f.layout.outputs[i].height; }
    } else if ((p.flags & (PRIMARY_CAP_INTEL_PANEL | PRIMARY_CAP_MODESET)) == (PRIMARY_CAP_INTEL_PANEL | PRIMARY_CAP_MODESET) && p.native_width && p.native_height) { *w = (int)p.native_width; *h = (int)p.native_height; }
}
void sdwin_screen(int* out_w, int* out_h) {
    const struct KernelApi* k = __sdos_kernel(); int w = 640, h = 480;
    struct DeskRect size = {0}; struct MonitorLayout screens;
    if (k->desktop_control && !k->desktop_control(DESK_SURFACE_SIZE, &size, sizeof(size))) { w = size.w; h = size.h; }
    else if (win.open) { w = win.c.view_w; h = win.c.view_h; }
    else if (k->monitor_control && !k->monitor_control(MONITOR_LAYOUT_GET, &screens, sizeof(screens)) && screens.count) {
        w = screens.outputs[0].width; h = screens.outputs[0].height; coming_size(k, &screens, &w, &h);
    } else gui_load_resolution(k, &w, &h);
    *out_w = w; *out_h = h;
}
void sdwin_full(int* w, int* h) { sdwin_screen(w, h); if (*w >= 1024 && !(*w & 1) && !(*h & 1)) { *w /= 2; *h /= 2; } }
void sdwin_mouse(int v[6]) {
    static int last_x, last_y; struct GuiMouseInput m; memset(v, 0, 6 * sizeof(int)); if (!win.open) return;
    struct DeskPointer p = {0};
    if (win.grabbed && win.k->desktop_control && !win.k->desktop_control(DESK_POINTER_READ, &p, sizeof(p))) {
        v[0] = win.w / 2; v[1] = win.h / 2; v[2] = p.dx; v[3] = -p.dy; v[4] = p.buttons; v[5] = 1; win.buttons = p.buttons;
    } else if (!gui_mouse_sample(&win.c, win.k, win.buttons, &m)) {
        int x0, y0, title = !win.bare && m.left_pressed;
        if (title && gui_window_hit_close_frame(m.view_x, m.view_y, &win.f)) win.close = 1;
        else if (title && gui_window_hit_title_frame(m.view_x, m.view_y, &win.f)) { win.dragging = 1; win.dx = m.view_x - win.f.x; win.dy = m.view_y - win.f.y; }
        if (!(m.buttons & 1)) win.dragging = 0;
        if (win.dragging) { win.f.x = m.view_x - win.dx; win.f.y = m.view_y - win.dy; gui_window_clamp_frame(&win.c, &win.f); if (win.painted) show(1); }
        win.buttons = m.buttons; origin(&x0, &y0);
        int x = m.screen_x - x0, y = m.screen_y - y0; if (win.times == 2) { x >>= 1; y >>= 1; } y = win.h - 1 - y; v[5] = x >= 0 && y >= 0 && x < win.w && y < win.h;
        v[0] = x < 0 ? 0 : x >= win.w ? win.w - 1 : x; v[1] = y < 0 ? 0 : y >= win.h ? win.h - 1 : y;
        v[2] = v[0] - last_x; v[3] = v[1] - last_y; last_x = v[0]; last_y = v[1]; v[4] = v[5] && !win.dragging ? m.buttons : 0;
    }
}
void sdwin_grab(int on) {
    on = on != 0; win.grabbed = on;
    if (win.open && win.k->desktop_control && win.k->desktop_control(DESK_POINTER_LOCK, &on, sizeof(on))) win.grabbed = 0;
}
int sdwin_key(int v[4]) {
    struct KeyboardEvent e; if (!win.open || !win.k->keyboard_read_event || win.k->keyboard_read_event(&e) <= 0) return 0;
    v[0] = (int)e.type; v[1] = (int)e.scancode; v[2] = (int)e.text; v[3] = (int)e.repeat; return 1;
}

#ifndef SDWIN_ONLY
/* ---- the native functions of SdosDisplay ------------------------------------------- */
#define J(type, name) JNIEXPORT type JNICALL Java_org_lwjgl_opengl_SdosDisplay_##name
#define UNUSED (void)env; (void)c
static const char* chars(JNIEnv* env, jstring s) { return s ? (*env)->GetStringUTFChars(env, s, 0) : 0; }
static void chars_done(JNIEnv* env, jstring s, const char* p) { if (p) (*env)->ReleaseStringUTFChars(env, s, p); }
J(jboolean, nOpen)(JNIEnv* env, jclass c, jint w, jint h, jstring title) { UNUSED; const char* t = chars(env, title); int ok = sdwin_open(w, h, t); chars_done(env, title, t); return (jboolean)ok; }
J(void, nClose)(JNIEnv* env, jclass c) { UNUSED; sdwin_close(); }
J(void, nSwap)(JNIEnv* env, jclass c) { UNUSED; sdwin_swap(); }
J(jboolean, nSurface)(JNIEnv* env, jclass c, jint w, jint h) { UNUSED; return (jboolean)sdwin_surface(w, h); }
J(void, nTitle)(JNIEnv* env, jclass c, jstring title) { UNUSED; const char* t = chars(env, title); sdwin_title(t); chars_done(env, title, t); }
J(jboolean, nCloseRequested)(JNIEnv* env, jclass c) { UNUSED; return (jboolean)sdwin_close_requested(); }
J(void, nScreen)(JNIEnv* env, jclass c, jintArray out) { UNUSED; int v[4]; sdwin_full(&v[0], &v[1]); sdwin_screen(&v[2], &v[3]); (*env)->SetIntArrayRegion(env, out, 0, 4, (jint*)v); }
J(void, nMouse)(JNIEnv* env, jclass c, jintArray out) { UNUSED; int v[6]; sdwin_mouse(v); (*env)->SetIntArrayRegion(env, out, 0, 6, (jint*)v); }
J(void, nGrab)(JNIEnv* env, jclass c, jboolean grab) { UNUSED; sdwin_grab(grab); }
J(jboolean, nKey)(JNIEnv* env, jclass c, jintArray out) { UNUSED; int v[4]; if (!sdwin_key(v)) return 0; (*env)->SetIntArrayRegion(env, out, 0, 4, (jint*)v); return 1; }
#endif
