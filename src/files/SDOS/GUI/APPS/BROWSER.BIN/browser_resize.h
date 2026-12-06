/* Included by browser_script.h after the page-local JS state. */
static void js_relayout(void);
static int browser_resize_width;

static int browser_viewport_width(void) {
    return g_ui_ww ? gui_max_int(1, *g_ui_ww - 29) :
           browser_resize_width ? browser_resize_width : (int)g_layout_columns * 8;
}

static void browser_resize_viewport(int width, int height) {
    width = gui_max_int(1, width);
    height = gui_max_int(1, height);
    int changed = css_view_width != width || g_css_view_height != height;
    browser_resize_width = width;
    g_layout_columns = (usize)gui_max_int(1, width / 8);
    if (g_layout_columns >= BROWSER_LINE_CHARS) g_layout_columns = BROWSER_LINE_CHARS - 1;
    css_view_width = css_containing_w = width;
    g_css_view_height = css_containing_h = height;
    if (!changed) return;
    js_dirty = 1;
    if (js) {
        double dimensions[] = {width, height};
        if (js->call("__resize", "", dimensions, 2, 0, 0)) js_log_error();
    }
    js_relayout();
    usize maximum = browser_max_scroll(gui_max_int(1, height / 9));
    if (g_scroll > maximum) g_scroll = maximum;
    browser_paint_invalidate(1);
}

static int browser_resize_desktop(struct GuiCanvas* canvas, int* task,
                                  int* x, int* y, int* width, int* height) {
    const struct KernelApi* api = canvas->api;
    if (!canvas->managed || !api->desktop_control || !api->proc_getpid) return 0;
    int pid = api->proc_getpid();
    struct DeskWindow window = {.task = *task};
    if (*task < 0 || api->desktop_control(DESK_WINDOW, &window, sizeof(window)) || window.pid != pid) {
        window.task = 0;
        for (;;) {
            if (api->desktop_control(DESK_WINDOW_LIST, &window, sizeof(window))) return 0;
            if (window.pid == pid) break;
            if (window.task < 0 || window.task == 2147483647) return 0;
            window.task++;
        }
        *task = window.task;
    }
    if (window.w < 1 || window.h < 1) return 0;
    int w = gui_min_int(window.w, canvas->view_w);
    int h = gui_min_int(window.h, canvas->view_h);
    if (*x == 0 && *y == 0 && *width == w && *height == h) return 0;
    *x = *y = 0; *width = w; *height = h;
    /* Surfaces keep their original stride. Register a 1:1 source rectangle. */
    if (api->window_region) api->window_region(0, 0, w, h);
    browser_resize_viewport(w - 29, h - 58 - browser_tab_row_height);
    browser_paint_invalidate(1);
    return 1;
}

enum { BROWSER_RESIZE_LEFT = 1, BROWSER_RESIZE_RIGHT = 2,
       BROWSER_RESIZE_TOP = 4, BROWSER_RESIZE_BOTTOM = 8 };
struct BrowserResizeDrag { int edges, mx, my, x, y, w, h; };

static int browser_resize_edges(int mx, int my, int x, int y, int w, int h) {
    if (!gui_in_rect(mx, my, x, y, w, h) || gui_window_hit_close(mx, my, x, y, w)) return 0;
    int edge = 0;
    if (mx < x + 4) edge |= BROWSER_RESIZE_LEFT;
    if (mx >= x + w - 4) edge |= BROWSER_RESIZE_RIGHT;
    if (my < y + 4) edge |= BROWSER_RESIZE_TOP;
    if (my >= y + h - 4) edge |= BROWSER_RESIZE_BOTTOM;
    if (my >= y + h - 12) {
        if (mx < x + 12) edge |= BROWSER_RESIZE_LEFT | BROWSER_RESIZE_BOTTOM;
        if (mx >= x + w - 12) edge |= BROWSER_RESIZE_RIGHT | BROWSER_RESIZE_BOTTOM;
    }
    return edge;
}

static int browser_resize_pointer(struct GuiCanvas* canvas, struct BrowserResizeDrag* drag,
                                  int mx, int my, int left, int previous,
                                  int* x, int* y, int* width, int* height) {
    if (canvas->managed) return 0;
    if (!left) { int handled = drag->edges != 0; drag->edges = 0; return handled; }
    if (!previous) {
        int edges = browser_resize_edges(mx, my, *x, *y, *width, *height);
        if (edges) *drag = (struct BrowserResizeDrag){edges, mx, my, *x, *y, *width, *height};
    }
    if (!drag->edges) return 0;
    int x0 = drag->x, y0 = drag->y, x1 = x0 + drag->w, y1 = y0 + drag->h;
    int min_w = gui_min_int(240, canvas->view_w), min_h = gui_min_int(120, canvas->view_h);
    if (drag->edges & BROWSER_RESIZE_LEFT) x0 = gui_max_int(0, gui_min_int(x1 - min_w, drag->x + mx - drag->mx));
    if (drag->edges & BROWSER_RESIZE_RIGHT) x1 = gui_min_int(canvas->view_w, gui_max_int(x0 + min_w, drag->x + drag->w + mx - drag->mx));
    if (drag->edges & BROWSER_RESIZE_TOP) y0 = gui_max_int(0, gui_min_int(y1 - min_h, drag->y + my - drag->my));
    if (drag->edges & BROWSER_RESIZE_BOTTOM) y1 = gui_min_int(canvas->view_h, gui_max_int(y0 + min_h, drag->y + drag->h + my - drag->my));
    if (*x != x0 || *y != y0 || *width != x1 - x0 || *height != y1 - y0) {
        *x = x0; *y = y0; *width = x1 - x0; *height = y1 - y0;
        browser_resize_viewport(*width - 29, *height - 58 - browser_tab_row_height);
        browser_paint_invalidate(1);
    }
    return 1;
}
