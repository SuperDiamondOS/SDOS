#ifndef SDOS_BROWSER_DEVTOOLS_H
#define SDOS_BROWSER_DEVTOOLS_H

/* Include after gui_common.h; no browser/JS globals or string helpers required.
   bd_init(api, evalfn): 0 on success, -1 on OOM/invalid allocator. The synchronous
   void evalfn(const char*) borrows source only for the call, evaluates PAGE JS,
   and reports results/errors with bd_log("result"/"error", text). No JS values
   or KernelApi pointers are exposed to the page. Call shutdown only on browser
   exit, not navigation. All records/history are volatile, bounded heap data.

   bd_draw and bd_pointer both use absolute VIEW coordinates (not framebuffer
   pixels or page-relative coordinates). draw records the panel's outer rect;
   pointer translates internally. Main owns Ctrl+F12, capture/focus and repaint.
   While open, send KeyboardEvent to bd_key BEFORE any page/JS input handling.
   bd_key/char consume all keys while open, including the Escape that closes it.
   Network bytes are cumulative; id 0 means unavailable. Errors are plain
   diagnostic text, NEVER request/response headers or credentials. URL userinfo
   is removed; user-requested query tokens remain visible. No disk writes.
*/
/* ~2 MiB of heap while the browser runs: 1000 console entries keep the whole
   of a busy page load (and browser-internal messages) instead of the last 64. */
#define BD_LOG_COUNT 1000
#define BD_NET_COUNT 256
#define BD_TEXT_CAP 512
#define BD_LOG_TEXT_CAP 2048
#define BD_URL_CAP 512
#define BD_HISTORY_COUNT 16
#define BD_LINE_H 10
#define BD_BODY_Y 20

/* rows caches the wrapped height at rows_cols columns (0 = not measured). */
struct BdLog { char level[16], text[BD_LOG_TEXT_CAP]; int rows, rows_cols; };
struct BdRequest {
    u32 id, started, elapsed;
    usize bytes;
    int status, done;
    char url[BD_URL_CAP], error[160];
};
struct BdState {
    const struct KernelApi* api;
    void (*eval)(const char*);
    struct BdLog logs[BD_LOG_COUNT];
    struct BdRequest requests[BD_NET_COUNT];
    char history[BD_HISTORY_COUNT][BD_TEXT_CAP];
    char input[BD_TEXT_CAP], draft[BD_TEXT_CAP];
    char log_scratch[BD_LOG_TEXT_CAP + 20];
    int log_head, log_count, log_scroll;
    int net_head, net_count, net_scroll, selected, detail_scroll;
    int history_head, history_count, history_pos;
    int length, cursor, input_view;
    int open, tab, x, y, w, h, cols, rows, list_rows, detail_y, detail_rows;
    u32 next_id;
};
#ifdef SDOS_BROWSER_SVC
/* i686 BROWSER.BIN: the code below lives in BROWSVC.LIB and operates on this
   binary's bd_state (declared in browser_svc_client.h) through the host table. */
static int bd_is_open(void) { return bd_state && bd_state->open; }
static void bd_toggle(void) {
    if (bd_state) {
        bd_state->open = !bd_state->open;
        bd_state->w = bd_state->h = 0;
    }
}
static int bd_init(const struct KernelApi* api, void (*evalfn)(const char*)) {
    return g_svc ? g_svc->bd_init(api, evalfn) : -1;
}
static void bd_shutdown(void) { if (g_svc) g_svc->bd_shutdown(); }
static void bd_log(const char* level, const char* text) { if (g_svc) g_svc->bd_log(level, text); }
static u32 bd_net_begin(const char* url) { return g_svc ? g_svc->bd_net_begin(url) : 0; }
static void bd_net_update(u32 id, usize bytes) { if (g_svc) g_svc->bd_net_update(id, bytes); }
static void bd_net_end(u32 id, int status, const char* error, usize bytes) {
    if (g_svc) g_svc->bd_net_end(id, status, error, bytes);
}
static int bd_key(const struct KeyboardEvent* event) { return g_svc ? g_svc->bd_key(event) : 0; }
static int bd_pointer(int x, int y, unsigned buttons, unsigned previous) {
    return g_svc ? g_svc->bd_pointer(x, y, buttons, previous) : 0;
}
static void bd_draw(struct GuiCanvas* c, int x, int y, int w, int h) {
    if (g_svc) g_svc->bd_draw(c, x, y, w, h);
}
#else
/* The only static storage is a pointer, including in i686 builds. BROWSVC.LIB
   defines BD_STATE_EXTERNAL and maps bd_state onto BROWSER.BIN's variable. */
#ifndef BD_STATE_EXTERNAL
static struct BdState* bd_state;
#endif

static int bd_min(int a, int b) { return a < b ? a : b; }
static int bd_max(int a, int b) { return a > b ? a : b; }
static int bd_length(const char* s) { int n = 0; if (s) while (s[n]) n++; return n; }
static void bd_copy(char* out, const char* in, int cap) {
    int n = 0;
    if (cap <= 0) return;
    while (in && in[n] && n + 1 < cap) { out[n] = in[n]; n++; }
    out[n] = 0;
}
static void bd_append(char* out, int cap, const char* in) {
    int n = bd_length(out);
    if (n < cap) bd_copy(out + n, in, cap - n);
}
static void bd_number(char* out, int cap, usize value) {
    char number[3 * sizeof(usize) + 1];
    int n = 0;
    do { number[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) { char digit[2] = {number[--n], 0}; bd_append(out, cap, digit); }
}
static void bd_signed(char* out, int cap, int value) {
    if (value < 0) bd_append(out, cap, "-");
    bd_number(out, cap, value < 0 ? (usize)(0U - (unsigned)value) : (usize)value);
}
static void bd_zero(void* memory, usize size) {
    volatile u8* p = (volatile u8*)memory;
    while (size--) *p++ = 0;
}
static void bd_shutdown(void) {
    if (bd_state) {
        struct BdState* old = bd_state;
        const struct KernelApi* api = old->api;
        bd_state = 0;
        bd_zero(old, sizeof(*old));
        api->mem_free(old);
    }
}
static int bd_init(const struct KernelApi* api, void (*evalfn)(const char*)) {
    bd_shutdown();
    if (!api || !api->mem_alloc || !api->mem_free) return -1;
    bd_state = (struct BdState*)api->mem_alloc(sizeof(*bd_state));
    if (!bd_state) return -1;
    bd_zero(bd_state, sizeof(*bd_state));
    bd_state->api = api;
    bd_state->eval = evalfn;
    bd_state->selected = -1;
    bd_state->history_pos = -1;
    bd_state->cols = 1;
    return 0;
}
static int bd_is_open(void) { return bd_state && bd_state->open; }
static void bd_toggle(void) {
    if (bd_state) {
        bd_state->open = !bd_state->open;
        /* Stale hit boxes are invalid until the next draw. */
        bd_state->w = bd_state->h = 0;
    }
}
static u32 bd_now(void) {
    return bd_state->api->uptime_ms ? bd_state->api->uptime_ms() : 0;
}
static struct BdLog* bd_log_at(int index) {
    return &bd_state->logs[(bd_state->log_head + index) % BD_LOG_COUNT];
}
static struct BdRequest* bd_net_at(int index) {
    return &bd_state->requests[(bd_state->net_head + index) % BD_NET_COUNT];
}
static struct BdRequest* bd_net_find(u32 id) {
    if (bd_state && id) for (int i = 0; i < bd_state->net_count; i++) {
        struct BdRequest* r = bd_net_at(i);
        if (r->id == id) return r;
    }
    return 0;
}

/* All drawing is clipped in VIEW space before invoking GUI primitives. Glyphs
   are omitted unless all 8x8 pixels fit; gui_draw_text itself does not clip. */
static void bd_fill(struct GuiCanvas* c, int x, int y, int w, int h, u8 color) {
    struct BdState* s = bd_state;
    int x0 = bd_max(x, 0), y0 = bd_max(y, 0);
    int x1 = bd_min(x + w, s->w), y1 = bd_min(y + h, s->h);
    if (x0 < x1 && y0 < y1)
        gui_fill_rect(c, s->x + x0, s->y + y0, x1 - x0, y1 - y0, color);
}
static void bd_text(struct GuiCanvas* c, int x, int y, int width, u8 color, const char* text) {
    struct BdState* s = bd_state;
    int right = bd_min(s->w, x + width);
    if (y < 0 || y + 8 > s->h) return;
    while (*text && x + 8 <= right) {
        char ch = *text++;
        if ((u8)ch < 32 || (u8)ch > 126) ch = '?';
        if (x >= 0) gui_draw_char(c, s->x + x, s->y + y, color, ch);
        x += 8;
    }
}
/* Return wrapped row count; a null canvas is the identical measurement pass. */
static int bd_wrap(struct GuiCanvas* c, const char* text, int y, int cols,
                   int skip, int rows, u8 color) {
    int at = 0, row = 0;
    cols = bd_max(1, cols);
    for (;;) {
        int start = at, count = 0;
        while (text[at] && text[at] != '\n' && count < cols) { at++; count++; }
        if (c && row >= skip && row - skip < rows) {
            int draw_y = y + (row - skip) * BD_LINE_H;
            for (int i = 0; i < count; i++) {
                char ch[2] = {text[start + i], 0};
                bd_text(c, 4 + i * 8, draw_y, 8, color, ch);
            }
        }
        row++;
        if (!text[at]) break;
        if (text[at] == '\n') at++;
    }
    return row;
}
static void bd_log_text(struct BdLog* log, char* out, int cap) {
    bd_copy(out, "[", cap); bd_append(out, cap, log->level);
    bd_append(out, cap, "] "); bd_append(out, cap, log->text);
}
static int bd_log_rows(struct BdLog* log) {
    if (!log->rows || log->rows_cols != bd_state->cols) {
        char* text = bd_state->log_scratch;
        bd_log_text(log, text, BD_LOG_TEXT_CAP + 20);
        log->rows = bd_wrap(0, text, 0, bd_state->cols, 0, 0, 0);
        log->rows_cols = bd_state->cols;
    }
    return log->rows;
}
static int bd_log_total(void) {
    int total = 0;
    for (int i = 0; i < bd_state->log_count; i++) total += bd_log_rows(bd_log_at(i));
    return total;
}
#if defined(SDOS_DEVTOOLS_E9) && (defined(__i386__) || defined(__x86_64__))
/* Test builds only (SDOS_BROWSER_DEBUG=1): mirror the console to the emulator
   debug port, read with QEMU -debugcon file:out.txt. Never on in releases:
   port 0xE9 is not guaranteed unused on real hardware. */
static void bd_e9(const char* text) {
    /* Port I/O faults at CPL 3 (the browser is a ring 3 app): skip it there. */
    unsigned short cs;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    if (cs & 3) return;
    while (text && *text) __asm__ volatile("outb %0, $0xe9" :: "a"(*text++));
}
#else
static void bd_e9(const char* text) { (void)text; }
#endif
static void bd_log(const char* level, const char* text) {
    struct BdState* s = bd_state;
    bd_e9("["); bd_e9(level ? level : "log"); bd_e9("] "); bd_e9(text); bd_e9("\n");
    if (!s) return;
    if (s->log_count == BD_LOG_COUNT) s->log_head = (s->log_head + 1) % BD_LOG_COUNT;
    else s->log_count++;
    struct BdLog* log = bd_log_at(s->log_count - 1);
    bd_copy(log->level, level ? level : "log", sizeof(log->level));
    bd_copy(log->text, text, sizeof(log->text));
    log->rows = log->rows_cols = 0;
    if (s->log_scroll) {
        s->log_scroll += bd_log_rows(log);
        s->log_scroll = bd_min(s->log_scroll, bd_max(0, bd_log_total() - s->rows));
    }
}
static void bd_url(char* out, const char* url) {
    usize authority = 0, last_at = 0;
    if (!url) { out[0] = 0; return; }
    /* Only authority userinfo is a credential; '@' in paths/queries is not. */
    if (url[0] == '/' && url[1] == '/') authority = 2;
    else for (usize i = 0; url[i] && i < BD_URL_CAP; i++) {
        if (url[i] == ':') {
            if (url[i + 1] == '/' && url[i + 2] == '/') authority = i + 3;
            break;
        }
        if (url[i] == '/' || url[i] == '?' || url[i] == '#') break;
    }
    /* Find userinfo BEFORE truncation, including an '@' beyond the URL cap. */
    if (authority) for (usize i = authority; url[i] && url[i] != '/' && url[i] != '?' && url[i] != '#'; i++)
        if (url[i] == '@') last_at = i;
    if (!last_at) { bd_copy(out, url, BD_URL_CAP); return; }
    int n = 0;
    while ((usize)n < authority && n + 1 < BD_URL_CAP) { out[n] = url[n]; n++; }
    bd_copy(out + n, url + last_at + 1, BD_URL_CAP - n);
}
static u32 bd_net_begin(const char* url) {
    struct BdState* s = bd_state;
    if (!s) return 0;
    if (s->net_count == BD_NET_COUNT) {
        s->net_head = (s->net_head + 1) % BD_NET_COUNT;
        if (s->selected > 0) s->selected--;
        else s->detail_scroll = 0;
        if (s->net_scroll > 0) s->net_scroll--;
    } else s->net_count++;
    struct BdRequest* r = bd_net_at(s->net_count - 1);
    bd_zero(r, sizeof(*r));
    do { s->next_id++; } while (!s->next_id || bd_net_find(s->next_id));
    r->id = s->next_id;
    r->started = bd_now();
    bd_url(r->url, url);
    if (s->selected < 0) s->selected = 0;
    return r->id;
}
static void bd_net_update(u32 id, usize bytes) {
    struct BdRequest* r = bd_net_find(id);
    if (r && !r->done) r->bytes = bytes;
}
static void bd_net_end(u32 id, int status, const char* error, usize bytes) {
    struct BdRequest* r = bd_net_find(id);
    if (!r || r->done) return;
    r->elapsed = (u32)(bd_now() - r->started);
    r->status = status; r->bytes = bytes; r->done = 1;
    bd_copy(r->error, error, sizeof(r->error));
}
static void bd_details(struct BdRequest* r, char* out, int cap) {
    bd_copy(out, "URL: ", cap); bd_append(out, cap, r->url);
    bd_append(out, cap, "\nStatus: ");
    if (r->done) bd_signed(out, cap, r->status); else bd_append(out, cap, "pending");
    bd_append(out, cap, "\nError: "); bd_append(out, cap, r->error[0] ? r->error : "none");
    bd_append(out, cap, "\nBytes: "); bd_number(out, cap, r->bytes);
    bd_append(out, cap, "\nTime: ");
    if (bd_state->api->uptime_ms) {
        bd_number(out, cap, r->done ? r->elapsed : (u32)(bd_now() - r->started));
        bd_append(out, cap, " ms");
    } else bd_append(out, cap, "unavailable");
}
static void bd_scroll_log(int delta) {
    struct BdState* s = bd_state;
    s->log_scroll = bd_min(bd_max(0, s->log_scroll + delta), bd_max(0, bd_log_total() - s->rows));
}
static void bd_select(int index) {
    struct BdState* s = bd_state;
    if (!s->net_count) return;
    index = bd_min(bd_max(0, index), s->net_count - 1);
    if (index != s->selected) s->detail_scroll = 0;
    s->selected = index;
    if (s->net_scroll > index) s->net_scroll = index;
    if (index >= s->net_scroll + bd_max(1, s->list_rows))
        s->net_scroll = index - bd_max(1, s->list_rows) + 1;
}
static void bd_scroll_details(int delta) {
    struct BdState* s = bd_state;
    char details[BD_URL_CAP + 320];
    if (s->selected < 0) return;
    bd_details(bd_net_at(s->selected), details, sizeof(details));
    int total = bd_wrap(0, details, 0, s->cols, 0, 0, 0);
    s->detail_scroll = bd_min(bd_max(0, s->detail_scroll + delta), bd_max(0, total - s->detail_rows));
}
static void bd_history(int delta) {
    struct BdState* s = bd_state;
    if (!s->history_count) return;
    if (s->history_pos < 0 && delta < 0) {
        bd_copy(s->draft, s->input, sizeof(s->draft));
        s->history_pos = s->history_count;
    }
    if (s->history_pos < 0) return;
    s->history_pos = bd_max(0, s->history_pos + delta);
    if (s->history_pos >= s->history_count) {
        s->history_pos = -1;
        bd_copy(s->input, s->draft, sizeof(s->input));
    } else bd_copy(s->input, s->history[(s->history_head + s->history_pos) % BD_HISTORY_COUNT], sizeof(s->input));
    s->length = s->cursor = bd_length(s->input); s->input_view = 0;
}
static void bd_enter(void) {
    struct BdState* s = bd_state;
    char source[BD_TEXT_CAP];
    if (!s->length) return;
    bd_copy(source, s->input, sizeof(source));
    if (s->history_count == BD_HISTORY_COUNT) s->history_head = (s->history_head + 1) % BD_HISTORY_COUNT;
    else s->history_count++;
    bd_copy(s->history[(s->history_head + s->history_count - 1) % BD_HISTORY_COUNT], source, BD_TEXT_CAP);
    s->history_pos = -1; s->draft[0] = s->input[0] = 0;
    s->length = s->cursor = s->input_view = s->log_scroll = 0;
    bd_log("input", source);
    /* Clear editing state before entering page code, and do not touch s after
       the callback: the host may synchronously close/reinitialize DevTools. */
    if (s->eval) s->eval(source);
    else bd_log("error", "Page JavaScript evaluator is unavailable.");
}
static int bd_char(int key) {
    struct BdState* s = bd_state;
    if (!bd_is_open()) return 0;
    if (key == 27) { bd_toggle(); return 1; }
    if (key == '\t') { s->tab = !s->tab; return 1; }
    if (key == (SD_KEY_SPECIAL | 75)) {
        if (s->tab) bd_select(s->selected - bd_max(1, s->list_rows));
        else bd_scroll_log(bd_max(1, s->rows));
    } else if (key == (SD_KEY_SPECIAL | 78)) {
        if (s->tab) bd_select(s->selected + bd_max(1, s->list_rows));
        else bd_scroll_log(-bd_max(1, s->rows));
    } else if (s->tab) {
        if (key == KEY_UP) bd_select(s->selected - 1);
        if (key == KEY_DOWN) bd_select(s->selected + 1);
        if (key == KEY_LEFT) bd_scroll_details(-1);
        if (key == KEY_RIGHT) bd_scroll_details(1);
        if (key == (SD_KEY_SPECIAL | 74)) bd_select(0);
        if (key == (SD_KEY_SPECIAL | 77)) bd_select(s->net_count - 1);
    } else if (key == KEY_LEFT) { if (s->cursor) s->cursor--; }
    else if (key == KEY_RIGHT) { if (s->cursor < s->length) s->cursor++; }
    else if (key == KEY_UP) bd_history(-1);
    else if (key == KEY_DOWN) bd_history(1);
    else if (key == (SD_KEY_SPECIAL | 74)) s->cursor = 0;
    else if (key == (SD_KEY_SPECIAL | 77)) s->cursor = s->length;
    else if (key == '\b' || key == 127) {
        if (key == '\b' && s->cursor) {
            for (int i = s->cursor; i <= s->length; i++) s->input[i - 1] = s->input[i];
            s->cursor--; s->length--;
        } else if (key == 127 && s->cursor < s->length) {
            for (int i = s->cursor; i < s->length; i++) s->input[i] = s->input[i + 1];
            s->length--;
        }
    } else if (key == '\n' || key == '\r') bd_enter();
    else if (key >= 32 && key <= 126 && s->length + 1 < BD_TEXT_CAP) {
        for (int i = s->length; i >= s->cursor; i--) s->input[i + 1] = s->input[i];
        s->input[s->cursor++] = (char)key; s->length++;
    }
    return 1;
}
static int bd_key(const struct KeyboardEvent* event) {
    if (!bd_is_open()) return 0;
    if (!event || event->type != SD_KEY_DOWN) return 1;
    /* Shortcut modifiers must not leak control text into the editor. */
    if (event->scancode == 41) return bd_char(27);
    /* Ctrl+L clears the console (HID 'L' = 15). */
    if ((event->modifiers & 192U) && !(event->modifiers & (768U | 3072U)) && event->scancode == 15) {
        bd_state->log_head = bd_state->log_count = bd_state->log_scroll = 0;
        return 1;
    }
    if (event->modifiers & (192U | 768U | 3072U)) return 1;
    switch (event->scancode) {
        case 40: case 88: return bd_char('\n');
        case 42: return bd_char('\b');
        case 43: return bd_char('\t');
        case 76: return bd_char(127);
        case 79: return bd_char(KEY_RIGHT);
        case 80: return bd_char(KEY_LEFT);
        case 81: return bd_char(KEY_DOWN);
        case 82: return bd_char(KEY_UP);
        case 74: case 75: case 77: case 78:
            return bd_char(SD_KEY_SPECIAL | (int)event->scancode);
        default:
            if (event->text >= 32 && event->text <= 126) return bd_char((int)event->text);
            return 1;
    }
}

static void bd_arrows(struct GuiCanvas* c, int y, int rows) {
    if (rows < 2 || bd_state->w < 16) return;
    bd_fill(c, bd_state->w - 12, y, 12, 10, 60);
    bd_text(c, bd_state->w - 10, y, 8, 231, "^");
    bd_fill(c, bd_state->w - 12, y + (rows - 1) * BD_LINE_H, 12, 10, 60);
    bd_text(c, bd_state->w - 10, y + (rows - 1) * BD_LINE_H, 8, 231, "v");
}
static void bd_draw(struct GuiCanvas* c, int x, int y, int w, int h) {
    struct BdState* s = bd_state;
    if (!s) return;
    s->w = s->h = 0;
    if (!s->open || !c || w <= 0 || h <= 0 || c->view_w <= 0 || c->view_h <= 0) return;
    /* Intersect using wide addition so malformed/extreme rectangles are safe. */
    long long right = (long long)x + w, bottom = (long long)y + h;
    x = bd_max(0, x); y = bd_max(0, y);
    if (right > c->view_w) right = c->view_w;
    if (bottom > c->view_h) bottom = c->view_h;
    if (right <= x || bottom <= y) return;
    s->x = x; s->y = y; s->w = w = (int)right - x; s->h = h = (int)bottom - y;
    s->cols = bd_max(1, (w - 20) / 8);
    s->rows = bd_max(0, (h - BD_BODY_Y - 14) / BD_LINE_H);
    s->list_rows = s->rows / 2;
    s->detail_y = BD_BODY_Y + s->list_rows * BD_LINE_H + 2;
    s->detail_rows = bd_max(0, (h - 14 - s->detail_y) / BD_LINE_H);
    bd_fill(c, 0, 0, w, h, 234);
    int tabs = bd_max(0, w - 16), split = tabs / 2;
    bd_fill(c, 0, 0, split, 16, s->tab ? 238 : 60);
    bd_fill(c, split, 0, tabs - split, 16, s->tab ? 60 : 238);
    bd_text(c, 4, 4, split - 4, 231, "Console");
    bd_text(c, split + 4, 4, tabs - split - 4, 231, "Network");
    bd_fill(c, tabs, 0, w - tabs, 16, 88);
    bd_text(c, tabs + 4, 4, 8, 231, "X");
    if (h < BD_BODY_Y + 14) return;
    if (!s->tab) {
        char* text = s->log_scratch;
        int total = bd_log_total(), row = 0;
        s->log_scroll = bd_min(s->log_scroll, bd_max(0, total - s->rows));
        int first = bd_max(0, total - s->rows - s->log_scroll);
        for (int i = 0; i < s->log_count; i++) {
            struct BdLog* log = bd_log_at(i);
            int n = bd_log_rows(log);
            if (row + n > first && row < first + s->rows) {
                bd_log_text(log, text, BD_LOG_TEXT_CAP + 20);
                bd_wrap(c, text, BD_BODY_Y + bd_max(0, row - first) * BD_LINE_H,
                        s->cols, bd_max(0, first - row), s->rows - bd_max(0, row - first),
                        log->level[0] == 'e' ? 203 : log->level[0] == 'w' ? 220 :
                        log->level[0] == 'b' ? 117 : 252);
            }
            row += n;
        }
        bd_arrows(c, BD_BODY_Y, s->rows);
        bd_fill(c, 0, h - 14, w, 14, 236);
        bd_text(c, 4, h - 11, 8, 117, ">");
        int cols = bd_max(0, (w - 24) / 8);
        if (cols) {
            if (s->cursor < s->input_view) s->input_view = s->cursor;
            if (s->cursor >= s->input_view + cols) s->input_view = s->cursor - cols + 1;
            bd_text(c, 20, h - 11, cols * 8, 231, s->input + s->input_view);
            bd_fill(c, 20 + (s->cursor - s->input_view) * 8, h - 3, 7, 1, 117);
        }
    } else {
        bd_select(s->selected);
        for (int i = 0; i < s->list_rows && s->net_scroll + i < s->net_count; i++) {
            int index = s->net_scroll + i, yy = BD_BODY_Y + i * BD_LINE_H;
            struct BdRequest* r = bd_net_at(index);
            char line[BD_URL_CAP + 48] = "";
            if (index == s->selected) bd_fill(c, 0, yy, w - 14, BD_LINE_H, 60);
            bd_number(line, sizeof(line), r->id); bd_append(line, sizeof(line), " ");
            if (r->done) bd_signed(line, sizeof(line), r->status); else bd_append(line, sizeof(line), "...");
            bd_append(line, sizeof(line), " "); bd_append(line, sizeof(line), r->url);
            bd_text(c, 4, yy, w - 20, r->error[0] ? 203 : 252, line);
        }
        bd_arrows(c, BD_BODY_Y, s->list_rows);
        bd_fill(c, 0, s->detail_y - 2, w, 1, 60);
        if (s->selected >= 0) {
            char details[BD_URL_CAP + 320];
            bd_details(bd_net_at(s->selected), details, sizeof(details));
            bd_scroll_details(0);
            bd_wrap(c, details, s->detail_y, s->cols, s->detail_scroll, s->detail_rows, 252);
        } else if (s->detail_rows) bd_text(c, 4, s->detail_y, w - 20, 250, "No requests recorded.");
        bd_arrows(c, s->detail_y, s->detail_rows);
        bd_text(c, 4, h - 11, w - 8, 245, "Up/Down: select  Left/Right: details  Tab: console");
    }
}
static int bd_pointer(int x, int y, unsigned buttons, unsigned previous) {
    struct BdState* s = bd_state;
    if (!bd_is_open() || x < s->x || y < s->y ||
        (long long)x >= (long long)s->x + s->w || (long long)y >= (long long)s->y + s->h) return 0;
    x -= s->x; y -= s->y;
    if (!(buttons & MOUSE_BTN_LEFT) || (previous & MOUSE_BTN_LEFT)) return 1;
    int tabs = bd_max(0, s->w - 16);
    if (y < 16) {
        if (x >= tabs) bd_toggle();
        else s->tab = x >= tabs / 2;
        return 1;
    }
    if (y < BD_BODY_Y || y >= s->h - 14) return 1;
    int rows = s->tab ? s->list_rows : s->rows;
    if (x >= s->w - 12 && rows >= 2) {
        if (y < BD_BODY_Y + BD_LINE_H) {
            if (s->tab) bd_select(s->selected - bd_max(1, rows)); else bd_scroll_log(rows);
            return 1;
        }
        if (y >= BD_BODY_Y + (rows - 1) * BD_LINE_H && y < BD_BODY_Y + rows * BD_LINE_H) {
            if (s->tab) bd_select(s->selected + bd_max(1, rows)); else bd_scroll_log(-rows);
            return 1;
        }
    }
    if (s->tab) {
        if (x < s->w - 12 && y < BD_BODY_Y + s->list_rows * BD_LINE_H) {
            int index = s->net_scroll + (y - BD_BODY_Y) / BD_LINE_H;
            if (index < s->net_count) bd_select(index);
        } else if (x >= s->w - 12 && s->detail_rows >= 2) {
            if (y >= s->detail_y && y < s->detail_y + BD_LINE_H) bd_scroll_details(-1);
            if (y >= s->detail_y + (s->detail_rows - 1) * BD_LINE_H &&
                y < s->detail_y + s->detail_rows * BD_LINE_H) bd_scroll_details(1);
        }
    }
    return 1;
}
#endif /* SDOS_BROWSER_SVC */

#endif
