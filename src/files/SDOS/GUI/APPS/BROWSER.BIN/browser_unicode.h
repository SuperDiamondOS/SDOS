#ifndef SDOS_BROWSER_UNICODE_H
#define SDOS_BROWSER_UNICODE_H
#include "../../../LIBS/GRAPHICS/FONT/font_utf8.h"

static u32 decode_utf8(const char** input, const char* end) {
    return sdos_utf8_next(input, end);
}

/* A bounded common-entity subset, not the full WHATWG named-entity table. */
static u32 decode_entity(const char** input, const char* end) {
    static const struct { const char* name; u32 cp; } names[] = {
        {"lt;", '<'}, {"gt;", '>'}, {"amp;", '&'}, {"quot;", '"'}, {"apos;", '\''},
        {"nbsp;", 0xA0}, {"copy;", 0xA9}, {"reg;", 0xAE}, {"trade;", 0x2122},
        {"cent;", 0xA2}, {"pound;", 0xA3}, {"yen;", 0xA5}, {"euro;", 0x20AC},
        {"ndash;", 0x2013}, {"mdash;", 0x2014}, {"lsquo;", 0x2018}, {"rsquo;", 0x2019},
        {"ldquo;", 0x201C}, {"rdquo;", 0x201D}, {"hellip;", 0x2026}, {"bull;", 0x2022},
        {"middot;", 0xB7}, {"times;", 0xD7}, {"divide;", 0xF7},
        {"larr;", 0x2190}, {"rarr;", 0x2192}, {"uarr;", 0x2191}, {"darr;", 0x2193},
        {"star;", 0x2606}, {"starf;", 0x2605}, {"bigstar;", 0x2605},
        {"hearts;", 0x2665}, {"heartsuit;", 0x2665}, {"check;", 0x2713}
    };
    const char* p = *input;
    if (p >= end) return 0;
    if (*p != '&') return decode_utf8(input, end);
    if (end - p >= 2 && p[1] == '#') {
        const char* q = p + 2;
        u32 cp = 0, base = 10;
        int digits = 0;
        if (q < end && (*q == 'x' || *q == 'X')) { base = 16; q++; }
        while (q < end) {
            int d = *q >= '0' && *q <= '9' ? *q - '0' :
                *q >= 'a' && *q <= 'f' ? *q - 'a' + 10 :
                *q >= 'A' && *q <= 'F' ? *q - 'A' + 10 : -1;
            if (d < 0 || (u32)d >= base) break;
            if (cp <= 0x10FFFFU) cp = cp * base + (u32)d;
            q++; digits = 1;
        }
        if (digits) {
            if (q < end && *q == ';') q++;
            *input = q;
            if (!cp || !sdos_unicode_scalar(cp)) return 0xFFFD;
            /* HTML numeric references use Windows-1252 for the C1 range. */
            if (cp >= 0x80 && cp <= 0x9F) {
                static const unsigned short c1[32] = {
                    0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,
                    0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,
                    0x90,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
                    0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178
                };
                cp = c1[cp - 0x80];
            }
            return cp;
        }
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        const char* q = p + 1;
        const char* name = names[i].name;
        while (q < end && *name && *q == *name) { q++; name++; }
        if (!*name) { *input = q; return names[i].cp; }
    }
    *input = p + 1;
    return '&';
}

static void decode_entities(char* out, usize cap, const char* input, usize length) {
    const char* p = input;
    const char* end = input + length;
    usize used = 0;
    if (!cap) return;
    while (p < end) {
        char encoded[4];
        u32 cp = *p == '&' ? decode_entity(&p, end) : decode_utf8(&p, end);
        unsigned n = sdos_utf8_encode(cp ? cp : 0xFFFD, encoded);
        if (n >= cap - used) break;
        for (unsigned i = 0; i < n; i++) out[used++] = encoded[i];
    }
    out[used] = 0;
}
#endif
