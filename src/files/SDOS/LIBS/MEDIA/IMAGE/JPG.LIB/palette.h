#ifndef SDOS_MEDIA_PALETTE_H
#define SDOS_MEDIA_PALETTE_H

/* Fixed xterm entries used by SDOS surfaces, not a uniform 51-step cube.
 * Leave the mutable first 16 entries alone. VGA16 can quantize these further. */
static inline unsigned media_cube_level(unsigned v) {
    return v < 48U ? 0U : v < 115U ? 1U : v < 155U ? 2U :
           v < 195U ? 3U : v < 235U ? 4U : 5U;
}
static inline unsigned media_square(int v) { return (unsigned)(v * v); }
static inline unsigned char media_palette(unsigned r, unsigned g, unsigned b) {
    static const unsigned char steps[6] = {0, 95, 135, 175, 215, 255};
    unsigned ri = media_cube_level(r), gi = media_cube_level(g), bi = media_cube_level(b);
    unsigned cost = media_square((int)r - steps[ri]) + media_square((int)g - steps[gi]) +
                    media_square((int)b - steps[bi]);
    unsigned sum = r + g + b;
    unsigned gray = sum < 9U ? 0U : (sum - 9U) / 30U;
    if (gray > 23U) gray = 23U;
    int value = (int)(8U + gray * 10U);
    unsigned gray_cost = media_square((int)r - value) + media_square((int)g - value) +
                         media_square((int)b - value);
    return (unsigned char)(gray_cost < cost ? 232U + gray : 16U + 36U * ri + 6U * gi + bi);
}
static inline void media_palette_rgb(unsigned char index, unsigned char* rgb) {
    static const unsigned char steps[6] = {0, 95, 135, 175, 215, 255};
    static const unsigned char basic[16][3] = {
        {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
        {128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}
    };
    if (index < 16U) {
        for (unsigned k = 0; k < 3; k++) rgb[k] = basic[index][k];
    } else if (index < 232U) {
        unsigned n = index - 16U;
        rgb[0] = steps[n / 36U]; rgb[1] = steps[n / 6U % 6U]; rgb[2] = steps[n % 6U];
    } else rgb[0] = rgb[1] = rgb[2] = (unsigned char)(8U + (index - 232U) * 10U);
}
#endif
