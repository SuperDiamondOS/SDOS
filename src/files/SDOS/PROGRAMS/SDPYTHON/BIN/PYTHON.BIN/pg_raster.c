#include "pg_raster.h"
static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
unsigned char pg_rgb(unsigned r, unsigned g, unsigned b) {
    if (r == g && g == b) {
        if (!r) return 16;
        if (r == 255) return 231;
        unsigned gray = ((r > 8 ? r - 8 : 0) + 5) / 10;
        return (unsigned char)(232 + (gray > 23 ? 23 : gray));
    }
    return (unsigned char)(16 + 36 * ((r + 25) / 51) + 6 * ((g + 25) / 51) + (b + 25) / 51);
}
void pg_unpack(unsigned char color, int rgb[3]) {
    if (color >= 232) { rgb[0] = rgb[1] = rgb[2] = 8 + (color - 232) * 10; return; }
    if (color >= 16) { int n = color - 16; rgb[0] = n / 36 * 51; rgb[1] = n / 6 % 6 * 51; rgb[2] = n % 6 * 51; return; }
    static const unsigned char base[16][3] = {{0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},{128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
    for (int i = 0; i < 3; i++) rgb[i] = base[color][i];
}
struct PgRect pg_clip(struct PgRect a, struct PgRect b) {
    int x = max(a.x, b.x), y = max(a.y, b.y);
    return (struct PgRect){x, y, max(0, min(a.x + a.w, b.x + b.w) - x), max(0, min(a.y + a.h, b.y + b.h) - y)};
}
struct PgRect pg_fill(struct PgRaster* s, struct PgRect rect, unsigned char color) {
    rect = pg_clip(rect, (struct PgRect){0, 0, s->w, s->h});
    for (int y = rect.y; y < rect.y + rect.h; y++)
        for (int x = rect.x; x < rect.x + rect.w; x++) s->pixels[y * s->w + x] = color;
    return rect;
}
struct PgRect pg_blit(struct PgRaster* dst, const struct PgRaster* src, int x, int y, struct PgRect area) {
    struct PgRect source = pg_clip(area, (struct PgRect){0, 0, src->w, src->h});
    x += source.x - area.x; y += source.y - area.y;
    struct PgRect target = pg_clip((struct PgRect){x, y, source.w, source.h}, (struct PgRect){0, 0, dst->w, dst->h});
    int sx = source.x + target.x - x, sy = source.y + target.y - y;
    /* Reverse overlapping self-blits, like memmove, rather than smearing pixels. */
    int reverse = dst->pixels == src->pixels && target.y * dst->w + target.x > sy * src->w + sx;
    for (int row = 0; row < target.h; row++) {
        int yy = reverse ? target.h - 1 - row : row;
        for (int col = 0; col < target.w; col++) {
            int xx = reverse ? target.w - 1 - col : col;
            unsigned char pixel = src->pixels[(sy + yy) * src->w + sx + xx];
            if (pixel != src->key) dst->pixels[(target.y + yy) * dst->w + target.x + xx] = pixel;
        }
    }
    return target;
}
void pg_line(struct PgRaster* s, int x0, int y0, int x1, int y1, unsigned char color, int width) {
    int dx = x1 > x0 ? x1-x0 : x0-x1, dy = y1 > y0 ? y0-y1 : y1-y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, error = dx+dy;
    for (;;) {
        pg_fill(s, (struct PgRect){x0-width/2, y0-width/2, width, width}, color);
        if (x0 == x1 && y0 == y1) break;
        int e = error*2;
        if (e >= dy) { error += dy; x0 += sx; }
        if (e <= dx) { error += dx; y0 += sy; }
    }
}
void pg_circle(struct PgRaster* s, int cx, int cy, int radius, unsigned char color, int width) {
    int inner = radius - width;
    if (inner < 0) inner = 0;
    int x0 = max(0, cx-radius), y0 = max(0, cy-radius), x1 = min(s->w, cx+radius+1), y1 = min(s->h, cy+radius+1);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        int dx = x-cx, dy = y-cy, d = dx*dx+dy*dy;
        if (d <= radius*radius && (!width || d >= inner*inner)) s->pixels[y*s->w+x] = color;
    }
}
