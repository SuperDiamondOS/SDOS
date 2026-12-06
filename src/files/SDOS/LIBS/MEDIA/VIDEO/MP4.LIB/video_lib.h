#ifndef SDOS_VIDEO_LIB_H
#define SDOS_VIDEO_LIB_H

#include "user_api.h"

#define SDOS_MP4_LIB_API 4
#define SDOS_H264_LIB_API 3

struct Mp4VideoInfo {
    u32 track_id;
    u32 width;
    u32 height;
    u32 timescale;
    u32 duration;
    u32 sample_count;
    char codec[8];
    u8 nal_length_size;
    u8 profile;
    u8 compatibility;
    u8 level;
    u8 fragmented;
};

struct Mp4VideoSample {
    u32 offset;
    u32 size;
    u32 duration;
    u32 decode_time;
    u32 index;
    int keyframe;
};

struct Mp4AudioInfo {
    u32 track_id;
    u32 sample_rate;
    u32 timescale;
    u32 duration;
    u32 sample_count;
    char codec[8];
    u8 channels;
    u8 bits_per_sample;
    u8 object_type;
    u8 fragmented;
};

struct Mp4AudioSample {
    u32 offset;
    u32 size;
    u32 duration;
    u32 decode_time;
    u32 index;
};

/* Metadata survives eviction of compressed media. Offsets always refer to the
   original file, not the current download window (32-bit files, below 4 GiB). */
struct Mp4StreamApi {
    u32 version;
    void* (*create)(const struct KernelApi* api);
    void (*destroy)(void* stream);
    int (*box)(void* stream, u32 offset, const u8* data, usize size);
    int (*video_info)(void* stream, struct Mp4VideoInfo* out);
    int (*audio_info)(void* stream, struct Mp4AudioInfo* out);
    int (*video_sample)(void* stream, u32 index, struct Mp4VideoSample* out);
    int (*audio_sample)(void* stream, u32 index, struct Mp4AudioSample* out);
    int (*config)(void* stream, int audio, u8* out, usize capacity, usize* size);
};

struct H264StreamInfo {
    u32 width;
    u32 height;
    u8 profile;
    u8 compatibility;
    u8 level;
    u8 chroma_format;
    u8 frame_mbs_only;
};

struct H264DecodedFrame {
    const u8* data;
    u32 width;
    u32 height;
    u32 color_matrix; /* 0: BT.601, 1: BT.709 */
    u32 full_range;
};

#endif
