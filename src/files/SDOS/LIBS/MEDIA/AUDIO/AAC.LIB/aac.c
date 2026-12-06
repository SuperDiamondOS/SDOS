#include "aac_lib.h"
#include "aacdec.h"

#define AAC_STREAM_BUFFER_SIZE 65536U
#define AAC_STREAM_PATH_MAX 256U
#define AAC_PCM_FRAMES 1024U

struct AacDecoder {
    const struct KernelApi* api;
    HAACDecoder decoder;
    const u8* data;
    usize size;
    usize offset;
    int raw_mode;
    int file_mode;
    char path[AAC_STREAM_PATH_MAX];
    u8* file_buffer;
    usize file_size;
    usize buffer_file_offset;
    usize buffer_size;
    usize buffer_position;
    struct AacStreamInfo info;
};

static const struct KernelApi* g_allocator_api;

void* malloc(unsigned long size) {
    if (!g_allocator_api || !g_allocator_api->mem_alloc || size == 0U) return 0;
    return g_allocator_api->mem_alloc((usize)size);
}

void free(void* pointer) {
    if (pointer && g_allocator_api && g_allocator_api->mem_free) {
        g_allocator_api->mem_free(pointer);
    }
}

void* memset(void* destination, int value, unsigned long size) {
    u8* out = (u8*)destination;
    unsigned long i;
    for (i = 0U; i < size; i++) out[i] = (u8)value;
    return destination;
}

void* memmove(void* destination, const void* source, unsigned long size) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    if (out < in) {
        unsigned long i;
        for (i = 0U; i < size; i++) out[i] = in[i];
    } else if (out > in) {
        while (size) {
            size--;
            out[size] = in[size];
        }
    }
    return destination;
}

static void byte_copy(void* destination, const void* source, usize size) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    usize i;
    for (i = 0U; i < size; i++) out[i] = in[i];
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

static u32 sample_rate_from_index(u8 index) {
    static const u32 rates[13] = {
        96000U, 88200U, 64000U, 48000U, 44100U, 32000U, 24000U,
        22050U, 16000U, 12000U, 11025U, 8000U, 7350U
    };
    return index < 13U ? rates[index] : 0U;
}

static u32 frames_to_duration_ms(u32 frames, u32 sample_rate) {
    u32 whole;
    u32 remainder;
    u32 samples;
    if (!sample_rate) return 0U;
    whole = frames / sample_rate;
    remainder = frames % sample_rate;
    samples = remainder * AAC_PCM_FRAMES;
    return whole * AAC_PCM_FRAMES * 1000U +
           (samples / sample_rate) * 1000U +
           ((samples % sample_rate) * 1000U) / sample_rate;
}

static int parse_audio_specific_config(const u8* config, usize size,
                                       struct AacStreamInfo* out) {
    u8 object_type;
    u8 rate_index;
    u8 channels;
    u32 rate;
    if (!config || size < 2U || !out) return 0;
    object_type = (u8)(config[0] >> 3);
    rate_index = (u8)(((config[0] & 7U) << 1) | (config[1] >> 7));
    channels = (u8)((config[1] >> 3) & 15U);
    if (object_type != SDOS_AAC_LC_OBJECT_TYPE || rate_index == 15U ||
        channels == 0U || channels > 2U) return 0;
    rate = sample_rate_from_index(rate_index);
    if (!rate) return 0;
    memset(out, 0, sizeof(*out));
    out->sample_rate = rate;
    out->channels = channels;
    out->object_type = object_type;
    return 1;
}

static int parse_adts_header(const u8* data, usize size, usize offset,
                             u32* out_rate, u8* out_channels,
                             u32* out_frame_size) {
    u8 rate_index;
    u8 channels;
    u32 frame_size;
    if (!data || offset + 7U > size || data[offset] != 0xFFU ||
        (data[offset + 1U] & 0xF6U) != 0xF0U) return 0;
    rate_index = (u8)((data[offset + 2U] >> 2) & 15U);
    channels = (u8)(((data[offset + 2U] & 1U) << 2) |
                    (data[offset + 3U] >> 6));
    frame_size = ((u32)(data[offset + 3U] & 3U) << 11) |
                 ((u32)data[offset + 4U] << 3) |
                 ((u32)data[offset + 5U] >> 5);
    if (((data[offset + 2U] >> 6) & 3U) != AAC_PROFILE_LC ||
        !sample_rate_from_index(rate_index) || channels == 0U ||
        channels > 2U || frame_size < 7U || offset + frame_size > size) {
        return 0;
    }
    *out_rate = sample_rate_from_index(rate_index);
    *out_channels = channels;
    *out_frame_size = frame_size;
    return 1;
}

static int scan_adts(const u8* data, usize size,
                     struct AacStreamInfo* out_info) {
    usize offset = 0U;
    usize first = size;
    u32 frames = 0U;
    u32 rate = 0U;
    u8 channels = 0U;
    while (offset + 7U <= size) {
        u32 frame_rate;
        u32 frame_size;
        u8 frame_channels;
        if (!parse_adts_header(data, size, offset, &frame_rate,
                               &frame_channels, &frame_size)) {
            offset++;
            continue;
        }
        if (first == size) {
            first = offset;
            rate = frame_rate;
            channels = frame_channels;
        }
        frames++;
        offset += frame_size;
    }
    if (!frames || first == size || !rate) return 0;
    memset(out_info, 0, sizeof(*out_info));
    out_info->sample_rate = rate;
    out_info->channels = channels;
    out_info->object_type = SDOS_AAC_LC_OBJECT_TYPE;
    out_info->frame_count = frames;
    out_info->duration_ms = frames_to_duration_ms(frames, rate);
    out_info->data_offset = first;
    return 1;
}

static int probe_file(const struct KernelApi* api, const char* path,
                      struct AacStreamInfo* out_info) {
    u8 window[8192];
    usize got = 0U;
    usize file_size = 0U;
    usize i;
    u32 rate;
    u32 frame_size;
    u8 channels;
    if (!api || !path || !out_info || !api->fs_get_file_size ||
        !api->fs_read_area || api->fs_get_file_size(path, &file_size) != 0 ||
        file_size < 7U || api->fs_read_area(path, 0U, window, sizeof(window),
                                            &got) != 0) return 0;
    for (i = 0U; i + 7U <= got; i++) {
        if (parse_adts_header(window, got, i, &rate, &channels, &frame_size)) {
            u32 approximate_frames = (u32)((file_size - i) / frame_size);
            memset(out_info, 0, sizeof(*out_info));
            out_info->sample_rate = rate;
            out_info->channels = channels;
            out_info->object_type = SDOS_AAC_LC_OBJECT_TYPE;
            out_info->frame_count = approximate_frames;
            out_info->duration_ms = frames_to_duration_ms(approximate_frames,
                                                          rate);
            out_info->data_offset = i;
            return 1;
        }
    }
    return 0;
}

static int stream_refill(struct AacDecoder* decoder) {
    usize remaining;
    usize got = 0U;
    usize read_offset;
    if (!decoder || !decoder->file_mode || !decoder->file_buffer) return 0;
    remaining = decoder->buffer_size - decoder->buffer_position;
    if (remaining && decoder->buffer_position) {
        byte_copy(decoder->file_buffer,
                  decoder->file_buffer + decoder->buffer_position, remaining);
    }
    decoder->buffer_file_offset += decoder->buffer_position;
    decoder->buffer_position = 0U;
    decoder->buffer_size = remaining;
    read_offset = decoder->buffer_file_offset + remaining;
    if (read_offset >= decoder->file_size) return remaining > 0U;
    if (decoder->api->fs_read_area(
            decoder->path, read_offset, decoder->file_buffer + remaining,
            AAC_STREAM_BUFFER_SIZE - remaining, &got) != 0) return 0;
    decoder->buffer_size += got;
    return decoder->buffer_size > 0U;
}

static struct AacDecoder* allocate_decoder(const struct KernelApi* api) {
    struct AacDecoder* decoder;
    if (!api || !api->mem_alloc || !api->mem_free) return 0;
    decoder = (struct AacDecoder*)api->mem_alloc(sizeof(*decoder));
    if (!decoder) return 0;
    memset(decoder, 0, sizeof(*decoder));
    decoder->api = api;
    g_allocator_api = api;
    decoder->decoder = AACInitDecoder();
    if (!decoder->decoder) {
        api->mem_free(decoder);
        return 0;
    }
    return decoder;
}

int aac_media_api_impl(void) {
    return SDOS_AAC_LIB_API;
}

int aac_probe_impl(const u8* data, usize size,
                   struct AacStreamInfo* out_info) {
    struct AacStreamInfo local;
    return scan_adts(data, size, out_info ? out_info : &local);
}

int aac_file_probe_impl(const struct KernelApi* api, const char* path,
                        struct AacStreamInfo* out_info) {
    struct AacStreamInfo local;
    return probe_file(api, path, out_info ? out_info : &local);
}

void* aac_decoder_create_impl(const struct KernelApi* api, const u8* data,
                              usize size) {
    struct AacDecoder* decoder;
    decoder = allocate_decoder(api);
    if (!decoder) return 0;
    if (!scan_adts(data, size, &decoder->info)) {
        AACFreeDecoder(decoder->decoder);
        api->mem_free(decoder);
        return 0;
    }
    decoder->data = data;
    decoder->size = size;
    decoder->offset = decoder->info.data_offset;
    return decoder;
}

void* aac_file_decoder_create_impl(const struct KernelApi* api,
                                   const char* path) {
    struct AacDecoder* decoder = allocate_decoder(api);
    if (!decoder) return 0;
    if (!probe_file(api, path, &decoder->info) ||
        api->fs_get_file_size(path, &decoder->file_size) != 0) {
        AACFreeDecoder(decoder->decoder);
        api->mem_free(decoder);
        return 0;
    }
    decoder->file_buffer = (u8*)api->mem_alloc(AAC_STREAM_BUFFER_SIZE);
    if (!decoder->file_buffer) {
        AACFreeDecoder(decoder->decoder);
        api->mem_free(decoder);
        return 0;
    }
    decoder->file_mode = 1;
    string_copy(decoder->path, path, sizeof(decoder->path));
    decoder->buffer_file_offset = decoder->info.data_offset;
    if (!stream_refill(decoder)) {
        AACFreeDecoder(decoder->decoder);
        api->mem_free(decoder->file_buffer);
        api->mem_free(decoder);
        return 0;
    }
    return decoder;
}

void* aac_decoder_create_raw_impl(const struct KernelApi* api,
                                  const u8* config, usize config_size) {
    struct AacDecoder* decoder;
    AACFrameInfo frame;
    struct AacStreamInfo info;
    if (!parse_audio_specific_config(config, config_size, &info)) return 0;
    decoder = allocate_decoder(api);
    if (!decoder) return 0;
    memset(&frame, 0, sizeof(frame));
    frame.nChans = info.channels;
    frame.sampRateCore = (int)info.sample_rate;
    frame.profile = AAC_PROFILE_LC;
    if (AACSetRawBlockParams(decoder->decoder, 0, &frame) != 0) {
        AACFreeDecoder(decoder->decoder);
        api->mem_free(decoder);
        return 0;
    }
    decoder->raw_mode = 1;
    decoder->info = info;
    return decoder;
}

int aac_decoder_decode_impl(void* context, const u8* packet,
                            usize packet_size, short* out_pcm,
                            usize frame_capacity, usize* out_frame_count,
                            u32* out_sample_rate, u8* out_channels) {
    struct AacDecoder* decoder = (struct AacDecoder*)context;
    unsigned char* input;
    int available;
    int result;
    AACFrameInfo frame;
    if (out_frame_count) *out_frame_count = 0U;
    if (!decoder || !out_pcm || frame_capacity < AAC_PCM_FRAMES) return -1;
    if (decoder->raw_mode) {
        if (!packet || packet_size == 0U || packet_size > 0x7FFFFFFFU) return -1;
        input = (unsigned char*)packet;
        available = (int)packet_size;
    } else if (decoder->file_mode) {
        if (decoder->buffer_size - decoder->buffer_position < 4096U &&
            decoder->buffer_file_offset + decoder->buffer_size < decoder->file_size &&
            !stream_refill(decoder)) return -2;
        if (decoder->buffer_position >= decoder->buffer_size) return 0;
        input = decoder->file_buffer + decoder->buffer_position;
        available = (int)(decoder->buffer_size - decoder->buffer_position);
    } else {
        if (decoder->offset >= decoder->size) return 0;
        input = (unsigned char*)decoder->data + decoder->offset;
        available = (int)(decoder->size - decoder->offset);
    }
    {
        unsigned char* start = input;
        int before = available;
        result = AACDecode(decoder->decoder, &input, &available, out_pcm);
        if (result == ERR_AAC_INDATA_UNDERFLOW && decoder->file_mode &&
            decoder->buffer_file_offset + decoder->buffer_size < decoder->file_size &&
            stream_refill(decoder)) {
            return aac_decoder_decode_impl(context, packet, packet_size,
                                           out_pcm, frame_capacity,
                                           out_frame_count, out_sample_rate,
                                           out_channels);
        }
        if (result != ERR_AAC_NONE) return result;
        if (decoder->file_mode) {
            decoder->buffer_position += (usize)(input - start);
        } else if (!decoder->raw_mode) {
            decoder->offset += (usize)(input - start);
        }
        (void)before;
    }
    AACGetLastFrameInfo(decoder->decoder, &frame);
    if (frame.nChans < 1 || frame.nChans > 2 || frame.outputSamps <= 0) return -3;
    if ((usize)(frame.outputSamps / frame.nChans) > frame_capacity) return -4;
    if (out_frame_count) *out_frame_count = (usize)(frame.outputSamps / frame.nChans);
    if (out_sample_rate) *out_sample_rate = (u32)frame.sampRateOut;
    if (out_channels) *out_channels = (u8)frame.nChans;
    return 1;
}

void aac_decoder_destroy_impl(void* context) {
    struct AacDecoder* decoder = (struct AacDecoder*)context;
    if (!decoder || !decoder->api) return;
    g_allocator_api = decoder->api;
    if (decoder->decoder) AACFreeDecoder(decoder->decoder);
    if (decoder->file_buffer) decoder->api->mem_free(decoder->file_buffer);
    decoder->api->mem_free(decoder);
}
