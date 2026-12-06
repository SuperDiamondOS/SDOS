#ifndef SDOS_SHUTDOWN_SCREEN_H
#define SDOS_SHUTDOWN_SCREEN_H
#include "types.h"

/* Allocation-free rendering for the final frame, including small VGA modes. */
static void shutdown_screen_draw(volatile u8* pixels, int stride, int rows,
                                 int x, int y, int width, int height,
                                 const u8* font) {
    static const char* const lines[] = {
        "READY TO SHUT DOWN", "HOLD POWER BUTTON", "TO POWER OFF."
    };
    if (!pixels || !font || stride <= 0 || rows <= 0 ||
        x < 0 || y < 0 || width <= 0 || height <= 0 ||
        x >= stride || y >= rows) return;
    if (width > stride - x) width = stride - x;
    if (height > rows - y) height = rows - y;
    for (int yy = 0; yy < height; yy++)
        for (int xx = 0; xx < width; xx++)
            pixels[(usize)(y + yy) * stride + x + xx] = 0;
    int top = height > 48 ? (height - 48) / 2 : 0;
    for (int line = 0; line < 3; line++) {
        const char* text = lines[line];
        int length = 0;
        while (text[length]) length++;
        int left = width > length * 8 ? (width - length * 8) / 2 : 0;
        for (int i = 0; i < length; i++) {
            const u8* glyph = font + (u8)text[i] * 8U;
            for (int row = 0; row < 8; row++) {
                int py = top + line * 20 + row;
                if (py >= height) continue;
                for (int col = 0; col < 8; col++) {
                    int px = left + i * 8 + col;
                    if (px < width && (glyph[row] & (1U << (7 - col))))
                        pixels[(usize)(y + py) * stride + x + px] = 15;
                }
            }
        }
    }
}
#endif
