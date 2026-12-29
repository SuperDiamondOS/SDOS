/* The question before SDOSAppBox installs something. The service starts it as _system on the screen of
   the person who asked, with the number of the question. A window in the desktop, else text. */
#include "gui_common.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"

static struct AppBoxCall call;
static u32 number;
static void answer(const struct KernelApi* k, u32 yes) {
    appbox_message(&call, APPBOX_ANSWER, ""); call.m.number = number; call.m.index = yes;
    (void)appbox_call(k, &call, 5000);
}
static void button(struct GuiCanvas* c, int x, int y, int w, const char* text, u8 color) {
    gui_fill_rect(c, x, y, w, 26, color); gui_draw_text(c, x + 10, y + 9, 231, text);
}
static int window(const struct KernelApi* k, const char* text) {
    struct GuiCanvas c; int rc, previous = MOUSE_BTN_LEFT, dirty = 1, result = 0; u32 start = k->uptime_ms();
    do { rc = k->desktop_start(DESKTOP_CONNECT); if (rc > 0) gui_idle(k); } while (rc > 0);
    if (rc < 0) return -1;
    gui_canvas_init(&c, k, 560, 320);
    while (k->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        int no = c.view_w - 122, yes = no - 132, y = c.view_h - 38;
        /* Somebody who is typing or clicking when it appears has not read it yet. */
        int ready = k->uptime_ms() - start >= 1000;
        if (dirty) {
            gui_clear(&c, 17); gui_draw_window(&c, 0, 0, c.view_w, c.view_h, "Install this app?");
            char line[72]; int n = 0, row = 0;
            for (const char* s = text;; s++) {
                if (*s && *s != '\n' && n < 66) { line[n++] = *s; continue; }
                line[n] = 0; gui_draw_text(&c, 14, 34 + 16 * row, row ? 250 : 231, line); row++; n = 0;
                if (!*s) break;
                if (*s != '\n') line[n++] = *s;
            }
            button(&c, yes, y, 120, "Install", ready ? 28 : 240); button(&c, no, y, 110, "Cancel", 124);
            gui_present(&c); dirty = !ready;
        }
        char key = k->read_char_nonblock(); struct GuiMouseInput m;
        if (key == 27 || (ready && (key == 'n' || key == 'N'))) break;
        if (ready && (key == 'y' || key == 'Y')) { result = 1; break; }
        if (!gui_mouse_sample(&c, k, previous, &m)) {
            if (m.left_pressed && gui_in_rect(m.view_x, m.view_y, no, y, 110, 26)) break;
            if (m.left_pressed && ready && gui_in_rect(m.view_x, m.view_y, yes, y, 120, 26)) { result = 1; break; }
            previous = m.buttons;
        }
        gui_idle(k);
    }
    gui_canvas_close(&c); k->desktop_start(DESKTOP_DISCONNECT);
    return result;
}
void app_main(const struct KernelApi* k) {
    static char text[sizeof(call.m.text)]; int yes = -1;
    for (const char* s = k->get_command_line(); *s >= '0' && *s <= '9'; s++) number = number * 10 + (u32)(*s - '0');
    /* The service writes down who we are right after it started us. */
    for (int i = 0; i < 20; i++) {
        appbox_message(&call, APPBOX_QUESTION, ""); call.m.number = number;
        if (!appbox_call(k, &call, 5000)) break;
        if (i == 19) return;
        if (k->thread_wait) (void)k->thread_wait(0, 0, 50); else k->yield();
    }
    appbox_text(text, call.m.text, sizeof(text));
    if (k->desktop_start && k->desktop_start(DESKTOP_STATUS) > 0) yes = window(k, text);
    if (yes < 0) {
        while (k->read_char_nonblock()) {}               /* what was typed before the question */
        k->print("\nInstall this app?\n\n"); k->print(text); k->print("\nInstall it? Y/N: ");
        char c; do c = k->read_char(); while (c != 'y' && c != 'Y' && c != 'n' && c != 'N' && c != 27);
        yes = c == 'y' || c == 'Y'; k->print(yes ? "Y\n" : "N\n");
    }
    answer(k, (u32)yes);
}