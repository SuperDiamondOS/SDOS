#ifndef SDOS_GUI_CONFIG_H
#define SDOS_GUI_CONFIG_H

#include "user_api.h"

#define GUI_SETTINGS_PATH "/SDOS/GUI/CONFIG/SETTINGS.CFG"

#define GUI_DEFAULT_WIDTH 640
#define GUI_DEFAULT_HEIGHT 480
#define GUI_RES_MIN_W 192
#define GUI_RES_MIN_H 120
#define GUI_RES_MAX_W 1920
#define GUI_RES_MAX_H 1080

static inline int gui_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static inline void gui_clamp_resolution(int* w, int* h) {
    if (*w < GUI_RES_MIN_W) {
        *w = GUI_RES_MIN_W;
    }
    if (*h < GUI_RES_MIN_H) {
        *h = GUI_RES_MIN_H;
    }
    if (*w > GUI_RES_MAX_W) {
        *w = GUI_RES_MAX_W;
    }
    if (*h > GUI_RES_MAX_H) {
        *h = GUI_RES_MAX_H;
    }
    *w &= ~7;
    *h &= ~1;
}

static inline int gui_parse_u32(const char* s, usize* io_idx, int* out_value) {
    int value = 0;
    int found = 0;
    usize i = *io_idx;

    while (gui_is_digit(s[i])) {
        found = 1;
        value = value * 10 + (s[i] - '0');
        i++;
    }

    if (!found) {
        return 0;
    }

    *io_idx = i;
    *out_value = value;
    return 1;
}

static inline void gui_default_resolution(int* out_w, int* out_h) {
    *out_w = GUI_DEFAULT_WIDTH;
    *out_h = GUI_DEFAULT_HEIGHT;
}

static inline void gui_load_resolution(const struct KernelApi* api, int* out_w, int* out_h) {
    char buf[64];
    usize size = 0;
    usize i = 0;
    int w;
    int h;

    gui_default_resolution(&w, &h);

    if (!api->fs_read_file || api->fs_read_file(GUI_SETTINGS_PATH, buf, sizeof(buf) - 1, &size) != 0) {
        *out_w = w;
        *out_h = h;
        return;
    }

    buf[size] = 0;

    while (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n') {
        i++;
    }

    if (buf[i] == 'R' && buf[i + 1] == 'E' && buf[i + 2] == 'S' && buf[i + 3] == '=') {
        i += 4;
        if (gui_parse_u32(buf, &i, &w) && (buf[i] == 'x' || buf[i] == 'X')) {
            i++;
            if (!gui_parse_u32(buf, &i, &h)) {
                gui_default_resolution(&w, &h);
            }
        } else {
            gui_default_resolution(&w, &h);
        }
    }

    gui_clamp_resolution(&w, &h);
    *out_w = w;
    *out_h = h;
}

static inline int gui_save_resolution(const struct KernelApi* api, int w, int h) {
    char out[32];
    usize n = 0;
    int temp;
    int digits[4];
    int count;
    int i;

    if (!api->fs_write_file) {
        return -1;
    }

    gui_clamp_resolution(&w, &h);

    out[n++] = 'R';
    out[n++] = 'E';
    out[n++] = 'S';
    out[n++] = '=';

    temp = w;
    count = 0;
    do {
        digits[count++] = temp % 10;
        temp /= 10;
    } while (temp > 0 && count < 4);
    for (i = count - 1; i >= 0; i--) {
        out[n++] = (char)('0' + digits[i]);
    }

    out[n++] = 'x';

    temp = h;
    count = 0;
    do {
        digits[count++] = temp % 10;
        temp /= 10;
    } while (temp > 0 && count < 4);
    for (i = count - 1; i >= 0; i--) {
        out[n++] = (char)('0' + digits[i]);
    }

    out[n++] = '\n';
    out[n] = 0;

    return api->fs_write_file(GUI_SETTINGS_PATH, out, n);
}

#endif
