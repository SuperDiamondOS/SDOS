#ifndef SDOS_PAINT_PICTURE_H
#define SDOS_PAINT_PICTURE_H
#include "../../../LIBS/KERNEL.LIB/user_api.h"

/* The picture and what can be drawn on it: no window, no files. */
struct Picture { int w, h; u8* pixels; };
struct Area { int x0, y0, x1, y1; };

static inline void picture_set(struct Picture* p, int x, int y, u8 color) {
    if (x >= 0 && y >= 0 && x < p->w && y < p->h) p->pixels[(usize)y * (usize)p->w + (usize)x] = color;
}
/* A round dot with this diameter. */
static inline void picture_dot(struct Picture* p, int x, int y, int size, u8 color) {
    if (size <= 1) { picture_set(p, x, y, color); return; }
    int first = -(size - 1) / 2;
    for (int j = 0; j < size; j++) for (int i = 0; i < size; i++) {
        int dx = 2 * i - size + 1, dy = 2 * j - size + 1;
        if (dx * dx + dy * dy <= size * size - (size > 2)) picture_set(p, x + first + i, y + first + j, color);
    }
}
static inline void picture_line(struct Picture* p, int x0, int y0, int x1, int y1, int size, u8 color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x1 > x0 ? 1 : -1, sy = y1 > y0 ? 1 : -1, error = dx - dy;
    for (;;) {
        picture_dot(p, x0, y0, size, color);
        if (x0 == x1 && y0 == y1) return;
        int twice = 2 * error;
        if (twice > -dy) { error -= dy; x0 += sx; }
        if (twice < dx) { error += dx; y0 += sy; }
    }
}
static inline int picture_inside(const struct Area* a, int oval, int x, int y) {
    if (x < a->x0 || y < a->y0 || x > a->x1 || y > a->y1) return 0;
    if (!oval) return 1;
    long long w = a->x1 - a->x0 + 1, h = a->y1 - a->y0 + 1;
    long long dx = (2 * x - a->x0 - a->x1) * h, dy = (2 * y - a->y0 - a->y1) * w;
    return dx * dx + dy * dy <= w * w * h * h;
}
/* A rectangle or an oval between two corners: full, or a line of this thickness. */
static inline void picture_shape(struct Picture* p, int x0, int y0, int x1, int y1, int oval, int full, int size, u8 color) {
    struct Area a = {x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0};
    struct Area inner = {a.x0 + size, a.y0 + size, a.x1 - size, a.y1 - size};
    int hole = !full && inner.x0 <= inner.x1 && inner.y0 <= inner.y1;
    for (int y = a.y0 < 0 ? 0 : a.y0; y <= a.y1 && y < p->h; y++)
        for (int x = a.x0 < 0 ? 0 : a.x0; x <= a.x1 && x < p->w; x++)
            if (picture_inside(&a, oval, x, y) && !(hole && picture_inside(&inner, oval, x, y))) picture_set(p, x, y, color);
}
/* Colours the connected area around a point. room: a u32 for each pixel. */
static inline void picture_fill(struct Picture* p, int x, int y, u8 color, u32* room) {
    if (x < 0 || y < 0 || x >= p->w || y >= p->h) return;
    u32 at = (u32)y * (u32)p->w + (u32)x, count = 0, w = (u32)p->w, total = w * (u32)p->h;
    u8 old = p->pixels[at];
    if (old == color) return;
    p->pixels[at] = color; room[count++] = at;
    while (count) {
        at = room[--count];
        u32 column = at % w, next[4]; int n = 0;
        if (column) next[n++] = at - 1U;
        if (column + 1U < w) next[n++] = at + 1U;
        if (at >= w) next[n++] = at - w;
        if (at + w < total) next[n++] = at + w;
        while (n--) if (p->pixels[next[n]] == old) { p->pixels[next[n]] = color; room[count++] = next[n]; }
    }
}
#endif
