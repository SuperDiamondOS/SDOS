/* CRASH: popup that shows an app crash report (kernel_api/crash_report.h).
   The kernel starts it with the raw report as the command line when a GUI app
   with no terminal is stopped by a CPU fault. Up/Down scroll a line, W/S a page; Esc, Enter, Q or the close button dismiss it. The text is
   shown raw so it can be copied into SYMLOOK / an issue as-is. */
#include "gui_common.h"

#define CRASH_LINES 96
#define CRASH_COLUMNS 96

static char lines[CRASH_LINES][CRASH_COLUMNS + 1];
static int line_count;

static void add_line(const char* start, int length) {
    if (line_count >= CRASH_LINES) return;
    if (length > CRASH_COLUMNS) length = CRASH_COLUMNS;
    for (int i = 0; i < length; i++) lines[line_count][i] = start[i] == '\t' ? ' ' : start[i];
    lines[line_count][length] = 0;
    line_count++;
}

/* Hard line breaks first, then wrap at the visible width. */
static void layout(const char* text, int columns) {
    line_count = 0;
    while (text && *text == '\n') text++;
    while (text && *text && line_count < CRASH_LINES) {
        const char* end = text;
        while (*end && *end != '\n') end++;
        int length = (int)(end - text);
        if (!length) add_line(text, 0);
        while (length > 0 && line_count < CRASH_LINES) {
            int take = length > columns ? columns : length;
            add_line(text, take);
            text += take; length -= take;
        }
        text = *end ? end + 1 : end;
    }
    if (!line_count) add_line("An app crashed, but no report was passed.", 41);
}

static void draw(struct GuiCanvas* c, int wx, int wy, int ww, int wh, int top, int visible) {
    gui_clear(c, 0);
    gui_fill_rect(c, 0, 0, c->view_w, c->view_h, 17);
    gui_draw_window(c, wx, wy, ww, wh, "App crashed");
    gui_fill_rect(c, wx + 6, wy + 18, ww - 12, wh - 44, 16);
    for (int i = 0; i < visible && top + i < line_count; i++) {
        const char* line = lines[top + i];
        u8 color = top + i == 0 ? 210 : (line[0] == ' ' && line[1] == ' ' && line[2] != ' ') ? 231 : 250;
        gui_draw_text(c, wx + 10, wy + 22 + i * 10, color, line);
    }
    gui_fill_rect(c, wx + ww - 70, wy + wh - 22, 60, 16, 124);
    gui_draw_text(c, wx + ww - 56, wy + wh - 18, 231, "Close");
    gui_draw_text(c, wx + 10, wy + wh - 18, 248, line_count > visible ? "Up/Down/W/S scroll, Esc closes" : "Esc or Enter closes");
    gui_fill_rect(c, wx + ww - 12, wy + 4, 8, 8, 124);
    gui_draw_text(c, wx + ww - 10, wy + 4, 231, "X");
}

void app_main(const struct KernelApi* api) {
    int view_w = GUI_DEFAULT_WIDTH, view_h = GUI_DEFAULT_HEIGHT;
    struct GuiCanvas canvas;
    const char* report = api->get_command_line ? api->get_command_line() : 0;
    if (!api->video_set_mode || !api->mouse_get_state || !api->read_char_nonblock) {
        if (report) api->print(report);
        return;
    }
    gui_load_resolution(api, &view_w, &view_h);
    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        if (report) api->print(report);
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    gui_sync_mouse_bounds(&canvas);
    int ww = canvas.view_w - 40, wh = canvas.view_h - 40;
    if (ww > 8 * CRASH_COLUMNS + 24) ww = 8 * CRASH_COLUMNS + 24;
    int wx = (canvas.view_w - ww) / 2, wy = (canvas.view_h - wh) / 2;
    int columns = (ww - 20) / 8, visible = (wh - 50) / 10;
    if (columns > CRASH_COLUMNS) columns = CRASH_COLUMNS;
    if (visible < 1) visible = 1;
    layout(report, columns);
    int top = 0, running = 1, prev_left = 0;
    int mouse_x = canvas.screen_w / 2, mouse_y = canvas.screen_h / 2;
    while (running) {
        struct GuiMouseInput mouse;
        if (gui_mouse_sample(&canvas, api, prev_left ? MOUSE_BTN_LEFT : 0, &mouse) == 0) {
            int left = (mouse.buttons & MOUSE_BTN_LEFT) != 0;
            mouse_x = mouse.screen_x; mouse_y = mouse.screen_y;
            if (left && !prev_left) {
                if (gui_in_rect(mouse.view_x, mouse.view_y, wx + ww - 12, wy + 4, 8, 8) ||
                    gui_in_rect(mouse.view_x, mouse.view_y, wx + ww - 70, wy + wh - 22, 60, 16)) running = 0;
            }
            prev_left = left;
        }
        char key = api->read_char_nonblock();
        int max_top = line_count > visible ? line_count - visible : 0;
        if (key == KEY_UP && top > 0) top--;
        else if (key == KEY_DOWN && top < max_top) top++;
        else if (key == 'w' || key == 'W') top = top > visible ? top - visible : 0;
        else if (key == 's' || key == 'S') top = top + visible < max_top ? top + visible : max_top;
        else if (key == 27 || key == '\n' || key == '\r' || key == 'q' || key == 'Q') running = 0;
        draw(&canvas, wx, wy, ww, wh, top, visible);
        gui_draw_mouse(&canvas, mouse_x, mouse_y);
        gui_present(&canvas);
        gui_idle(api);
    }
    gui_canvas_close(&canvas);
}
