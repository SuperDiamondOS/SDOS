#include "video_lib.h"
#include "libavcodec/avcodec.h"
#include "libavutil/imgutils.h"

#define H264_SPS_MAX 2048U
#define H264_MAX_WIDTH 1920U
#define H264_MAX_HEIGHT 1088U

struct H264Decoder {
    const struct KernelApi* api;
    AVCodecContext* context;
    AVFrame* frame;
    AVPacket* packet;
    u8* picture;
    usize picture_capacity;
    int flushing;
};

const struct KernelApi* h264_allocator_api;
extern void* h264_abort_target[16];
extern int h264_abort_armed;

void h264_decoder_destroy_impl(void* opaque);

struct H264Bits {
    const u8* data;
    usize size;
    usize bit;
    int failed;
};

static void memory_zero(void* data, usize size) {
    u8* p = (u8*)data;
    usize i;
    for (i = 0U; i < size; i++) p[i] = 0U;
}

static u32 read_bits(struct H264Bits* bits, u8 count) {
    u32 value = 0U;
    u8 i;
    if (count > 32U || bits->bit + count > bits->size * 8U) {
        bits->failed = 1;
        return 0U;
    }
    for (i = 0U; i < count; i++) {
        usize at = bits->bit++;
        value = (value << 1) |
                ((bits->data[at >> 3] >> (7U - (at & 7U))) & 1U);
    }
    return value;
}

static u32 read_ue(struct H264Bits* bits) {
    u8 zeros = 0U;
    while (!bits->failed && read_bits(bits, 1U) == 0U) {
        zeros++;
        if (zeros > 30U) {
            bits->failed = 1;
            return 0U;
        }
    }
    if (bits->failed || zeros == 0U) return 0U;
    return ((1U << zeros) - 1U) + read_bits(bits, zeros);
}

static int read_se(struct H264Bits* bits) {
    u32 value = read_ue(bits);
    return (value & 1U) ? (int)((value + 1U) >> 1) : -(int)(value >> 1);
}

static int high_profile(u8 profile) {
    return profile == 100U || profile == 110U || profile == 122U ||
           profile == 244U || profile == 44U || profile == 83U ||
           profile == 86U || profile == 118U || profile == 128U ||
           profile == 138U || profile == 139U || profile == 134U ||
           profile == 135U;
}

static void skip_scaling_list(struct H264Bits* bits, u32 size) {
    int last = 8;
    int next = 8;
    u32 i;
    for (i = 0U; i < size && !bits->failed; i++) {
        if (next != 0) {
            int delta = read_se(bits);
            next = (last + delta + 256) & 255;
        }
        if (next != 0) last = next;
    }
}

static const u8* find_sps(const u8* data, usize size, usize* nal_size) {
    usize at;
    if (!data || size < 2U) return 0;
    if ((data[0] & 31U) == 7U) {
        *nal_size = size;
        return data;
    }
    for (at = 0U; at + 4U < size; at++) {
        usize start_size = 0U;
        usize start;
        usize end;
        if (data[at] == 0U && data[at + 1U] == 0U && data[at + 2U] == 1U) {
            start_size = 3U;
        } else if (at + 4U < size && data[at] == 0U && data[at + 1U] == 0U &&
                   data[at + 2U] == 0U && data[at + 3U] == 1U) {
            start_size = 4U;
        }
        if (start_size == 0U) continue;
        start = at + start_size;
        if (start >= size || (data[start] & 31U) != 7U) continue;
        end = start + 1U;
        while (end + 3U < size) {
            if (data[end] == 0U && data[end + 1U] == 0U &&
                (data[end + 2U] == 1U ||
                 (data[end + 2U] == 0U && data[end + 3U] == 1U))) break;
            end++;
        }
        if (end + 3U >= size) end = size;
        *nal_size = end - start;
        return data + start;
    }
    return 0;
}

static usize make_rbsp(const u8* nal, usize size, u8* out, usize cap) {
    usize input;
    usize used = 0U;
    u8 zeros = 0U;
    if (!nal || size < 2U) return 0U;
    for (input = 1U; input < size && used < cap; input++) {
        u8 value = nal[input];
        if (zeros >= 2U && value == 3U) {
            zeros = 0U;
            continue;
        }
        out[used++] = value;
        if (value == 0U) zeros++;
        else zeros = 0U;
    }
    return used;
}

int h264_media_api_impl(void) {
    return SDOS_H264_LIB_API;
}

int h264_probe_impl(const u8* data, usize size) {
    usize nal_size = 0U;
    return find_sps(data, size, &nal_size) != 0 && nal_size >= 4U;
}

int h264_read_sps_impl(const u8* data, usize size,
                       struct H264StreamInfo* out) {
    u8 rbsp[H264_SPS_MAX];
    const u8* nal;
    usize nal_size = 0U;
    usize rbsp_size;
    struct H264Bits bits;
    u32 chroma_format = 1U;
    u32 pic_order_count_type;
    u32 width_mbs;
    u32 height_map_units;
    u32 frame_mbs_only;
    u32 crop_left = 0U;
    u32 crop_right = 0U;
    u32 crop_top = 0U;
    u32 crop_bottom = 0U;
    u32 crop_unit_x;
    u32 crop_unit_y;
    u32 i;
    if (!out) return -1;
    memory_zero(out, sizeof(*out));
    nal = find_sps(data, size, &nal_size);
    if (!nal || nal_size < 4U) return -2;
    rbsp_size = make_rbsp(nal, nal_size, rbsp, sizeof(rbsp));
    if (rbsp_size < 4U) return -3;
    bits.data = rbsp;
    bits.size = rbsp_size;
    bits.bit = 0U;
    bits.failed = 0;
    out->profile = (u8)read_bits(&bits, 8U);
    out->compatibility = (u8)read_bits(&bits, 8U);
    out->level = (u8)read_bits(&bits, 8U);
    (void)read_ue(&bits);
    if (high_profile(out->profile)) {
        chroma_format = read_ue(&bits);
        if (chroma_format > 3U) return -3;
        if (chroma_format == 3U) (void)read_bits(&bits, 1U);
        (void)read_ue(&bits);
        (void)read_ue(&bits);
        (void)read_bits(&bits, 1U);
        if (read_bits(&bits, 1U)) {
            u32 list_count = chroma_format == 3U ? 12U : 8U;
            for (i = 0U; i < list_count; i++) {
                if (read_bits(&bits, 1U)) skip_scaling_list(&bits, i < 6U ? 16U : 64U);
            }
        }
    }
    (void)read_ue(&bits);
    pic_order_count_type = read_ue(&bits);
    if (pic_order_count_type == 0U) {
        (void)read_ue(&bits);
    } else if (pic_order_count_type == 1U) {
        u32 cycle;
        (void)read_bits(&bits, 1U);
        (void)read_se(&bits);
        (void)read_se(&bits);
        cycle = read_ue(&bits);
        if (cycle > 255U) return -3;
        for (i = 0U; i < cycle; i++) (void)read_se(&bits);
    } else if (pic_order_count_type > 2U) return -3;
    (void)read_ue(&bits);
    (void)read_bits(&bits, 1U);
    width_mbs = read_ue(&bits) + 1U;
    height_map_units = read_ue(&bits) + 1U;
    frame_mbs_only = read_bits(&bits, 1U);
    if (!frame_mbs_only) (void)read_bits(&bits, 1U);
    (void)read_bits(&bits, 1U);
    if (read_bits(&bits, 1U)) {
        crop_left = read_ue(&bits);
        crop_right = read_ue(&bits);
        crop_top = read_ue(&bits);
        crop_bottom = read_ue(&bits);
    }
    if (bits.failed || width_mbs > 8192U || height_map_units > 8192U) return -3;
    if (chroma_format == 0U) {
        crop_unit_x = 1U;
        crop_unit_y = 2U - frame_mbs_only;
    } else if (chroma_format == 1U) {
        crop_unit_x = 2U;
        crop_unit_y = 2U * (2U - frame_mbs_only);
    } else if (chroma_format == 2U) {
        crop_unit_x = 2U;
        crop_unit_y = 2U - frame_mbs_only;
    } else {
        crop_unit_x = 1U;
        crop_unit_y = 2U - frame_mbs_only;
    }
    out->width = width_mbs * 16U;
    out->height = height_map_units * 16U * (2U - frame_mbs_only);
    if ((crop_left + crop_right) * crop_unit_x >= out->width ||
        (crop_top + crop_bottom) * crop_unit_y >= out->height) return -3;
    out->width -= (crop_left + crop_right) * crop_unit_x;
    out->height -= (crop_top + crop_bottom) * crop_unit_y;
    out->chroma_format = (u8)chroma_format;
    out->frame_mbs_only = (u8)frame_mbs_only;
    return 0;
}

static void* decoder_create(const struct KernelApi* api) {
    struct H264Decoder* decoder;
    if (!api || !api->mem_alloc || !api->mem_free) return 0;
    h264_allocator_api = api;
    decoder = (struct H264Decoder*)api->mem_alloc(sizeof(*decoder));
    if (!decoder) return 0;
    memory_zero(decoder,sizeof(*decoder));
    decoder->api=api;
    const AVCodec* codec=avcodec_find_decoder(AV_CODEC_ID_H264);
    decoder->context=avcodec_alloc_context3(codec);
    decoder->frame=av_frame_alloc();
    decoder->packet=av_packet_alloc();
    if (!codec || !decoder->context || !decoder->frame || !decoder->packet) {
        h264_decoder_destroy_impl(decoder);
        return 0;
    }
    decoder->context->thread_count=1;
    decoder->context->thread_type=0;
    decoder->context->max_pixels=H264_MAX_WIDTH*H264_MAX_HEIGHT;
    if (avcodec_open2(decoder->context,codec,0)<0) {
        h264_decoder_destroy_impl(decoder);
        return 0;
    }
    return decoder;
}

static int decoder_decode(void* opaque, const u8* data, usize size,
                             struct H264DecodedFrame* out) {
    struct H264Decoder* decoder = (struct H264Decoder*)opaque;
    struct H264StreamInfo info;
    int result;
    if (!decoder || !decoder->context || (!data && size) ||
        size > 0x1000000U || !out) return -1;
    out->data = 0;
    out->width = 0U;
    out->height = 0U;
    out->color_matrix=0;out->full_range=0;
    h264_allocator_api = decoder->api;
    if (h264_read_sps_impl(data, size, &info) == 0 &&
        (info.width > H264_MAX_WIDTH || info.height > H264_MAX_HEIGHT)) {
        return -6;
    }
    if (size) {
        if (decoder->flushing) return -1;
        /* FFmpeg requires zero padding after the packet for bitstream reads.
           Copying also decouples decoder references from the caller buffer. */
        if (av_new_packet(decoder->packet,(int)size)<0) return -5;
        for (usize i=0;i<size;i++) decoder->packet->data[i]=data[i];
        result=avcodec_send_packet(decoder->context,decoder->packet);
        av_packet_unref(decoder->packet);
        if(result<0) return -3;
    } else if(!decoder->flushing) {
        result=avcodec_send_packet(decoder->context,0);
        if(result<0 && result!=AVERROR_EOF) return -3;
        decoder->flushing=1;
    }
    result=avcodec_receive_frame(decoder->context,decoder->frame);
    if(result==AVERROR(EAGAIN) || result==AVERROR_EOF) return 1;
    if(result<0) return -3;
    AVFrame* frame=decoder->frame;
    u32 width=(u32)frame->width,height=(u32)frame->height;
    if(!width || !height || width>H264_MAX_WIDTH || height>H264_MAX_HEIGHT ||
       (width&1U) || (height&1U) ||
       (frame->format!=AV_PIX_FMT_YUV420P && frame->format!=AV_PIX_FMT_YUVJ420P)) return -6;
    usize bytes=width*height*3U/2U;
    if(bytes>decoder->picture_capacity) {
        u8* replacement=decoder->api->mem_alloc(bytes);
        if(!replacement) return -5;
        if(decoder->picture) decoder->api->mem_free(decoder->picture);
        decoder->picture=replacement;decoder->picture_capacity=bytes;
    }
    usize offset=0;
    for(u32 plane=0;plane<3;plane++) {
        u32 w=plane?width/2U:width,h=plane?height/2U:height;
        for(u32 y=0;y<h;y++) for(u32 x=0;x<w;x++)
            decoder->picture[offset++]=frame->data[plane][y*frame->linesize[plane]+x];
    }
    out->data=decoder->picture;out->width=width;out->height=height;
    out->color_matrix=frame->colorspace==AVCOL_SPC_BT709?1:0;
    out->full_range=frame->color_range==AVCOL_RANGE_JPEG || frame->format==AV_PIX_FMT_YUVJ420P;
    if(decoder->api->audio_poll) decoder->api->audio_poll();
    return 0;
}

void* h264_decoder_create_impl(const struct KernelApi* api) {
    h264_abort_armed=1;
    if(sdos_context_save(h264_abort_target)) {h264_abort_armed=0;return 0;}
    void* decoder=decoder_create(api);h264_abort_armed=0;return decoder;
}

int h264_decoder_decode_impl(void* opaque,const u8* data,usize size,struct H264DecodedFrame* out) {
    h264_abort_armed=1;
    if(sdos_context_save(h264_abort_target)) {h264_abort_armed=0;return -7;}
    int result=decoder_decode(opaque,data,size,out);h264_abort_armed=0;return result;
}

void h264_decoder_destroy_impl(void* opaque) {
    struct H264Decoder* decoder = (struct H264Decoder*)opaque;
    if (!decoder || !decoder->api) return;
    h264_allocator_api = decoder->api;
    avcodec_free_context(&decoder->context);
    av_frame_free(&decoder->frame);
    av_packet_free(&decoder->packet);
    if(decoder->picture) decoder->api->mem_free(decoder->picture);
    decoder->api->mem_free(decoder);
}
