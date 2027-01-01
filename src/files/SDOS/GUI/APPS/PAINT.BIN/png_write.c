#include "png_write.h"
#include "../../../LIBS/MEDIA/IMAGE/JPG.LIB/palette.h"

/* Deflate with the fixed codes. It looks for repetitions in two places only: the pixel
   before and the row above. Drawings consist of little else. */
struct Bits { u8* out; usize size; u32 held, count; };

static void put(struct Bits* b, u32 value, u32 count) {
    b->held |= value << b->count;
    b->count += count;
    while (b->count >= 8U) { b->out[b->size++] = (u8)b->held; b->held >>= 8; b->count -= 8U; }
}
/* Huffman codes start with their highest bit. */
static void put_code(struct Bits* b, u32 code, u32 count) {
    u32 turned = 0;
    for (u32 i = 0; i < count; i++) turned |= (code >> i & 1U) << (count - 1U - i);
    put(b, turned, count);
}
static void put_symbol(struct Bits* b, u32 symbol) {
    if (symbol < 144U) put_code(b, 0x30U + symbol, 8);
    else if (symbol < 256U) put_code(b, 0x190U + symbol - 144U, 9);
    else if (symbol < 280U) put_code(b, symbol - 256U, 7);
    else put_code(b, 0xc0U + symbol - 280U, 8);
}
static void put_match(struct Bits* b, u32 length, u32 distance) {
    u32 symbol, extra = 0, rest = 0;
    if (length == 258U) symbol = 285U;
    else if (length < 11U) symbol = 254U + length;
    else {
        u32 n = length - 3U;
        while (n >> (extra + 3U)) extra++;
        symbol = 257U + extra * 4U + (n >> extra);
        rest = n & ((1U << extra) - 1U);
    }
    put_symbol(b, symbol); put(b, rest, extra);
    u32 n = distance - 1U; extra = 0;
    if (n < 4U) { put_code(b, n, 5); return; }
    while (n >> (extra + 2U)) extra++;
    put_code(b, extra * 2U + (n >> extra), 5); put(b, n & ((1U << extra) - 1U), extra);
}

static void big(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 checksum(const u8* p, usize size) {
    u32 table[16], crc = ~0U;
    for (u32 i = 0; i < 16U; i++) {
        u32 v = i;
        for (int k = 0; k < 4; k++) v = v & 1U ? v >> 1 ^ 0xedb88320U : v >> 1;
        table[i] = v;
    }
    while (size--) {
        crc ^= *p++;
        crc = crc >> 4 ^ table[crc & 15U];
        crc = crc >> 4 ^ table[crc & 15U];
    }
    return ~crc;
}
/* The data of the chunk is at out + 8 already. Returns the size of the whole chunk. */
static usize chunk(u8* out, const char* type, usize size) {
    big(out, (u32)size);
    for (int i = 0; i < 4; i++) out[4 + i] = (u8)type[i];
    big(out + 8U + size, checksum(out + 4, size + 4U));
    return size + 12U;
}

usize png_write_bound(u32 width, u32 height) {
    usize raw = ((usize)width + 1U) * height;
    return raw + raw / 8U + 1024U;
}

/* The picture as PNG compresses it: a 0 (no filter) before each row. */
struct Rows { const u8* pixels; u32 width; };
static u8 raw_at(const struct Rows* r, u32 x, u32 y) {
    return x ? r->pixels[(usize)y * r->width + x - 1U] : 0;
}

usize png_write(const u8* pixels, u32 width, u32 height, u8* out) {
    static const u8 signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    usize at = 0;
    for (; at < 8U; at++) out[at] = signature[at];
    u8* data = out + at + 8U;
    big(data, width); big(data + 4, height);
    data[8] = 8; data[9] = 3; data[10] = data[11] = data[12] = 0;
    at += chunk(out + at, "IHDR", 13);
    data = out + at + 8U;
    for (u32 i = 0; i < 256U; i++) media_palette_rgb((u8)i, data + i * 3U);
    at += chunk(out + at, "PLTE", 768);

    struct Bits b = {out + at + 8U, 0, 0, 0};
    struct Rows rows = {pixels, width};
    u32 stride = width + 1U, low = 1, high = 0;
    usize total = (usize)stride * height, position = 0;
    b.out[b.size++] = 0x78; b.out[b.size++] = 1;
    put(&b, 1, 1); put(&b, 1, 2);                /* the only block, fixed codes */
    u32 x = 0, y = 0;
    while (position < total) {
        u32 best = 0, distance = 0;
        for (u32 way = 0; way < 2U; way++) {
            u32 back = way ? stride : 1U, n = 0;
            if (position < back || back > 32768U) continue;
            u32 ax = x, ay = y, bx = way ? x : x ? x - 1U : width, by = way || !x ? y - 1U : y;
            while (n < 258U && position + n < total && raw_at(&rows, ax, ay) == raw_at(&rows, bx, by)) {
                n++;
                if (++ax == stride) { ax = 0; ay++; }
                if (++bx == stride) { bx = 0; by++; }
            }
            if (n > best) { best = n; distance = back; }
        }
        if (best < 3U) best = 0;
        if (best) put_match(&b, best, distance);
        else { put_symbol(&b, raw_at(&rows, x, y)); best = 1; }
        position += best;
        while (best--) {
            low += raw_at(&rows, x, y); if (low >= 65521U) low -= 65521U;
            high += low; if (high >= 65521U) high -= 65521U;
            if (++x == stride) { x = 0; y++; }
        }
    }
    put_symbol(&b, 256);
    if (b.count) put(&b, 0, 8U - b.count);
    big(b.out + b.size, high << 16 | low); b.size += 4U;
    at += chunk(out + at, "IDAT", b.size);
    at += chunk(out + at, "IEND", 0);
    return at;
}
