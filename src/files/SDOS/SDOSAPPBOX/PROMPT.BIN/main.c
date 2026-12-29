/* The question before SDOSAppBox installs something. The service starts it as _system on the screen of
   the person who asked, with the number of the question. A window in the desktop, else text. */
#include "gui_common.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
#include "desktop_api.h"
#include "../../GUI/APPS/BROWSER.BIN/browser_image.h"

static struct AppBoxCall call;
static u32 number;
static void answer(const struct KernelApi* k, u32 yes) {
    appbox_message(&call, APPBOX_ANSWER, ""); call.m.number = number; call.m.index = yes;
    (void)appbox_call(k, &call, 5000);
}
#define WIDTH 320
#define ICON 48
#define LINE 36                 /* letters in a line of the notes */
static void button(struct GuiCanvas* c, int x, int y, int w, const char* text, u8 color) {
    int n = 0; while (text[n]) n++;
    gui_fill_rect(c, x, y, w, 28, color); gui_draw_text(c, x + (w - n * 8) / 2, y + 10, 231, text);
}
static void icon_load(const struct KernelApi* k, const char* path, struct BrowserBitmap* out) {
    usize size = 0, n = 0; u8* data;
    if (!path[0] || !k->lib_open || k->fs_get_file_size(path, &size) || size < 8 || size > 262144 || !(data = k->mem_alloc(size))) return;
    if (!k->fs_read_file(path, data, size, &n) && n == size) {
        const char* lib = data[0] == 137 ? "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB" : data[0] == 255 ? "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB" : 0;
        int h = lib ? k->lib_open(lib) : 0;
        if (h > 0) {
            int (*decode)(const struct KernelApi*, const u8*, usize, u32, u32, struct BrowserBitmap*) = (void*)k->lib_get_export(h, "image_decode_scaled");
            if (!decode || decode(k, data, size, ICON, ICON, out) || !out->width || !out->height) out->pixels = 0;
            k->lib_close(h);
        }
    }
    k->mem_free(data);
}
static void icon_draw(struct GuiCanvas* c, int x, int y, const struct BrowserBitmap* b, const char* name) {
    if (!b->pixels) {           /* none: its first letter */
        char letter[2] = {(u8)name[0] < 128 ? name[0] : '*', 0};
        gui_fill_rect(c, x, y, ICON, ICON, 60); gui_draw_text_scaled(c, x + 12, y + 12, 231, letter, 3); return;
    }
    for (int row = 0; row < ICON; row++) for (int col = 0; col < ICON; col++) {
        usize p = (usize)((u32)row * b->height / ICON) * b->width + (u32)col * b->width / ICON;
        if (!b->alpha || b->alpha[p] >= 128) gui_put_pixel_abs(c, x + col, y + row, b->pixels[p]);
    }
}
static void size_text(char* to, u32 bytes) {
    u32 v = bytes / 1024 + 1, tenth = 0; const char* unit = " KiB"; char t[12]; int n = 11, i = 0;
    if (v >= 1024) { tenth = v % 1024 * 10 / 1024 + 1; v /= 1024; unit = " MiB"; }
    t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v);
    while (t[n]) to[i++] = t[n++];
    if (tenth) { to[i++] = '.'; to[i++] = (char)('0' + tenth - 1); }
    while (*unit) to[i++] = *unit++;
    to[i] = 0;
}
/* Draws (with c) and counts the lines of the notes. */
static int notes(struct GuiCanvas* c, int y, int rows, const char* s) {
    while (*s) {
        char line[LINE + 1]; int n = 0, end;
        while (s[n] && s[n] != '\n' && n < LINE) { line[n] = s[n]; n++; }
        end = n; if (n == LINE && s[n] && s[n] != '\n' && s[n] != ' ') { while (end && s[end - 1] != ' ') end--; if (!end) end = n; }
        line[end] = 0; if (c) gui_draw_text(c, 16, y + 13 * rows, 220, line);
        rows++; s += end; while (*s == ' ') s++; if (*s == '\n') s++;
    }
    return rows;
}
/* The icon on the left, the name and the size beside it, the buttons below. */
static int window(const struct KernelApi* k, const struct AppBoxMessage* m) {
    struct GuiCanvas c; struct BrowserBitmap icon = {0}; char size[24], name[64]; int rc, previous = MOUSE_BTN_LEFT, dirty = 1, result = 0, letters = 0; u32 start;
    do { rc = k->desktop_start(DESKTOP_CONNECT); if (rc > 0) gui_idle(k); } while (rc > 0);
    if (rc < 0) return -1;
    icon_load(k, m->icon, &icon); size_text(size, m->index);
    appbox_text(name, m->name, sizeof(name)); while (name[letters]) letters++;
    int big = letters <= 14; if (letters > 29) { name[27] = name[28] = '.'; name[29] = 0; }
    int rows = notes(0, 0, notes(0, 0, 0, m->args), m->path), y = 82 + (rows ? 13 * rows + 8 : 0), height = y + 40, half = (WIDTH - 40) / 2;
    struct DeskRect r = {0, 0, WIDTH, height}; static struct DeskLabel label;
    if (k->desktop_control) (void)k->desktop_control(DESK_SURFACE_SIZE, &r, sizeof(r));
    gui_canvas_init(&c, k, WIDTH, height); start = k->uptime_ms();
    appbox_text(label.name, "Install", sizeof(label.name));
    if (k->desktop_control) (void)k->desktop_control(DESK_LABEL, &label, sizeof(label));
    while (k->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        /* Somebody who is typing or clicking when it appears has not read it yet. */
        int ready = k->uptime_ms() - start >= 1000;
        if (dirty) {
            gui_clear(&c, 17); gui_draw_window(&c, 0, 0, WIDTH, height, "Install this app?");
            icon_draw(&c, 16, 24, &icon, m->name);
            if (big) gui_draw_text_scaled(&c, 78, 28, 231, name, 2); else gui_draw_text(&c, 78, 32, 231, name);
            gui_draw_text(&c, 78, 54, 250, size);
            (void)notes(&c, 82, notes(&c, 82, 0, m->args), m->path);
            button(&c, 16, y, half, "Install", ready ? 28 : 240); button(&c, 24 + half, y, half, "Cancel", 124);
            gui_present(&c); dirty = !ready;
        }
        char key = k->read_char_nonblock(); struct GuiMouseInput in;
        if (key == 27 || (ready && (key == 'n' || key == 'N'))) break;
        if (ready && (key == 'y' || key == 'Y')) { result = 1; break; }
        if (!gui_mouse_sample(&c, k, (u8)previous, &in)) {
            if (in.left_pressed && gui_in_rect(in.view_x, in.view_y, 24 + half, y, half, 28)) break;
            if (in.left_pressed && ready && gui_in_rect(in.view_x, in.view_y, 16, y, half, 28)) { result = 1; break; }
            previous = in.buttons;
        }
        gui_idle(k);
    }
    gui_canvas_close(&c); k->desktop_start(DESKTOP_DISCONNECT);
    return result;
}
void app_main(const struct KernelApi* k) {
    static struct AppBoxMessage question; const char* text = question.text; int yes = -1;
    for (const char* s = k->get_command_line(); *s >= '0' && *s <= '9'; s++) number = number * 10 + (u32)(*s - '0');
    /* The service writes down who we are right after it started us. */
    for (int i = 0; i < 20; i++) {
        appbox_message(&call, APPBOX_QUESTION, ""); call.m.number = number;
        if (!appbox_call(k, &call, 5000)) break;
        if (i == 19) return;
        if (k->thread_wait) (void)k->thread_wait(0, 0, 50); else k->yield();
    }
    question = call.m;
    if (k->desktop_start && k->desktop_start(DESKTOP_STATUS) > 0) yes = window(k, &question);
    if (yes < 0) {
        while (k->read_char_nonblock()) {}               /* what was typed before the question */
        k->print("\nInstall this app?\n\n"); k->print(text); k->print("\nInstall it? Y/N: ");
        char c; do c = k->read_char(); while (c != 'y' && c != 'Y' && c != 'n' && c != 'N' && c != 27);
        yes = c == 'y' || c == 'Y'; k->print(yes ? "Y\n" : "N\n");
    }
    answer(k, (u32)yes);
}