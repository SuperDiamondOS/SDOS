/* The questions of SDOSAppBox: may this be installed, may this app use that. The service starts it as
   _system on the screen of the person who is asked, with the number of the question. A window in the
   desktop, else text. After "Install" the window stays and shows the progress. */
#include "gui_common.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
#include "desktop_api.h"
#include "../../GUI/APPS/BROWSER.BIN/browser_image.h"

static const struct KernelApi* k;
static struct AppBoxCall call;
static struct AppBoxMessage question;
static u32 number;
static int answer(u32 yes) {
    appbox_message(&call, APPBOX_ANSWER, ""); call.m.number = number; call.m.index = yes;
    return appbox_call(k, &call, 5000);
}
#define ICON 48
#define LINE 36                 /* letters in a line of the notes */
static int width = 320, height;
static struct GuiCanvas c;
static struct BrowserBitmap icon;
static void button(int x, int y, int w, const char* text, u8 color) {
    int n = 0; while (text[n]) n++;
    gui_fill_rect(&c, x, y, w, 28, color); gui_draw_text(&c, x + (w - n * 8) / 2, y + 10, 231, text);
}
static void icon_load(const char* path) {
    usize size = 0, n = 0; u8* data;
    if (!path[0] || !k->lib_open || k->fs_get_file_size(path, &size) || size < 8 || size > 262144 || !(data = k->mem_alloc(size))) return;
    if (!k->fs_read_file(path, data, size, &n) && n == size) {
        const char* lib = data[0] == 137 ? "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB" : data[0] == 255 ? "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB" : 0;
        int h = lib ? k->lib_open(lib) : 0;
        if (h > 0) {
            int (*decode)(const struct KernelApi*, const u8*, usize, u32, u32, struct BrowserBitmap*) = (void*)k->lib_get_export(h, "image_decode_scaled");
            if (!decode || decode(k, data, size, ICON, ICON, &icon) || !icon.width || !icon.height) icon.pixels = 0;
            k->lib_close(h);
        }
    }
    k->mem_free(data);
}
static void icon_draw(int x, int y, const char* name) {
    const struct BrowserBitmap* b = &icon;
    if (!b->pixels) {           /* none: its first letter */
        char letter[2] = {(u8)name[0] < 128 ? name[0] : '*', 0};
        gui_fill_rect(&c, x, y, ICON, ICON, 60); gui_draw_text_scaled(&c, x + 12, y + 12, 231, letter, 3); return;
    }
    for (int row = 0; row < ICON; row++) for (int col = 0; col < ICON; col++) {
        usize p = (usize)((u32)row * b->height / ICON) * b->width + (u32)col * b->width / ICON;
        if (!b->alpha || b->alpha[p] >= 128) gui_put_pixel_abs(&c, x + col, y + row, b->pixels[p]);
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
/* Draws (or only counts) the lines of a text. */
static int notes(int draw, int y, int rows, const char* s) {
    while (*s) {
        char line[LINE + 1]; int n = 0, end;
        while (s[n] && s[n] != '\n' && n < LINE) { line[n] = s[n]; n++; }
        end = n; if (n == LINE && s[n] && s[n] != '\n' && s[n] != ' ') { while (end && s[end - 1] != ' ') end--; if (!end) end = n; }
        line[end] = 0; if (draw) gui_draw_text(&c, 16, y + 13 * rows, 220, line);
        rows++; s += end; while (*s == ' ') s++; if (*s == '\n') s++;
    }
    return rows;
}
static int window_open(const char* name) {
    struct DeskRect r = {0, 0, width, height}; static struct DeskLabel label; int rc;
    do { rc = k->desktop_start(DESKTOP_CONNECT); if (rc > 0) gui_idle(k); } while (rc > 0);
    if (rc < 0) return -1;
    if (k->desktop_control) (void)k->desktop_control(DESK_SURFACE_SIZE, &r, sizeof(r));
    gui_canvas_init(&c, k, width, height);
    appbox_text(label.name, name, sizeof(label.name));
    if (k->desktop_control) (void)k->desktop_control(DESK_LABEL, &label, sizeof(label));
    return 0;
}
static void window_close(void) { gui_canvas_close(&c); k->desktop_start(DESKTOP_DISCONNECT); }
/* The icon on the left, the name and a line beside it, then the notes. */
static void head(const char* title, const char* line) {
    char name[64]; int letters = 0, room = (width - 94) / 8;
    appbox_text(name, question.name, sizeof(name)); while (name[letters]) letters++;
    int big = letters <= room / 2; if (letters > room) { name[room - 2] = name[room - 1] = '.'; name[room] = 0; }
    gui_clear(&c, 17); gui_draw_window(&c, 0, 0, width, height, title);
    icon_draw(16, 24, question.name);
    if (big) gui_draw_text_scaled(&c, 78, 28, 231, name, 2); else gui_draw_text(&c, 78, 32, 231, name);
    gui_draw_text(&c, 78, 54, 250, line);
    (void)notes(1, 82, notes(1, 82, 0, question.args), question.path);
}
/* Two buttons. 1 the first, 0 the second, 2 closed. */
static int choose(const char* title, const char* line, const char* yes, const char* no, int y) {
    int previous = MOUSE_BTN_LEFT, dirty = 1, half = (width - 40) / 2; u32 start = k->uptime_ms();
    char yes_key = (char)(yes[0] + 32), no_key = (char)(no[0] + 32);
    while (k->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        /* Somebody who is typing or clicking when it appears has not read it yet. */
        if (k->desktop_control && !k->desktop_control(DESK_FOCUSED, 0, 0)) { start = k->uptime_ms(); dirty = 1; }      /* nor while another window is in front */
        int ready = k->uptime_ms() - start >= 1000;
        if (dirty) {
            head(title, line); button(16, y, half, yes, ready ? 28 : 240); button(24 + half, y, half, no, 124);
            gui_present(&c); dirty = !ready;
        }
        char key = k->read_char_nonblock(); struct GuiMouseInput in;
        if (key == 27) return 2;
        if (ready && (key == 'n' || key == 'N' || key == no_key || key == no[0])) return 0;
        if (ready && (key == 'y' || key == 'Y' || key == yes_key || key == yes[0])) return 1;
        if (!gui_mouse_sample(&c, k, (u8)previous, &in)) {
            if (in.left_pressed && ready && gui_in_rect(in.view_x, in.view_y, 24 + half, y, half, 28)) return 0;
            if (in.left_pressed && ready && gui_in_rect(in.view_x, in.view_y, 16, y, half, 28)) return 1;
            previous = in.buttons;
        }
        gui_idle(k);
    }
    return 2;
}
/* The bar is where the buttons were. 0: installed, else the reason is in call.m.text. */
static int progress(const char* line, int y) {
    u32 at = 0, shown = 0xffffffffU, asked = k->uptime_ms(); int full = width - 32;
    while (k->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        if (at != shown) {
            head("Installing", line); gui_draw_text(&c, 16, y, 231, at < 1000 ? "Installing..." : "Installed");
            gui_fill_rect(&c, 16, y + 14, full, 12, 240); gui_fill_rect(&c, 16, y + 14, (int)((u32)full * at / 1000), 12, 34);
            gui_present(&c); shown = at;
        }
        if (at >= 1000) { u32 start = k->uptime_ms(); while (k->uptime_ms() - start < 700) gui_idle(k); return 0; }
        (void)k->read_char_nonblock(); gui_idle(k);
        if (k->uptime_ms() - asked < 100) continue;
        appbox_message(&call, APPBOX_PROGRESS, ""); call.m.number = number;
        int rc = appbox_call(k, &call, 1000); asked = k->uptime_ms();
        if (rc == APPBOX_BUSY) continue;                     /* it writes and has no time to answer */
        if (rc) { appbox_text(call.m.text, "SDOSAppBox stopped. Look at APPBOX LIST whether the app is there.", sizeof(call.m.text)); return -1; }
        if (call.m.flags && call.m.text[0]) return -1;
        if (call.m.index > at || call.m.flags) at = call.m.flags ? 1000 : call.m.index;
    }
    return 0;
}
static void failed(const char* text) {
    static char why[512]; int previous = MOUSE_BTN_LEFT;
    appbox_text(why, text, sizeof(why)); question.args[0] = question.path[0] = 0;
    int y = 82 + 13 * notes(0, 0, 0, why) + 8; height = y + 40;
    if (window_open("Install")) return;
    head("Not installed", ""); (void)notes(1, 82, 0, why); button(width / 2 - 50, y, 100, "Close", 240); gui_present(&c);
    while (k->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        char key = k->read_char_nonblock(); struct GuiMouseInput in;
        if (key == 27 || key == '\r' || key == '\n') break;
        if (!gui_mouse_sample(&c, k, (u8)previous, &in)) {
            if (in.left_pressed && gui_in_rect(in.view_x, in.view_y, width / 2 - 50, y, 100, 28)) break;
            previous = in.buttons;
        }
        gui_idle(k);
    }
    window_close();
}
/* Asks, answers and shows what follows. -1: there is no window. */
static int window(void) {
    char line[64]; int permission = (question.flags & 1) != 0, n = 0;
    if (permission) {
        appbox_text(line, "is requesting ", sizeof(line)); while (line[n]) n++;
        appbox_text(line + n, question.key, sizeof(line) - (usize)n); while (line[n]) n++;
        if (94 + 8 * n > width) width = 94 + 8 * n;
    } else size_text(line, question.index);
    int rows = notes(0, 0, notes(0, 0, 0, question.args), question.path), y = 82 + (rows ? 13 * rows + 8 : 0); height = y + 40;
    if (window_open(permission ? "Permission" : "Install")) return -1;
    icon_load(question.icon);
    int yes = permission ? choose("Permission", line, "Grant", "Deny", y) : choose("Install this app?", line, "Install", "Cancel", y);
    if (permission || yes != 1) { window_close(); (void)answer((u32)yes); return 0; }
    int rc = answer(1);
    if (!rc) rc = progress(line, y); else appbox_text(call.m.text, "The question was withdrawn.", sizeof(call.m.text));
    window_close(); if (rc) failed(call.m.text);
    return 0;
}
void app_main(const struct KernelApi* api) {
    k = api;
    for (const char* s = k->get_command_line(); *s >= '0' && *s <= '9'; s++) number = number * 10 + (u32)(*s - '0');
    /* The service writes down who we are right after it started us. */
    for (int i = 0; i < 20; i++) {
        appbox_message(&call, APPBOX_QUESTION, ""); call.m.number = number;
        if (!appbox_call(k, &call, 5000)) break;
        if (i == 19) return;
        if (k->thread_wait) (void)k->thread_wait(0, 0, 50); else k->yield();
    }
    question = call.m;
    if (k->desktop_start && k->desktop_start(DESKTOP_STATUS) > 0 && !window()) return;
    while (k->read_char_nonblock()) {}                   /* what was typed before the question */
    if (question.flags & 1) {
        k->print("\n"); k->print(question.name); k->print("\nis requesting "); k->print(question.key); k->print(" ("); k->print(question.args); k->print(")\n\nGrant it? Y/N: ");
    } else { k->print("\nInstall this app?\n\n"); k->print(question.text); k->print("\nInstall it? Y/N: "); }
    char key; do key = k->read_char(); while (key != 'y' && key != 'Y' && key != 'n' && key != 'N' && key != 27);
    int yes = key == 'y' || key == 'Y'; k->print(yes ? "Y\n" : "N\n");
    (void)answer(yes ? 1 : key == 27 ? 2 : 0);
}
