#include <stddef.h>
#include "audio_lib.h"
#include "minimp3.h"

#define MP3_STREAM_BUFFER_SIZE 65536U
#define MP3_STREAM_PATH_MAX 256U

struct Mp3Decoder {
    const struct KernelApi* api;
    const u8* data;
    usize size;
    usize offset;
    int file_mode;
    char path[MP3_STREAM_PATH_MAX];
    u8* file_buffer;
    usize file_size;
    usize buffer_file_offset;
    usize buffer_size;
    usize buffer_position;
    struct Mp3StreamInfo info;
    mp3dec_t decoder;
};

void* memcpy(void* destination, const void* source, size_t size) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    size_t i;
    for (i = 0U; i < size; i++) out[i] = in[i];
    return destination;
}

void* memset(void* destination, int value, size_t size) {
    u8* out = (u8*)destination;
    size_t i;
    for (i = 0U; i < size; i++) out[i] = (u8)value;
    return destination;
}

void* memmove(void* destination, const void* source, size_t size) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    if (out < in) {
        size_t i;
        for (i = 0U; i < size; i++) out[i] = in[i];
    } else if (out > in) {
        while (size) {
            size--;
            out[size] = in[size];
        }
    }
    return destination;
}

static u32 synchsafe_size(const u8* p) {
    return ((u32)(p[0] & 0x7FU) << 21) |
           ((u32)(p[1] & 0x7FU) << 14) |
           ((u32)(p[2] & 0x7FU) << 7) |
           (u32)(p[3] & 0x7FU);
}

static usize skip_id3v2(const u8* data, usize size) {
    usize offset = 0U;
    while (offset + 10U <= size && data[offset] == 'I' &&
           data[offset + 1U] == 'D' && data[offset + 2U] == '3') {
        usize tag_size = 10U + (usize)synchsafe_size(data + offset + 6U);
        if (data[offset + 5U] & 0x10U) tag_size += 10U;
        if (tag_size > size - offset) return size;
        offset += tag_size;
    }
    return offset;
}

static int parse_header(const u8* data, usize size, usize offset,
                        u32* out_rate, u32* out_bitrate, u32* out_bytes,
                        u32* out_samples, u8* out_channels) {
    static const u16 mpeg1_rates[15] = {
        0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320
    };
    static const u16 mpeg2_rates[15] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160
    };
    static const u32 sample_rates[3] = {44100U, 48000U, 32000U};
    u32 header;
    u32 version;
    u32 layer;
    u32 bitrate_index;
    u32 rate_index;
    u32 padding;
    u32 rate;
    u32 bitrate;
    if (!data || offset + 4U > size) return 0;
    header = ((u32)data[offset] << 24) | ((u32)data[offset + 1U] << 16) |
             ((u32)data[offset + 2U] << 8) | (u32)data[offset + 3U];
    if ((header & 0xFFE00000U) != 0xFFE00000U) return 0;
    version = (header >> 19) & 3U;
    layer = (header >> 17) & 3U;
    bitrate_index = (header >> 12) & 15U;
    rate_index = (header >> 10) & 3U;
    padding = (header >> 9) & 1U;
    if (version == 1U || layer != 1U || bitrate_index == 0U ||
        bitrate_index == 15U || rate_index == 3U) return 0;
    rate = sample_rates[rate_index];
    if (version == 2U) rate /= 2U;
    else if (version == 0U) rate /= 4U;
    bitrate = version == 3U ? mpeg1_rates[bitrate_index] :
                             mpeg2_rates[bitrate_index];
    *out_rate = rate;
    *out_bitrate = bitrate;
    *out_bytes = ((version == 3U ? 144000U : 72000U) * bitrate) /
                 rate + padding;
    *out_samples = version == 3U ? 1152U : 576U;
    *out_channels = ((header >> 6) & 3U) == 3U ? 1U : 2U;
    return *out_bytes >= 4U && offset + *out_bytes <= size;
}

static int scan_stream(const u8* data, usize size,
                       struct Mp3StreamInfo* out_info) {
    usize offset = skip_id3v2(data, size);
    usize first = size;
    u32 total_samples = 0U;
    u32 frames = 0U;
    u32 first_rate = 0U;
    u32 bitrate_sum = 0U;
    u8 first_channels = 0U;
    while (offset + 4U <= size) {
        u32 rate;
        u32 bitrate;
        u32 bytes;
        u32 samples;
        u8 channels;
        if (!parse_header(data, size, offset, &rate, &bitrate, &bytes,
                          &samples, &channels)) {
            offset++;
            continue;
        }
        if (first == size) {
            first = offset;
            first_rate = rate;
            first_channels = channels;
        }
        if (rate == first_rate && 0xFFFFFFFFU - total_samples >= samples) {
            total_samples += samples;
        }
        bitrate_sum += bitrate;
        frames++;
        offset += bytes;
    }
    if (!frames || first == size || !first_rate) return 0;
    out_info->sample_rate = first_rate;
    out_info->bitrate_kbps = bitrate_sum / frames;
    out_info->duration_ms = (total_samples / first_rate) * 1000U +
        ((total_samples % first_rate) * 1000U) / first_rate;
    out_info->frame_count = frames;
    out_info->data_offset = first;
    out_info->channels = first_channels;
    out_info->layer = 3U;
    return 1;
}

static void string_copy(char* out, const char* in, usize capacity) {
    usize i = 0U;
    if (!out || capacity == 0U) return;
    while (in && in[i] && i + 1U < capacity) {
        out[i] = in[i];
        i++;
    }
    out[i] = 0;
}

static u32 estimate_duration_ms(usize audio_bytes, u32 bitrate_kbps) {
    if (!bitrate_kbps) return 0U;
    return (u32)((audio_bytes / bitrate_kbps) * 8U +
                 ((audio_bytes % bitrate_kbps) * 8U) / bitrate_kbps);
}

static int probe_file_stream(const struct KernelApi* api, const char* path,
                             struct Mp3StreamInfo* out_info) {
    u8 header[10];
    u8* window;
    usize file_size = 0U;
    usize got = 0U;
    usize search_offset = 0U;
    usize i;
    u32 rate;
    u32 bitrate;
    u32 frame_bytes;
    u32 frame_samples;
    u8 channels;

    if (!api || !path || !out_info || !api->fs_get_file_size ||
        !api->fs_read_area || !api->mem_alloc || !api->mem_free ||
        api->fs_get_file_size(path, &file_size) != 0 || file_size < 4U) {
        return 0;
    }
    if (api->fs_read_area(path, 0U, header, sizeof(header), &got) != 0 ||
        got < 4U) return 0;
    if (got >= 10U && header[0] == 'I' && header[1] == 'D' &&
        header[2] == '3') {
        search_offset = 10U + (usize)synchsafe_size(header + 6U);
        if (header[5] & 0x10U) search_offset += 10U;
        if (search_offset >= file_size) return 0;
    }
    window = (u8*)api->mem_alloc(MP3_STREAM_BUFFER_SIZE);
    if (!window) return 0;
    if (api->fs_read_area(path, search_offset, window,
                          MP3_STREAM_BUFFER_SIZE, &got) != 0) {
        api->mem_free(window);
        return 0;
    }
    for (i = 0U; i + 4U <= got; i++) {
        if (parse_header(window, got, i, &rate, &bitrate, &frame_bytes,
                         &frame_samples, &channels)) {
            usize data_offset = search_offset + i;
            u32 duration = estimate_duration_ms(file_size - data_offset,
                                                bitrate);
            u32 frames = (duration / 1000U) * rate / frame_samples;
            frames += ((duration % 1000U) * rate) /
                      (1000U * frame_samples);
            out_info->sample_rate = rate;
            out_info->bitrate_kbps = bitrate;
            out_info->duration_ms = duration;
            out_info->frame_count = frames;
            out_info->data_offset = data_offset;
            out_info->channels = channels;
            out_info->layer = 3U;
            api->mem_free(window);
            return 1;
        }
    }
    api->mem_free(window);
    return 0;
}

static int stream_refill(struct Mp3Decoder* decoder) {
    usize remaining;
    usize got = 0U;
    usize read_offset;
    if (!decoder || !decoder->file_mode || !decoder->file_buffer) return 0;
    remaining = decoder->buffer_size - decoder->buffer_position;
    if (remaining && decoder->buffer_position) {
        memmove(decoder->file_buffer,
                decoder->file_buffer + decoder->buffer_position, remaining);
    }
    decoder->buffer_file_offset += decoder->buffer_position;
    decoder->buffer_position = 0U;
    decoder->buffer_size = remaining;
    read_offset = decoder->buffer_file_offset + remaining;
    if (read_offset >= decoder->file_size) return remaining > 0U;
    if (decoder->api->fs_read_area(
            decoder->path, read_offset, decoder->file_buffer + remaining,
            MP3_STREAM_BUFFER_SIZE - remaining, &got) != 0) return 0;
    decoder->buffer_size += got;
    return decoder->buffer_size > 0U;
}

int mp3_media_api_impl(void) {
    return 1;
}

int mp3_probe_impl(const u8* data, usize size,
                   struct Mp3StreamInfo* out_info) {
    struct Mp3StreamInfo local;
    return scan_stream(data, size, out_info ? out_info : &local);
}

int mp3_file_probe_impl(const struct KernelApi* api, const char* path,
                        struct Mp3StreamInfo* out_info) {
    struct Mp3StreamInfo local;
    return probe_file_stream(api, path, out_info ? out_info : &local);
}

void* mp3_decoder_create_impl(const struct KernelApi* api, const u8* data,
                              usize size) {
    struct Mp3Decoder* decoder;
    if (!api || !api->mem_alloc || !data || !size) return 0;
    decoder = (struct Mp3Decoder*)api->mem_alloc(sizeof(*decoder));
    if (!decoder) return 0;
    memset(decoder, 0, sizeof(*decoder));
    if (!scan_stream(data, size, &decoder->info)) {
        api->mem_free(decoder);
        return 0;
    }
    decoder->api = api;
    decoder->data = data;
    decoder->size = size;
    decoder->offset = decoder->info.data_offset;
    mp3dec_init(&decoder->decoder);
    return decoder;
}

void* mp3_file_decoder_create_impl(const struct KernelApi* api,
                                   const char* path) {
    struct Mp3Decoder* decoder;
    usize path_length = 0U;
    if (!api || !path || !api->mem_alloc || !api->mem_free ||
        !api->fs_get_file_size || !api->fs_read_area) return 0;
    while (path[path_length]) path_length++;
    if (path_length + 1U > MP3_STREAM_PATH_MAX) return 0;
    decoder = (struct Mp3Decoder*)api->mem_alloc(sizeof(*decoder));
    if (!decoder) return 0;
    memset(decoder, 0, sizeof(*decoder));
    decoder->api = api;
    if (!probe_file_stream(api, path, &decoder->info) ||
        api->fs_get_file_size(path, &decoder->file_size) != 0) {
        api->mem_free(decoder);
        return 0;
    }
    decoder->file_buffer = (u8*)api->mem_alloc(MP3_STREAM_BUFFER_SIZE);
    if (!decoder->file_buffer) {
        api->mem_free(decoder);
        return 0;
    }
    decoder->file_mode = 1;
    string_copy(decoder->path, path, sizeof(decoder->path));
    decoder->buffer_file_offset = decoder->info.data_offset;
    if (!stream_refill(decoder)) {
        api->mem_free(decoder->file_buffer);
        api->mem_free(decoder);
        return 0;
    }
    mp3dec_init(&decoder->decoder);
    return decoder;
}

int mp3_decoder_decode_impl(void* context, short* out_pcm,
                            usize frame_capacity, usize* out_frame_count,
                            u32* out_sample_rate, u8* out_channels) {
    struct Mp3Decoder* decoder = (struct Mp3Decoder*)context;
    unsigned int attempts = 0U;
    if (out_frame_count) *out_frame_count = 0U;
    if (!decoder || !out_pcm || frame_capacity < 1152U) return -1;
    while (attempts++ < 64U) {
        mp3dec_frame_info_t frame;
        const u8* input;
        usize available;
        int samples;
        usize consumed;
        if (decoder->file_mode) {
            available = decoder->buffer_size - decoder->buffer_position;
            if (available < 8192U &&
                decoder->buffer_file_offset + decoder->buffer_size <
                    decoder->file_size) {
                if (!stream_refill(decoder)) return -2;
                available = decoder->buffer_size - decoder->buffer_position;
            }
            if (available == 0U) return 0;
            input = decoder->file_buffer + decoder->buffer_position;
        } else {
            if (decoder->offset >= decoder->size) return 0;
            input = decoder->data + decoder->offset;
            available = decoder->size - decoder->offset;
        }
        samples = mp3dec_decode_frame(&decoder->decoder, input,
                                      (int)available, out_pcm, &frame);
        consumed = (usize)frame.frame_bytes;
        if (consumed == 0U) {
            if (decoder->file_mode &&
                decoder->buffer_file_offset + decoder->buffer_size <
                    decoder->file_size) {
                if (!stream_refill(decoder)) return -2;
                continue;
            }
            if (decoder->file_mode) decoder->buffer_position++;
            else decoder->offset++;
            continue;
        }
        if (consumed > available) return -2;
        if (decoder->file_mode) decoder->buffer_position += consumed;
        else decoder->offset += consumed;
        if (samples > 0) {
            if ((usize)samples > frame_capacity) return -3;
            if (out_frame_count) *out_frame_count = (usize)samples;
            if (out_sample_rate) *out_sample_rate = (u32)frame.hz;
            if (out_channels) *out_channels = (u8)frame.channels;
            return 1;
        }
    }
    if (decoder->file_mode) {
        return decoder->buffer_file_offset + decoder->buffer_position >=
               decoder->file_size ? 0 : -2;
    }
    return decoder->offset >= decoder->size ? 0 : -2;
}

int mp3_decoder_seek_impl(void* context, u32 position_ms) {
    struct Mp3Decoder* decoder = (struct Mp3Decoder*)context;
    usize offset;
    u32 elapsed = 0U;
    if (!decoder) return -1;
    if (decoder->file_mode) {
        usize byte_offset;
        if (!decoder->info.bitrate_kbps) return -1;
        byte_offset = (usize)(position_ms / 8U) *
                      decoder->info.bitrate_kbps;
        byte_offset += ((usize)(position_ms % 8U) *
                        decoder->info.bitrate_kbps) / 8U;
        if (byte_offset > decoder->file_size - decoder->info.data_offset) {
            byte_offset = decoder->file_size - decoder->info.data_offset;
        }
        decoder->buffer_file_offset = decoder->info.data_offset + byte_offset;
        decoder->buffer_position = 0U;
        decoder->buffer_size = 0U;
        mp3dec_init(&decoder->decoder);
        return stream_refill(decoder) ? 0 : -1;
    }
    offset = decoder->info.data_offset;
    while (offset + 4U <= decoder->size) {
        u32 rate;
        u32 bitrate;
        u32 bytes;
        u32 samples;
        u8 channels;
        if (!parse_header(decoder->data, decoder->size, offset, &rate,
                          &bitrate, &bytes, &samples, &channels)) {
            offset++;
            continue;
        }
        if (elapsed >= position_ms) break;
        elapsed += (samples * 1000U) / rate;
        offset += bytes;
    }
    decoder->offset = offset;
    mp3dec_init(&decoder->decoder);
    return 0;
}

void mp3_decoder_destroy_impl(void* context) {
    struct Mp3Decoder* decoder = (struct Mp3Decoder*)context;
    if (decoder && decoder->api && decoder->api->mem_free) {
        if (decoder->file_buffer) decoder->api->mem_free(decoder->file_buffer);
        decoder->api->mem_free(decoder);
    }
}
