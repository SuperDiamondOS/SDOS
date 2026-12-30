#include "browser_image.h"

#define PNG_MAX_WIDTH 4096U
#define PNG_MAX_HEIGHT 8192U
#define PNG_MAX_PIXELS 4194304U
#define PNG_MAX_RAW_BYTES (12U * 1024U * 1024U)
#define PNG_MAX_COMPRESSED_BYTES (4U * 1024U * 1024U)
#define DEFLATE_MAX_SYMBOLS 320U
#define HUFFMAN_FAST_BITS 9U
#define HUFFMAN_FAST_SIZE (1U << HUFFMAN_FAST_BITS)
#define PNG_YIELD_BYTES 65536U
#define GIF_MAX_FRAMES 32U
#define GIF_MAX_ANIMATION_PIXELS 2097152U

struct BitReader {
    const u8* data;
    usize size;
    usize byte_pos;
    u32 bits;
    u32 bit_count;
    int failed;
};

struct Huffman {
    u16 symbols[DEFLATE_MAX_SYMBOLS];
    u16 counts[16],first[16],offset[16];
    /* Low four bits are the length; zero selects the canonical fallback. */
    u16 fast[HUFFMAN_FAST_SIZE];
};

struct InflateProgress {
    usize input,output;
    u32 blocks;
};

static void png_yield(const struct KernelApi* api) {
    if (api && api->yield) api->yield();
}

static void inflate_checkpoint(const struct KernelApi* api,
                               struct InflateProgress* progress,
                               usize input, usize output, u32 blocks) {
    progress->blocks += blocks;
    /* Empty blocks still rebuild tables, so output alone cannot bound work. */
    if (input - progress->input >= PNG_YIELD_BYTES ||
        output - progress->output >= PNG_YIELD_BYTES || progress->blocks >= 64U) {
        progress->input = input;
        progress->output = output;
        progress->blocks = 0U;
        png_yield(api);
    }
}

static u32 read_be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static void memory_zero(void* data, usize size) {
    u8* p = (u8*)data;
    usize i;
    for (i = 0U; i < size; i++) p[i] = 0U;
}

static u32 bits_read(struct BitReader* reader, u32 count) {
    u32 mask;
    u32 value;
    while (reader->bit_count < count) {
        if (reader->byte_pos >= reader->size) {
            reader->failed = 1;
            return 0U;
        }
        reader->bits |= (u32)reader->data[reader->byte_pos++] << reader->bit_count;
        reader->bit_count += 8U;
    }
    mask = count == 32U ? 0xFFFFFFFFU : ((1U << count) - 1U);
    value = reader->bits & mask;
    reader->bits >>= count;
    reader->bit_count -= count;
    return value;
}

static int huffman_build(struct Huffman* table, const u8* lengths, u16 symbols) {
    u16 next[16];
    u32 code = 0U;
    u16 symbol;
    u8 length;
    if (symbols > DEFLATE_MAX_SYMBOLS) return 0;
    memory_zero(table, sizeof(*table));
    memory_zero(next, sizeof(next));
    for (symbol = 0U; symbol < symbols; symbol++) {
        if (lengths[symbol] > 15U) return 0;
        if (lengths[symbol] != 0U) table->counts[lengths[symbol]]++;
    }
    for (length = 1U; length <= 15U; length++) {
        code = (code + table->counts[length - 1U]) << 1;
        if(code+table->counts[length]>(1U<<length))return 0;
        table->first[length]=(u16)code;
        table->offset[length]=table->offset[length-1]+table->counts[length-1];
        next[length]=table->offset[length];
    }
    for (symbol = 0U; symbol < symbols; symbol++) {
        length = lengths[symbol];
        if(length)table->symbols[next[length]++]=symbol;
    }
    for (length = 1U; length <= HUFFMAN_FAST_BITS; length++) {
        u16 i;
        for (i = 0U; i < table->counts[length]; i++) {
            u32 canonical = table->first[length] + i;
            u32 reversed = 0U;
            u32 bit;
            u32 slot;
            u16 entry = (u16)((table->symbols[table->offset[length] + i] << 4) | length);
            for (bit = 0U; bit < length; bit++) {
                reversed = (reversed << 1) | (canonical & 1U);
                canonical >>= 1;
            }
            for (slot = reversed; slot < HUFFMAN_FAST_SIZE; slot += 1U << length)
                table->fast[slot] = entry;
        }
    }
    return 1;
}

static int huffman_decode(struct BitReader* reader, const struct Huffman* table) {
    u16 code = 0U;
    u8 length;
    if (reader->failed) return -1;
    /* Lookahead is optional: a final short code need not have nine bits left. */
    while (reader->bit_count < HUFFMAN_FAST_BITS && reader->byte_pos < reader->size) {
        reader->bits |= (u32)reader->data[reader->byte_pos++] << reader->bit_count;
        reader->bit_count += 8U;
    }
    if (reader->bit_count >= HUFFMAN_FAST_BITS) {
        u16 entry = table->fast[reader->bits & (HUFFMAN_FAST_SIZE - 1U)];
        length = (u8)(entry & 15U);
        if (length != 0U) {
            reader->bits >>= length;
            reader->bit_count -= length;
            return entry >> 4;
        }
    }
    for (length = 1U; length <= 15U; length++) {
        code = (u16)((code<<1)|bits_read(reader,1U));
        if (reader->failed) return -1;
        /* Canonical codes of a given length occupy one contiguous range. */
        if(code>=table->first[length]&&code-table->first[length]<table->counts[length])
            return table->symbols[table->offset[length]+code-table->first[length]];
    }
    reader->failed = 1;
    return -1;
}

static int fixed_tables(struct Huffman* literals, struct Huffman* distances) {
    u8 lit_lengths[288];
    u8 dist_lengths[32];
    u16 i;
    for (i = 0U; i <= 143U; i++) lit_lengths[i] = 8U;
    for (; i <= 255U; i++) lit_lengths[i] = 9U;
    for (; i <= 279U; i++) lit_lengths[i] = 7U;
    for (; i <= 287U; i++) lit_lengths[i] = 8U;
    for (i = 0U; i < 32U; i++) dist_lengths[i] = 5U;
    return huffman_build(literals, lit_lengths, 288U) &&
           huffman_build(distances, dist_lengths, 32U);
}

static int dynamic_tables(struct BitReader* reader, struct Huffman* literals,
                          struct Huffman* distances) {
    static const u8 order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    u8 code_lengths[19];
    u8 lengths[DEFLATE_MAX_SYMBOLS];
    struct Huffman code_table;
    u16 literal_count = (u16)(bits_read(reader, 5U) + 257U);
    u16 distance_count = (u16)(bits_read(reader, 5U) + 1U);
    u16 code_count = (u16)(bits_read(reader, 4U) + 4U);
    u16 total = (u16)(literal_count + distance_count);
    u16 i;
    if (reader->failed || total > DEFLATE_MAX_SYMBOLS) return 0;
    memory_zero(code_lengths, sizeof(code_lengths));
    memory_zero(lengths, sizeof(lengths));
    for (i = 0U; i < code_count; i++) code_lengths[order[i]] = (u8)bits_read(reader, 3U);
    if (reader->failed || !huffman_build(&code_table, code_lengths, 19U)) return 0;
    i = 0U;
    while (i < total) {
        int symbol = huffman_decode(reader, &code_table);
        u16 repeat;
        u8 value;
        if (symbol < 0) return 0;
        if (symbol <= 15) {
            lengths[i++] = (u8)symbol;
            continue;
        }
        if (symbol == 16) {
            if (i == 0U) return 0;
            repeat = (u16)(bits_read(reader, 2U) + 3U);
            value = lengths[i - 1U];
        } else if (symbol == 17) {
            repeat = (u16)(bits_read(reader, 3U) + 3U);
            value = 0U;
        } else if (symbol == 18) {
            repeat = (u16)(bits_read(reader, 7U) + 11U);
            value = 0U;
        } else return 0;
        if (reader->failed || i + repeat > total) return 0;
        while (repeat-- > 0U) lengths[i++] = value;
    }
    return huffman_build(literals, lengths, literal_count) &&
           huffman_build(distances, lengths + literal_count, distance_count);
}

static int inflate_zlib(const struct KernelApi* api,
                        const u8* input, usize input_size, u8* output,
                        usize output_capacity, usize* output_size) {
    static const u16 length_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,
        131,163,195,227,258
    };
    static const u8 length_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const u16 distance_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,
        1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const u8 distance_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    struct BitReader reader;
    struct InflateProgress progress = {0};
    usize used = 0U;
    int final = 0;
    if (input_size < 6U || (input[0] & 0x0FU) != 8U ||
        ((((u16)input[0] << 8) | input[1]) % 31U) != 0U || (input[1] & 0x20U)) return 0;
    reader.data = input + 2U;
    reader.size = input_size - 6U;
    reader.byte_pos = 0U;
    reader.bits = 0U;
    reader.bit_count = 0U;
    reader.failed = 0;
    while (!final && !reader.failed) {
        u32 type;
        inflate_checkpoint(api, &progress, reader.byte_pos, used, 1U);
        final = (int)bits_read(&reader, 1U);
        type = bits_read(&reader, 2U);
        if (type == 0U) {
            u16 length;
            u16 inverse;
            /* Drop padding only, retaining whole bytes prefetched by Huffman. */
            bits_read(&reader, reader.bit_count & 7U);
            length = (u16)bits_read(&reader, 16U);
            inverse = (u16)bits_read(&reader, 16U);
            if (reader.failed || (u16)(length ^ inverse) != 0xFFFFU ||
                length > reader.size - reader.byte_pos + reader.bit_count / 8U ||
                length > output_capacity - used) return 0;
            while (length > 0U) {
                usize count = PNG_YIELD_BYTES - (used - progress.output);
                if (count > length) count = length;
                length = (u16)(length - count);
                while (count-- > 0U) output[used++] = (u8)bits_read(&reader, 8U);
                inflate_checkpoint(api, &progress, reader.byte_pos, used, 0U);
            }
        } else if (type == 1U || type == 2U) {
            struct Huffman literals;
            struct Huffman distances;
            if (type == 1U) {
                if (!fixed_tables(&literals, &distances)) return 0;
            } else if (!dynamic_tables(&reader, &literals, &distances)) return 0;
            for (;;) {
                int symbol = huffman_decode(&reader, &literals);
                if (symbol < 0) return 0;
                if (symbol < 256) {
                    if (used >= output_capacity) return 0;
                    output[used++] = (u8)symbol;
                } else if (symbol == 256) break;
                else {
                    u32 length_index;
                    u32 length;
                    int distance_symbol;
                    u32 distance;
                    u32 copy;
                    if (symbol < 257 || symbol > 285) return 0;
                    length_index = (u32)(symbol - 257);
                    length = length_base[length_index] +
                             bits_read(&reader, length_extra[length_index]);
                    distance_symbol = huffman_decode(&reader, &distances);
                    if (distance_symbol < 0 || distance_symbol >= 30) return 0;
                    distance = distance_base[distance_symbol] +
                               bits_read(&reader, distance_extra[distance_symbol]);
                    if (reader.failed || distance == 0U || distance > used ||
                        used + length > output_capacity) return 0;
                    for (copy = 0U; copy < length; copy++) {
                        output[used] = output[used - distance];
                        used++;
                    }
                }
                inflate_checkpoint(api, &progress, reader.byte_pos, used, 0U);
            }
        } else return 0;
        inflate_checkpoint(api, &progress, reader.byte_pos, used, 0U);
    }
    if (reader.failed) return 0;
    *output_size = used;
    return 1;
}

static u8 paeth(u8 a, u8 b, u8 c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p - (int)a;
    int pb = p - (int)b;
    int pc = p - (int)c;
    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;
    return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

static u8 rgb_index(u8 r, u8 g, u8 b) {
    u8 ri = (u8)(((u32)r * 5U + 127U) / 255U);
    u8 gi = (u8)(((u32)g * 5U + 127U) / 255U);
    u8 bi = (u8)(((u32)b * 5U + 127U) / 255U);
    return (u8)(16U + 36U * ri + 6U * gi + bi);
}

int browser_png_decode_scaled(const struct KernelApi* api, const u8* data,
                              usize size, u32 max_width, u32 max_height,
                              struct BrowserBitmap* out) {
    static const u8 signature[8] = {137,80,78,71,13,10,26,10};
    u32 width = 0U;
    u32 height = 0U;
    u8 depth = 0U;
    u8 color_type = 0U;
    u8 interlace = 0U;
    u8 palette[256 * 3];
    u8 transparency[256];
    usize palette_entries = 0U;
    usize idat_size = 0U;
    usize position = 8U;
    usize yielded_at = 8U;
    u8* compressed = 0;
    u8* scanlines = 0;
    usize compressed_at = 0U;
    usize row_bytes;
    usize expected;
    usize actual = 0U;
    u32 channels;
    u32 y;
    u32 output_width;
    u32 output_height;
    usize i;
    if (!out) return -1;
    out->width = 0U;
    out->height = 0U;
    out->pixels = 0;
    out->alpha = 0;
    if (!api || !api->mem_alloc || !api->mem_free || !data || size < 33U) return -1;
    for (i = 0U; i < 8U; i++) if (data[i] != signature[i]) return -2;
    for (i = 0U; i < sizeof(transparency); i++) transparency[i] = 255U;
    while (position + 12U <= size) {
        u32 chunk_size = read_be32(data + position);
        const u8* type = data + position + 4U;
        const u8* chunk = data + position + 8U;
        if ((usize)chunk_size > size - position - 12U) return -2;
        if (type[0] == 'I' && type[1] == 'H' && type[2] == 'D' && type[3] == 'R') {
            if (chunk_size != 13U) return -2;
            width = read_be32(chunk);
            height = read_be32(chunk + 4U);
            depth = chunk[8];
            color_type = chunk[9];
            interlace = chunk[12];
        } else if (type[0] == 'P' && type[1] == 'L' && type[2] == 'T' && type[3] == 'E') {
            palette_entries = chunk_size / 3U;
            if (palette_entries > 256U) palette_entries = 256U;
            for (i = 0U; i < palette_entries * 3U; i++) palette[i] = chunk[i];
        } else if (type[0] == 't' && type[1] == 'R' && type[2] == 'N' && type[3] == 'S') {
            usize count = chunk_size > 256U ? 256U : chunk_size;
            for (i = 0U; i < count; i++) transparency[i] = chunk[i];
        } else if (type[0] == 'I' && type[1] == 'D' && type[2] == 'A' && type[3] == 'T') {
            if (chunk_size > PNG_MAX_COMPRESSED_BYTES ||
                idat_size > PNG_MAX_COMPRESSED_BYTES - chunk_size) return -3;
            idat_size += chunk_size;
        }
        position += 12U + chunk_size;
        if (position - yielded_at >= PNG_YIELD_BYTES) {
            yielded_at = position;
            png_yield(api);
        }
    }
    if (width == 0U || height == 0U || width > PNG_MAX_WIDTH ||
        height > PNG_MAX_HEIGHT || height > PNG_MAX_PIXELS / width ||
        depth != 8U || interlace != 0U || idat_size == 0U) return -3;
    channels = color_type == 0U ? 1U : color_type == 2U ? 3U :
               color_type == 3U ? 1U : color_type == 4U ? 2U :
               color_type == 6U ? 4U : 0U;
    if (channels == 0U || (color_type == 3U && palette_entries == 0U)) return -3;
    if (width > 0xFFFFFFFFU / channels) return -3;
    row_bytes = (usize)width * channels;
    if (height > 0U && row_bytes + 1U > 0xFFFFFFFFU / height) return -3;
    expected = (row_bytes + 1U) * (usize)height;
    if (expected > PNG_MAX_RAW_BYTES) return -3;
    output_width = width;
    output_height = height;
    if (max_width > 0U && output_width > max_width) {
        output_height = (height * max_width) / width;
        output_width = max_width;
        if (output_height == 0U) output_height = 1U;
    }
    if (max_height > 0U && output_height > max_height) {
        output_width = (output_width * max_height) / output_height;
        output_height = max_height;
        if (output_width == 0U) output_width = 1U;
    }
    compressed = (u8*)api->mem_alloc(idat_size);
    scanlines = (u8*)api->mem_alloc(expected);
    out->pixels = (u8*)api->mem_alloc((usize)output_width * output_height);
    out->alpha = (u8*)api->mem_alloc((usize)output_width * output_height);
    if (!compressed || !scanlines || !out->pixels || !out->alpha) goto failure;
    position = 8U;
    yielded_at = 8U;
    while (position + 12U <= size) {
        u32 chunk_size = read_be32(data + position);
        const u8* type = data + position + 4U;
        if ((usize)chunk_size > size - position - 12U) goto failure;
        if (type[0] == 'I' && type[1] == 'D' && type[2] == 'A' && type[3] == 'T') {
            i = 0U;
            while (i < chunk_size) {
                usize count = PNG_YIELD_BYTES - (compressed_at % PNG_YIELD_BYTES);
                if (count > chunk_size - i) count = chunk_size - i;
                usize end = i + count;
                for (; i < end; i++) compressed[compressed_at++] = data[position + 8U + i];
                if (compressed_at % PNG_YIELD_BYTES == 0U) png_yield(api);
            }
        }
        position += 12U + chunk_size;
        if (position - yielded_at >= PNG_YIELD_BYTES) {
            yielded_at = position;
            png_yield(api);
        }
    }
    if (!inflate_zlib(api, compressed, idat_size, scanlines, expected, &actual) || actual != expected) goto failure;
    for (y = 0U; y < height; y++) {
        u8 filter = scanlines[(row_bytes + 1U) * y];
        u8* dst = scanlines + (row_bytes + 1U) * y + 1U;
        const u8* previous = y > 0U ?
            scanlines + (row_bytes + 1U) * (y - 1U) + 1U : 0;
        usize x;
        if (filter > 4U) goto failure;
        for (x = 0U; x < row_bytes; x++) {
            u8 left = x >= channels ? dst[x - channels] : 0U;
            u8 up = previous ? previous[x] : 0U;
            u8 upper_left = previous && x >= channels ? previous[x - channels] : 0U;
            u8 encoded = dst[x];
            if (filter == 0U) dst[x] = encoded;
            else if (filter == 1U) dst[x] = (u8)(encoded + left);
            else if (filter == 2U) dst[x] = (u8)(encoded + up);
            else if (filter == 3U) dst[x] = (u8)(encoded + (u8)(((u16)left + up) / 2U));
            else dst[x] = (u8)(encoded + paeth(left, up, upper_left));
        }
        if ((y + 1U) % 32U == 0U) png_yield(api);
    }
    for (y = 0U; y < output_height; y++) {
        u32 source_y = (y * height) / output_height;
        u32 x;
        const u8* row = scanlines + (row_bytes + 1U) * source_y + 1U;
        for (x = 0U; x < output_width; x++) {
            u32 source_x = (x * width) / output_width;
            const u8* pixel = row + (usize)source_x * channels;
            usize output = (usize)y * output_width + x;
            u8 r;
            u8 g;
            u8 b;
            u8 a = 255U;
            if (color_type == 0U || color_type == 4U) {
                r = g = b = pixel[0];
                if (color_type == 4U) a = pixel[1];
            } else if (color_type == 2U || color_type == 6U) {
                r = pixel[0]; g = pixel[1]; b = pixel[2];
                if (color_type == 6U) a = pixel[3];
            } else {
                u8 index = pixel[0];
                if ((usize)index >= palette_entries) goto failure;
                r = palette[index * 3U]; g = palette[index * 3U + 1U];
                b = palette[index * 3U + 2U]; a = transparency[index];
            }
            out->pixels[output] = rgb_index(r, g, b);
            out->alpha[output] = a;
        }
        if ((y + 1U) % 32U == 0U) png_yield(api);
    }
    out->width = output_width;
    out->height = output_height;
    api->mem_free(compressed);
    api->mem_free(scanlines);
    return 0;

failure:
    if (compressed) api->mem_free(compressed);
    if (scanlines) api->mem_free(scanlines);
    if (out->pixels) api->mem_free(out->pixels);
    if (out->alpha) api->mem_free(out->alpha);
    out->pixels = 0;
    out->alpha = 0;
    return -4;
}

int browser_png_decode(const struct KernelApi* api, const u8* data, usize size,
                       struct BrowserBitmap* out) {
    return browser_png_decode_scaled(api, data, size, 0U, 0U, out);
}

void browser_bitmap_destroy(const struct KernelApi* api, struct BrowserBitmap* bitmap) {
    if (!api || !api->mem_free || !bitmap) return;
    if (bitmap->pixels) api->mem_free(bitmap->pixels);
    if (bitmap->alpha) api->mem_free(bitmap->alpha);
    bitmap->width = 0U;
    bitmap->height = 0U;
    bitmap->pixels = 0;
    bitmap->alpha = 0;
}

static u16 read_le16(const u8* p) {
    return (u16)(p[0] | ((u16)p[1] << 8));
}

static u32 read_le32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) |
           ((u32)p[3] << 24);
}

static int browser_bmp_decode(const struct KernelApi* api, const u8* data,
                              usize size, struct BrowserBitmap* out) {
    u32 pixel_offset;
    u32 dib_size;
    int width;
    int signed_height;
    u32 height;
    u16 bpp;
    u32 row_stride;
    u32 y;
    usize pixels;
    if (!api || !api->mem_alloc || !api->mem_free || !data || !out ||
        size < 54U || data[0] != 'B' || data[1] != 'M') return -2;
    pixel_offset = read_le32(data + 10U);
    dib_size = read_le32(data + 14U);
    if (dib_size < 40U || dib_size > size - 14U || read_le16(data + 26U) != 1U ||
        read_le32(data + 30U) != 0U) return -3;
    width = (int)read_le32(data + 18U);
    signed_height = (int)read_le32(data + 22U);
    if (width <= 0 || signed_height == 0) return -3;
    height = signed_height < 0 ? 0U - (u32)signed_height : (u32)signed_height;
    bpp = read_le16(data + 28U);
    if ((bpp != 8U && bpp != 24U && bpp != 32U) ||
        (u32)width > PNG_MAX_WIDTH || height > PNG_MAX_HEIGHT ||
        (u32)width * height > PNG_MAX_PIXELS) return -3;
    row_stride = (((u32)width * (u32)bpp + 31U) / 32U) * 4U;
    if (pixel_offset > size || (usize)row_stride * height > size - pixel_offset) return -3;
    pixels = (usize)(u32)width * height;
    out->pixels = (u8*)api->mem_alloc(pixels);
    out->alpha = (u8*)api->mem_alloc(pixels);
    if (!out->pixels || !out->alpha) goto bmp_failure;
    for (y = 0U; y < height; y++) {
        u32 source_y = signed_height < 0 ? y : height - y - 1U;
        const u8* row = data + pixel_offset + (usize)source_y * row_stride;
        u32 x;
        for (x = 0U; x < (u32)width; x++) {
            u8 r;
            u8 g;
            u8 b;
            if (bpp == 8U) {
                u32 palette_at = 14U + dib_size + (u32)row[x] * 4U;
                if ((usize)palette_at + 3U > size || palette_at >= pixel_offset) goto bmp_failure;
                b = data[palette_at];
                g = data[palette_at + 1U];
                r = data[palette_at + 2U];
            } else {
                usize at = (usize)x * (usize)(bpp / 8U);
                b = row[at];
                g = row[at + 1U];
                r = row[at + 2U];
            }
            out->pixels[(usize)y * (u32)width + x] = rgb_index(r, g, b);
            out->alpha[(usize)y * (u32)width + x] = 255U;
        }
    }
    out->width = (u32)width;
    out->height = height;
    return 0;

bmp_failure:
    browser_bitmap_destroy(api, out);
    return -4;
}

struct GifBits {
    const u8* data;
    usize size;
    usize bit;
};

static int gif_code(struct GifBits* bits, int width) {
    u32 value = 0U;
    int i;
    if (!bits || width < 1 || width > 12 ||
        bits->bit + (usize)width > bits->size * 8U) return -1;
    for (i = 0; i < width; i++) {
        usize bit_at = bits->bit++;
        if (bits->data[bit_at >> 3] & (u8)(1U << (bit_at & 7U))) {
            value |= 1U << i;
        }
    }
    return (int)value;
}

static int gif_lzw(const u8* compressed, usize compressed_size, int minimum,
                   u8* output, usize output_size) {
    u16 prefix[4096];
    u8 suffix[4096];
    u8 stack[4096];
    struct GifBits bits;
    int clear;
    int finish;
    int next;
    int width;
    int old = -1;
    int first = 0;
    usize written = 0U;
    if (minimum < 2 || minimum > 8) return 0;
    clear = 1 << minimum;
    finish = clear + 1;
    next = finish + 1;
    width = minimum + 1;
    bits.data = compressed;
    bits.size = compressed_size;
    bits.bit = 0U;
    for (;;) {
        int code = gif_code(&bits, width);
        int input;
        int stacked = 0;
        if (code < 0) break;
        if (code == clear) {
            next = finish + 1;
            width = minimum + 1;
            old = -1;
            continue;
        }
        if (code == finish) break;
        input = code;
        if (code >= next) {
            if (old < 0 || code != next) return 0;
            stack[stacked++] = (u8)first;
            code = old;
        }
        while (code >= clear) {
            if (code >= next || stacked >= 4095) return 0;
            stack[stacked++] = suffix[code];
            code = prefix[code];
        }
        first = code;
        stack[stacked++] = (u8)first;
        while (stacked > 0) {
            if (written >= output_size) return 0;
            output[written++] = stack[--stacked];
        }
        if (old >= 0 && next < 4096) {
            prefix[next] = (u16)old;
            suffix[next] = (u8)first;
            next++;
            if (next == (1 << width) && width < 12) width++;
        }
        old = input;
    }
    return written == output_size;
}

static int browser_gif_decode(const struct KernelApi* api, const u8* data,
                              usize size, struct BrowserBitmap* out) {
    usize at = 13U;
    u8 global_palette[256 * 3];
    usize global_count = 0U;
    int transparent = -1;
    u32 screen_width;
    u32 screen_height;
    if (!api || !api->mem_alloc || !api->mem_free || !data || !out ||
        size < 13U || data[0] != 'G' || data[1] != 'I' || data[2] != 'F') return -2;
    screen_width = read_le16(data + 6U);
    screen_height = read_le16(data + 8U);
    if (screen_width == 0U || screen_height == 0U ||
        screen_width > PNG_MAX_WIDTH || screen_height > PNG_MAX_HEIGHT) return -3;
    if (data[10] & 0x80U) {
        global_count = (usize)1U << ((data[10] & 7U) + 1U);
        if (at + global_count * 3U > size) return -3;
        {
            usize i;
            for (i = 0U; i < global_count * 3U; i++) global_palette[i] = data[at + i];
        }
        at += global_count * 3U;
    }
    while (at < size) {
        if (data[at] == 0x3BU) break;
        if (data[at] == 0x21U) {
            u8 label;
            at++;
            if (at >= size) return -3;
            label = data[at++];
            if (label == 0xF9U && at + 6U <= size && data[at] == 4U) {
                if (data[at + 1U] & 1U) transparent = data[at + 4U];
            }
            while (at < size) {
                usize block = data[at++];
                if (block == 0U) break;
                if (at + block > size) return -3;
                at += block;
            }
            continue;
        }
        if (data[at] == 0x2CU) {
            u32 width;
            u32 height;
            u8 packed;
            u8 local_palette[256 * 3];
            const u8* palette = global_palette;
            usize palette_count = global_count;
            int minimum;
            usize blocks_at;
            usize compressed_size = 0U;
            u8* compressed;
            u8* indices;
            usize copied = 0U;
            usize pixels;
            u32 row;
            if (at + 10U > size) return -3;
            width = read_le16(data + at + 5U);
            height = read_le16(data + at + 7U);
            packed = data[at + 9U];
            at += 10U;
            if (width == 0U || height == 0U || width > PNG_MAX_WIDTH ||
                height > PNG_MAX_HEIGHT || width * height > PNG_MAX_PIXELS) return -3;
            if (packed & 0x80U) {
                usize i;
                palette_count = (usize)1U << ((packed & 7U) + 1U);
                if (at + palette_count * 3U > size) return -3;
                for (i = 0U; i < palette_count * 3U; i++) local_palette[i] = data[at + i];
                palette = local_palette;
                at += palette_count * 3U;
            }
            if (palette_count == 0U || at >= size) return -3;
            minimum = data[at++];
            blocks_at = at;
            while (at < size && data[at] != 0U) {
                usize block = data[at++];
                if (at + block > size) return -3;
                compressed_size += block;
                at += block;
            }
            if (at >= size) return -3;
            at++;
            pixels = (usize)width * height;
            compressed = (u8*)api->mem_alloc(compressed_size ? compressed_size : 1U);
            indices = (u8*)api->mem_alloc(pixels);
            out->pixels = (u8*)api->mem_alloc(pixels);
            out->alpha = (u8*)api->mem_alloc(pixels);
            if (!compressed || !indices || !out->pixels || !out->alpha) {
                if (compressed) api->mem_free(compressed);
                if (indices) api->mem_free(indices);
                goto gif_failure;
            }
            while (blocks_at < size && data[blocks_at] != 0U) {
                usize block = data[blocks_at++];
                usize i;
                for (i = 0U; i < block; i++) compressed[copied++] = data[blocks_at + i];
                blocks_at += block;
            }
            if (!gif_lzw(compressed, compressed_size, minimum, indices, pixels)) {
                api->mem_free(compressed);
                api->mem_free(indices);
                goto gif_failure;
            }
            for (row = 0U; row < height; row++) {
                u32 source_row = row;
                u32 x;
                if (packed & 0x40U) {
                    u32 pass_rows[4] = {0U, 4U, 2U, 1U};
                    u32 pass_steps[4] = {8U, 8U, 4U, 2U};
                    u32 remaining = row;
                    u32 pass;
                    for (pass = 0U; pass < 4U; pass++) {
                        u32 count = height > pass_rows[pass] ?
                                    (height - pass_rows[pass] + pass_steps[pass] - 1U) /
                                    pass_steps[pass] : 0U;
                        if (remaining < count) {
                            source_row = pass_rows[pass] + remaining * pass_steps[pass];
                            break;
                        }
                        remaining -= count;
                    }
                }
                for (x = 0U; x < width; x++) {
                    u8 index = indices[(usize)row * width + x];
                    usize dst = (usize)source_row * width + x;
                    if ((usize)index >= palette_count) {
                        api->mem_free(compressed);
                        api->mem_free(indices);
                        goto gif_failure;
                    }
                    out->pixels[dst] = rgb_index(palette[index * 3U],
                                                 palette[index * 3U + 1U],
                                                 palette[index * 3U + 2U]);
                    out->alpha[dst] = index == transparent ? 0U : 255U;
                }
            }
            api->mem_free(compressed);
            api->mem_free(indices);
            out->width = width;
            out->height = height;
            return 0;
        }
        return -3;
    }
    return -3;

gif_failure:
    browser_bitmap_destroy(api, out);
    return -4;
}

static int gif_skip_blocks(const u8* data, usize size, usize* at) {
    while (*at < size) {
        usize block = data[(*at)++];
        if (block == 0U) return 1;
        if (*at + block > size) return 0;
        *at += block;
    }
    return 0;
}

static int gif_scan(const u8* data, usize size, u32* out_frames,
                    usize* out_after_palette) {
    usize at = 13U;
    u32 frames = 0U;
    if (!data || size < 13U || data[0] != 'G' || data[1] != 'I' ||
        data[2] != 'F') return 0;
    if (data[10] & 0x80U) {
        usize colors = (usize)1U << ((data[10] & 7U) + 1U);
        if (at + colors * 3U > size) return 0;
        at += colors * 3U;
    }
    if (out_after_palette) *out_after_palette = at;
    while (at < size) {
        u8 marker = data[at++];
        if (marker == 0x3BU) break;
        if (marker == 0x21U) {
            if (at >= size) return 0;
            at++;
            if (!gif_skip_blocks(data, size, &at)) return 0;
        } else if (marker == 0x2CU) {
            u8 packed;
            usize colors;
            if (at + 9U > size) return 0;
            packed = data[at + 8U];
            at += 9U;
            if (packed & 0x80U) {
                colors = (usize)1U << ((packed & 7U) + 1U);
                if (at + colors * 3U > size) return 0;
                at += colors * 3U;
            }
            if (at >= size) return 0;
            at++;
            if (!gif_skip_blocks(data, size, &at)) return 0;
            frames++;
            if (frames > GIF_MAX_FRAMES) break;
        } else {
            return 0;
        }
    }
    *out_frames = frames;
    return frames > 0U;
}

void browser_animation_destroy(const struct KernelApi* api,
                               struct BrowserAnimation* animation) {
    if (!api || !api->mem_free || !animation) return;
    if (animation->pixels) api->mem_free(animation->pixels);
    if (animation->alpha) api->mem_free(animation->alpha);
    if (animation->delay_cs) api->mem_free(animation->delay_cs);
    animation->width = 0U;
    animation->height = 0U;
    animation->frame_count = 0U;
    animation->pixels = 0;
    animation->alpha = 0;
    animation->delay_cs = 0;
}

int browser_gif_decode_animation(const struct KernelApi* api, const u8* data,
                                 usize size, struct BrowserAnimation* out) {
    u8 global_palette[256 * 3];
    usize global_count = 0U;
    usize at;
    usize canvas_pixels;
    u32 screen_width;
    u32 screen_height;
    u32 scanned_frames;
    u32 frame = 0U;
    u8* canvas = 0;
    u8* canvas_alpha = 0;
    u8* restore = 0;
    u8* restore_alpha = 0;
    int gce_transparent = -1;
    int gce_disposal = 0;
    u16 gce_delay = 10U;
    int previous_disposal = 0;
    u32 previous_left = 0U;
    u32 previous_top = 0U;
    u32 previous_width = 0U;
    u32 previous_height = 0U;
    if (!out) return -1;
    out->width = 0U;
    out->height = 0U;
    out->frame_count = 0U;
    out->pixels = 0;
    out->alpha = 0;
    out->delay_cs = 0;
    if (!api || !api->mem_alloc || !api->mem_free || !data || size < 13U ||
        !gif_scan(data, size, &scanned_frames, &at)) return -2;
    screen_width = read_le16(data + 6U);
    screen_height = read_le16(data + 8U);
    if (screen_width == 0U || screen_height == 0U ||
        screen_width > PNG_MAX_WIDTH || screen_height > PNG_MAX_HEIGHT ||
        screen_width * screen_height > PNG_MAX_PIXELS) return -3;
    if (scanned_frames > GIF_MAX_FRAMES) scanned_frames = GIF_MAX_FRAMES;
    canvas_pixels = (usize)screen_width * screen_height;
    if (canvas_pixels > GIF_MAX_ANIMATION_PIXELS / scanned_frames) return -3;
    if (data[10] & 0x80U) {
        usize i;
        global_count = (usize)1U << ((data[10] & 7U) + 1U);
        for (i = 0U; i < global_count * 3U; i++) global_palette[i] = data[13U + i];
    }
    out->pixels = (u8*)api->mem_alloc(canvas_pixels * scanned_frames);
    out->alpha = (u8*)api->mem_alloc(canvas_pixels * scanned_frames);
    out->delay_cs = (u16*)api->mem_alloc((usize)scanned_frames * sizeof(u16));
    canvas = (u8*)api->mem_alloc(canvas_pixels);
    canvas_alpha = (u8*)api->mem_alloc(canvas_pixels);
    restore = (u8*)api->mem_alloc(canvas_pixels);
    restore_alpha = (u8*)api->mem_alloc(canvas_pixels);
    if (!out->pixels || !out->alpha || !out->delay_cs || !canvas ||
        !canvas_alpha || !restore || !restore_alpha) goto animation_failure;
    memory_zero(canvas, canvas_pixels);
    memory_zero(canvas_alpha, canvas_pixels);
    memory_zero(restore, canvas_pixels);
    memory_zero(restore_alpha, canvas_pixels);
    while (at < size && frame < scanned_frames) {
        u8 marker = data[at++];
        if (marker == 0x3BU) break;
        if (marker == 0x21U) {
            u8 label;
            if (at >= size) goto animation_failure;
            label = data[at++];
            if (label == 0xF9U && at + 6U <= size && data[at] == 4U) {
                u8 packed = data[at + 1U];
                gce_disposal = (packed >> 2) & 7;
                gce_delay = read_le16(data + at + 2U);
                if (gce_delay < 2U) gce_delay = 10U;
                gce_transparent = (packed & 1U) ? data[at + 4U] : -1;
            }
            if (!gif_skip_blocks(data, size, &at)) goto animation_failure;
            continue;
        }
        if (marker == 0x2CU) {
            u32 left;
            u32 top;
            u32 width;
            u32 height;
            u8 packed;
            u8 local_palette[256 * 3];
            const u8* palette = global_palette;
            usize palette_count = global_count;
            int minimum;
            usize blocks_at;
            usize compressed_size = 0U;
            usize copied = 0U;
            usize frame_pixels;
            u8* compressed = 0;
            u8* indices = 0;
            u32 row;
            if (at + 9U > size) goto animation_failure;
            left = read_le16(data + at);
            top = read_le16(data + at + 2U);
            width = read_le16(data + at + 4U);
            height = read_le16(data + at + 6U);
            packed = data[at + 8U];
            at += 9U;
            if (width == 0U || height == 0U || left + width > screen_width ||
                top + height > screen_height || width * height > PNG_MAX_PIXELS) {
                goto animation_failure;
            }
            if (packed & 0x80U) {
                usize i;
                palette_count = (usize)1U << ((packed & 7U) + 1U);
                if (at + palette_count * 3U > size) goto animation_failure;
                for (i = 0U; i < palette_count * 3U; i++) local_palette[i] = data[at + i];
                palette = local_palette;
                at += palette_count * 3U;
            }
            if (palette_count == 0U || at >= size) goto animation_failure;
            minimum = data[at++];
            blocks_at = at;
            while (at < size && data[at] != 0U) {
                usize block = data[at++];
                if (at + block > size) goto animation_failure;
                compressed_size += block;
                at += block;
            }
            if (at >= size) goto animation_failure;
            at++;
            if (previous_disposal == 2) {
                u32 y;
                for (y = 0U; y < previous_height; y++) {
                    usize offset = (usize)(previous_top + y) * screen_width + previous_left;
                    memory_zero(canvas + offset, previous_width);
                    memory_zero(canvas_alpha + offset, previous_width);
                }
            } else if (previous_disposal == 3) {
                usize i;
                for (i = 0U; i < canvas_pixels; i++) {
                    canvas[i] = restore[i];
                    canvas_alpha[i] = restore_alpha[i];
                }
            }
            if (gce_disposal == 3) {
                usize i;
                for (i = 0U; i < canvas_pixels; i++) {
                    restore[i] = canvas[i];
                    restore_alpha[i] = canvas_alpha[i];
                }
            }
            frame_pixels = (usize)width * height;
            compressed = (u8*)api->mem_alloc(compressed_size ? compressed_size : 1U);
            indices = (u8*)api->mem_alloc(frame_pixels);
            if (!compressed || !indices) {
                if (compressed) api->mem_free(compressed);
                if (indices) api->mem_free(indices);
                goto animation_failure;
            }
            while (blocks_at < size && data[blocks_at] != 0U) {
                usize block = data[blocks_at++];
                usize i;
                for (i = 0U; i < block; i++) compressed[copied++] = data[blocks_at + i];
                blocks_at += block;
            }
            if (!gif_lzw(compressed, compressed_size, minimum, indices, frame_pixels)) {
                api->mem_free(compressed);
                api->mem_free(indices);
                goto animation_failure;
            }
            for (row = 0U; row < height; row++) {
                u32 source_row = row;
                u32 x;
                if (packed & 0x40U) {
                    static const u32 starts[4] = {0U, 4U, 2U, 1U};
                    static const u32 steps[4] = {8U, 8U, 4U, 2U};
                    u32 remaining = row;
                    u32 pass;
                    for (pass = 0U; pass < 4U; pass++) {
                        u32 count = height > starts[pass] ?
                            (height - starts[pass] + steps[pass] - 1U) / steps[pass] : 0U;
                        if (remaining < count) {
                            source_row = starts[pass] + remaining * steps[pass];
                            break;
                        }
                        remaining -= count;
                    }
                }
                for (x = 0U; x < width; x++) {
                    u8 index = indices[(usize)row * width + x];
                    usize dst = (usize)(top + source_row) * screen_width + left + x;
                    if ((usize)index >= palette_count) {
                        api->mem_free(compressed);
                        api->mem_free(indices);
                        goto animation_failure;
                    }
                    if ((int)index != gce_transparent) {
                        canvas[dst] = rgb_index(palette[index * 3U],
                                                palette[index * 3U + 1U],
                                                palette[index * 3U + 2U]);
                        canvas_alpha[dst] = 255U;
                    }
                }
            }
            api->mem_free(compressed);
            api->mem_free(indices);
            {
                usize i;
                usize output = (usize)frame * canvas_pixels;
                for (i = 0U; i < canvas_pixels; i++) {
                    out->pixels[output + i] = canvas[i];
                    out->alpha[output + i] = canvas_alpha[i];
                }
            }
            out->delay_cs[frame] = gce_delay;
            previous_disposal = gce_disposal;
            previous_left = left;
            previous_top = top;
            previous_width = width;
            previous_height = height;
            gce_transparent = -1;
            gce_disposal = 0;
            gce_delay = 10U;
            frame++;
            continue;
        }
        goto animation_failure;
    }
    api->mem_free(canvas);
    api->mem_free(canvas_alpha);
    api->mem_free(restore);
    api->mem_free(restore_alpha);
    if (frame == 0U) {
        browser_animation_destroy(api, out);
        return -3;
    }
    out->width = screen_width;
    out->height = screen_height;
    out->frame_count = frame;
    return 0;

animation_failure:
    if (canvas) api->mem_free(canvas);
    if (canvas_alpha) api->mem_free(canvas_alpha);
    if (restore) api->mem_free(restore);
    if (restore_alpha) api->mem_free(restore_alpha);
    browser_animation_destroy(api, out);
    return -4;
}

static int browser_ico_decode(const struct KernelApi* api, const u8* data,
                              usize size, struct BrowserBitmap* out) {
    u16 count;
    u16 chosen = 0U;
    u32 chosen_area = 0U;
    u32 payload_size;
    u32 payload_offset;
    u32 width;
    u32 height;
    u32 dib_size;
    u16 bpp;
    u32 palette_count;
    u32 xor_stride;
    u32 mask_stride;
    usize pixel_start;
    usize mask_start;
    usize pixels;
    u32 y;
    int saw_alpha = 0;
    if (!api || !api->mem_alloc || !api->mem_free || !data || !out ||
        size < 22U || data[0] != 0U || data[1] != 0U || data[2] != 1U ||
        data[3] != 0U) return -2;
    count = read_le16(data + 4U);
    if (count == 0U || 6U + (usize)count * 16U > size) return -3;
    {
        u16 i;
        for (i = 0U; i < count; i++) {
            const u8* entry = data + 6U + (usize)i * 16U;
            u32 candidate_width = entry[0] ? entry[0] : 256U;
            u32 candidate_height = entry[1] ? entry[1] : 256U;
            u32 candidate_size = read_le32(entry + 8U);
            u32 candidate_offset = read_le32(entry + 12U);
            u32 area = candidate_width * candidate_height;
            if (candidate_offset <= size && candidate_size <= size - candidate_offset &&
                candidate_size > 0U && area > chosen_area &&
                area <= PNG_MAX_PIXELS) {
                chosen = i;
                chosen_area = area;
            }
        }
    }
    {
        const u8* entry = data + 6U + (usize)chosen * 16U;
        width = entry[0] ? entry[0] : 256U;
        height = entry[1] ? entry[1] : 256U;
        payload_size = read_le32(entry + 8U);
        payload_offset = read_le32(entry + 12U);
    }
    if (payload_offset > size || payload_size > size - payload_offset ||
        payload_size < 8U) return -3;
    if (data[payload_offset] == 137U && data[payload_offset + 1U] == 'P' &&
        data[payload_offset + 2U] == 'N' && data[payload_offset + 3U] == 'G') {
        return browser_png_decode(api, data + payload_offset, payload_size, out);
    }
    if (payload_size < 40U) return -3;
    dib_size = read_le32(data + payload_offset);
    if (dib_size < 40U || dib_size > payload_size) return -3;
    if (read_le32(data + payload_offset + 4U) != width) return -3;
    if (read_le32(data + payload_offset + 8U) / 2U != height) return -3;
    bpp = read_le16(data + payload_offset + 14U);
    if ((bpp != 8U && bpp != 24U && bpp != 32U) ||
        read_le32(data + payload_offset + 16U) != 0U) return -3;
    palette_count = bpp == 8U ? read_le32(data + payload_offset + 32U) : 0U;
    if (bpp == 8U && palette_count == 0U) palette_count = 256U;
    if (palette_count > 256U) return -3;
    pixel_start = (usize)payload_offset + dib_size + (usize)palette_count * 4U;
    xor_stride = (width * (u32)bpp + 31U) / 32U * 4U;
    mask_stride = (width + 31U) / 32U * 4U;
    mask_start = pixel_start + (usize)xor_stride * height;
    if (mask_start > (usize)payload_offset + payload_size ||
        mask_start + (usize)mask_stride * height > (usize)payload_offset + payload_size) {
        return -3;
    }
    pixels = (usize)width * height;
    out->pixels = (u8*)api->mem_alloc(pixels);
    out->alpha = (u8*)api->mem_alloc(pixels);
    if (!out->pixels || !out->alpha) goto ico_failure;
    for (y = 0U; y < height; y++) {
        const u8* row = data + pixel_start + (usize)(height - y - 1U) * xor_stride;
        const u8* mask = data + mask_start + (usize)(height - y - 1U) * mask_stride;
        u32 x;
        for (x = 0U; x < width; x++) {
            u8 r;
            u8 g;
            u8 b;
            u8 alpha = 255U;
            usize dst = (usize)y * width + x;
            if (bpp == 8U) {
                usize palette_at = (usize)payload_offset + dib_size + (usize)row[x] * 4U;
                if (row[x] >= palette_count) goto ico_failure;
                b = data[palette_at];
                g = data[palette_at + 1U];
                r = data[palette_at + 2U];
            } else {
                usize source = (usize)x * (bpp / 8U);
                b = row[source];
                g = row[source + 1U];
                r = row[source + 2U];
                if (bpp == 32U) {
                    alpha = row[source + 3U];
                    if (alpha != 0U) saw_alpha = 1;
                }
            }
            if (mask[x >> 3] & (u8)(0x80U >> (x & 7U))) alpha = 0U;
            out->pixels[dst] = rgb_index(r, g, b);
            out->alpha[dst] = alpha;
        }
    }
    if (bpp == 32U && !saw_alpha) {
        for (y = 0U; y < height; y++) {
            const u8* mask = data + mask_start + (usize)(height - y - 1U) * mask_stride;
            u32 x;
            for (x = 0U; x < width; x++) {
                out->alpha[(usize)y * width + x] =
                    (mask[x >> 3] & (u8)(0x80U >> (x & 7U))) ? 0U : 255U;
            }
        }
    }
    out->width = width;
    out->height = height;
    return 0;

ico_failure:
    browser_bitmap_destroy(api, out);
    return -4;
}

int browser_image_decode(const struct KernelApi* api, const u8* data, usize size,
                         struct BrowserBitmap* out) {
    if (!out) return -1;
    out->width = 0U;
    out->height = 0U;
    out->pixels = 0;
    out->alpha = 0;
    if (!data || size < 2U) return -2;
    if (size >= 8U && data[0] == 137U && data[1] == 'P' && data[2] == 'N' &&
        data[3] == 'G') return browser_png_decode(api, data, size, out);
    if (data[0] == 'B' && data[1] == 'M') return browser_bmp_decode(api, data, size, out);
    if (size >= 6U && data[0] == 'G' && data[1] == 'I' && data[2] == 'F') {
        return browser_gif_decode(api, data, size, out);
    }
    if (size >= 6U && data[0] == 0U && data[1] == 0U && data[2] == 1U &&
        data[3] == 0U) return browser_ico_decode(api, data, size, out);
    return -2;
}
