#include "gui_common.h"

#define BOOT_FLAG_PATH "/SDOS/BOOTFLAG"
#define BOOT_FLAG_VALUE "MEMTEST"

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;
    if (max_len == 0) {
        return;
    }
    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void clamp_window(int* x, int* y, int w, int h, int vw, int vh) {
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x + w > vw) {
        *x = vw - w;
    }
    if (*y + h > vh) {
        *y = vh - h;
    }
}

static void draw_ui(struct GuiCanvas* c, int wx, int wy, int ww, int wh, const char* status) {

    gui_clear(c, 0);
    gui_fill_rect(c, 0, 0, c->view_w, c->view_h, 17);
    gui_draw_window(c, wx, wy, ww, wh, "GUI MEMTEST");
    gui_draw_text(c, wx + 8, wy + 20, 223, "Writes /SDOS/BOOTFLAG=MEMTEST");
    gui_draw_text(c, wx + 8, wy + 30, 223, "Then reboots into boot-time memory test.");

    gui_fill_rect(c, wx + 12, wy + 52, 102, 16, 34);
    gui_draw_text(c, wx + 21, wy + 56, 231, "RUN MEMTEST");
    gui_fill_rect(c, wx + 124, wy + 52, 46, 16, 124);
    gui_draw_text(c, wx + 136, wy + 56, 231, "CLOSE");
    gui_fill_rect(c, wx + ww - 12, wy + 4, 8, 8, 124);
    gui_draw_text(c, wx + ww - 10, wy + 4, 231, "X");

    gui_draw_text(c, wx + 8, wy + wh - 22, 229, "Click RUN or press ENTER. Q/ESC closes.");
    gui_draw_text(c, wx + 8, wy + wh - 12, 196, status && status[0] ? status : "Ready.");
}

void app_main(const struct KernelApi* api) {
    int view_w = GUI_DEFAULT_WIDTH;
    int view_h = GUI_DEFAULT_HEIGHT;
    int mouse_x = GUI_DEFAULT_WIDTH / 2;
    int mouse_y = GUI_DEFAULT_HEIGHT / 2;
    int prev_left = 0;
    int running = 1;
    char status[64];
    struct GuiCanvas canvas;
    int wx = 24;
    int wy = 30;
    int ww;
    int wh;
    int dragging = 0;
    int drag_off_x = 0;
    int drag_off_y = 0;

    if (!api->video_set_mode || !api->mouse_get_state || !api->read_char_nonblock) {
        api->print("GUI MEMTEST APIs unavailable.\n");
        return;
    }

    status[0] = 0;
    gui_load_resolution(api, &view_w, &view_h);
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 48;
    wh = canvas.view_h - 60;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        gui_canvas_close(&canvas);
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 48;
    wh = canvas.view_h - 60;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    gui_sync_mouse_bounds(&canvas);
    mouse_x = canvas.screen_w / 2;
    mouse_y = canvas.screen_h / 2;

    while (running) {
        char key = api->read_char_nonblock();
        struct GuiMouseInput mouse_input;
        int run_action = 0;

        if (gui_mouse_sample(&canvas, api,
                             prev_left ? MOUSE_BTN_LEFT : 0,
                             &mouse_input) == 0) {
            int rel_x = mouse_input.view_x;
            int rel_y = mouse_input.view_y;
            int left_down = (mouse_input.buttons & MOUSE_BTN_LEFT) != 0;
            mouse_x = mouse_input.screen_x;
            mouse_y = mouse_input.screen_y;

            if (left_down && !prev_left && gui_in_rect(rel_x, rel_y, wx + 2, wy + 2, ww - 4, 12)) {
                dragging = 1;
                drag_off_x = rel_x - wx;
                drag_off_y = rel_y - wy;
            } else if (!left_down) {
                dragging = 0;
            }

            if (dragging) {
                wx = rel_x - drag_off_x;
                wy = rel_y - drag_off_y;
                clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
            }

            if (left_down && !prev_left) {
                if (gui_in_rect(rel_x, rel_y, wx + ww - 12, wy + 4, 8, 8)) {
                    running = 0;
                } else if (gui_in_rect(rel_x, rel_y, wx + 12, wy + 52, 102, 16)) {
                    run_action = 1;
                } else if (gui_in_rect(rel_x, rel_y, wx + 124, wy + 52, 46, 16)) {
                    running = 0;
                }
            }
            prev_left = left_down;
        }

        if (key == '\n') {
            run_action = 1;
        } else if (key == 'q' || key == 'Q' || key == 27) {
            running = 0;
        }

        if (run_action) {
            if (!api->fs_write_file || api->fs_write_file(BOOT_FLAG_PATH, BOOT_FLAG_VALUE, 7) != 0) {
                string_copy(status, "Failed to write /SDOS/BOOTFLAG.", sizeof(status));
            } else if (api->power_reboot) {
                string_copy(status, "Rebooting...", sizeof(status));
                draw_ui(&canvas, wx, wy, ww, wh, status);
                gui_draw_mouse(&canvas, mouse_x, mouse_y);
                gui_present(&canvas);
                api->power_reboot();
            } else {
                string_copy(status, "Reboot API unavailable.", sizeof(status));
            }
        }

        draw_ui(&canvas, wx, wy, ww, wh, status);
        gui_draw_mouse(&canvas, mouse_x, mouse_y);
        gui_present(&canvas);
        gui_idle(api);
    }
    gui_canvas_close(&canvas);
}
