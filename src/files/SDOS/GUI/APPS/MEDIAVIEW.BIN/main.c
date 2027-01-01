#include "viewer.h"
#include "../../CORE/GUI.BIN/gui_common.h"
#include "file_picker.h"

static void text_lines(struct GuiCanvas* c, int x, int y, int width,
                       int lines, u8 color, const char* text) {
    int columns = width / 8;
    if (columns > 120) columns = 120;
    if (columns < 1 || !text) return;
    for (int line = 0; line < lines && *text; line++) {
        char part[121]; int n = 0;
        while (*text && n < columns) part[n++] = *text++;
        part[n] = 0;
        gui_draw_text(c, x, y + line * 14, color, part);
    }
}

static u8 transparent_pixel(u8 color, u8 alpha, u32 x, u32 y) {
    u32 bg = ((x / 8U + y / 8U) & 1U) ? 102U : 153U;
    if (alpha == 255U) return color;
    u8 rgb[3]; media_palette_rgb(color, rgb);
    u32 r = (rgb[0] * alpha + bg * (255U - alpha)) / 255U;
    u32 g = (rgb[1] * alpha + bg * (255U - alpha)) / 255U;
    u32 b = (rgb[2] * alpha + bg * (255U - alpha)) / 255U;
    return media_palette(r, g, b);
}

struct LoadingView { struct GuiCanvas* canvas; struct GuiWindowFrame* window; };
static void draw(struct GuiCanvas*, const struct GuiWindowFrame*, const struct MediaViewer*);
static void loading_progress(const struct MediaViewer* m, void* context) {
    struct LoadingView* view = context;
    draw(view->canvas, view->window, m);
}

static void draw(struct GuiCanvas* c, const struct GuiWindowFrame* w,
                 const struct MediaViewer* m) {
    gui_clear(c, 0);
    gui_window_draw_frame(c, w);
    int x0 = w->x + 8, y0 = w->y + 40, bw = w->w - 16, bh = w->h - 112;
    text_lines(c, x0, w->y + 21, bw, 1, 250, m->path);
    if (m->bitmap.pixels && bw > 0 && bh > 0) {
        u32 dw, dh;
        mv_fit(m->bitmap.width, m->bitmap.height, (u32)bw, (u32)bh, &dw, &dh);
        int ox = x0 + (bw - (int)dw) / 2, oy = y0 + (bh - (int)dh) / 2;
        for (u32 y = 0; y < dh; y++) {
            u32 sy = y * m->bitmap.height / dh;
            for (u32 x = 0; x < dw; x++) {
                usize at = (usize)sy * m->bitmap.width + x * m->bitmap.width / dw;
                u8 color = m->bitmap.pixels[at];
                if (m->bitmap.alpha) color = transparent_pixel(color, m->bitmap.alpha[at], x, y);
                gui_put_pixel_abs(c, ox + (int)x, oy + (int)y, color);
            }
        }
    }
    if (m->state == MV_LOADING) {
        gui_fill_rect(c, x0, y0, bw, bh, 0);
        gui_draw_text(c, x0, y0 + 4, 250, "Opening media");
        text_lines(c, x0, y0 + 26, bw, (bh - 26) / 14, 250, m->message);
        if (m->file_size && bh >= 112) {
            u32 percent = (u32)(m->read_bytes * 100U / m->file_size);
            if (percent > 100U) percent = 100U;
            char progress[] = "File read: 000%";
            progress[11] = (char)('0' + percent / 100U);
            progress[12] = (char)('0' + percent / 10U % 10U);
            progress[13] = (char)('0' + percent % 10U);
            gui_draw_text(c, x0, y0 + bh - 20, 250, progress);
        }
    } else if (m->state == MV_ERROR) {
        gui_fill_rect(c, x0, y0, bw, bh, 0);
        gui_draw_text(c, x0, y0 + 4, 214, "Unable to open media");
        text_lines(c, x0, y0 + 26, bw, (bh - 26) / 14, 250, m->message);
    } else text_lines(c, x0, w->y + w->h - 68, bw, 3, 250, m->message);
    if (m->kind == MV_MOVIE && (m->state == MV_PLAYING || m->state == MV_PAUSED || m->state == MV_ENDED)) {
        gui_fill_rect(c, x0, w->y + w->h - 24, 96, 16, 24);
        gui_draw_text(c, x0 + 4, w->y + w->h - 21, 231,
                      m->state == MV_PLAYING ? "Pause" : m->state == MV_ENDED ? "Replay" : "Resume");
    }
    if (m->state != MV_LOADING) {
        gui_fill_rect(c, x0 + 104, w->y + w->h - 24, 96, 16, 24);
        gui_draw_text(c, x0 + 108, w->y + w->h - 21, 231, "Open...");
    }
    gui_draw_text(c, w->x + w->w - 104, w->y + w->h - 21, 245, "Esc: close");
    gui_present(c);
}

/* The command line for a file that the user chooses; 0: none. */
static int choose(struct GuiCanvas* c, const struct KernelApi* a, const char* now, char args[520]) {
    char path[512];
    return gui_open_file(a, c, "Open a picture or a video", now && *now ? now : SDOS_HOME "/pictures",
                         "png jpg jpeg webp mov mp4", path, sizeof(path)) && !assoc_quote(args, path, 520);
}

void app_main(const struct KernelApi* a) {
    if (!a || !a->desktop_start || !a->window_surface || !a->window_present ||
        !a->window_region || !a->read_char_nonblock || !a->mouse_get_state || !a->yield) {
        if (a && a->print) a->print("Media Viewer requires the desktop/window APIs.\n");
        return;
    }
    int connected = 1;
    u32 began = a->uptime_ms ? a->uptime_ms() : 0;
    for (unsigned tries = 0; tries < 10000U && connected > 0; tries++) {
        connected = a->desktop_start(DESKTOP_CONNECT);
        if (connected > 0) {
            a->yield();
            if (a->uptime_ms && (u32)(a->uptime_ms() - began) >= 5000U) break;
        }
    }
    if (connected) {
        a->desktop_start(DESKTOP_DISCONNECT);
        if (a->print) a->print("Media Viewer: desktop unavailable or startup timed out.\n");
        return;
    }
    struct GuiCanvas c;
    gui_canvas_init(&c, a, 960, 640);
    if (!c.managed || !c.fb || c.view_w < 240 || c.view_h < 180) {
        gui_canvas_close(&c); a->desktop_start(DESKTOP_DISCONNECT);
        if (a->print) a->print("Media Viewer: managed window surface unavailable.\n");
        return;
    }
    struct GuiWindowFrame w;
    gui_window_init_centered(&w, &c, 12, 12, 240, 180, "Media Viewer", 232, 24);
    w.w = gui_min_int(w.w, 960); w.h = gui_min_int(w.h, 640);
    w.x = (c.view_w - w.w) / 2; w.y = (c.view_h - w.h) / 2;
    const char* args = a->get_command_line ? a->get_command_line() : "";
    char chosen[520];
    if (!args || !*args) {
        if (!choose(&c, a, 0, chosen)) { gui_canvas_close(&c); a->desktop_start(DESKTOP_DISCONNECT); return; }
        args = chosen;
    }
    struct MediaViewer m;
    mv_zero(&m, sizeof(m));
    m.state = MV_LOADING;
    m.message = "Reading and decoding local media. Large photos may take a moment...";
    draw(&c, &w, &m);
    struct LoadingView loading = {&c, &w};
    struct MvOpenOptions options = {(u32)(w.w - 16), (u32)(w.h - 112), loading_progress, &loading};
    mv_open_ex(&m, a, args, &options);
    int dirty = 1, dragging = 0, dx = 0, dy = 0;
    u8 previous = 0;
    while (a->desktop_start(DESKTOP_EXIT_PENDING) <= 0) {
        u32 now = a->uptime_ms ? a->uptime_ms() : 0;
        char key = a->read_char_nonblock();
        int other = key == 'o' || key == 'O';
        if (key == 27 || key == 'q' || key == 'Q') break;
        if (key == ' ') { mv_movie_toggle(&m, now); dirty = 1; }
        if ((key == 'r' || key == 'R') &&
            (m.state == MV_PLAYING || m.state == MV_PAUSED || m.state == MV_ENDED)) {
            mv_movie_restart(&m, now); dirty = 1;
        }
        struct GuiMouseInput input;
        if (!gui_mouse_sample(&c, a, previous, &input)) {
            int x = input.view_x, y = input.view_y;
            if (input.left_pressed) {
                if (gui_window_hit_close_frame(x, y, &w)) break;
                if (gui_window_hit_title_frame(x, y, &w)) {
                    dragging = 1; dx = x - w.x; dy = y - w.y;
                } else if (gui_in_rect(x, y, w.x + 8, w.y + w.h - 24, 96, 16)) {
                    mv_movie_toggle(&m, now); dirty = 1;
                } else if (gui_in_rect(x, y, w.x + 112, w.y + w.h - 24, 96, 16)) other = 1;
            }
            if (!(input.buttons & MOUSE_BTN_LEFT)) dragging = 0;
            if (dragging) {
                w.x = x - dx; w.y = y - dy; gui_window_clamp_frame(&c, &w); dirty = 1;
            }
            previous = input.buttons;
        }
        if (other) {
            if (m.state == MV_PLAYING) mv_movie_toggle(&m, now);
            if (choose(&c, a, m.path, chosen)) { mv_close(&m); mv_open_ex(&m, a, chosen, &options); }
            previous = MOUSE_BTN_LEFT; dragging = 0; dirty = 1; now = a->uptime_ms ? a->uptime_ms() : 0;
        }
        if (mv_movie_step(&m, now)) dirty = 1;
        if (dirty) { draw(&c, &w, &m); dirty = 0; }
        a->yield();
    }
    mv_close(&m);
    gui_canvas_close(&c);
    a->desktop_start(DESKTOP_DISCONNECT);
}
