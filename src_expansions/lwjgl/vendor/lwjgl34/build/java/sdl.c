/* SDL 3 for SDOS, for LWJGL 3.4: one display and one window that is seen, on the window of LWJGL 2
   (sdwin.h). Hidden windows are only notes: Minecraft makes some to try OpenGL out. All contexts are
   the same one. Functions of SDL that are not here are made by build.sh and return 0.
   With the headers of SDL included first (sdlcheck.c in the tests), the compiler compares all of
   this with them. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "sdgl.h"
#include "sdvk.h"
#include "sdwin.h"
void* dlsym(void*, const char*);

#ifndef SDL_h_
typedef uint32_t SDL_WindowID, SDL_DisplayID, SDL_PropertiesID, SDL_Keycode, SDL_InitFlags, SDL_MouseButtonFlags, SDL_MessageBoxFlags; typedef uint16_t SDL_Keymod; typedef uint64_t SDL_WindowFlags;
typedef int SDL_Scancode, SDL_PixelFormat, SDL_GLAttr, SDL_SystemCursor, SDL_LogPriority; typedef void (*SDL_FunctionPointer)(void); typedef struct SDL_Window SDL_Window; typedef struct SDL_GLContextState* SDL_GLContext; typedef struct SDL_Cursor SDL_Cursor;
typedef struct { SDL_DisplayID displayID; SDL_PixelFormat format; int w, h; float pixel_density, refresh_rate; int refresh_rate_numerator, refresh_rate_denominator; void* internal; } SDL_DisplayMode;
typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct SDL_Surface { uint32_t flags; SDL_PixelFormat format; int w, h, pitch; void* pixels; int refcount; void* reserved; } SDL_Surface;
typedef struct { SDL_PixelFormat format; uint8_t bits_per_pixel, bytes_per_pixel, padding[2]; uint32_t Rmask, Gmask, Bmask, Amask; uint8_t Rbits, Gbits, Bbits, Abits, Rshift, Gshift, Bshift, Ashift; } SDL_PixelFormatDetails;
#define HEAD uint32_t type, reserved; uint64_t timestamp
typedef union { uint32_t type; struct { HEAD; } common; struct { HEAD; SDL_WindowID windowID; int32_t data1, data2; } window;
    struct { HEAD; SDL_WindowID windowID; uint32_t which; SDL_Scancode scancode; SDL_Keycode key; SDL_Keymod mod; uint16_t raw; bool down, repeat; } key;
    struct { HEAD; SDL_WindowID windowID; const char* text; } text;
    struct { HEAD; SDL_WindowID windowID; uint32_t which; SDL_MouseButtonFlags state; float x, y, xrel, yrel; } motion;
    struct { HEAD; SDL_WindowID windowID; uint32_t which; uint8_t button; bool down; uint8_t clicks, padding; float x, y; } button; uint8_t padding[128]; } SDL_Event;
typedef struct { uint32_t flags; int buttonID; const char* text; } SDL_MessageBoxButtonData;
typedef struct { SDL_MessageBoxFlags flags; SDL_Window* window; const char *title, *message; int numbuttons; const SDL_MessageBoxButtonData* buttons; const void* colorScheme; } SDL_MessageBoxData;
typedef void (*SDL_LogOutputFunction)(void*, int, SDL_LogPriority, const char*);
#endif
enum { E_QUIT = 0x100, E_SHOWN = 0x202, E_HIDDEN, E_EXPOSED, E_RESIZED = 0x206, E_PIXELS, E_ENTER = 0x20C, E_LEAVE, E_FOCUS, E_UNFOCUS, E_CLOSE, E_FULL = 0x217, E_NOT_FULL, E_KEY_DOWN = 0x300, E_KEY_UP, E_TEXT = 0x303, E_MOTION = 0x400, E_BUTTON_DOWN, E_BUTTON_UP };
enum { F_FULL = 1, F_OPENGL = 2, F_HIDDEN = 8, F_BARE = 16, F_FOCUS = 0x200, F_MOUSE = 0x400, F_RELATIVE = 0x8000, F_VULKAN = 0x10000000 };

struct SDL_Window { SDL_WindowID id; uint64_t flags; int w, h, old_w, old_h, has_mode; SDL_DisplayMode mode; char title[64]; struct SDL_Window* next; };
static SDL_Window *windows, *seen, *current; static SDL_WindowID last_id; static int contexts, surface_w, surface_h, major = 3, minor = 3, mods, buttons, inside, relative, typing; static float mx, my;
static char error[200], *clipboard; static bool keys[512]; static uint64_t start;
static SDL_GLContext context = (SDL_GLContext)&contexts, now_context;

static bool fail(const char* s) { snprintf(error, sizeof(error), "%s", s); return false; }
static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); uint64_t n = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; if (!start) start = n - 1; return n - start; }
const char* SDL_GetError(void) { return error; }
bool SDL_ClearError(void) { error[0] = 0; return true; }
bool SDL_Init(SDL_InitFlags f) { (void)f; now(); return true; }
bool SDL_InitSubSystem(SDL_InitFlags f) { return SDL_Init(f); }
bool SDL_SetAppMetadataProperty(const char* a, const char* b) { (void)a; (void)b; return true; }
bool SDL_SetHint(const char* a, const char* b) { (void)a; (void)b; return true; }
const char* SDL_GetPlatform(void) { return "SDOS"; }
int SDL_GetVersion(void) { return 3004000; }
uint64_t SDL_GetTicksNS(void) { return now(); }
uint64_t SDL_GetTicks(void) { return now() / 1000000; }
void* SDL_malloc(size_t n) { return malloc(n ? n : 1); }
void SDL_free(void* p) { free(p); }
void SDL_SetLogOutputFunction(SDL_LogOutputFunction f, void* p) { (void)f; (void)p; }
void SDL_SetLogPriorities(SDL_LogPriority p) { (void)p; }
bool SDL_OpenURL(const char* u) { (void)u; return fail("SDOS has no program for web pages"); }

/* ---- events -------------------------------------------------------------------------- */
enum { WAITING = 512, TEXTS = 64 };
static SDL_Event queue[WAITING]; static int first, count; static char texts[TEXTS][8];
static SDL_Event* add(uint32_t type, SDL_WindowID id) {
    static SDL_Event lost; SDL_Event* e = &lost; if (count < WAITING) e = &queue[(first + count++) % WAITING];
    memset(e, 0, sizeof(*e)); e->type = type; e->common.timestamp = now(); e->window.windowID = id; return e;
}
static void tell(SDL_Window* w, uint32_t type, int a, int b) { SDL_Event* e = add(type, w->id); e->window.data1 = a; e->window.data2 = b; }
void SDL_FlushEvents(uint32_t from, uint32_t to) { int n = 0; for (int i = 0; i < count; i++) { SDL_Event* e = &queue[(first + i) % WAITING]; if (e->type < from || e->type > to) { SDL_Event* o = &queue[(first + n++) % WAITING]; if (o != e) *o = *e; } } count = n; }
SDL_Window* SDL_GetWindowFromID(SDL_WindowID id) { for (SDL_Window* w = windows; w; w = w->next) if (w->id == id) return w; return 0; }
SDL_Window* SDL_GetWindowFromEvent(const SDL_Event* e) { return e->type >= 0x200 && e->type < 0x500 ? SDL_GetWindowFromID(e->window.windowID) : 0; }

/* ---- windows ------------------------------------------------------------------------- */
static void screen(int* w, int* h) { static int sw, sh; if (!sw || !seen || !(seen->flags & F_FULL)) sdwin_full(&sw, &sh); *w = sw; *h = sh; }
static bool surface(SDL_Window* w) { if (surface_w == w->w && surface_h == w->h) return true; if (!sdwin_surface(w->w, w->h)) return fail("Not enough memory for a picture of this size"); surface_w = w->w; surface_h = w->h; return true; }
static bool open_(SDL_Window* w) {
    int sw, sh; sdwin_screen(&sw, &sh); if (w->w > sw) w->w = sw; if (w->h > sh) w->h = sh; if (w->w < 1) w->w = 1; if (w->h < 1) w->h = 1;
    if (!sdwin_open(w->w, w->h, w->title)) return fail("The SDOS desktop gave no window"); if (relative) sdwin_grab(1); return true;
}
static void shut(SDL_Window* w) { if (seen != w) return; if (relative) sdwin_grab(0); sdwin_close(); seen = 0; buttons = mods = inside = 0; memset(keys, 0, sizeof(keys)); }
bool SDL_ShowWindow(SDL_Window* w);
SDL_Window* SDL_CreateWindow(const char* title, int w, int h, SDL_WindowFlags flags) {
    if (w < 1 || h < 1) { fail("A window needs a size"); return 0; } SDL_Window* n = calloc(1, sizeof(*n)); if (!n) { fail("Out of memory"); return 0; }
    n->id = ++last_id; n->w = n->old_w = w; n->h = n->old_h = h; n->flags = flags | F_HIDDEN; snprintf(n->title, sizeof(n->title), "%s", title ? title : ""); n->next = windows; windows = n;
    if (!(flags & F_HIDDEN) && !SDL_ShowWindow(n)) { windows = n->next; free(n); return 0; } return n;
}
bool SDL_ShowWindow(SDL_Window* w) {
    if (seen == w) return true; if (seen) return fail("SDOS shows one window of a program");
    if (!open_(w)) return false; seen = w; w->flags = (w->flags & ~(uint64_t)F_HIDDEN) | F_FOCUS; if (current == w && !surface(w)) return false;
    tell(w, E_SHOWN, 0, 0); tell(w, E_FOCUS, 0, 0); tell(w, E_RESIZED, w->w, w->h); tell(w, E_PIXELS, w->w, w->h); return true;
}
bool SDL_HideWindow(SDL_Window* w) { if (seen == w) { shut(w); w->flags = (w->flags | F_HIDDEN) & ~(uint64_t)(F_FOCUS | F_MOUSE); tell(w, E_HIDDEN, 0, 0); } return true; }
void SDL_DestroyWindow(SDL_Window* w) { if (!w) return; shut(w); if (current == w) current = 0; for (SDL_Window** p = &windows; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; } free(w); }
void SDL_Quit(void) { while (windows) SDL_DestroyWindow(windows); count = 0; free(clipboard); clipboard = 0; }
static bool resize(SDL_Window* w, int width, int height) {
    if (width == w->w && height == w->h) return true; int a = w->w, b = w->h; w->w = width; w->h = height; if (seen != w) return true;
    shut(w); bool ok = open_(w); if (!ok) { w->w = a; w->h = b; ok = open_(w); } if (!ok) { tell(w, E_CLOSE, 0, 0); return false; } seen = w;
    if (current == w && !surface(w)) return false; tell(w, E_RESIZED, w->w, w->h); tell(w, E_PIXELS, w->w, w->h); return true;
}
bool SDL_SetWindowSize(SDL_Window* w, int a, int b) { w->old_w = a; w->old_h = b; return w->flags & F_FULL ? true : resize(w, a, b); }
bool SDL_GetWindowSize(SDL_Window* w, int* a, int* b) { if (a) *a = w->w; if (b) *b = w->h; return true; }
bool SDL_GetWindowSizeInPixels(SDL_Window* w, int* a, int* b) { return SDL_GetWindowSize(w, a, b); }
float SDL_GetWindowPixelDensity(SDL_Window* w) { (void)w; return 1; }
float SDL_GetWindowDisplayScale(SDL_Window* w) { (void)w; return 1; }
bool SDL_GetWindowPosition(SDL_Window* w, int* x, int* y) { int a = 0, b = 0; if (seen == w) sdwin_place(&a, &b); if (x) *x = a; if (y) *y = b; return true; }
bool SDL_SetWindowPosition(SDL_Window* w, int x, int y) { (void)w; (void)x; (void)y; return true; /* the desktop puts it in the middle */ }
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window* w) { return w->flags; }
SDL_WindowID SDL_GetWindowID(SDL_Window* w) { return w->id; }
SDL_PropertiesID SDL_GetWindowProperties(SDL_Window* w) { return w->id; }
void* SDL_GetPointerProperty(SDL_PropertiesID p, const char* n, void* d) { (void)p; (void)n; return d; }
bool SDL_SetWindowTitle(SDL_Window* w, const char* t) { snprintf(w->title, sizeof(w->title), "%s", t ? t : ""); if (seen == w) sdwin_title(w->title); return true; }
bool SDL_SetWindowFullscreenMode(SDL_Window* w, const SDL_DisplayMode* m) { w->has_mode = m != 0; if (m) w->mode = *m; if (m && w->flags & F_FULL) return resize(w, m->w, m->h); return true; }
const SDL_DisplayMode* SDL_GetWindowFullscreenMode(SDL_Window* w) { return w->has_mode ? &w->mode : 0; }
bool SDL_SetWindowFullscreen(SDL_Window* w, bool on) {
    int a, b; if (on == ((w->flags & F_FULL) != 0)) return true; screen(&a, &b); if (on && w->has_mode) { a = w->mode.w; b = w->mode.h; }
    if (on) w->flags |= F_FULL; else w->flags &= ~(uint64_t)F_FULL; tell(w, on ? E_FULL : E_NOT_FULL, 0, 0); return on ? resize(w, a, b) : resize(w, w->old_w, w->old_h);
}
#define YES(name, ...) bool name(__VA_ARGS__) { return true; }
#pragma GCC diagnostic ignored "-Wunused-parameter"
YES(SDL_RestoreWindow, SDL_Window* w) YES(SDL_RaiseWindow, SDL_Window* w) YES(SDL_SyncWindow, SDL_Window* w) YES(SDL_SetWindowMinimumSize, SDL_Window* w, int a, int b) YES(SDL_SetWindowMaximumSize, SDL_Window* w, int a, int b)
YES(SDL_SetWindowMouseGrab, SDL_Window* w, bool on) YES(SDL_SetWindowIcon, SDL_Window* w, SDL_Surface* s) YES(SDL_SetWindowBordered, SDL_Window* w, bool on)
YES(SDL_SetTextInputArea, SDL_Window* w, const SDL_Rect* r, int c) YES(SDL_ClearComposition, SDL_Window* w) YES(SDL_AddSurfaceAlternateImage, SDL_Surface* s, SDL_Surface* i)

/* ---- the display ----------------------------------------------------------------------- */
enum { XRGB8888 = 0x16161804 };
SDL_DisplayID* SDL_GetDisplays(int* n) { SDL_DisplayID* d = calloc(2, sizeof(*d)); if (d) d[0] = 1; if (n) *n = d != 0; return d; }
SDL_DisplayID SDL_GetPrimaryDisplay(void) { return 1; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window* w) { return 1; }
const char* SDL_GetDisplayName(SDL_DisplayID d) { return "SDOS screen"; }
float SDL_GetDisplayContentScale(SDL_DisplayID d) { return 1; }
bool SDL_GetDisplayBounds(SDL_DisplayID d, SDL_Rect* r) { r->x = r->y = 0; screen(&r->w, &r->h); return true; }
bool SDL_GetDisplayUsableBounds(SDL_DisplayID d, SDL_Rect* r) { return SDL_GetDisplayBounds(d, r); }
static SDL_DisplayMode mode_of(int w, int h) { SDL_DisplayMode m; memset(&m, 0, sizeof(m)); m.displayID = 1; m.format = XRGB8888; m.w = w; m.h = h; m.pixel_density = 1; m.refresh_rate = 60; m.refresh_rate_numerator = 60; m.refresh_rate_denominator = 1; return m; }
const SDL_DisplayMode* SDL_GetCurrentDisplayMode(SDL_DisplayID d) { static SDL_DisplayMode m; int w, h; screen(&w, &h); m = mode_of(w, h); return &m; }
const SDL_DisplayMode* SDL_GetDesktopDisplayMode(SDL_DisplayID d) { return SDL_GetCurrentDisplayMode(d); }
/* From big to small, as in SDL; the first one is the real size of the screen. The desktop's own is
   half of a large screen, see sdwin_full(). */
SDL_DisplayMode** SDL_GetFullscreenDisplayModes(SDL_DisplayID d, int* n) {
    static const int sizes[][2] = {{1280, 720}, {1024, 768}, {800, 600}, {854, 480}, {640, 480}, {640, 360}, {427, 240}, {320, 240}}; int w, h, uw, uh, c = 0; screen(&uw, &uh); sdwin_screen(&w, &h); int own = uw == w && uh == h;
    struct { SDL_DisplayMode* at[11]; SDL_DisplayMode m[10]; }* a = calloc(1, sizeof(*a)); if (!a) return 0; a->m[c++] = mode_of(w, h);
    for (int i = 0; i < 8; i++) { if (!own && (sizes[i][0] < uw || (sizes[i][0] == uw && sizes[i][1] <= uh))) { own = 1; a->m[c++] = mode_of(uw, uh); } if (sizes[i][0] == uw && sizes[i][1] == uh) continue; if (sizes[i][0] <= w && sizes[i][1] <= h && !(sizes[i][0] == w && sizes[i][1] == h)) a->m[c++] = mode_of(sizes[i][0], sizes[i][1]); }
    for (int i = 0; i < c; i++) a->at[i] = &a->m[i]; if (n) *n = c; return a->at;
}
bool SDL_GetClosestFullscreenDisplayMode(SDL_DisplayID d, int w, int h, float rate, bool dense, SDL_DisplayMode* out) {
    int n = 0, best = -1; SDL_DisplayMode** m = SDL_GetFullscreenDisplayModes(d, &n); for (int i = 0; i < n; i++) if (m[i]->w >= w && m[i]->h >= h) best = i; if (best >= 0) *out = *m[best]; free(m); return best >= 0 ? true : fail("No mode of this size");
}
const char* SDL_GetCurrentVideoDriver(void) { return "sdos"; }
const SDL_PixelFormatDetails* SDL_GetPixelFormatDetails(SDL_PixelFormat f) { static SDL_PixelFormatDetails d = {.bits_per_pixel = 24, .bytes_per_pixel = 4, .Rmask = 0xff0000, .Gmask = 0xff00, .Bmask = 0xff, .Rbits = 8, .Gbits = 8, .Bbits = 8, .Rshift = 16, .Gshift = 8}; d.format = f; return &d; }
SDL_Surface* SDL_CreateSurfaceFrom(int w, int h, SDL_PixelFormat f, void* px, int pitch) { SDL_Surface* s = calloc(1, sizeof(*s)); if (s) { s->format = f; s->w = w; s->h = h; s->pixels = px; s->pitch = pitch; s->refcount = 1; } return s; }
void SDL_DestroySurface(SDL_Surface* s) { free(s); }

/* ---- keyboard ---------------------------------------------------------------------------- */
/* SDL counts keys as USB does, and so does SDOS. */
static const char plain[] = "abcdefghijklmnopqrstuvwxyz1234567890\r\x1b\b\t -=[]\\\\;'`,./", shifted[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\r\x1b\b\t _+{}||:\"~<>?";
static const char* const named[] = {[40] = "Return", "Escape", "Backspace", "Tab", "Space", [57] = "CapsLock", "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "PrintScreen", "ScrollLock", "Pause", "Insert", "Home", "PageUp", "Delete", "End", "PageDown", "Right", "Left", "Down", "Up", "Numlock",
    "Keypad /", "Keypad *", "Keypad -", "Keypad +", "Keypad Enter", "Keypad 1", "Keypad 2", "Keypad 3", "Keypad 4", "Keypad 5", "Keypad 6", "Keypad 7", "Keypad 8", "Keypad 9", "Keypad 0", "Keypad .", 0, "Application",
    [224] = "Left Ctrl", "Left Shift", "Left Alt", "Left GUI", "Right Ctrl", "Right Shift", "Right Alt", "Right GUI"};
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode c, SDL_Keymod m, bool event) { int i = (int)c; if (i == 76) return 127; if (i >= 4 && i <= 56) return (unsigned char)(!event && m & 3 ? shifted : plain)[i - 4]; return i > 0 && i < 232 ? 1u << 30 | (unsigned)i : 0; }
SDL_Scancode SDL_GetScancodeFromKey(SDL_Keycode k, SDL_Keymod* m) { if (m) *m = 0; for (int i = 4; i < 232; i++) if (SDL_GetKeyFromScancode((SDL_Scancode)i, 0, true) == k) return (SDL_Scancode)i; return (SDL_Scancode)0; }
const char* SDL_GetScancodeName(SDL_Scancode c) { static char s[2]; int i = (int)c; if (i > 0 && i < 232 && named[i]) return named[i]; if (i < 4 || i > 56) return ""; s[0] = i < 30 ? shifted[i - 4] : plain[i - 4]; return s; }
const char* SDL_GetKeyName(SDL_Keycode k) { return SDL_GetScancodeName(SDL_GetScancodeFromKey(k, 0)); }
const bool* SDL_GetKeyboardState(int* n) { if (n) *n = 512; return keys; }
SDL_Keymod SDL_GetModState(void) { return (SDL_Keymod)mods; }
bool SDL_StartTextInput(SDL_Window* w) { typing = 1; return true; }
bool SDL_StopTextInput(SDL_Window* w) { typing = 0; return true; }
bool SDL_TextInputActive(SDL_Window* w) { return typing; }
bool SDL_SetClipboardText(const char* s) { char* n = strdup(s ? s : ""); if (!n) return fail("Out of memory"); free(clipboard); clipboard = n; return true; }
char* SDL_GetClipboardText(void) { return strdup(clipboard ? clipboard : ""); }
bool SDL_HasClipboardText(void) { return clipboard && *clipboard; }

/* ---- mouse ------------------------------------------------------------------------------- */
static char arrow; static bool hidden_cursor;
SDL_Cursor* SDL_CreateSystemCursor(SDL_SystemCursor c) { return (SDL_Cursor*)&arrow; }
SDL_Cursor* SDL_GetDefaultCursor(void) { return (SDL_Cursor*)&arrow; }
YES(SDL_SetCursor, SDL_Cursor* c)
void SDL_DestroyCursor(SDL_Cursor* c) {}
bool SDL_ShowCursor(void) { hidden_cursor = false; return true; }
bool SDL_HideCursor(void) { hidden_cursor = true; return true; }
bool SDL_CursorVisible(void) { return !hidden_cursor; }
SDL_MouseButtonFlags SDL_GetMouseState(float* x, float* y) { if (x) *x = mx; if (y) *y = my; return (SDL_MouseButtonFlags)buttons; }
SDL_MouseButtonFlags SDL_GetGlobalMouseState(float* x, float* y) { int a = 0, b = 0; if (seen) sdwin_place(&a, &b); if (x) *x = mx + (float)a; if (y) *y = my + (float)b; return (SDL_MouseButtonFlags)buttons; }
void SDL_WarpMouseInWindow(SDL_Window* w, float x, float y) { if (relative) { mx = x; my = y; } /* else the pointer belongs to the desktop */ }
bool SDL_SetWindowRelativeMouseMode(SDL_Window* w, bool on) { if (on) w->flags |= F_RELATIVE; else w->flags &= ~(uint64_t)F_RELATIVE; if (relative == on) return true; relative = on; if (seen) { int m[6]; sdwin_mouse(m); sdwin_grab(on); } return true; }
bool SDL_GetWindowRelativeMouseMode(SDL_Window* w) { return (w->flags & F_RELATIVE) != 0; }
void SDL_PumpEvents(void) {
    int k[4], m[6]; SDL_Window* w = seen; if (!w) return;
    while (count < WAITING - 8 && sdwin_key(k)) {
        static const short bit[8] = {0x40, 1, 0x100, 0x400, 0x80, 2, 0x200, 0x800}; int c = k[1] & 511, down = k[0] == 1; if (c >= 224 && c < 232) { if (down) mods |= bit[c - 224]; else mods &= ~bit[c - 224]; } if (down && !keys[c] && c == 57) mods ^= 0x2000; if (down && !keys[c] && c == 83) mods ^= 0x1000;
        SDL_Event* e = add(down ? E_KEY_DOWN : E_KEY_UP, w->id); e->key.scancode = (SDL_Scancode)c; e->key.key = SDL_GetKeyFromScancode((SDL_Scancode)c, 0, true); e->key.mod = (SDL_Keymod)mods; e->key.down = down; e->key.repeat = down && keys[c]; keys[c] = down;
        if (typing && down && k[2] >= 32 && k[2] != 127 && !(mods & 0xC0)) { static int turn; char* t = texts[turn++ % TEXTS]; unsigned u = (unsigned)k[2]; int n = 0;
            if (u < 0x80) t[n++] = (char)u; else if (u < 0x800) { t[n++] = (char)(0xC0 | u >> 6); t[n++] = (char)(0x80 | (u & 63)); } else { t[n++] = (char)(0xE0 | u >> 12); t[n++] = (char)(0x80 | (u >> 6 & 63)); t[n++] = (char)(0x80 | (u & 63)); } t[n] = 0; add(E_TEXT, w->id)->text.text = t; }
    }
    sdwin_mouse(m); float dx, dy;
    if (relative) { dx = (float)m[2]; dy = (float)-m[3]; } else { float x = mx, y = my; if (m[5]) { x = (float)m[0]; y = (float)(w->h - 1 - m[1]); } dx = x - mx; dy = y - my; mx = x; my = y; if (m[5] != inside) { inside = m[5]; if (inside) w->flags |= F_MOUSE; else w->flags &= ~(uint64_t)F_MOUSE; tell(w, inside ? E_ENTER : E_LEAVE, 0, 0); } }
    if (dx != 0 || dy != 0) { SDL_Event* e = add(E_MOTION, w->id); e->motion.state = (SDL_MouseButtonFlags)buttons; e->motion.x = mx; e->motion.y = my; e->motion.xrel = dx; e->motion.yrel = dy; }
    for (int b = 0; b < 3; b++) { static const char to[3] = {1, 3, 2}; int f = 1 << (to[b] - 1), down = m[4] >> b & 1; if (down == !!(buttons & f)) continue; buttons ^= f; SDL_Event* e = add(down ? E_BUTTON_DOWN : E_BUTTON_UP, w->id); e->button.button = (uint8_t)to[b]; e->button.down = down; e->button.clicks = 1; e->button.x = mx; e->button.y = my; }
    if (sdwin_close_requested()) tell(w, E_CLOSE, 0, 0);
}
bool SDL_PollEvent(SDL_Event* e) { if (!count) SDL_PumpEvents(); if (!count) return false; if (e) { *e = queue[first]; first = (first + 1) % WAITING; count--; } return true; }
bool SDL_WaitEventTimeout(SDL_Event* e, int32_t ms) { uint64_t end = now() + (uint64_t)(ms < 0 ? 0 : ms) * 1000000; for (;;) { if (SDL_PollEvent(e)) return true; if (ms >= 0 && now() >= end) return false; usleep(2000); } }

/* ---- OpenGL ------------------------------------------------------------------------------ */
bool SDL_GL_LoadLibrary(const char* path) { return true; }
void SDL_GL_UnloadLibrary(void) {}
SDL_FunctionPointer SDL_GL_GetProcAddress(const char* n) { return strncmp(n, "gl", 2) ? 0 : (SDL_FunctionPointer)dlsym(0, n); }
bool SDL_GL_ExtensionSupported(const char* n) {
    const char* (*get)(unsigned) = (const char* (*)(unsigned))dlsym(0, "glGetString"); const char* all = get ? get(0x1F03) : 0; size_t l = strlen(n);
    for (const char* p = all; l && p && (p = strstr(p, n)); p += l) if ((p == all || p[-1] == ' ') && (!p[l] || p[l] == ' ')) return true;
    return false;
}
void SDL_GL_ResetAttributes(void) { major = 2; minor = 1; }
bool SDL_GL_SetAttribute(SDL_GLAttr a, int v) { if ((int)a == 17) major = v; if ((int)a == 18) minor = v; return true; }
bool SDL_GL_GetAttribute(SDL_GLAttr a, int* v) { int i = (int)a; *v = i < 4 ? 8 : i == 4 ? 32 : i == 5 ? 1 : i == 6 ? 24 : i == 7 ? 8 : i == 15 ? sdgl_on_card() : i == 17 ? major : i == 18 ? minor : 0; return true; }
SDL_GLContext SDL_GL_CreateContext(SDL_Window* w) {
    if (major > 3 || (major == 3 && minor > 3)) { fail("SDOS has OpenGL 3.3, this program asks for a newer one"); return 0; }
    if (!contexts) { if (major == 3) sdgl_version(3, minor > 2 ? 3 : 2); else sdgl_version(2, 1); }
    if (!surface(w)) return 0; contexts++; current = w; now_context = context; return context;
}
bool SDL_GL_MakeCurrent(SDL_Window* w, SDL_GLContext c) { now_context = c; current = c ? w : 0; return current ? surface(current) : true; }
SDL_GLContext SDL_GL_GetCurrentContext(void) { return now_context; }
SDL_Window* SDL_GL_GetCurrentWindow(void) { return current; }
bool SDL_GL_DestroyContext(SDL_GLContext c) { if (contexts) contexts--; return true; }
bool SDL_GL_SetSwapInterval(int n) { return true; }
bool SDL_GL_SwapWindow(SDL_Window* w) { if (seen == w) sdwin_swap(); return true; }

/* ---- Vulkan ------------------------------------------------------------------------------ */
#ifndef SDL_vulkan_h_
typedef void *VkInstance, *VkPhysicalDevice; typedef uint64_t VkSurfaceKHR; struct VkAllocationCallbacks;
#endif
SDL_FunctionPointer SDL_Vulkan_GetVkGetInstanceProcAddr(void) { return sdvk_get("vkGetInstanceProcAddr"); }
bool SDL_Vulkan_LoadLibrary(const char* path) { if (!surface_w) { if (!sdwin_surface(64, 64)) return fail("Not enough memory"); surface_w = surface_h = 64; } return true; /* looks for the card, too */ }
void SDL_Vulkan_UnloadLibrary(void) {}
char const* const* SDL_Vulkan_GetInstanceExtensions(uint32_t* n) { static const char* const all[] = {"VK_KHR_surface"}; if (n) *n = 1; return all; }
static void vk_size(void* w, int* a, int* b) { *a = ((SDL_Window*)w)->w; *b = ((SDL_Window*)w)->h; }
static void vk_show(void* w) { surface_w = surface_h = -1; if (seen == w) sdwin_swap(); }
bool SDL_Vulkan_CreateSurface(SDL_Window* w, VkInstance i, const struct VkAllocationCallbacks* a, VkSurfaceKHR* s) { uint64_t n = sdvk_surface(w, vk_size, vk_show); *s = (VkSurfaceKHR)n; return n ? true : fail("Out of memory"); }
void SDL_Vulkan_DestroySurface(VkInstance i, VkSurfaceKHR s, const struct VkAllocationCallbacks* a) { SdvkFunction f = sdvk_get("vkDestroySurfaceKHR"); ((void (*)(VkInstance, VkSurfaceKHR, const void*))f)(i, s, a); }
bool SDL_Vulkan_GetPresentationSupport(VkInstance i, VkPhysicalDevice d, uint32_t q) { return true; }

/* Message boxes come as text. */
bool SDL_ShowMessageBox(const SDL_MessageBoxData* d, int* button) { fprintf(stderr, "%s: %s\n", d->title ? d->title : "", d->message ? d->message : ""); if (button) *button = d->numbuttons > 0 ? d->buttons[0].buttonID : -1; return true; }
bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags f, const char* title, const char* text, SDL_Window* w) { fprintf(stderr, "%s: %s\n", title ? title : "", text ? text : ""); return true; }

#ifndef SDL_h_
/* ---- what the other parts of LWJGL look for ------------------------------------------------ */
#include <jni.h>
#include <sys/mman.h>
void* alGetProcAddress(const char* n) { return strncmp(n, "al", 2) ? 0 : dlsym(0, n); }
void* alcGetProcAddress(void* d, const char* n) { return alGetProcAddress(n); }

/* Memory for the callbacks of libffi. Its own allocator wants files of Linux. */
void* ffi_closure_alloc(size_t n, void** code) {
    static char* free_list; enum { SIZE = 128, PAGE = 65536 }; static volatile int busy; if (n > SIZE) return 0;
    while (__sync_lock_test_and_set(&busy, 1)) usleep(0);
    if (!free_list) { char* p = mmap(0, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (p != MAP_FAILED) for (int i = 0; i < PAGE; i += SIZE) { *(char**)(p + i) = free_list; free_list = p + i; } }
    char* r = free_list; if (r) free_list = *(char**)r;
    __sync_lock_release(&busy); if (code) *code = r; return r;
}
void ffi_closure_free(void* p) { /* callbacks live as long as the game; a freed one could still be running */ }
void* ffi_data_to_code_pointer(void* p) { return p; }
int ffi_tramp_is_supported(void) { return 0; }
int ffi_tramp_is_present(void* p) { return 0; }
void ffi_tramp_set_parms(void* a, void* b, void* c) {}
void* ffi_tramp_alloc(int f) { return 0; }
void ffi_tramp_free(void* p) {}
void* ffi_tramp_get_addr(void* p) { return p; }
/* LWJGL has the headers of a newer libffi than Debian's 3.4: what it asks about, and calls made ahead, which are only calls. */
const char* ffi_get_version(void) { return "3.4"; }
unsigned long ffi_get_version_number(void) { return 30400; }
unsigned ffi_get_default_abi(void) { return 2; /* FFI_UNIX64 */ }
size_t ffi_get_closure_size(void) { return 64; /* 56 in use */ }
void ffi_call(void* cif, void (*f)(void), void* result, void** values);
void* ffi_call_plan_alloc(void* cif) { return cif; }
void ffi_call_plan_invoke(void* plan, void (*f)(void), void* result, void** values) { ffi_call(plan, f, result, values); }
void ffi_call_plan_free(void* plan) {}
size_t ffi_call_plan_size(void* plan) { return 1; }
/* shaderc calls this function of glslang, which was built without HLSL. */
void hlsl_mapping(void* shader, bool on) __asm__("_ZN7glslang7TShader16setHlslIoMappingEb"); void hlsl_mapping(void* shader, bool on) {}
int _dl_find_object(void* at, void* result) { return -1; /* for exceptions, which nobody throws */ }

/* A library that is linked in is known by a function of this kind (as in LWJGL 3.3's glfw.c). */
extern const char* sdos_name_prefix; jint lwjgl3_load(JavaVM*, void*);
JNIEXPORT jint JNICALL JNI_OnLoad_lwjgl(JavaVM* vm, void* r) { sdos_name_prefix = "L3_"; lwjgl3_load(vm, r); return JNI_VERSION_1_8; }
#define PART(name) JNIEXPORT jint JNICALL JNI_OnLoad_##name(JavaVM* vm, void* r) { return JNI_VERSION_1_8; }
PART(lwjgl_opengl) PART(lwjgl_stb) PART(lwjgl_vma)
#endif
