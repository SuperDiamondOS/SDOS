#ifndef SDPY_TK_HOST_H
#define SDPY_TK_HOST_H
#include "../../../../LIBS/KERNEL.LIB/keyboard_event.h"

/* Backend-neutral snapshots. No interpreter pointers enter the display driver. */
#define PY_TK_WIDGETS 128
#define PY_TK_TEXT 1024
enum { TK_ROOT, TK_FRAME, TK_LABEL, TK_BUTTON, TK_ENTRY, TK_VARIABLE };
struct PyTkRect { int x, y, w, h; };
struct PyTkPaint {
    int kind, visible, disabled, focused, pressed, cursor;
    struct PyTkRect box, clip;
    unsigned char bg, fg;
    const char* text;
    char show;
};
struct PyTkScene {
    struct PyTkRect window;
    const char* title;
    unsigned char bg;
    unsigned count;
    struct PyTkPaint widgets[PY_TK_WIDGETS];
};
struct PyTkEvent { int x, y, left, key; unsigned ms; unsigned buttons; };
struct PyGameFrame {
    struct PyTkRect window;
    const unsigned char* pixels;
    int width, height, mouse_visible, fullscreen;
    const char* title;
};
struct PyGuiHost {
    int (*open)(void* context, void** session, int* width, int* height);
    void (*close)(void* context, void* session);
    int (*poll)(void* context, void* session, struct PyTkEvent* event);
    unsigned (*milliseconds)(void* context, void* session);
    void (*draw)(void* context, void* session, const struct PyTkScene* scene);
    void (*game_draw)(void* context, void* session, const struct PyGameFrame* frame);
    const unsigned char* (*font_data)(void* context);
    int (*key_capture)(void* context, int enabled);
    int (*key_event)(void* context, struct KeyboardEvent* event);
    int (*key_state)(void* context, unsigned char* held, unsigned* modifiers);
};
#endif
