#ifndef SDOS_AUDIO_LIB_H
#define SDOS_AUDIO_LIB_H

#include "user_api.h"

struct Mp3StreamInfo {
    u32 sample_rate;
    u32 bitrate_kbps;
    u32 duration_ms;
    u32 frame_count;
    usize data_offset;
    u8 channels;
    u8 layer;
};

typedef int (*mp3_probe_fn)(const u8* data, usize size,
                            struct Mp3StreamInfo* out_info);
typedef int (*mp3_file_probe_fn)(const struct KernelApi* api,
                                 const char* path,
                                 struct Mp3StreamInfo* out_info);
typedef void* (*mp3_decoder_create_fn)(const struct KernelApi* api,
                                       const u8* data, usize size);
typedef void* (*mp3_file_decoder_create_fn)(const struct KernelApi* api,
                                            const char* path);
typedef int (*mp3_decoder_decode_fn)(void* decoder, short* out_pcm,
                                     usize frame_capacity,
                                     usize* out_frame_count,
                                     u32* out_sample_rate,
                                     u8* out_channels);
typedef int (*mp3_decoder_seek_fn)(void* decoder, u32 position_ms);
typedef void (*mp3_decoder_destroy_fn)(void* decoder);

#endif
