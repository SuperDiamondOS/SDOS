/* What the pages of the graphical installer are made of. Places are in units of a 640 x 480 picture
   that is enlarged to the middle of the real screen; text is always 8 units high, or 16. A page is
   drawn anew for every change and says at the same time where its buttons are, so there is one list
   for the picture, the mouse and the keyboard. */
#ifndef SDOS_INSTALLER_SCREEN_H
#define SDOS_INSTALLER_SCREEN_H
#include "../../../../../files/SDOS/GUI/CORE/GUI.BIN/gui_common.h"

#define PAGE_W 640
#define PAGE_H 480
#define ITEMS 48
enum Color { BACK = 17, PANEL = 234, PART = 237, LINE = 240, TEXT = 231, QUIET = 248, FOCUS = 45, MAIN = 26, PLAIN = 239, DANGER = 160, WARNING = 220, SYSTEM_PART = 33, DATA_PART = 35 };
enum ItemKind { ITEM_BUTTON, ITEM_ROW, ITEM_TICK, ITEM_CHOICE, ITEM_FIELD };
struct Item { enum ItemKind kind; int id, x, y, w, h; char* text; u32 room; };

static struct {
    const struct KernelApi* api;
    struct GuiCanvas canvas;
    int left, top, size;                    /* of the picture on the screen; size: units of 1/1024 */
    struct Item items[ITEMS]; int count;
    int focus;                              /* the id of an item */
    int dirty; u8 buttons;
} ui;

static u32 text_length(const char* s) { u32 n = 0; while (s[n]) n++; return n; }
static int at_x(int x) { return ui.left + x * ui.size / 1024; }
static int at_y(int y) { return ui.top + y * ui.size / 1024; }
static void box(int x, int y, int w, int h, u8 color) { gui_fill_rect(&ui.canvas, at_x(x), at_y(y), at_x(x + w) - at_x(x), at_y(y + h) - at_y(y), color); }
static void frame(int x, int y, int w, int h, u8 color) { box(x, y, w, 2, color); box(x, y + h - 2, w, 2, color); box(x, y, 2, h, color); box(x + w - 2, y, 2, h, color); }
static void text(int x, int y, u8 color, const char* s) { gui_draw_text_px(&ui.canvas, at_x(x), at_y(y), color, s, 8 * ui.size / 1024); }
static void large(int x, int y, u8 color, const char* s) { gui_draw_text_px(&ui.canvas, at_x(x), at_y(y), color, s, 16 * ui.size / 1024); }

/* A line of text from pieces. */
struct Line { char text[160]; u32 n; };
static struct Line* add(struct Line* l, const char* s) { while (*s && l->n + 1U < sizeof(l->text)) l->text[l->n++] = *s++; l->text[l->n] = 0; return l; }
static struct Line* add_number(struct Line* l, u32 n) {
    char digits[12]; u32 at = sizeof(digits) - 1U;
    digits[at] = 0; do { digits[--at] = (char)('0' + n % 10U); n /= 10U; } while (n);
    return add(l, digits + at);
}
/* Names from a disk: only what the font surely has. */
static struct Line* add_name(struct Line* l, const char* s, u32 most) {
    for (u32 i = 0; i < most && s[i]; i++) { char one[2] = {s[i] >= ' ' && s[i] <= '~' ? s[i] : '?', 0}; add(l, one); }
    return l;
}
static struct Line* add_size(struct Line* l, unsigned long long sectors) {
    u32 mib = (u32)(sectors >> 11);
    return mib >= 10240U ? add(add_number(l, mib / 1024U), " GiB") : add(add_number(l, mib), " MiB");
}

static struct Item* item(enum ItemKind kind, int id, int x, int y, int w, int h) {
    static struct Item none;
    if (ui.count == ITEMS) return &none;
    ui.items[ui.count] = (struct Item){.kind = kind, .id = id, .x = x, .y = y, .w = w, .h = h};
    if (ui.focus == id) frame(x - 3, y - 3, w + 6, h + 6, FOCUS);
    return &ui.items[ui.count++];
}
static void button(int id, int x, int y, int w, u8 color, const char* label) {
    item(ITEM_BUTTON, id, x, y, w, 26); box(x, y, w, 26, color); text(x + (w - (int)text_length(label) * 8) / 2, y + 9, TEXT, label);
}
/* A button that cannot be used now: no item. */
static void no_button(int x, int y, int w, const char* label) { box(x, y, w, 26, PART); text(x + (w - (int)text_length(label) * 8) / 2, y + 9, LINE + 3, label); }
static void mark(int id, enum ItemKind kind, int x, int y, int w, int on, const char* label, const char* more) {
    item(kind, id, x, y, w, more ? 26 : 16);
    frame(x + 2, y + 1, 14, 14, QUIET);
    if (on) box(x + (kind == ITEM_CHOICE ? 6 : 5), y + (kind == ITEM_CHOICE ? 5 : 4), kind == ITEM_CHOICE ? 6 : 8, kind == ITEM_CHOICE ? 6 : 8, FOCUS);
    text(x + 24, y + 4, TEXT, label); if (more) text(x + 24, y + 16, QUIET, more);
}
static void field(int id, int x, int y, int w, char* content, u32 room, int secret) {
    struct Item* i = item(ITEM_FIELD, id, x, y, w, 22); i->text = content; i->room = room;
    box(x, y, w, 22, BACK - 1); frame(x, y, w, 22, LINE);
    u32 n = text_length(content), most = (u32)(w - 20) / 8U, from = n > most ? n - most : 0;
    char shown[80]; u32 at = 0;
    for (u32 k = from; k < n && at + 1U < sizeof(shown); k++) shown[at++] = secret ? '*' : content[k];
    shown[at] = 0; text(x + 7, y + 7, TEXT, shown);
    if (ui.focus == id) box(x + 8 + (int)at * 8, y + 5, 2, 12, FOCUS);
}

static void screen_fit(void) {
    struct GuiCanvas* c = &ui.canvas;
    int wide = c->screen_w * 1024 / PAGE_W, high = c->screen_h * 1024 / PAGE_H;
    ui.size = wide < high ? wide : high;
    ui.left = (c->screen_w - PAGE_W * ui.size / 1024) / 2; ui.top = (c->screen_h - PAGE_H * ui.size / 1024) / 2;
    ui.dirty = 1;
}
/* The whole screen is this program's. 0: there is a picture. */
static int screen_open(const struct KernelApi* api) {
    u32 began = api->uptime_ms(); int rc;
    ui.api = api;
    do { rc = api->desktop_start(DESKTOP_CONNECT); if (rc > 0) gui_idle(api); } while (rc > 0 && api->uptime_ms() - began < 8000U);
    if (rc) return -1;
    api->desktop_control(DESK_DETACH_CONSOLE, 0, 0);
    if (!api->desktop_start(DESKTOP_SHELL)) gui_canvas_init(&ui.canvas, api, PAGE_W, PAGE_H);
    if (!ui.canvas.managed) { api->desktop_start(DESKTOP_DISCONNECT); return -1; }
    ui.buttons = 0xff; screen_fit(); return 0;
}
static void screen_close(void) { gui_canvas_close(&ui.canvas); ui.api->desktop_start(DESKTOP_DISCONNECT); }
/* The resolution can change while the program runs, for example with another screen. */
static void screen_check(void) {
    struct GuiSurface s; struct GuiCanvas* c = &ui.canvas;
    if (ui.api->window_surface(&s) || (s.back == c->fb && s.width == c->screen_w && s.height == c->screen_h)) return;
    c->fb = s.back; c->current_fb = s.front; c->screen_w = c->view_w = s.width; c->screen_h = c->view_h = s.height;
    screen_fit();
}
static void screen_begin(const char* title, const char* step) {
    ui.count = 0; gui_clear(&ui.canvas, BACK);
    box(20, 20, 600, 440, PANEL); box(20, 20, 600, 40, MAIN - 2);
    large(36, 32, TEXT, title); text(604 - (int)text_length(step) * 8, 36, QUIET + 4, step);
}
static void screen_end(void) {
    gui_note_window(&ui.canvas, 0, 0, ui.canvas.screen_w, ui.canvas.screen_h);
    gui_present(&ui.canvas);
}

static struct Item* focused(void) { for (int i = 0; i < ui.count; i++) if (ui.items[i].id == ui.focus) return &ui.items[i]; return 0; }
static void focus_move(int by) {
    int at = -1;
    if (!ui.count) return;
    for (int i = 0; i < ui.count; i++) if (ui.items[i].id == ui.focus) at = i;
    at = at < 0 ? (by > 0 ? 0 : ui.count - 1) : (at + by + ui.count) % ui.count;
    ui.focus = ui.items[at].id; ui.dirty = 1;
}
/* Waits for the person: the id of what was pressed, or -1 for Esc. Fields change by themselves; each
   change returns their id too. */
static int screen_ask(void (*draw)(void)) {
    u32 looked = ui.api->uptime_ms();
    for (;;) {
        if (ui.api->desktop_start(DESKTOP_EXIT_PENDING) > 0) return -1;
        if (ui.dirty) { ui.dirty = 0; draw(); if (!focused() && ui.count) { ui.focus = ui.items[0].id; draw(); } screen_end(); }
        for (char key; (key = ui.api->read_char_nonblock()) != 0;) {
            struct Item* i = focused(); u8 k = (u8)key;
            if (k == 27) return -1;
            if (k == '\t' || k == KEY_DOWN || (k == KEY_RIGHT && (!i || i->kind != ITEM_FIELD))) { focus_move(1); break; }
            if (k == KEY_UP || (k == KEY_LEFT && (!i || i->kind != ITEM_FIELD))) { focus_move(-1); break; }
            if (!i) continue;
            if (i->kind == ITEM_FIELD) {
                u32 n = text_length(i->text);
                if (k == '\n' || k == '\r') { focus_move(1); break; }
                if ((k == 8 || k == 127) && n) i->text[n - 1U] = 0;
                else if (k >= ' ' && k <= '~' && n + 1U < i->room) { i->text[n] = key; i->text[n + 1U] = 0; }
                else continue;
                ui.dirty = 1; return i->id;
            }
            if (k == '\n' || k == '\r' || k == ' ') { ui.dirty = 1; return i->id; }
        }
        struct GuiMouseInput m;
        if (!gui_mouse_sample(&ui.canvas, ui.api, ui.buttons, &m)) {
            ui.buttons = m.buttons;
            if (m.left_pressed) for (int i = ui.count - 1; i >= 0; i--) {
                const struct Item* t = &ui.items[i];
                if (!gui_in_rect(m.view_x, m.view_y, at_x(t->x), at_y(t->y), at_x(t->x + t->w) - at_x(t->x), at_y(t->y + t->h) - at_y(t->y))) continue;
                ui.focus = t->id; ui.dirty = 1;
                if (t->kind != ITEM_FIELD) return t->id;
                break;
            }
        }
        if (ui.api->uptime_ms() - looked > 500U) { looked = ui.api->uptime_ms(); screen_check(); }
        gui_idle(ui.api);
    }
}
#endif
