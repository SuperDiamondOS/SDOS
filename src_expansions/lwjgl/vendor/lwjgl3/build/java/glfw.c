/* GLFW 3 for SDOS, for LWJGL 3: one window and one monitor, on the window of LWJGL 2
   (sdwin.h). Functions of GLFW that are not here are made by build.sh and return 0. */
#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "sdgl.h"
#include "sdwin.h"

void* dlsym(void*, const char*);

enum { KEYS = 349, NOT_INITIALIZED = 0x10001, INVALID_ENUM = 0x10003, VERSION_UNAVAILABLE = 0x10007, PLATFORM_ERROR = 0x10008,
    CURSOR = 0x33001, STICKY_KEYS, STICKY_BUTTONS, LOCK_MODS, RAW_MOTION, CURSOR_NORMAL = 0x34001, CURSOR_DISABLED = 0x34003,
    FOCUSED = 0x20001, VISIBLE = 0x20004, DECORATED = 0x20005, HOVERED = 0x2000B, VERSION_MAJOR = 0x22002, VERSION_MINOR, CLIENT_API = 0x22001 };
struct mode { int width, height, red, green, blue, rate; };
struct window; typedef void (*call)(struct window*); typedef void (*call_i)(struct window*, int); typedef void (*call_ii)(struct window*, int, int);
struct window {
    int open, w, h, full, want_w, want_h, should_close, focus_told, cursor, sticky, inside; double x, y; void* user;
    unsigned char key[KEYS], button[8];
    void (*on_key)(struct window*, int, int, int, int); void (*on_char)(struct window*, unsigned); void (*on_char_mods)(struct window*, unsigned, int);
    void (*on_button)(struct window*, int, int, int); void (*on_pos)(struct window*, double, double); call_i on_enter, on_focus, on_iconify, on_maximize; void (*on_scroll)(struct window*, double, double);
    call on_close, on_refresh; call_ii on_size, on_framebuffer, on_place; void* on_scale; void* on_drop;
};
static struct window the; static struct window* current; static int ready, mods, buttons, got, major = 1, minor; static char monitor, *monitors[1] = {&monitor}; static void* monitor_user; static char* clipboard;
static void (*on_error)(int, const char*); static int error; static const char* error_text; static uint64_t start;

static void fail(int code, const char* text) { error = code; error_text = text; if (on_error) on_error(code, text); }
static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }

int glfwInit(void) { if (!ready) { ready = 1; start = now(); } return 1; }
void glfwDestroyWindow(struct window* w) { if (w && w->open) { sdwin_grab(0); sdwin_close(); memset(w, 0, sizeof(*w)); buttons = mods = 0; } if (current == w) current = 0; }
void glfwTerminate(void) { glfwDestroyWindow(&the); free(clipboard); clipboard = 0; ready = 0; }
void glfwGetVersion(int* a, int* b, int* c) { if (a) *a = 3; if (b) *b = 4; if (c) *c = 0; }
const char* glfwGetVersionString(void) { return "3.4.0 SDOS"; }
int glfwGetError(const char** text) { int e = error; if (text) *text = e ? error_text : 0; error = 0; return e; }
void* glfwSetErrorCallback(void* f) { void* old = (void*)on_error; on_error = (void (*)(int, const char*))f; return old; }
int glfwGetPlatform(void) { return 0x60005; /* NULL: no window system that programs know */ }
int glfwPlatformSupported(int p) { return p == 0x60005; }

/* ---- monitor ------------------------------------------------------------------------ */
void** glfwGetMonitors(int* n) { *n = 1; return (void**)monitors; }
void* glfwGetPrimaryMonitor(void) { return &monitor; }
void glfwGetMonitorPos(void* m, int* x, int* y) { (void)m; if (x) *x = 0; if (y) *y = 0; }
static void screen(int* w, int* h) { static int sw, sh; if (!the.full || !sw) sdwin_full(&sw, &sh); *w = sw; *h = sh; }
void glfwGetMonitorWorkarea(void* m, int* x, int* y, int* w, int* h) { int a, b; glfwGetMonitorPos(m, x, y); screen(&a, &b); if (w) *w = a; if (h) *h = b; }
void glfwGetMonitorPhysicalSize(void* m, int* w, int* h) { int a, b; (void)m; screen(&a, &b); if (w) *w = a * 254 / 960; if (h) *h = b * 254 / 960; }
void glfwGetMonitorContentScale(void* m, float* x, float* y) { (void)m; if (x) *x = 1; if (y) *y = 1; }
const char* glfwGetMonitorName(void* m) { (void)m; return "SDOS screen"; }
void glfwSetMonitorUserPointer(void* m, void* p) { (void)m; monitor_user = p; }
void* glfwGetMonitorUserPointer(void* m) { (void)m; return monitor_user; }
const struct mode* glfwGetVideoMode(void* m) { static struct mode v; (void)m; v = (struct mode){0, 0, 8, 8, 8, 60}; screen(&v.width, &v.height); return &v; }
/* From small to big, as in GLFW; the last one is the real size of the screen. The usual one of a large
   screen (glfwGetVideoMode) is half of it, see sdwin_full(). */
const struct mode* glfwGetVideoModes(void* m, int* n) {
    static const int sizes[][2] = {{320, 240}, {427, 240}, {640, 360}, {640, 480}, {854, 480}, {800, 600}, {1024, 768}, {1280, 720}}; static struct mode v[10]; struct mode u = *glfwGetVideoMode(m), real = u, *s = &real; int c = 0, own = 0; sdwin_screen(&real.width, &real.height); if (u.width == real.width && u.height == real.height) own = 1;
    for (int i = 0; i < 8; i++) { if (!own && (sizes[i][0] > u.width || (sizes[i][0] == u.width && sizes[i][1] >= u.height))) { own = 1; v[c++] = u; } if (sizes[i][0] == u.width && sizes[i][1] == u.height) continue; if (sizes[i][0] <= s->width && sizes[i][1] <= s->height && !(sizes[i][0] == s->width && sizes[i][1] == s->height)) v[c++] = (struct mode){sizes[i][0], sizes[i][1], 8, 8, 8, 60}; }
    if (!own) v[c++] = u;
    v[c++] = *s; *n = c; return v;
}

/* ---- window ------------------------------------------------------------------------- */
void glfwDefaultWindowHints(void) { major = 1; minor = 0; }
void glfwWindowHint(int hint, int value) { if (hint == VERSION_MAJOR) major = value; if (hint == VERSION_MINOR) minor = value; }
static int show(struct window* w, int width, int height, const char* title) {
    static char name[64] = "Java"; if (title) snprintf(name, sizeof(name), "%s", title);
    int sw, sh; sdwin_screen(&sw, &sh); if (width > sw) width = sw; if (height > sh) height = sh; if (width < 1) width = 1; if (height < 1) height = 1;
    if (w->open) { if (w->cursor == CURSOR_DISABLED) sdwin_grab(0); sdwin_close(); w->open = 0; }
    if (!sdwin_open(width, height, name)) { fail(PLATFORM_ERROR, "The SDOS desktop gave no window"); return 0; }
    if (!sdwin_surface(width, height)) { sdwin_close(); fail(PLATFORM_ERROR, "Not enough memory for a picture of this size"); return 0; }
    w->open = 1; w->w = width; w->h = height; if (w->cursor == CURSOR_DISABLED) sdwin_grab(1);
    return 1;
}
struct window* glfwCreateWindow(int width, int height, const char* title, void* full, struct window* share) {
    (void)share; if (the.open) { fail(PLATFORM_ERROR, "SDOS gives a program one window"); return 0; }
    if (major > 3 || (major == 3 && minor > 3)) { fail(VERSION_UNAVAILABLE, "SDOS has OpenGL 3.3, this program asks for a newer one"); return 0; }
    if (major == 3) sdgl_version(3, minor > 2 ? 3 : 2); else sdgl_version(2, 1);
    memset(&the, 0, sizeof(the)); the.cursor = CURSOR_NORMAL; the.full = full != 0; the.want_w = width; the.want_h = height; return show(&the, width, height, title) ? &the : 0;
}
static void resize(struct window* w, int width, int height) {
    if (!w->open || (width == w->w && height == w->h)) return;
    int old_w = w->w, old_h = w->h; if (!show(w, width, height, 0) && !show(w, old_w, old_h, 0)) { w->should_close = 1; return; }
    if (w->on_size) w->on_size(w, w->w, w->h);
    if (w->on_framebuffer) w->on_framebuffer(w, w->w, w->h);
}
void glfwSetWindowSize(struct window* w, int width, int height) { w->want_w = width; w->want_h = height; resize(w, width, height); }
void* glfwGetWindowMonitor(struct window* w) { return w->full ? &monitor : 0; }
void glfwSetWindowMonitor(struct window* w, void* m, int x, int y, int width, int height, int rate) { (void)x; (void)y; (void)rate; screen(&(int){0}, &(int){0}); w->full = m != 0; w->want_w = width; w->want_h = height; resize(w, width, height); }
int glfwWindowShouldClose(struct window* w) { return w->should_close; }
void glfwSetWindowShouldClose(struct window* w, int v) { w->should_close = v; }
void glfwSetWindowTitle(struct window* w, const char* t) { (void)w; sdwin_title(t); }
void glfwGetWindowPos(struct window* w, int* x, int* y) { int a, b; (void)w; sdwin_place(&a, &b); if (x) *x = a; if (y) *y = b; }
void glfwGetWindowSize(struct window* w, int* a, int* b) { if (a) *a = w->w; if (b) *b = w->h; }
void glfwGetFramebufferSize(struct window* w, int* a, int* b) { glfwGetWindowSize(w, a, b); }
void glfwGetWindowContentScale(struct window* w, float* x, float* y) { (void)w; glfwGetMonitorContentScale(0, x, y); }
float glfwGetWindowOpacity(struct window* w) { (void)w; return 1; }
int glfwGetWindowAttrib(struct window* w, int what) { return what == FOCUSED || what == VISIBLE || what == DECORATED ? w->open : what == HOVERED ? w->inside : what == CLIENT_API ? 0x30001 : what == VERSION_MAJOR ? (major == 3 ? 3 : 2) : what == VERSION_MINOR ? (major == 3 ? minor > 2 ? 3 : 2 : 1) : 0; }
void glfwSetWindowUserPointer(struct window* w, void* p) { w->user = p; }
void* glfwGetWindowUserPointer(struct window* w) { return w->user; }

#define SETTER(name, field) void* name(struct window* w, void* f) { void* old; memcpy(&old, &w->field, sizeof(old)); memcpy(&w->field, &f, sizeof(f)); return old; }
SETTER(glfwSetWindowPosCallback, on_place) SETTER(glfwSetWindowSizeCallback, on_size) SETTER(glfwSetWindowCloseCallback, on_close) SETTER(glfwSetWindowRefreshCallback, on_refresh)
SETTER(glfwSetWindowFocusCallback, on_focus) SETTER(glfwSetWindowIconifyCallback, on_iconify) SETTER(glfwSetWindowMaximizeCallback, on_maximize) SETTER(glfwSetFramebufferSizeCallback, on_framebuffer)
SETTER(glfwSetWindowContentScaleCallback, on_scale) SETTER(glfwSetKeyCallback, on_key) SETTER(glfwSetCharCallback, on_char) SETTER(glfwSetCharModsCallback, on_char_mods) SETTER(glfwSetMouseButtonCallback, on_button)
SETTER(glfwSetCursorPosCallback, on_pos) SETTER(glfwSetCursorEnterCallback, on_enter) SETTER(glfwSetScrollCallback, on_scroll) SETTER(glfwSetDropCallback, on_drop)

/* ---- keyboard and mouse --------------------------------------------------------------- */
/* USB key number to the number and the name of GLFW. */
static const struct { short key; const char* name; } usb[232] = {
#define K(n, k) [n] = {k, 0}
#define T(n, k, t) [n] = {k, t}
    T(4,65,"a"), T(5,66,"b"), T(6,67,"c"), T(7,68,"d"), T(8,69,"e"), T(9,70,"f"), T(10,71,"g"), T(11,72,"h"), T(12,73,"i"), T(13,74,"j"), T(14,75,"k"), T(15,76,"l"), T(16,77,"m"),
    T(17,78,"n"), T(18,79,"o"), T(19,80,"p"), T(20,81,"q"), T(21,82,"r"), T(22,83,"s"), T(23,84,"t"), T(24,85,"u"), T(25,86,"v"), T(26,87,"w"), T(27,88,"x"), T(28,89,"y"), T(29,90,"z"),
    T(30,49,"1"), T(31,50,"2"), T(32,51,"3"), T(33,52,"4"), T(34,53,"5"), T(35,54,"6"), T(36,55,"7"), T(37,56,"8"), T(38,57,"9"), T(39,48,"0"),
    K(40,257), K(41,256), K(42,259), K(43,258), K(44,32), T(45,45,"-"), T(46,61,"="), T(47,91,"["), T(48,93,"]"), T(49,92,"\\"), T(50,92,"\\"), T(51,59,";"), T(52,39,"'"), T(53,96,"`"), T(54,44,","), T(55,46,"."), T(56,47,"/"),
    K(57,280), K(58,290), K(59,291), K(60,292), K(61,293), K(62,294), K(63,295), K(64,296), K(65,297), K(66,298), K(67,299), K(68,300), K(69,301), K(70,283), K(71,281), K(72,284),
    K(73,260), K(74,268), K(75,266), K(76,261), K(77,269), K(78,267), K(79,262), K(80,263), K(81,264), K(82,265), K(83,282), T(84,331,"/"), T(85,332,"*"), T(86,333,"-"), T(87,334,"+"), K(88,335),
    T(89,321,"1"), T(90,322,"2"), T(91,323,"3"), T(92,324,"4"), T(93,325,"5"), T(94,326,"6"), T(95,327,"7"), T(96,328,"8"), T(97,329,"9"), T(98,320,"0"), T(99,330,"."), T(100,162,"\\"), K(101,348),
    K(224,341), K(225,340), K(226,342), K(227,343), K(228,345), K(229,344), K(230,346), K(231,347)
};
int glfwGetKeyScancode(int key) { for (int i = 0; i < 232; i++) if (usb[i].key == key && key > 0) return i; return -1; }
const char* glfwGetKeyName(int key, int code) { if (key != -1) code = glfwGetKeyScancode(key); return code >= 0 && code < 232 ? usb[code].name : 0; }
int glfwGetKey(struct window* w, int key) { if (key < 0 || key >= KEYS) { fail(INVALID_ENUM, "No such key"); return 0; } int v = w->key[key]; if (v == 2) { w->key[key] = 0; v = 1; } return v; }
int glfwGetMouseButton(struct window* w, int b) { return b >= 0 && b < 8 ? w->button[b] : 0; }
void glfwGetCursorPos(struct window* w, double* x, double* y) { if (x) *x = w->x; if (y) *y = w->y; }
void glfwSetCursorPos(struct window* w, double x, double y) { if (w->cursor == CURSOR_DISABLED) { w->x = x; w->y = y; } /* else the pointer belongs to the desktop */ }
int glfwGetInputMode(struct window* w, int what) { return what == CURSOR ? w->cursor : what == STICKY_KEYS ? w->sticky : 0; }
void glfwSetInputMode(struct window* w, int what, int v) {
    if (what == STICKY_KEYS) w->sticky = v;
    if (what != CURSOR || v == w->cursor) return;
    if ((v == CURSOR_DISABLED) != (w->cursor == CURSOR_DISABLED)) { int m[6]; sdwin_mouse(m); sdwin_grab(v == CURSOR_DISABLED); }
    w->cursor = v;
}
void glfwPollEvents(void) {
    struct window* w = &the; int e[4], m[6]; if (!w->open) return;
    if (!w->focus_told) { w->focus_told = 1; if (w->on_focus) w->on_focus(w, 1); }
    while (w->open && sdwin_key(e)) {
        int code = e[1], key = code >= 0 && code < 232 && usb[code].key ? usb[code].key : -1, down = e[0] == 1; got = 1;
        int bit = code == 225 || code == 229 ? 1 : code == 224 || code == 228 ? 2 : code == 226 || code == 230 ? 4 : code == 227 || code == 231 ? 8 : 0; if (down) mods |= bit; else mods &= ~bit;
        if (key > 0) {
            int was = w->key[key] == 1; w->key[key] = (unsigned char)(down ? 1 : w->sticky && was ? 2 : 0);
            if (w->on_key) w->on_key(w, key, code, down ? was ? 2 : 1 : 0, mods);
        }
        if (down && e[2] >= 32 && e[2] != 127) { if (w->on_char) w->on_char(w, (unsigned)e[2]); if (w->on_char_mods) w->on_char_mods(w, (unsigned)e[2], mods); }
    }
    if (!w->open) return;
    sdwin_mouse(m); double x = w->x, y = w->y;
    if (w->cursor == CURSOR_DISABLED) { x += m[2]; y -= m[3]; } else if (m[5]) { x = m[0]; y = w->h - 1 - m[1]; }
    if (w->cursor != CURSOR_DISABLED && m[5] != w->inside) { w->inside = m[5]; if (w->on_enter) w->on_enter(w, m[5]); }
    if (x != w->x || y != w->y) { w->x = x; w->y = y; got = 1; if (w->on_pos) w->on_pos(w, x, y); }
    for (int b = 0; b < 3; b++) if ((m[4] ^ buttons) >> b & 1) { int down = m[4] >> b & 1; got = 1; buttons ^= 1 << b; w->button[b] = (unsigned char)down; if (w->on_button) w->on_button(w, b, down, mods); }
    if (sdwin_close_requested()) { w->should_close = got = 1; if (w->on_close) w->on_close(w); }
}
void glfwWaitEventsTimeout(double seconds) { uint64_t end = now() + (uint64_t)(seconds > 0 ? seconds * 1e9 : 0); got = 0; for (;;) { glfwPollEvents(); uint64_t t = now(); if (got || t >= end) return; usleep(end - t > 2000000 ? 2000 : (unsigned)((end - t) / 1000)); } }
void glfwWaitEvents(void) { glfwWaitEventsTimeout(3600); }
void glfwPostEmptyEvent(void) { got = 1; }
void glfwSetClipboardString(struct window* w, const char* s) { (void)w; char* n = strdup(s); if (n) { free(clipboard); clipboard = n; } }
const char* glfwGetClipboardString(struct window* w) { (void)w; return clipboard; }

/* ---- time and OpenGL ------------------------------------------------------------------- */
double glfwGetTime(void) { return (double)(now() - start) / 1e9; }
void glfwSetTime(double t) { start = now() - (uint64_t)(t * 1e9); }
uint64_t glfwGetTimerValue(void) { return now(); }
uint64_t glfwGetTimerFrequency(void) { return 1000000000u; }
void glfwMakeContextCurrent(struct window* w) { current = w; }
struct window* glfwGetCurrentContext(void) { return current; }
void glfwSwapBuffers(struct window* w) { if (w && w->open) sdwin_swap(); }
void* glfwGetProcAddress(const char* n) { return strncmp(n, "gl", 2) ? 0 : dlsym(0, n); }
int glfwExtensionSupported(const char* n) {
    const char* (*get)(unsigned) = (const char* (*)(unsigned))dlsym(0, "glGetString"); const char* all = get(0x1F03); size_t l = strlen(n);
    for (const char* p = all; l && p && (p = strstr(p, n)); p += l) if ((p == all || p[-1] == ' ') && (!p[l] || p[l] == ' ')) return 1;
    return 0;
}

/* ---- what the other parts of LWJGL 3 look for -------------------------------------------- */
void* alGetProcAddress(const char* n) { return strncmp(n, "al", 2) ? 0 : dlsym(0, n); }
void* alcGetProcAddress(void* d, const char* n) { (void)d; return alGetProcAddress(n); }

/* Memory for the callbacks of libffi. Its own allocator wants files of Linux. */
void* ffi_closure_alloc(size_t n, void** code) {
    static char* free_list; enum { SIZE = 128, PAGE = 65536 }; static volatile int busy; if (n > SIZE) return 0;
    while (__sync_lock_test_and_set(&busy, 1)) usleep(0);
    if (!free_list) { char* p = mmap(0, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (p != MAP_FAILED) for (int i = 0; i < PAGE; i += SIZE) { *(char**)(p + i) = free_list; free_list = p + i; } }
    char* r = free_list; if (r) free_list = *(char**)r;
    __sync_lock_release(&busy); if (code) *code = r;
    return r;
}
void ffi_closure_free(void* p) { (void)p; /* callbacks live as long as the game; a freed one could still be running */ }
void* ffi_data_to_code_pointer(void* p) { return p; }
int ffi_tramp_is_supported(void) { return 0; }
int ffi_tramp_is_present(void* p) { (void)p; return 0; }
void ffi_tramp_set_parms(void* a, void* b, void* c) { (void)a; (void)b; (void)c; }
void* ffi_tramp_alloc(int f) { (void)f; return 0; }
void ffi_tramp_free(void* p) { (void)p; }
void* ffi_tramp_get_addr(void* p) { return p; }

/* A library that is linked in is known by a function of this kind. From the first one on the
   native functions of LWJGL 3 are the right ones for the class names both versions have. */
extern const char* sdos_name_prefix; jint lwjgl3_load(JavaVM*, void*);
JNIEXPORT jint JNICALL JNI_OnLoad_lwjgl(JavaVM* vm, void* r) { sdos_name_prefix = "L3_"; lwjgl3_load(vm, r); return JNI_VERSION_1_8; }
#define PART(name) JNIEXPORT jint JNICALL JNI_OnLoad_##name(JavaVM* vm, void* r) { (void)vm; (void)r; return JNI_VERSION_1_8; }
PART(lwjgl_opengl) PART(lwjgl_stb) PART(lwjgl_tinyfd)

/* Message boxes come as text. */
JNIEXPORT jint JNICALL Java_org_lwjgl_util_tinyfd_TinyFileDialogs_ntinyfd_1messageBox(JNIEnv* env, jclass c, jlong title, jlong text, jlong kind, jlong icon, jint button) {
    (void)env; (void)c; (void)kind; (void)icon; fprintf(stderr, "%s: %s\n", title ? (const char*)(intptr_t)title : "", text ? (const char*)(intptr_t)text : ""); return button;
}
