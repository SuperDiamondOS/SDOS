#ifndef SDOS_FONT_UTF8_H
#define SDOS_FONT_UTF8_H

/* Bounded scalar decoding. Invalid bytes consume one byte, never read past end. */
static inline unsigned sdos_unicode_scalar(unsigned cp) {
    return cp <= 0x10FFFFU && !(cp >= 0xD800U && cp <= 0xDFFFU);
}
static inline unsigned sdos_utf8_next(const char** cursor, const char* end) {
    const unsigned char* p = (const unsigned char*)*cursor;
    unsigned cp, need, minimum;
    if (*cursor >= end) return 0;
    (*cursor)++;
    if (*p < 0x80U) return *p;
    if (*p >= 0xC2U && *p <= 0xDFU) { cp = *p & 31U; need = 2; minimum = 0x80; }
    else if (*p >= 0xE0U && *p <= 0xEFU) { cp = *p & 15U; need = 3; minimum = 0x800; }
    else if (*p >= 0xF0U && *p <= 0xF4U) { cp = *p & 7U; need = 4; minimum = 0x10000; }
    else return 0xFFFDU;
    if (end - (const char*)p < (long)need) return 0xFFFDU;
    for (unsigned i = 1; i < need; i++) {
        if ((p[i] & 0xC0U) != 0x80U) return 0xFFFDU;
        cp = (cp << 6) | (p[i] & 63U);
    }
    if (cp < minimum || !sdos_unicode_scalar(cp)) return 0xFFFDU;
    *cursor = (const char*)p + need;
    return cp;
}
static inline unsigned sdos_utf8_encode(unsigned cp, char out[4]) {
    if (!sdos_unicode_scalar(cp)) cp = 0xFFFD;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 63)); return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 63));
        out[2] = (char)(0x80 | (cp & 63)); return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 63));
    out[2] = (char)(0x80 | ((cp >> 6) & 63)); out[3] = (char)(0x80 | (cp & 63)); return 4;
}
/* Presentation selectors and joiners do not create extra monospace cells.
   Sequences are not shaped: their visible bases remain independent glyphs. */
static inline int sdos_font_ignorable(unsigned cp) {
    return cp == 0x200BU || cp == 0x200CU || cp == 0x200DU || cp == 0xFEFFU ||
           (cp >= 0xFE00U && cp <= 0xFE0FU) || (cp >= 0xE0100U && cp <= 0xE01EFU);
}
static inline unsigned sdos_utf8_cells(const char* text, const char* end) {
    unsigned cells = 0;
    while (text < end) if (!sdos_font_ignorable(sdos_utf8_next(&text, end))) cells++;
    return cells;
}
#endif
