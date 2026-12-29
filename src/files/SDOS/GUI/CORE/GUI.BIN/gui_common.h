#ifndef SDOS_GUI_COMMON_H
#define SDOS_GUI_COMMON_H

#include "gui_config.h"
#include "mouse_cursor.h"
#include "../../../LIBS/GRAPHICS/FONT/font.h"
#include "desktop_color.h"
#include "desktop_api.h"

#define GUI_SCREEN_W 320
#define GUI_SCREEN_H 200
#ifdef SDOS_ARM32
/* Unmanaged full-screen fallback, reserved below the ARM heap (0x42000000).
   Desktop windows always receive private surfaces from window_surface. */
#define GUI_FRAMEBUFFER_CURRENT_ADDR 0x41000000U
#define GUI_FRAMEBUFFER_NEW_ADDR 0x41200000U
#else
#define GUI_FRAMEBUFFER_CURRENT_ADDR 0x00400000U
#define GUI_FRAMEBUFFER_NEW_ADDR 0x00600000U
#endif
#define GUI_FRAMEBUFFER_SLOT_BYTES 0x00200000U

/* Between two looks at the input. Sleeps: a window that only yields takes
   the processor from the programs that have work. */
static inline void gui_idle(const struct KernelApi* api) {
    if(api->thread_wait)(void)api->thread_wait(0,0,2);
    else if(api->yield)api->yield();
}
static inline u32 gui_ticks(const struct KernelApi* api) {
    return api->uptime_ms?api->uptime_ms()/55U:0;
}

struct GuiCanvas {
    const struct KernelApi* api;
    struct SdosFontClient* font;
    u8* fb;
    u8* current_fb;
    int view_w;
    int view_h;
    int screen_w;
    int screen_h;
    int use_backbuffer;
    int force_full_redraw;
    int managed;
    int region_count,region_x,region_y,region_w,region_h;
    int clip_enabled,clip_x,clip_y,clip_w,clip_h;
    int text_aa;   /* smooth edges (1:1 backbuffer canvases only): the setting of the desktop */
};

/* One pinned library/cache per translation unit, shared by at most 16 live
   canvas owners. Resize/re-init does not acquire another reference. Clipped
   canvas copies borrow font; only the registered original owns a lease. */
static struct SdosFontClient gui_font_client;
static struct GuiCanvas* gui_font_owners[16];
static unsigned gui_font_owner_count;
static inline void gui_canvas_font_open(struct GuiCanvas* c,const struct KernelApi* api) {
    int empty=-1;c->font=0;
    for(unsigned i=0;i<16;i++){
        if(gui_font_owners[i]==c){c->font=&gui_font_client;return;}
        if(!gui_font_owners[i]&&empty<0)empty=(int)i;
    }
    if(empty<0||(gui_font_owner_count&&gui_font_client.host!=api))return;
    if(!gui_font_owner_count)(void)sdos_font_open(&gui_font_client,api);
    gui_font_owners[empty]=c;gui_font_owner_count++;c->font=&gui_font_client;
}
static inline void gui_canvas_close(struct GuiCanvas* c) {
    if(!c)return;
    c->font=0;
    for(unsigned i=0;i<16;i++)if(gui_font_owners[i]==c){
        gui_font_owners[i]=0;
        if(!--gui_font_owner_count)sdos_font_close(&gui_font_client);
        return;
    }
}

struct GuiMouseInput {
    int screen_x;
    int screen_y;
    int view_x;
    int view_y;
    int dx;
    int dy;
    u8 buttons;
    int left_pressed;
    int left_released;
};

static inline usize gui_frame_pixel_count(const struct GuiCanvas* c) {
    return (usize)c->screen_w * (usize)c->screen_h;
}

static inline int gui_min_int(int a, int b) {
    return (a < b) ? a : b;
}

static inline int gui_max_int(int a, int b) {
    return (a > b) ? a : b;
}

static inline int gui_abs_int(int v) {
    return (v < 0) ? -v : v;
}

static inline int gui_map_x(const struct GuiCanvas* c, int x) {
    if (x <= 0) {
        return 0;
    }
    if (x >= c->view_w) {
        return c->screen_w;
    }
    return (x * c->screen_w) / c->view_w;
}

static inline int gui_map_y(const struct GuiCanvas* c, int y) {
    if (y <= 0) {
        return 0;
    }
    if (y >= c->view_h) {
        return c->screen_h;
    }
    return (y * c->screen_h) / c->view_h;
}

static inline int gui_clip_scale_axis(u32 value, u32 scale, u32 divisor, int round_up) {
    unsigned long long product = (unsigned long long)value * scale;
    if (product <= 0xFFFFFFFFU) {
        u32 p = (u32)product;
        return (int)(p / divisor + (round_up && p % divisor != 0U));
    }
    /* Rare oversized coordinates: bounded division without an i686 libgcc ABI. */
    unsigned long long remainder = 0U;
    u32 quotient = 0U;
    for (int bit = 30; bit >= 0; bit--) {
        remainder = (remainder << 1) + ((scale & (1U << bit)) ? value : 0U);
        quotient <<= 1;
        if (remainder >= divisor) { remainder -= divisor; quotient++; }
        if (remainder >= divisor) { remainder -= divisor; quotient++; }
    }
    return (int)(quotient + (round_up && remainder != 0U));
}

static inline int gui_clip_map_axis(long long p, int view, int screen) {
    if (p <= 0 || view <= 0 || screen <= 0) return 0;
    if (p >= view) return screen;
    return gui_clip_scale_axis((u32)p, (u32)screen, (u32)view, 0);
}

/* Replace the clip, using view coordinates; an empty/offscreen clip draws nothing. */
static inline void gui_clip_rect(struct GuiCanvas* c, int x, int y, int w, int h) {
    if (!c) return;
    c->clip_enabled = 1;
    c->clip_x = c->clip_y = c->clip_w = c->clip_h = 0;
    if (w <= 0 || h <= 0 || c->view_w <= 0 || c->view_h <= 0 ||
        c->screen_w <= 0 || c->screen_h <= 0) return;
    long long right = (long long)x + w, bottom = (long long)y + h;
    if (right <= 0 || bottom <= 0 || x >= c->view_w || y >= c->view_h) return;
    int x0 = gui_clip_map_axis(x, c->view_w, c->screen_w);
    int y0 = gui_clip_map_axis(y, c->view_h, c->screen_h);
    int x1 = gui_clip_map_axis(right, c->view_w, c->screen_w);
    int y1 = gui_clip_map_axis(bottom, c->view_h, c->screen_h);
    /* Match fill_rect's one-pixel minimum for a visible downscaled rectangle. */
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    c->clip_x = x0; c->clip_y = y0;
    c->clip_w = x1 - x0; c->clip_h = y1 - y0;
}

static inline void gui_clip_reset(struct GuiCanvas* c) {
    if (!c) return;
    c->clip_enabled = 0;
    c->clip_x = c->clip_y = c->clip_w = c->clip_h = 0;
}

static inline int gui_clip_bounds(const struct GuiCanvas* c,
                                  int* x0, int* y0, int* x1, int* y1) {
    *x0 = *y0 = 0; *x1 = c->screen_w; *y1 = c->screen_h;
    if (c->clip_enabled) {
        if (c->clip_w <= 0 || c->clip_h <= 0) return 0;
        long long right = (long long)c->clip_x + c->clip_w;
        long long bottom = (long long)c->clip_y + c->clip_h;
        *x0 = gui_max_int(0, c->clip_x); *y0 = gui_max_int(0, c->clip_y);
        if (right < *x1) *x1 = (int)right;
        if (bottom < *y1) *y1 = (int)bottom;
    }
    return *x0 < *x1 && *y0 < *y1;
}

/* Conservative, half-open view bounds for callers with direct drawing loops. */
static inline int gui_clip_get_bounds_view(const struct GuiCanvas* c,
                                           int* x0, int* y0, int* x1, int* y1) {
    int px0,py0,px1,py1;
    *x0 = *y0 = *x1 = *y1 = 0;
    if (!c || c->view_w <= 0 || c->view_h <= 0 ||
        !gui_clip_bounds(c, &px0, &py0, &px1, &py1)) return 0;
    *x0 = gui_clip_scale_axis((u32)px0, (u32)c->view_w, (u32)c->screen_w, 0);
    *y0 = gui_clip_scale_axis((u32)py0, (u32)c->view_h, (u32)c->screen_h, 0);
    *x1 = gui_clip_scale_axis((u32)px1, (u32)c->view_w, (u32)c->screen_w, 1);
    *y1 = gui_clip_scale_axis((u32)py1, (u32)c->view_h, (u32)c->screen_h, 1);
    return 1;
}

/* Intersect caller bounds, including with the viewport when clipping is disabled. */
static inline int gui_clip_bounds_view(const struct GuiCanvas* c,
                                       int* x0, int* y0, int* x1, int* y1) {
    int cx0,cy0,cx1,cy1;
    int visible = gui_clip_get_bounds_view(c, &cx0, &cy0, &cx1, &cy1);
    *x0 = gui_max_int(*x0, cx0); *y0 = gui_max_int(*y0, cy0);
    *x1 = gui_min_int(*x1, cx1); *y1 = gui_min_int(*y1, cy1);
    return visible && *x0 < *x1 && *y0 < *y1;
}

static inline int gui_unmap_x(const struct GuiCanvas* c, int x) {
    if (x <= 0) {
        return 0;
    }
    if (x >= c->screen_w) {
        return c->view_w;
    }
    return (x * c->view_w) / c->screen_w;
}

static inline int gui_unmap_y(const struct GuiCanvas* c, int y) {
    if (y <= 0) {
        return 0;
    }
    if (y >= c->screen_h) {
        return c->view_h;
    }
    return (y * c->view_h) / c->screen_h;
}

static inline int gui_in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && y >= ry && x < (rx + rw) && y < (ry + rh);
}

static inline int gui_mouse_sample(
    const struct GuiCanvas* c,
    const struct KernelApi* api,
    u8 previous_buttons,
    struct GuiMouseInput* out
) {
    struct MouseState state;

    if (!c || !api || !api->mouse_get_state || !out || api->mouse_get_state(&state) != 0) {
        return -1;
    }

    if (state.x < 0) {
        state.x = 0;
    }
    if (state.y < 0) {
        state.y = 0;
    }
    if (state.x >= c->screen_w) {
        state.x = c->screen_w - 1;
    }
    if (state.y >= c->screen_h) {
        state.y = c->screen_h - 1;
    }

    out->screen_x = state.x;
    out->screen_y = state.y;
    out->view_x = gui_unmap_x(c, state.x);
    out->view_y = gui_unmap_y(c, state.y);
    out->dx = state.dx;
    out->dy = state.dy;
    out->buttons = state.buttons;
    out->left_pressed = ((state.buttons & MOUSE_BTN_LEFT) != 0) &&
                        ((previous_buttons & MOUSE_BTN_LEFT) == 0);
    out->left_released = ((state.buttons & MOUSE_BTN_LEFT) == 0) &&
                         ((previous_buttons & MOUSE_BTN_LEFT) != 0);
    return 0;
}

static inline void gui_put_pixel_abs(struct GuiCanvas* c, int x, int y, u8 color) {
    if (x < 0 || y < 0 || x >= c->screen_w || y >= c->screen_h) {
        return;
    }
    if (c->clip_enabled && (x < c->clip_x || y < c->clip_y ||
        (long long)x - c->clip_x >= c->clip_w ||
        (long long)y - c->clip_y >= c->clip_h)) return;
    if (c->use_backbuffer) {
        c->fb[(usize)y * (usize)c->screen_w + (usize)x] = color;
    } else if (c->api->video_put_pixel) {
        c->api->video_put_pixel(x, y, color);
    }
}

static inline void gui_fill_rect_abs(struct GuiCanvas* c, int x, int y, int w, int h, u8 color) {
    int px;
    int py;
    int x0,y0,x1,y1;

    if (w <= 0 || h <= 0) {
        return;
    }

    if (!gui_clip_bounds(c, &x0, &y0, &x1, &y1)) return;
    x0 = gui_max_int(x0, x);
    y0 = gui_max_int(y0, y);
    long long right = (long long)x + w, bottom = (long long)y + h;
    if (right < x1) x1 = (int)right;
    if (bottom < y1) y1 = (int)bottom;

    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    if (!c->use_backbuffer) {
        if (c->api->video_fill_rect) {
            c->api->video_fill_rect(x0, y0, x1 - x0, y1 - y0, color);
        } else if (c->api->video_put_pixel) {
            for (py = y0; py < y1; py++) for (px = x0; px < x1; px++)
                c->api->video_put_pixel(px, py, color);
        }
        return;
    }

    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            c->fb[(usize)py * (usize)c->screen_w + (usize)px] = color;
        }
    }
}

static inline void gui_fill_rect(struct GuiCanvas* c, int x, int y, int w, int h, u8 color) {
    int x0 = gui_map_x(c, x);
    int y0 = gui_map_y(c, y);
    int x1 = gui_map_x(c, x + w);
    int y1 = gui_map_y(c, y + h);

    if (x1 <= x0) {
        x1 = x0 + 1;
    }
    if (y1 <= y0) {
        y1 = y0 + 1;
    }

    gui_fill_rect_abs(c, x0, y0, x1 - x0, y1 - y0, color);
}

static inline void gui_clear(struct GuiCanvas* c, u8 color) {
    usize i;
    if (c->clip_enabled) {
        gui_fill_rect_abs(c, 0, 0, c->screen_w, c->screen_h, color);
        return;
    }
    if (!c->use_backbuffer && c->api->video_clear) {
        c->api->video_clear(color);
        return;
    }
    for (i = 0; i < (usize)(c->screen_w * c->screen_h); i++) {
        c->fb[i] = color;
    }
}

static inline void gui_invalidate_framebuffer(struct GuiCanvas* c) {
    if (c) c->force_full_redraw = 1;
}

static inline void gui_reset_framebuffer(struct GuiCanvas* c, u8 color) {
    if (!c) return;
    gui_clear(c, color);
    gui_invalidate_framebuffer(c);
}

static inline void gui_draw_char(struct GuiCanvas* c, int x, int y, u8 color, u32 ch) {
    const u8* font;
    usize font_size = 0U;
    int row;
    int col;
    if (!c || !c->api || sdos_font_ignorable(ch)) return;
    if (c->clip_enabled) {
        int x0,y0,x1,y1;
        if (!gui_clip_bounds(c, &x0, &y0, &x1, &y1) ||
            gui_clip_map_axis(x, c->view_w, c->screen_w) >= x1 ||
            gui_clip_map_axis(y, c->view_h, c->screen_h) >= y1 ||
            gui_clip_map_axis((long long)x + 7, c->view_w, c->screen_w) < x0 ||
            gui_clip_map_axis((long long)y + 7, c->view_h, c->screen_h) < y0) return;
    }
    font = c->api->font_get_data ? (const u8*)c->api->font_get_data(FONT_KIND_GUI, &font_size) : 0;
    struct SdosFontMask scratch;
    const struct SdosFontMask* glyph = sdos_font_mask(c->font, ch, font, (unsigned)font_size, 8, &scratch);
    if (c->text_aa && c->use_backbuffer && c->view_w == c->screen_w && c->view_h == c->screen_h) {
        /* Anti-aliasing for the 1-bit glyph: each pixel is split into four
           subpixels with the scale2x/EPX rule, which fills the inner corners
           of diagonal steps. Partly covered pixels get a palette blend of the
           text color and what is already drawn underneath. */
        static const int weight[5] = {0, 104, 160, 216, 255};
        #define GUI_AA_BIT(cx, cy) ((cx) >= 0 && (cx) < 8 && (cy) >= 0 && (cy) < 8 && (glyph->rows[cy] & (1U << (cx))))
        for (row = 0; row < 8; row++) for (col = 0; col < 8; col++) {
            int p = GUI_AA_BIT(col, row) ? 1 : 0;
            int up = GUI_AA_BIT(col, row - 1) ? 1 : 0, down = GUI_AA_BIT(col, row + 1) ? 1 : 0;
            int left = GUI_AA_BIT(col - 1, row) ? 1 : 0, right = GUI_AA_BIT(col + 1, row) ? 1 : 0;
            int cover;
            if (p) cover = 4;
            else cover = (left == up && left != down && up != right ? left : 0) +
                         (up == right && up != left && right != down ? right : 0) +
                         (down == left && down != right && left != up ? left : 0) +
                         (right == down && right != up && down != left ? down : 0);
            if (!cover) continue;
            int px = x + col, py = y + row;
            if (px < 0 || py < 0 || px >= c->screen_w || py >= c->screen_h) continue;
            u8 under = c->fb[(usize)py * (usize)c->screen_w + (usize)px];
            /* 255 marks compositor glass: its real color is unknown here. */
            if (cover < 4 && under == 255) continue;
            gui_put_pixel_abs(c, px, py, cover == 4 ? color : desk_blend(color, under, weight[cover]));
        }
        #undef GUI_AA_BIT
        return;
    }

    for (row = 0; row < 8; row++) {
        unsigned bits = glyph->rows[row];
        for (col = 0; col < 8; col++) {
            if ((bits & (1U << col)) != 0U) {
                int px = gui_map_x(c, x + col);
                int py = gui_map_y(c, y + row);
                gui_put_pixel_abs(c, px, py, color);
            }
        }
    }
}

/* One scale2x/EPX step: doubles a mask of n x n bytes; the inner corners of
   diagonal steps are filled, so that they become smooth. */
static inline void gui_mask_double(const u8* in, int n, u8* out) {
    #define GUI_MASK_AT(cx, cy) ((cx) >= 0 && (cx) < n && (cy) >= 0 && (cy) < n ? in[(cy) * n + (cx)] : 0)
    for (int row = 0; row < n; row++) for (int col = 0; col < n; col++) {
        u8 p = in[row * n + col], up = GUI_MASK_AT(col, row - 1), right = GUI_MASK_AT(col + 1, row);
        u8 left = GUI_MASK_AT(col - 1, row), down = GUI_MASK_AT(col, row + 1);
        u8* to = out + row * 2 * n * 2 + col * 2;
        to[0] = left == up && left != down && up != right ? up : p;
        to[1] = up == right && up != left && right != down ? right : p;
        to[n * 2] = down == left && down != right && left != up ? left : p;
        to[n * 2 + 1] = right == down && right != up && down != left ? down : p;
    }
    #undef GUI_MASK_AT
}
/* A pixel that is covered alpha/255: blended with anti-aliasing, else there or not. */
static inline void gui_cover_pixel(struct GuiCanvas* c, int x, int y, u8 color, int alpha) {
    if (alpha <= 0 || x < 0 || y < 0 || x >= c->screen_w || y >= c->screen_h) return;
    if (alpha < 255) {
        u8 under = c->use_backbuffer ? c->fb[(usize)y * (usize)c->screen_w + (usize)x] : 255;
        /* 255 marks compositor glass: its real color is unknown here. */
        if (c->text_aa && under != 255) color = desk_blend(color, under, alpha);
        else if (alpha < 128) return;
    }
    gui_put_pixel_abs(c, x, y, color);
}
/* A mask of 8x8 or 16x16 bytes (1: set) drawn size x size screen pixels large. */
static inline void gui_draw_mask(struct GuiCanvas* c, const u8* mask, int n, int x, int y, int size, u8 color) {
    u8 first[32 * 32], second[32 * 32];
    if (size < 1) return;
    while (n < 32) { u8* to = mask == first ? second : first; gui_mask_double(mask, n, to); mask = to; n *= 2; }
    #define GUI_MASK_AT(cx, cy) ((cx) >= 0 && (cx) < 32 && (cy) >= 0 && (cy) < 32 && mask[(cy) * 32 + (cx)] ? 256 : 0)
    if (size > 32) for (int py = 0; py < size; py++) for (int px = 0; px < size; px++) {
        /* Larger than the mask: where a surface through the middles of its pixels is above
           one half. That makes straight lines out of the steps. */
        int fx = (2 * px + 1) * 4096 / size + 128, fy = (2 * py + 1) * 4096 / size + 128, i = (fx >> 8) - 1, j = (fy >> 8) - 1;
        fx &= 255; fy &= 255;
        int upper = GUI_MASK_AT(i, j) * (256 - fx) + GUI_MASK_AT(i + 1, j) * fx;
        int lower = GUI_MASK_AT(i, j + 1) * (256 - fx) + GUI_MASK_AT(i + 1, j + 1) * fx;
        int value = (upper / 256 * (256 - fy) + lower / 256 * fy) / 256;
        gui_cover_pixel(c, x + px, y + py, color, gui_max_int(0, gui_min_int(255, 128 + (value - 128) * size / 32)));
    }
    #undef GUI_MASK_AT
    if (size > 32) return;
    for (int py = 0; py < size; py++) for (int px = 0; px < size; px++) {
        /* The part of the mask below this pixel, in units of 1/size of a mask pixel. */
        int left = px * 32, top = py * 32, sum = 0;
        for (int j = top / size; j < 32 && j * size < top + 32; j++) {
            int high = gui_min_int((j + 1) * size, top + 32) - gui_max_int(j * size, top);
            for (int i = left / size; i < 32 && i * size < left + 32; i++)
                if (mask[j * 32 + i]) sum += high * (gui_min_int((i + 1) * size, left + 32) - gui_max_int(i * size, left));
        }
        gui_cover_pixel(c, x + px, y + py, color, sum * 255 / 1024);
    }
}
/* Text of any size in screen pixels, for 1:1 canvases. */
static inline void gui_draw_char_px(struct GuiCanvas* c, int x, int y, u8 color, u32 ch, int size) {
    if (size <= 8) { gui_draw_char(c, x, y, color, ch); return; }
    if (!c || !c->api || sdos_font_ignorable(ch)) return;
    usize font_size = 0U;
    const u8* font = c->api->font_get_data ? (const u8*)c->api->font_get_data(FONT_KIND_GUI, &font_size) : 0;
    struct SdosFontMask scratch;
    const struct SdosFontMask* glyph = sdos_font_mask(c->font, ch, font, (unsigned)font_size, 8, &scratch);
    u8 mask[64];
    for (int i = 0; i < 64; i++) mask[i] = glyph->rows[i / 8] & (1U << (i % 8)) ? 1 : 0;
    gui_draw_mask(c, mask, 8, x, y, size, color);
}
static inline void gui_draw_text_px(struct GuiCanvas* c, int x, int y, u8 color, const char* text, int size) {
    if (!text) return;
    if (size < 8) size = 8;
    int cx = x;
    const char* end = text;
    while (*end) end++;
    while (text < end) {
        u32 ch = sdos_utf8_next(&text, end);
        if (sdos_font_ignorable(ch)) continue;
        if (ch == '\n') { cx = x; y += size + size / 8; continue; }
        gui_draw_char_px(c, cx, y, color, ch, size);
        cx += size;
    }
}
/* The same at an integer scale, for high-resolution displays. */
static inline void gui_draw_text_scaled(struct GuiCanvas* c, int x, int y, u8 color, const char* text, int scale) {
    gui_draw_text_px(c, x, y, color, text, 8 * scale);
}

static inline void gui_draw_text(struct GuiCanvas* c, int x, int y, u8 color, const char* text) {
    int cx = x;
    int cy = y;
    if (!text) return;
    const char* end = text;
    while (*end) end++;
    while (text < end) {
        u32 ch = sdos_utf8_next(&text, end);
        if (sdos_font_ignorable(ch)) continue;
        if (ch == '\n') {
            cx = x;
            cy += 9;
            continue;
        }
        gui_draw_char(c, cx, cy, color, ch);
        cx += 8;
    }
}

/* The anti-aliasing setting of the desktop. */
static inline int gui_smooth(const struct KernelApi* api) {
    return api->desktop_control && api->desktop_control(DESK_SMOOTH, 0, 0) == 1;
}
static inline void gui_note_window(struct GuiCanvas* c,int x,int y,int w,int h) {
    c->region_count++;c->region_x=gui_map_x(c,x);c->region_y=gui_map_y(c,y);
    c->region_w=gui_map_x(c,w);c->region_h=gui_map_y(c,h);
}
static inline void gui_draw_window(struct GuiCanvas* c, int x, int y, int w, int h, const char* title) {
    gui_note_window(c,x,y,w,h);
    gui_fill_rect(c, x, y, w, h, 244);
    gui_fill_rect(c, x + 2, y + 2, w - 4, h - 4, 232);
    gui_fill_rect(c, x + 2, y + 2, w - 4, 12, 60);
    gui_draw_text(c, x + 6, y + 4, 231, title);
}

struct GuiWindowFrame {
    int x;
    int y;
    int w;
    int h;
    const char* title;
    u8 body_color;
    u8 title_color;
};

/* Standard window helpers for apps that want a consistent look/behavior. */
static inline void gui_window_default_rect(
    const struct GuiCanvas* c,
    int margin_x,
    int margin_y,
    int min_w,
    int min_h,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h
) {
    int w = c->view_w - margin_x * 2;
    int h = c->view_h - margin_y * 2;
    if (w < min_w) {
        w = min_w;
    }
    if (h < min_h) {
        h = min_h;
    }
    if (w > c->view_w) {
        w = c->view_w;
    }
    if (h > c->view_h) {
        h = c->view_h;
    }
    *out_w = w;
    *out_h = h;
    *out_x = (c->view_w - w) / 2;
    *out_y = (c->view_h - h) / 2;
}

static inline void gui_window_clamp_to_view(const struct GuiCanvas* c, int* x, int* y, int w, int h) {
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x + w > c->view_w) {
        *x = c->view_w - w;
    }
    if (*y + h > c->view_h) {
        *y = c->view_h - h;
    }
}

static inline void gui_window_draw_standard(
    struct GuiCanvas* c,
    int x,
    int y,
    int w,
    int h,
    const char* title,
    u8 body_color,
    u8 title_color
) {
    gui_note_window(c,x,y,w,h);
    gui_fill_rect(c, x, y, w, h, 244);
    gui_fill_rect(c, x + 2, y + 2, w - 4, h - 4, body_color);
    gui_fill_rect(c, x + 2, y + 2, w - 4, 12, title_color);
    gui_draw_text(c, x + 6, y + 4, 231, title ? title : "WINDOW");
    gui_fill_rect(c, x + w - 12, y + 4, 8, 8, 124);
    gui_draw_text(c, x + w - 10, y + 4, 231, "X");
}

static inline int gui_window_hit_title(int mx, int my, int x, int y, int w) {
    return gui_in_rect(mx, my, x + 2, y + 2, w - 4, 12);
}

static inline int gui_window_hit_close(int mx, int my, int x, int y, int w) {
    return gui_in_rect(mx, my, x + w - 12, y + 4, 8, 8);
}

static inline void gui_window_init_centered(
    struct GuiWindowFrame* out_window,
    const struct GuiCanvas* c,
    int margin_x,
    int margin_y,
    int min_w,
    int min_h,
    const char* title,
    u8 body_color,
    u8 title_color
) {
    gui_window_default_rect(c, margin_x, margin_y, min_w, min_h,
                            &out_window->x, &out_window->y, &out_window->w, &out_window->h);
    out_window->title = title;
    out_window->body_color = body_color;
    out_window->title_color = title_color;
}

static inline void gui_window_clamp_frame(const struct GuiCanvas* c, struct GuiWindowFrame* window) {
    gui_window_clamp_to_view(c, &window->x, &window->y, window->w, window->h);
}

static inline void gui_window_draw_frame(struct GuiCanvas* c, const struct GuiWindowFrame* window) {
    gui_window_draw_standard(c,
                             window->x,
                             window->y,
                             window->w,
                             window->h,
                             window->title,
                             window->body_color,
                             window->title_color);
}

static inline int gui_window_hit_title_frame(int mx, int my, const struct GuiWindowFrame* window) {
    return gui_window_hit_title(mx, my, window->x, window->y, window->w);
}

static inline int gui_window_hit_close_frame(int mx, int my, const struct GuiWindowFrame* window) {
    return gui_window_hit_close(mx, my, window->x, window->y, window->w);
}

static inline void gui_draw_mouse(struct GuiCanvas* c, int mouse_x, int mouse_y) {
    int row;
    int col;

    if (!c || c->managed) {
        return;
    }
    if (mouse_x < 0) {
        mouse_x = 0;
    }
    if (mouse_y < 0) {
        mouse_y = 0;
    }
    if (mouse_x >= c->screen_w) {
        mouse_x = c->screen_w - 1;
    }
    if (mouse_y >= c->screen_h) {
        mouse_y = c->screen_h - 1;
    }

    /* The compact arrow is the original cursor that worked reliably. Draw
       its outline first, then fill it, so it is part of the same frame. */
    for (row = 0; row < SDOS_MOUSE_CURSOR_HEIGHT; row++) {
        for (col = 0; col < SDOS_MOUSE_CURSOR_WIDTH; col++) {
            int nr;
            int nc;
            if ((sdos_mouse_cursor_bitmap[row] & (u8)(1U << (7 - col))) == 0U) {
                continue;
            }
            for (nr = row - 1; nr <= row + 1; nr++) {
                for (nc = col - 1; nc <= col + 1; nc++) {
                    if (nr >= 0 && nr < SDOS_MOUSE_CURSOR_HEIGHT &&
                        nc >= 0 && nc < SDOS_MOUSE_CURSOR_WIDTH &&
                        (sdos_mouse_cursor_bitmap[nr] & (u8)(1U << (7 - nc))) == 0U) {
                        gui_put_pixel_abs(c, mouse_x + nc, mouse_y + nr, 196);
                    }
                }
            }
        }
    }
    for (row = 0; row < SDOS_MOUSE_CURSOR_HEIGHT; row++) {
        for (col = 0; col < SDOS_MOUSE_CURSOR_WIDTH; col++) {
            if ((sdos_mouse_cursor_bitmap[row] & (u8)(1U << (7 - col))) != 0U) {
                gui_put_pixel_abs(c, mouse_x + col, mouse_y + row, 0);
            }
        }
    }
}

static inline void gui_present(struct GuiCanvas* c) {
    int y;
    int x0,y0,x1,y1;
    if (!c || !c->use_backbuffer || !c->current_fb) return;
    if(c->managed){
        if(c->region_count==1)c->api->window_region(c->region_x,c->region_y,c->region_w,c->region_h);
        else c->api->window_region(0,0,c->screen_w,c->screen_h);
        c->region_count=0;c->api->window_present(c->fb,c->screen_w);
        c->text_aa=gui_smooth(c->api);return;
    }
    c->region_count=0;
    if (!gui_clip_bounds(c, &x0, &y0, &x1, &y1)) return;

    if (c->force_full_redraw && x0 == 0 && y0 == 0 &&
        x1 == c->screen_w && y1 == c->screen_h) {
        usize i;
        usize pixels = gui_frame_pixel_count(c);
        if (c->api->video_blit_frame) {
            c->api->video_blit_frame(c->fb, c->screen_w);
        } else if (c->screen_w == GUI_SCREEN_W && c->screen_h == GUI_SCREEN_H &&
                   c->api->video_blit_320x200) {
            c->api->video_blit_320x200(c->fb);
        } else if (c->api->video_blit_rect) {
            c->api->video_blit_rect(c->fb, c->screen_w, 0, 0, c->screen_w, c->screen_h);
        } else if (c->api->video_put_pixel) {
            int x;
            for (y = 0; y < c->screen_h; y++) {
                for (x = 0; x < c->screen_w; x++) {
                    c->api->video_put_pixel(x, y,
                        c->fb[(usize)y * (usize)c->screen_w + (usize)x]);
                }
            }
        } else return;
        for (i = 0; i < pixels; i++) c->current_fb[i] = c->fb[i];
        c->force_full_redraw = 0;
        return;
    }

    if (c->force_full_redraw) {
        if (c->api->video_blit_rect) {
            c->api->video_blit_rect(c->fb, c->screen_w, x0, y0, x1-x0, y1-y0);
        } else if (c->api->video_put_pixel) {
            for (y=y0; y<y1; y++) for (int x=x0; x<x1; x++)
                c->api->video_put_pixel(x, y, c->fb[(usize)y*c->screen_w+x]);
        } else return;
        for (y=y0; y<y1; y++) for (int x=x0; x<x1; x++)
            c->current_fb[(usize)y*c->screen_w+x] = c->fb[(usize)y*c->screen_w+x];
        /* A partial presentation must not consume global invalidation. */
        return;
    }

    /* Each changed scanline is one dirty box. This keeps sparse cursor/text
       updates cheap without risking partially composed frames on screen. */
    for (y = y0; y < y1; y++) {
        usize row = (usize)y * (usize)c->screen_w;
        int first = x1;
        int last = -1;
        int x;
        for (x = x0; x < x1; x++) {
            if (c->fb[row + (usize)x] != c->current_fb[row + (usize)x]) {
                if (first == x1) first = x;
                last = x;
            }
        }
        if (last < first) continue;
        if (c->api->video_blit_rect) {
            c->api->video_blit_rect(c->fb, c->screen_w, first, y,
                                    last - first + 1, 1);
        } else if (c->api->video_put_pixel) {
            for (x = first; x <= last; x++) {
                c->api->video_put_pixel(x, y, c->fb[row + (usize)x]);
            }
        } else continue;
        for (x = first; x <= last; x++) {
            c->current_fb[row + (usize)x] = c->fb[row + (usize)x];
        }
    }
}

static inline void gui_canvas_init(struct GuiCanvas* c, const struct KernelApi* api, int view_w, int view_h) {
    int screen_w = GUI_SCREEN_W;
    int screen_h = GUI_SCREEN_H;
    int video_mode = VIDEO_MODE_TEXT;
    usize needed_bytes;

    if (api->video_get_info) {
        struct VideoInfo vi;
        if (api->video_get_info(&vi) == 0 && vi.width > 0 && vi.height > 0) {
            screen_w = vi.width;
            screen_h = vi.height;
            video_mode = vi.mode;
        }
    }

    c->api = api;
    gui_canvas_font_open(c,api);
    c->managed=0;
    c->region_count=0;
    c->clip_enabled=0;
    c->clip_x=c->clip_y=c->clip_w=c->clip_h=0;
    c->text_aa=0;
    c->fb = (u8*)(usize)GUI_FRAMEBUFFER_NEW_ADDR;
    c->current_fb = (u8*)(usize)GUI_FRAMEBUFFER_CURRENT_ADDR;
    c->view_w = view_w;
    c->view_h = view_h;
    if (video_mode == VIDEO_MODE_GFX_320X200X256) {
        c->view_w = screen_w;
        c->view_h = screen_h;
    }
    c->screen_w = screen_w;
    c->screen_h = screen_h;
    needed_bytes = (usize)screen_w * (usize)screen_h;
    c->use_backbuffer = (api->video_put_pixel != 0) && (needed_bytes <= GUI_FRAMEBUFFER_SLOT_BYTES);
    c->force_full_redraw = 1;
    if (!c->use_backbuffer) {
        c->current_fb = 0;
    }
    struct GuiSurface surface;
    if(api->window_surface && api->window_surface(&surface)==0) {
        c->fb=surface.back;c->current_fb=surface.front;
        c->screen_w=c->view_w=surface.width;c->screen_h=c->view_h=surface.height;
        c->managed=c->use_backbuffer=1;c->text_aa=gui_smooth(api);
    }
}

static inline int gui_enter_graphics_mode(const struct KernelApi* api, int view_w, int view_h) {
    if (api->video_set_mode_ex) {
        if (api->video_set_mode_ex(VIDEO_MODE_GFX_320X200X256, view_w, view_h) == 0) {
            return 0;
        }
    }
    return api->video_set_mode ? api->video_set_mode(VIDEO_MODE_GFX_320X200X256) : -1;
}

static inline void gui_sync_mouse_bounds(const struct GuiCanvas* c) {
    if (c->api->mouse_set_bounds) {
        c->api->mouse_set_bounds(c->screen_w - 1, c->screen_h - 1);
    }
}

#endif
