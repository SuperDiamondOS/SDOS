/* Reads .zip files (stored and deflated, without zip64 and passwords). Needs only u8, u16, u32.
   Everything in the file is checked: it comes from anywhere. */
#ifndef SDOS_ZIP_READER_H
#define SDOS_ZIP_READER_H
#define ZIP_NAME_MAX 121U
#define ZIP_WINDOW 32768U
#define ZIP_INPUT 262144U      /* each read finds the file and the place in it again */
typedef int (*zip_read_t)(void* user, u32 offset, void* data, u32 size);      /* 0: all of it read */
typedef int (*zip_write_t)(void* user, const void* data, u32 size);           /* 0: go on */
#define ZIP_FAST 9U
struct ZipHuffman { u16 count[16], symbol[288], fast[1U << ZIP_FAST]; };      /* fast: codes of up to 9 bits, symbol | length << 12 */
struct Zip {
    zip_read_t read; void* user;
    u32 size, at, end, left;                 /* the list of files: next entry, its end, entries left */
    /* for one file */
    zip_write_t write; void* write_user;
    u32 in_at, in_left, in_pos, in_count, bits, bit_count, out_pos, out_total, out_size, crc;
    int failed;
    struct ZipHuffman literals, distances;
    u32 crc_table[256];
    u8 input[ZIP_INPUT], window[ZIP_WINDOW];
};
struct ZipEntry { char name[ZIP_NAME_MAX]; u32 method, crc, packed, size, header; int folder; };

static u32 zip_16(const u8* p) { return p[0] | (u32)p[1] << 8; }
static u32 zip_32(const u8* p) { return zip_16(p) | zip_16(p + 2) << 16; }

/* 0, or -1: not a .zip file that can be read. */
static int zip_open(struct Zip* z, zip_read_t read, void* user, u32 size) {
    z->read = read; z->user = user; z->size = size;
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320U ^ (c >> 1) : c >> 1; z->crc_table[i] = c; }
    /* The end record is in the last 22 bytes, or before a comment of up to 65535. */
    for (u32 back = 22; back <= size && back <= 22 + 65535U;) {
        u32 n = size - back + 22 < ZIP_INPUT ? size - back + 22 : ZIP_INPUT, start = size - back + 22 - n;
        if (n < 22 || read(user, start, z->input, n)) return -1;
        for (u32 i = n - 22 + 1; i-- > 0;) {
            const u8* p = z->input + i;
            if (zip_32(p) != 0x06054b50U || start + i + 22 + zip_16(p + 20) != size) continue;
            u32 length = zip_32(p + 12), at = zip_32(p + 16);
            if (zip_16(p + 4) || zip_16(p + 6) || zip_16(p + 8) != zip_16(p + 10) || at > start + i || length > start + i - at) return -1;
            z->at = at; z->end = at + length; z->left = zip_16(p + 10);
            return 0;
        }
        if (!start) break;
        back += n - 21;
    }
    return -1;
}
/* A name that stays inside the folder where it is unpacked, on every kind of drive. */
static int zip_name(char* s, u32 n, int* folder) {
    u32 part = 0;
    *folder = 0;
    for (u32 i = 0; i < n; i++) {
        u8 c = (u8)s[i];
        if (c == '\\') s[i] = '/', c = '/';                    /* some Windows programs write these */
        if (c < 32 || c == 127 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return -1;
        if (c != '/') continue;
        if (i == part || s[i - 1] == '.' || s[i - 1] == ' ') return -1;      /* also "." and ".." */
        part = i + 1;
    }
    if (n && part == n) { *folder = 1; s[n - 1] = 0; return 0; }
    s[n] = 0;
    return !n || s[n - 1] == '.' || s[n - 1] == ' ' ? -1 : 0;
}
/* The next file or folder: 1, 0 after the last, -1: damaged, or it uses something unknown. */
static int zip_next(struct Zip* z, struct ZipEntry* e) {
    u8 h[46];
    if (!z->left) return 0;
    if (z->end - z->at < 46 || z->read(z->user, z->at, h, 46) || zip_32(h) != 0x02014b50U) return -1;
    u32 name = zip_16(h + 28), more = zip_16(h + 30) + zip_16(h + 32);
    if (z->end - z->at - 46 < name + more || !name || name >= ZIP_NAME_MAX || z->read(z->user, z->at + 46, e->name, name)) return -1;
    e->method = zip_16(h + 10); e->crc = zip_32(h + 16); e->packed = zip_32(h + 20); e->size = zip_32(h + 24); e->header = zip_32(h + 42);
    if ((zip_16(h + 8) & 1) || zip_name(e->name, name, &e->folder)) return -1;
    if (!e->folder && e->method != 0 && e->method != 8) return -1;
    z->at += 46 + name + more; z->left--;
    return 1;
}

static int zip_byte(struct Zip* z) {
    if (z->in_pos == z->in_count) {
        u32 n = z->in_left < ZIP_INPUT ? z->in_left : ZIP_INPUT;
        if (!n || z->failed || z->read(z->user, z->in_at, z->input, n)) { z->failed = 1; return 0; }
        z->in_at += n; z->in_left -= n; z->in_pos = 0; z->in_count = n;
    }
    return z->input[z->in_pos++];
}
static u32 zip_bits(struct Zip* z, u32 n) {
    while (z->bit_count < n) { z->bits |= (u32)zip_byte(z) << z->bit_count; z->bit_count += 8; }
    u32 v = z->bits & ((1U << n) - 1);
    z->bits >>= n; z->bit_count -= n;
    return v;
}
static void zip_flush(struct Zip* z) {
    u32 c = z->crc;
    for (u32 i = 0; i < z->out_pos; i++) c = z->crc_table[(c ^ z->window[i]) & 255] ^ (c >> 8);
    z->crc = c;
    if (z->out_pos && !z->failed && z->write(z->write_user, z->window, z->out_pos)) z->failed = 1;
    z->out_pos = 0;
}
static void zip_put(struct Zip* z, int c) {
    if (z->out_total == z->out_size) { z->failed = 1; return; }
    z->window[z->out_pos++] = (u8)c; z->out_total++;
    if (z->out_pos == ZIP_WINDOW) zip_flush(z);
}
/* Codes may be incomplete only where that is allowed (one distance): decoding refuses unused ones. */
static int zip_huffman(struct ZipHuffman* h, const u8* lengths, u32 n) {
    u16 at[16]; int left = 1;
    for (u32 i = 0; i < 16; i++) h->count[i] = 0;
    for (u32 i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    for (u32 i = 1; i < 16; i++) { left = left * 2 - h->count[i]; if (left < 0) return -1; }
    at[1] = 0;
    for (u32 i = 1; i < 15; i++) at[i + 1] = (u16)(at[i] + h->count[i]);
    for (u32 i = 0; i < n; i++) if (lengths[i]) h->symbol[at[lengths[i]]++] = (u16)i;
    for (u32 i = 0; i < 1U << ZIP_FAST; i++) h->fast[i] = 0;
    u32 code = 0, index = 0;
    for (u32 bits = 1; bits <= ZIP_FAST; bits++, code <<= 1) for (u32 i = 0; i < h->count[bits]; i++, code++, index++) {
        u32 turned = 0;                                  /* codes start with their highest bit */
        for (u32 b = 0; b < bits; b++) turned |= (code >> b & 1) << (bits - 1 - b);
        for (; turned < 1U << ZIP_FAST; turned += 1U << bits) h->fast[turned] = (u16)(h->symbol[index] | bits << 12);
    }
    return 0;
}
static int zip_symbol(struct Zip* z, const struct ZipHuffman* h) {
    int code = 0, first = 0, index = 0;
    while (z->bit_count < ZIP_FAST && (z->in_pos < z->in_count || z->in_left) && !z->failed) { z->bits |= (u32)zip_byte(z) << z->bit_count; z->bit_count += 8; }
    u32 known = h->fast[z->bits & ((1U << ZIP_FAST) - 1)], size = known >> 12;
    if (size && size <= z->bit_count) { z->bits >>= size; z->bit_count -= size; return (int)(known & 0xfffU); }
    for (u32 i = 1; i < 16; i++) {
        code |= (int)zip_bits(z, 1);
        if (z->failed) return -1;
        int count = h->count[i];
        if (code - first < count) return h->symbol[index + code - first];
        index += count; first = (first + count) << 1; code <<= 1;
    }
    z->failed = 1;
    return -1;
}
static void zip_codes(struct Zip* z) {
    static const u16 length_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const u8 length_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const u16 distance_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const u8 distance_extra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    while (!z->failed) {
        int s = zip_symbol(z, &z->literals);
        if (s < 0 || s == 256) return;
        if (s < 256) { zip_put(z, s); continue; }
        if (s > 285) { z->failed = 1; return; }
        u32 length = length_base[s - 257] + zip_bits(z, length_extra[s - 257]);
        int d = zip_symbol(z, &z->distances);
        if (d < 0 || d > 29) { z->failed = 1; return; }
        u32 distance = distance_base[d] + zip_bits(z, distance_extra[d]);
        if (distance > z->out_total) { z->failed = 1; return; }
        while (length-- && !z->failed) zip_put(z, z->window[(z->out_pos + ZIP_WINDOW - distance) % ZIP_WINDOW]);
    }
}
static void zip_dynamic(struct Zip* z) {
    static const u8 order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    u8 lengths[320]; u32 literals = zip_bits(z, 5) + 257, distances = zip_bits(z, 5) + 1, codes = zip_bits(z, 4) + 4, n = 0;
    if (literals > 286 || distances > 30) { z->failed = 1; return; }
    for (u32 i = 0; i < 19; i++) lengths[order[i]] = i < codes ? (u8)zip_bits(z, 3) : 0;
    if (zip_huffman(&z->literals, lengths, 19)) { z->failed = 1; return; }
    while (n < literals + distances && !z->failed) {
        int s = zip_symbol(z, &z->literals);
        if (s < 0) return;
        if (s < 16) { lengths[n++] = (u8)s; continue; }
        u8 value = 0; u32 repeat;
        if (s == 16) { if (!n) { z->failed = 1; return; } value = lengths[n - 1]; repeat = 3 + zip_bits(z, 2); }
        else repeat = s == 17 ? 3 + zip_bits(z, 3) : 11 + zip_bits(z, 7);
        if (n + repeat > literals + distances) { z->failed = 1; return; }
        while (repeat--) lengths[n++] = value;
    }
    if (z->failed || !lengths[256] || zip_huffman(&z->literals, lengths, literals) || zip_huffman(&z->distances, lengths + literals, distances)) { z->failed = 1; return; }
    zip_codes(z);
}
static void zip_fixed(struct Zip* z) {
    u8 lengths[288];
    for (u32 i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    (void)zip_huffman(&z->literals, lengths, 288);
    for (u32 i = 0; i < 30; i++) lengths[i] = 5;
    (void)zip_huffman(&z->distances, lengths, 30);
    zip_codes(z);
}
/* Unpacks one file in pieces of up to ZIP_WINDOW bytes. 0, or -1: damaged, or write stopped it. */
static int zip_extract(struct Zip* z, const struct ZipEntry* e, zip_write_t write, void* user) {
    u8 h[30];
    if (e->header > z->size || z->size - e->header < 30 || z->read(z->user, e->header, h, 30) || zip_32(h) != 0x04034b50U) return -1;
    u32 skip = 30 + zip_16(h + 26) + zip_16(h + 28);
    if (z->size - e->header < skip || z->size - e->header - skip < e->packed) return -1;
    z->in_at = e->header + skip; z->in_left = e->packed; z->in_pos = z->in_count = z->bits = z->bit_count = 0;
    z->out_pos = z->out_total = 0; z->out_size = e->size; z->crc = 0xffffffffU; z->failed = 0; z->write = write; z->write_user = user;
    if (!e->method) {
        if (e->packed != e->size) return -1;
        while (z->out_total < e->size && !z->failed) zip_put(z, zip_byte(z));
    } else for (u32 last = 0; !last && !z->failed;) {
        last = zip_bits(z, 1);
        u32 type = zip_bits(z, 2);
        if (type == 0) {
            z->bits >>= z->bit_count & 7; z->bit_count &= ~7U;       /* goes on at a whole byte; some may be read already */
            u32 n = zip_bits(z, 16), inverse = zip_bits(z, 16);
            if ((n ^ inverse) != 0xffffU) z->failed = 1;
            while (n-- && !z->failed) zip_put(z, zip_byte(z));
        } else if (type == 1) zip_fixed(z);
        else if (type == 2) zip_dynamic(z);
        else z->failed = 1;
    }
    zip_flush(z);
    return z->failed || z->out_total != e->size || (z->crc ^ 0xffffffffU) != e->crc ? -1 : 0;
}
#endif
