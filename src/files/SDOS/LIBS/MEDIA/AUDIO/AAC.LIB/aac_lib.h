#ifndef SDOS_AAC_LIB_H
#define SDOS_AAC_LIB_H

#include "user_api.h"

#define SDOS_AAC_LIB_API 1
#define SDOS_AAC_LC_OBJECT_TYPE 2U

struct AacStreamInfo {
    u32 sample_rate;
    u32 duration_ms;
    u32 frame_count;
    usize data_offset;
    u8 channels;
    u8 object_type;
};

typedef int (*aac_probe_fn)(const u8* data, usize size,
                            struct AacStreamInfo* out_info);
typedef int (*aac_file_probe_fn)(const struct KernelApi* api,
                                 const char* path,
                                 struct AacStreamInfo* out_info);
typedef void* (*aac_decoder_create_fn)(const struct KernelApi* api,
                                       const u8* data, usize size);
typedef void* (*aac_file_decoder_create_fn)(const struct KernelApi* api,
                                            const char* path);
typedef void* (*aac_decoder_create_raw_fn)(const struct KernelApi* api,
                                           const u8* config,
                                           usize config_size);
typedef int (*aac_decoder_decode_fn)(void* decoder, const u8* packet,
                                     usize packet_size, short* out_pcm,
                                     usize frame_capacity,
                                     usize* out_frame_count,
                                     u32* out_sample_rate,
                                     u8* out_channels);
typedef void (*aac_decoder_destroy_fn)(void* decoder);

#endif
