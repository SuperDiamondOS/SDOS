#include "gui_common.h"

static int is_leap(int year_full) {
    return (year_full % 4) == 0;
}

static int dim(int y, int m) {
    static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2) {
        return is_leap(y) ? 29 : 28;
    }
    return dm[m - 1];
}

static u32 to_epoch_2000(const struct RtcDateTime* t) {
    int y = 2000 + t->year;
    int m;
    int yy;
    u32 days = 0;

    for (yy = 2000; yy < y; yy++) {
        days += is_leap(yy) ? 366U : 365U;
    }
    for (m = 1; m < (int)t->month; m++) {
        days += (u32)dim(y, m);
    }
    days += (u32)t->day - 1U;
    return days * 86400U + (u32)t->hour * 3600U + (u32)t->minute * 60U + (u32)t->second;
}

static void from_epoch_2000(u32 sec, struct RtcDateTime* t) {
    int y = 2000;
    int m = 1;
    u32 days = sec / 86400U;

    sec %= 86400U;

    while (days >= (u32)(is_leap(y) ? 366 : 365)) {
        days -= (u32)(is_leap(y) ? 366 : 365);
        y++;
    }
    while (days >= (u32)dim(y, m)) {
        days -= (u32)dim(y, m);
        m++;
    }

    t->year = (u8)(y - 2000);
    t->month = (u8)m;
    t->day = (u8)(days + 1U);
    t->hour = (u8)(sec / 3600U);
    sec %= 3600U;
    t->minute = (u8)(sec / 60U);
    t->second = (u8)(sec % 60U);
}

static void put2(char* out, u8 v) {
    out[0] = (char)('0' + (v / 10));
    out[1] = (char)('0' + (v % 10));
}

static void fmt_time(const struct RtcDateTime* t, char out[20]) {
    put2(out + 0, t->year);
    out[2] = '/';
    put2(out + 3, t->month);
    out[5] = '/';
    put2(out + 6, t->day);
    out[8] = ' ';
    put2(out + 9, t->hour);
    out[11] = ':';
    put2(out + 12, t->minute);
    out[14] = ':';
    put2(out + 15, t->second);
    out[17] = 0;
}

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

static void draw_line(struct GuiCanvas* c, int x0, int y0, int x1, int y1, u8 color) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    int steps = gui_abs_int(dx);
    int i;

    if (gui_abs_int(dy) > steps) {
        steps = gui_abs_int(dy);
    }
    if (steps == 0) {
        gui_fill_rect(c, x0, y0, 1, 1, color);
        return;
    }

    for (i = 0; i <= steps; i++) {
        int x = x0 + (dx * i) / steps;
        int y = y0 + (dy * i) / steps;
        gui_fill_rect(c, x, y, 1, 1, color);
    }
}

static void draw_clock_face(struct GuiCanvas* c, int cx, int cy, int r, const struct RtcDateTime* t) {
    static const int ring_x[12] = {0, 5, 9, 10, 9, 5, 0, -5, -9, -10, -9, -5};
    static const int ring_y[12] = {-10, -9, -5, 0, 5, 9, 10, 9, 5, 0, -5, -9};
    int i;
    int sec_idx = (int)(t->second / 5U) % 12;
    int min_idx = (int)(t->minute / 5U) % 12;
    int hour_idx = (int)(((t->hour % 12U) * 60U + t->minute) / 60U) % 12;

    for (i = 0; i < 12; i++) {
        int x = cx + (ring_x[i] * r) / 10;
        int y = cy + (ring_y[i] * r) / 10;
        gui_fill_rect(c, x, y, 2, 2, 223);
    }

    draw_line(c, cx, cy, cx + (ring_x[hour_idx] * (r - 5)) / 10, cy + (ring_y[hour_idx] * (r - 5)) / 10, 196);
    draw_line(c, cx, cy, cx + (ring_x[min_idx] * (r - 2)) / 10, cy + (ring_y[min_idx] * (r - 2)) / 10, 46);
    draw_line(c, cx, cy, cx + (ring_x[sec_idx] * r) / 10, cy + (ring_y[sec_idx] * r) / 10, 231);
    gui_fill_rect(c, cx - 1, cy - 1, 3, 3, 231);
}

static void draw_ui(struct GuiCanvas* c, int wx, int wy, int ww, int wh, const struct RtcDateTime* show, const char* status) {
    int cx;
    int cy;
    char ts[20];

    gui_clear(c, 0);
    gui_fill_rect(c, 0, 0, c->view_w, c->view_h, 17);
    gui_draw_window(c, wx, wy, ww, wh, "GUI CLOCK");

    cx = wx + ww / 2;
    cy = wy + 68;

    draw_clock_face(c, cx, cy, 24, show);
    fmt_time(show, ts);

    gui_draw_text(c, wx + 22, wy + 100, 151, ts);
    gui_fill_rect(c, wx + 8, wy + 116, 24, 14, 60);
    gui_draw_text(c, wx + 13, wy + 119, 231, "-m");
    gui_fill_rect(c, wx + 36, wy + 116, 24, 14, 60);
    gui_draw_text(c, wx + 41, wy + 119, 231, "+m");
    gui_fill_rect(c, wx + 66, wy + 116, 24, 14, 60);
    gui_draw_text(c, wx + 71, wy + 119, 231, "-h");
    gui_fill_rect(c, wx + 94, wy + 116, 24, 14, 60);
    gui_draw_text(c, wx + 99, wy + 119, 231, "+h");
    gui_fill_rect(c, wx + 126, wy + 116, 36, 14, 34);
    gui_draw_text(c, wx + 136, wy + 119, 231, "SAVE");
    gui_fill_rect(c, wx + 166, wy + 116, 40, 14, 52);
    gui_draw_text(c, wx + 172, wy + 119, 231, "RESET");
    gui_fill_rect(c, wx + 210, wy + 116, 38, 14, 124);
    gui_draw_text(c, wx + 218, wy + 119, 231, "CLOSE");
    gui_fill_rect(c, wx + ww - 12, wy + 4, 8, 8, 124);
    gui_draw_text(c, wx + ww - 10, wy + 4, 231, "X");

    gui_draw_text(c, wx + 8, wy + wh - 14, 229, "Arrows adjust, S save, R reset, Q close");
    if (status && status[0]) {
        gui_draw_text(c, wx + 8, wy + wh - 24, 196, status);
    }
}

void app_main(const struct KernelApi* api) {
    int view_w = GUI_DEFAULT_WIDTH;
    int view_h = GUI_DEFAULT_HEIGHT;
    int mouse_x = GUI_DEFAULT_WIDTH / 2;
    int mouse_y = GUI_DEFAULT_HEIGHT / 2;
    int prev_left = 0;
    int offset_sec = 0;
    int running = 1;
    char status[32];
    struct GuiCanvas canvas;
    int wx = 22;
    int wy = 14;
    int ww;
    int wh;
    int dragging = 0;
    int drag_off_x = 0;
    int drag_off_y = 0;

    if (!api->rtc_get_time || !api->video_set_mode ||
        !api->mouse_get_state || !api->read_char_nonblock) {
        api->print("GUI CLOCK APIs unavailable.\n");
        return;
    }

    status[0] = 0;
    gui_load_resolution(api, &view_w, &view_h);
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 44;
    wh = canvas.view_h - 28;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);

    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        gui_canvas_close(&canvas);
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 44;
    wh = canvas.view_h - 28;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    gui_sync_mouse_bounds(&canvas);
    mouse_x = canvas.screen_w / 2;
    mouse_y = canvas.screen_h / 2;

    while (running) {
        struct RtcDateTime now;
        struct RtcDateTime show;
        int signed_time;
        char key;
        struct GuiMouseInput mouse_input;

        if (api->rtc_get_time(&now) != 0) {
            string_copy(status, "RTC read failed.", sizeof(status));
            running = 0;
            continue;
        }

        signed_time = (int)to_epoch_2000(&now) + offset_sec;
        if (signed_time < 0) {
            signed_time = 0;
        }
        from_epoch_2000((u32)signed_time, &show);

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
                } else if (gui_in_rect(rel_x, rel_y, wx + 8, wy + 116, 24, 14)) {
                    offset_sec -= 60;
                } else if (gui_in_rect(rel_x, rel_y, wx + 36, wy + 116, 24, 14)) {
                    offset_sec += 60;
                } else if (gui_in_rect(rel_x, rel_y, wx + 66, wy + 116, 24, 14)) {
                    offset_sec -= 3600;
                } else if (gui_in_rect(rel_x, rel_y, wx + 94, wy + 116, 24, 14)) {
                    offset_sec += 3600;
                } else if (gui_in_rect(rel_x, rel_y, wx + 126, wy + 116, 36, 14)) {
                    if (api->rtc_set_time && api->rtc_set_time(&show) == 0) {
                        offset_sec = 0;
                        string_copy(status, "Saved RTC.", sizeof(status));
                    } else {
                        string_copy(status, "Save failed.", sizeof(status));
                    }
                } else if (gui_in_rect(rel_x, rel_y, wx + 166, wy + 116, 40, 14)) {
                    offset_sec = 0;
                    string_copy(status, "Offset reset.", sizeof(status));
                } else if (gui_in_rect(rel_x, rel_y, wx + 210, wy + 116, 38, 14)) {
                    running = 0;
                }
            }
            prev_left = left_down;
        }

        key = api->read_char_nonblock();
        if (key == KEY_LEFT) {
            offset_sec -= 60;
        } else if (key == KEY_RIGHT) {
            offset_sec += 60;
        } else if (key == KEY_UP) {
            offset_sec -= 3600;
        } else if (key == KEY_DOWN) {
            offset_sec += 3600;
        } else if (key == 's' || key == 'S') {
            if (api->rtc_set_time && api->rtc_set_time(&show) == 0) {
                offset_sec = 0;
                string_copy(status, "Saved RTC.", sizeof(status));
            } else {
                string_copy(status, "Save failed.", sizeof(status));
            }
        } else if (key == 'r' || key == 'R') {
            offset_sec = 0;
            string_copy(status, "Offset reset.", sizeof(status));
        } else if (key == 'q' || key == 'Q' || key == 27) {
            running = 0;
        }

        draw_ui(&canvas, wx, wy, ww, wh, &show, status);
        gui_draw_mouse(&canvas, mouse_x, mouse_y);
        gui_present(&canvas);
        gui_idle(api);
    }
    gui_canvas_close(&canvas);
}
