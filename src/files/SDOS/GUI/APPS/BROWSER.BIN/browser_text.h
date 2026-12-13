#ifndef SDOS_BROWSER_TEXT_H
#define SDOS_BROWSER_TEXT_H
/* Freestanding string helpers shared by main.c and BROWSVC.LIB. */
#include "user_api.h"

static usize str_len(const char* text) {
    usize n = 0;
    while (text && text[n]) {
        n++;
    }
    return n;
}

static void str_copy(char* dst, const char* src, usize cap) {
    usize i = 0;
    if (!dst || cap == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void byte_copy(void* destination, const void* source, usize length) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    usize i;
    for (i = 0U; i < length; i++) out[i] = in[i];
}

static void str_append(char* dst, usize cap, const char* src) {
    usize used = str_len(dst);
    usize i = 0;
    while (src && src[i] && used + 1U < cap) {
        dst[used++] = src[i++];
    }
    if (cap > 0U) {
        dst[used] = 0;
    }
}

static int ci_char(char a, char b) {
    if (a >= 'a' && a <= 'z') {
        a = (char)(a - ('a' - 'A'));
    }
    if (b >= 'a' && b <= 'z') {
        b = (char)(b - ('a' - 'A'));
    }
    return a == b;
}

static int ci_starts(const char* text, const char* prefix) {
    usize i = 0;
    while (prefix && prefix[i]) {
        if (!text || !text[i] || !ci_char(text[i], prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static u8 rgb_palette(int r, int g, int b) {
    r = (r * 5 + 127) / 255;
    g = (g * 5 + 127) / 255;
    b = (b * 5 + 127) / 255;
    return (u8)(16 + r * 36 + g * 6 + b);
}

static void append_usize_text(char* text, usize capacity, usize value) {
    char digits[16];
    usize count = 0U;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value && count < sizeof(digits));
    while (count) {
        char one[2];
        one[0] = digits[--count];
        one[1] = 0;
        str_append(text, capacity, one);
    }
}

#endif
