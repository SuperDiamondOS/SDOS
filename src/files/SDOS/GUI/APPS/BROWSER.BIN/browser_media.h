/* Media engine: MP4/H.264/AAC/MP3 playback, rolling HTTP range downloads,
   A/V clock and video controls. Part of main.c on x86_64/arm32; on i686 it
   is compiled into /SDOS/LIBS/WEB/BROWSVC.LIB instead (see browser_svc.h). */
#include "cooperative_io.h"
static void service_stream_playback(const struct KernelApi* api);
static int g_mp4_handle = -1;
static int g_h264_handle = -1;
static int g_mp3_handle = -1;
static int g_aac_handle = -1;
static mp4_get_video_info_t g_mp4_get_video_info;
static mp4_get_avc_config_t g_mp4_get_avc_config;
static mp4_get_video_sample_t g_mp4_get_video_sample;
static mp4_sample_to_annexb_t g_mp4_sample_to_annexb;
static mp4_get_audio_info_t g_mp4_get_audio_info;
static mp4_get_audio_config_t g_mp4_get_audio_config;
static mp4_get_audio_sample_t g_mp4_get_audio_sample;
static const struct Mp4StreamApi* g_mp4_stream;
static h264_decoder_create_t g_h264_decoder_create;
static h264_decoder_decode_t g_h264_decoder_decode;
static const char* (*g_h264_last_error)(void);
static mp3_probe_t g_mp3_probe;
static mp3_decoder_create_t g_mp3_decoder_create;
static mp3_decoder_decode_t g_mp3_decoder_decode;
static mp3_decoder_seek_t g_mp3_decoder_seek;
static aac_decoder_create_raw_t g_aac_decoder_create_raw;
static aac_probe_t g_aac_probe;
static aac_decoder_create_t g_aac_decoder_create;
static aac_decoder_decode_t g_aac_decoder_decode;
static int g_video_clock_state;
static u32 g_video_clock_second;
static PlaybackCycles g_video_clock_boundary;
static PlaybackCycles g_video_clock_last;
static u32 g_video_cycles_per_ms;
static u32 g_video_clock_ticks;
static u32 g_video_rtc_ticks;
static PlaybackCycles g_video_rtc_poll;
static PlaybackCycles g_video_rtc_edge_gap;
static u32 g_video_clock_slew;
static struct BrowserCooperativeIo g_playback_io;

static int open_aac_codec(const struct KernelApi* api) {
    if (g_aac_decoder_create_raw && g_aac_decoder_decode) return 1;
    if (!api || !api->lib_open || !api->lib_get_export || !api->lib_close) return 0;
    g_aac_handle = api->lib_open("/SDOS/LIBS/MEDIA/AUDIO/AAC.LIB");
    if (g_aac_handle < 0) return 0;
    g_aac_probe = (aac_probe_t)api->lib_get_export(g_aac_handle, "aac_probe");
    g_aac_decoder_create = (aac_decoder_create_t)
        api->lib_get_export(g_aac_handle, "aac_decoder_create");
    g_aac_decoder_create_raw = (aac_decoder_create_raw_t)
        api->lib_get_export(g_aac_handle, "aac_decoder_create_raw");
    g_aac_decoder_decode = (aac_decoder_decode_t)
        api->lib_get_export(g_aac_handle, "aac_decoder_decode");
    g_aac_decoder_destroy = (aac_decoder_destroy_t)
        api->lib_get_export(g_aac_handle, "aac_decoder_destroy");
    if (!g_aac_probe || !g_aac_decoder_create ||
        !g_aac_decoder_create_raw || !g_aac_decoder_decode ||
        !g_aac_decoder_destroy) {
        api->lib_close(g_aac_handle);
        g_aac_handle = -1;
        g_aac_probe = 0;
        g_aac_decoder_create = 0;
        g_aac_decoder_create_raw = 0;
        g_aac_decoder_decode = 0;
        g_aac_decoder_destroy = 0;
        return 0;
    }
    return 1;
}

static int open_video_codecs(const struct KernelApi* api) {
    if (g_mp4_get_video_info && g_h264_decoder_create) return 1;
    if (!api || !api->lib_open || !api->lib_get_export || !api->lib_close) return 0;
    g_mp4_handle = api->lib_open("/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB");
    if (g_mp4_handle < 0) return 0;
    g_h264_handle = api->lib_open("/SDOS/LIBS/MEDIA/VIDEO/CODEC/H264.LIB");
    if (g_h264_handle < 0) {
        api->lib_close(g_mp4_handle);
        g_mp4_handle = -1;
        return 0;
    }
    int (*version)(void)=(int (*)(void))api->lib_get_export(g_h264_handle,"media_api");
    if(!version || version()!=SDOS_H264_LIB_API) {
        api->lib_close(g_h264_handle);api->lib_close(g_mp4_handle);
        g_h264_handle=g_mp4_handle=-1;return 0;
    }
    g_h264_last_error=(const char* (*)(void))api->lib_get_export(g_h264_handle,"h264_last_error");
    g_mp4_get_video_info = (mp4_get_video_info_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_video_info");
    g_mp4_get_avc_config = (mp4_get_avc_config_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_avc_config");
    g_mp4_get_video_sample = (mp4_get_video_sample_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_video_sample");
    g_mp4_sample_to_annexb = (mp4_sample_to_annexb_t)
        api->lib_get_export(g_mp4_handle, "mp4_sample_to_annexb");
    g_mp4_get_audio_info = (mp4_get_audio_info_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_audio_info");
    g_mp4_get_audio_config = (mp4_get_audio_config_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_audio_config");
    g_mp4_get_audio_sample = (mp4_get_audio_sample_t)
        api->lib_get_export(g_mp4_handle, "mp4_get_audio_sample");
    const struct Mp4StreamApi* (*stream_api)(void)=
        (const struct Mp4StreamApi* (*)(void))api->lib_get_export(g_mp4_handle,"mp4_stream_api");
    g_mp4_stream=stream_api?stream_api():0;
    if(g_mp4_stream && g_mp4_stream->version!=1U)g_mp4_stream=0;
    g_h264_decoder_create = (h264_decoder_create_t)
        api->lib_get_export(g_h264_handle, "h264_decoder_create");
    g_h264_decoder_decode = (h264_decoder_decode_t)
        api->lib_get_export(g_h264_handle, "h264_decoder_decode");
    g_h264_decoder_destroy = (h264_decoder_destroy_t)
        api->lib_get_export(g_h264_handle, "h264_decoder_destroy");
    if (!g_mp4_get_video_info || !g_mp4_get_avc_config ||
        !g_mp4_get_video_sample || !g_mp4_sample_to_annexb ||
        !g_h264_decoder_create || !g_h264_decoder_decode ||
        !g_h264_decoder_destroy) {
        api->lib_close(g_h264_handle);
        api->lib_close(g_mp4_handle);
        g_h264_handle = -1;
        g_mp4_handle = -1;
        g_mp4_get_video_info = 0;
        g_mp4_get_avc_config = 0;
        g_mp4_get_video_sample = 0;
        g_mp4_sample_to_annexb = 0;
        g_h264_decoder_create = 0;
        g_h264_decoder_decode = 0;
        g_h264_decoder_destroy = 0;
        return 0;
    }
    (void)open_aac_codec(api);
    return 1;
}

static void close_video_codecs(const struct KernelApi* api) {
    if (api && api->lib_close) {
        if (g_h264_handle >= 0) api->lib_close(g_h264_handle);
        if (g_mp4_handle >= 0) api->lib_close(g_mp4_handle);
        if (g_aac_handle >= 0) api->lib_close(g_aac_handle);
    }
    g_h264_handle = -1;
    g_mp4_handle = -1;
    g_aac_handle = -1;
    g_mp4_get_video_info = 0;
    g_mp4_get_avc_config = 0;
    g_mp4_get_video_sample = 0;
    g_mp4_sample_to_annexb = 0;
    g_mp4_get_audio_info = 0;
    g_mp4_get_audio_config = 0;
    g_mp4_get_audio_sample = 0;
    g_mp4_stream = 0;
    g_h264_decoder_create = 0;
    g_h264_decoder_decode = 0;
    g_h264_decoder_destroy = 0;
    g_aac_decoder_create_raw = 0;
    g_aac_probe = 0;
    g_aac_decoder_create = 0;
    g_aac_decoder_decode = 0;
    g_aac_decoder_destroy = 0;
}

static int open_audio_codec(const struct KernelApi* api) {
    if (g_mp3_probe && g_mp3_decoder_create) return 1;
    if (!api || !api->lib_open || !api->lib_get_export || !api->lib_close) return 0;
    g_mp3_handle = api->lib_open("/SDOS/LIBS/MEDIA/AUDIO/MP3.LIB");
    if (g_mp3_handle < 0) return 0;
    g_mp3_probe = (mp3_probe_t)api->lib_get_export(g_mp3_handle, "mp3_probe");
    g_mp3_decoder_create = (mp3_decoder_create_t)api->lib_get_export(
        g_mp3_handle, "mp3_decoder_create");
    g_mp3_decoder_decode = (mp3_decoder_decode_t)api->lib_get_export(
        g_mp3_handle, "mp3_decoder_decode");
    g_mp3_decoder_seek = (mp3_decoder_seek_t)api->lib_get_export(
        g_mp3_handle, "mp3_decoder_seek");
    g_mp3_decoder_destroy = (mp3_decoder_destroy_t)api->lib_get_export(
        g_mp3_handle, "mp3_decoder_destroy");
    if (!g_mp3_probe || !g_mp3_decoder_create || !g_mp3_decoder_decode ||
        !g_mp3_decoder_seek || !g_mp3_decoder_destroy) {
        api->lib_close(g_mp3_handle);
        g_mp3_handle = -1;
        g_mp3_probe = 0;
        g_mp3_decoder_create = 0;
        g_mp3_decoder_decode = 0;
        g_mp3_decoder_seek = 0;
        g_mp3_decoder_destroy = 0;
        return 0;
    }
    return 1;
}

static void close_audio_codec(const struct KernelApi* api) {
    if (api && api->audio_stop) api->audio_stop();
    if (api && api->lib_close && g_mp3_handle >= 0) {
        api->lib_close(g_mp3_handle);
    }
    g_mp3_handle = -1;
    g_mp3_probe = 0;
    g_mp3_decoder_create = 0;
    g_mp3_decoder_decode = 0;
    g_mp3_decoder_seek = 0;
    g_mp3_decoder_destroy = 0;
}

static int video_frame_to_bitmap(const struct KernelApi* api,
                                 struct BrowserImage* image,
                                 const struct H264DecodedFrame* frame) {
    u32 visible_width;
    u32 visible_height;
    u32 output_width;
    u32 output_height;
    usize output_pixels;
    const u8* y_plane;
    const u8* u_plane;
    const u8* v_plane;
    u32 chroma_stride;
    u32 y;
    if (!api || !image || !frame || !frame->data || frame->width == 0U ||
        frame->height == 0U) return 0;
    visible_width = image->video_info.width;
    visible_height = image->video_info.height;
    if (visible_width == 0U || visible_width > frame->width) visible_width = frame->width;
    if (visible_height == 0U || visible_height > frame->height) visible_height = frame->height;
    output_width = visible_width;
    output_height = visible_height;
    if (output_width > (u32)image->box_width) {
        output_height = (visible_height * (u32)image->box_width) / visible_width;
        output_width = (u32)image->box_width;
    }
    if (output_height > (u32)image->box_height) {
        output_width = (output_width * (u32)image->box_height) / output_height;
        output_height = (u32)image->box_height;
    }
    if (output_width == 0U) output_width = 1U;
    if (output_height == 0U) output_height = 1U;
    output_pixels = (usize)output_width * output_height;
    if (!image->bitmap.pixels || !image->bitmap.alpha ||
        image->bitmap.width != output_width || image->bitmap.height != output_height) {
        browser_bitmap_destroy(api, &image->bitmap);
        image->bitmap.pixels = (u8*)api->mem_alloc(output_pixels);
        image->bitmap.alpha = (u8*)api->mem_alloc(output_pixels);
        if (!image->bitmap.pixels || !image->bitmap.alpha) {
            browser_bitmap_destroy(api, &image->bitmap);
            return 0;
        }
        image->bitmap.width = output_width;
        image->bitmap.height = output_height;
    }
    y_plane = frame->data;
    u_plane = y_plane + (usize)frame->width * frame->height;
    chroma_stride = frame->width / 2U;
    v_plane = u_plane + (usize)chroma_stride * (frame->height / 2U);
    for (y = 0U; y < output_height; y++) {
        u32 source_y = (y * visible_height) / output_height;
        u32 x;
        for (x = 0U; x < output_width; x++) {
            u32 source_x = (x * visible_width) / output_width;
            int luma = (int)y_plane[(usize)source_y * frame->width + source_x] -
                       (frame->full_range?0:16);
            int cb = (int)u_plane[(usize)(source_y / 2U) * chroma_stride +
                                  source_x / 2U] - 128;
            int cr = (int)v_plane[(usize)(source_y / 2U) * chroma_stride +
                                  source_x / 2U] - 128;
            int r;
            int g;
            int b;
            usize at = (usize)y * output_width + x;
            if (luma < 0) luma = 0;
            int scale=frame->full_range?256:298;
            int rc=frame->color_matrix?(frame->full_range?403:459):(frame->full_range?359:409);
            int gc1=frame->color_matrix?(frame->full_range?48:55):(frame->full_range?88:100);
            int gc2=frame->color_matrix?(frame->full_range?120:136):(frame->full_range?183:208);
            int bc=frame->color_matrix?(frame->full_range?475:541):(frame->full_range?454:516);
            r = (scale * luma + rc * cr + 128) >> 8;
            g = (scale * luma - gc1 * cb - gc2 * cr + 128) >> 8;
            b = (scale * luma + bc * cb + 128) >> 8;
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;
            image->bitmap.pixels[at] = rgb_palette(r, g, b);
            image->bitmap.alpha[at] = 255U;
        }
    }
    image->display_width = (int)output_width;
    image->display_height = (int)output_height;
    image->state = BROWSER_IMAGE_READY;
    return 1;
}

static PlaybackCycles video_cycle_read(void) {
#ifdef SDOS_BROWSER_TEST
    extern PlaybackCycles browser_test_cycles;
    return browser_test_cycles;
#else
    return sdos_cycles();
#endif
}

static u32 video_clock_ms(const struct KernelApi* api) {
#if defined(SDOS_ARM32) && !defined(SDOS_BROWSER_TEST)
    if(api && api->uptime_ms) {
        /* The ARM architectural timer already has a known frequency. */
        g_video_clock_state=3;
        g_video_clock_ticks=api->uptime_ms();
        return g_video_clock_ticks;
    }
#endif
    PlaybackCycles cycle = video_cycle_read();
    PlaybackCycles poll_gap=cycle-g_video_rtc_poll;
    struct RtcDateTime rtc;
    u32 second;
    u32 rtc_interval=1000U;
    if (g_video_clock_state == 3) {
        u32 elapsed=playback_divide(cycle-g_video_clock_last,g_video_cycles_per_ms);
        g_video_clock_last+=(PlaybackCycles)elapsed*g_video_cycles_per_ms;
        u32 held=elapsed<g_video_clock_slew ? elapsed : g_video_clock_slew;
        g_video_clock_slew-=held;
        g_video_clock_ticks+=elapsed-held;
        /* Read RTC edges often enough to avoid a one-second polling phase
           error, but never make rendering wait for an edge. */
        rtc_interval=playback_divide(cycle-g_video_rtc_poll,g_video_cycles_per_ms);
        if(rtc_interval<20U)
            return g_video_clock_ticks;
        g_video_rtc_poll=cycle;
    }
    if (!api || !api->rtc_get_time || api->rtc_get_time(&rtc) != 0) {
        return g_video_clock_ticks;
    }
    if(g_video_clock_state!=3)g_video_rtc_poll=cycle;
    second = ((u32)rtc.hour * 60U + (u32)rtc.minute) * 60U +
             (u32)rtc.second;
    if (g_video_clock_state == 0) {
        g_video_clock_second = second;
        g_video_clock_boundary = cycle;
        g_video_rtc_edge_gap=0;
        g_video_clock_state = 1;
    } else if (second != g_video_clock_second) {
        u32 elapsed_seconds = second >= g_video_clock_second
                            ? second - g_video_clock_second
                            : second + 86400U - g_video_clock_second;
        if(g_video_clock_state==3) {
            if(elapsed_seconds>10U) g_video_rtc_ticks=g_video_clock_ticks;
            else g_video_rtc_ticks+=elapsed_seconds*1000U;
            /* A newly observed RTC edge happened since our previous poll.
               Use that uncertainty, and slew ahead clocks without reversal. */
            if(rtc_interval>999U) rtc_interval=999U;
            if(rtc_interval<20U) rtc_interval=20U;
            if(g_video_clock_ticks<g_video_rtc_ticks)
                g_video_clock_ticks=g_video_rtc_ticks;
            else if(g_video_clock_ticks-g_video_rtc_ticks>rtc_interval)
                g_video_clock_slew=g_video_clock_ticks-g_video_rtc_ticks-rtc_interval;
            if(elapsed_seconds==1U && rtc_interval<=50U &&
               g_video_rtc_edge_gap<=(PlaybackCycles)g_video_cycles_per_ms*50U) {
                u32 measured=playback_divide(cycle-g_video_clock_boundary,1000U);
                if(measured>=1000U && measured<=100000000U)
                    g_video_cycles_per_ms=(g_video_cycles_per_ms*3U+measured)/4U;
            }
        } else {
            g_video_clock_ticks+=elapsed_seconds*1000U;
            g_video_rtc_ticks=g_video_clock_ticks;
            if(g_video_clock_state==2 && elapsed_seconds==1U) {
                PlaybackCycles period=cycle-g_video_clock_boundary;
                u32 cycles=playback_divide(period,1000U);
                /* A TLS handshake may hide most of an RTC second. Calibrate
                   only when BOTH edges were observed with short poll gaps. */
                if(cycles>=1000U && cycles<=100000000U &&
                   poll_gap*20U<=period && g_video_rtc_edge_gap*20U<=period) {
                    g_video_cycles_per_ms=cycles;g_video_clock_state=3;
                    g_video_clock_last=cycle;g_video_rtc_poll=cycle;
                }
            } else {
                g_video_clock_state=2;
            }
        }
        g_video_clock_second = second;
        g_video_clock_boundary = cycle;
        g_video_rtc_edge_gap=poll_gap;
    }
    return g_video_clock_ticks;
}

static void update_video_clock(const struct KernelApi* api,struct BrowserImage* image) {
    u32 now=video_clock_ms(api);
    u32 queued=api->audio_buffered_frames ? api->audio_buffered_frames() : 0U;
    int audio_master=image->video_has_audio && api->audio_buffered_frames &&
        (image->audio_sample<image->audio_info.sample_count || queued ||
         image->media_range_state!=2);
    playback_tick(&image->video_clock,now);
    image->video_sync_ms=image->video_clock.milliseconds;
    if(audio_master) {
        u32 position=playback_audio_position(image->audio_start_ms,
            image->audio_frames_submitted,queued,image->audio_info.sample_rate);
        u32 drift=position>image->video_sync_ms ? position-image->video_sync_ms : image->video_sync_ms-position;
        /* Use sound-device precision only near the RTC-anchored timeline.
           An underrun must not turn that timeline into a slow-motion clock. */
        if(drift<=100U) image->video_sync_ms=position;
    }
    /* A fragmented file's duration can describe only the downloaded prefix. */
    image->video_position=playback_scale(image->video_sync_ms,1000U,
                                        image->video_info.timescale);
    if(image->media_range_state==2 && image->video_position>image->video_info.duration)
        image->video_position=image->video_info.duration;
}

static int media_video_info(const struct BrowserImage* image,struct Mp4VideoInfo* out) {
    return image->media_cache?image->media_cache->mp4->video_info(image->media_cache->index,out):
        g_mp4_get_video_info(image->video_data,image->video_size,out);
}
static int media_audio_info(const struct BrowserImage* image,struct Mp4AudioInfo* out) {
    return image->media_cache?image->media_cache->mp4->audio_info(image->media_cache->index,out):
        g_mp4_get_audio_info(image->video_data,image->video_size,out);
}
static int media_video_sample(const struct BrowserImage* image,u32 index,struct Mp4VideoSample* out) {
    return image->media_cache?image->media_cache->mp4->video_sample(image->media_cache->index,index,out):
        g_mp4_get_video_sample(image->video_data,image->video_size,index,out);
}
static int media_audio_sample(const struct BrowserImage* image,u32 index,struct Mp4AudioSample* out) {
    return image->media_cache?image->media_cache->mp4->audio_sample(image->media_cache->index,index,out):
        g_mp4_get_audio_sample(image->video_data,image->video_size,index,out);
}
static int media_sample_ready(const struct BrowserImage* image,u32 offset,u32 size) {
    return image->media_cache?media_cache_has(image->media_cache,offset,size):
        offset<=image->video_size && size<=image->video_size-offset;
}
static const u8* media_sample_data(struct BrowserImage* image,u32 offset,u32 size) {
    if(!media_sample_ready(image,offset,size))return 0;
    return image->media_cache?media_cache_data(image->media_cache,offset,size):image->video_data+offset;
}
static int media_config(const struct BrowserImage* image,int audio,u8* out,usize capacity,usize* size) {
    if(image->media_cache)return image->media_cache->mp4->config(image->media_cache->index,audio,out,capacity,size);
    return audio?g_mp4_get_audio_config(image->video_data,image->video_size,out,capacity,size):
        g_mp4_get_avc_config(image->video_data,image->video_size,out,capacity,size);
}

static u32 video_sample_ms(const struct BrowserImage* image,u32 index) {
    struct Mp4VideoSample sample;
    if(media_video_sample(image,index,&sample)!=0)
        return 0xffffffffU;
    return playback_scale(sample.decode_time,image->video_info.timescale,1000U);
}

static int decode_next_video_sample(const struct KernelApi* api,
                                    struct BrowserImage* image) {
    struct Mp4VideoSample sample;
    struct H264DecodedFrame frame;
    usize config_size = 0U;
    usize sample_size = 0U;
    usize stream_size;
    u8* stream;
    int result;
    if (!api || !image || !image->video_decoder || (!image->video_data && !image->media_cache) ||
        image->video_sample >= image->video_info.sample_count) return -1;
    result = media_video_sample(image,image->video_sample,&sample);
    if (result != 0) return -2;
    const u8* sample_data=media_sample_data(image,sample.offset,sample.size);
    if(!sample_data)return -2;
    if (!image->video_configured) {
        result = media_config(image,0,0,0U,&config_size);
        if (result != 0 || config_size > 65536U) return -3;
    }
    result = g_mp4_sample_to_annexb(sample_data,
                                    sample.size, image->video_info.nal_length_size,
                                    0, 0U, &sample_size);
    if (result != 0 || sample_size == 0U ||
        config_size > 0xFFFFFFFFU - sample_size) return -4;
    stream_size = config_size + sample_size;
    stream = (u8*)api->mem_alloc(stream_size);
    if (!stream) return -5;
    if (config_size > 0U &&
        media_config(image,0,stream,config_size,&config_size) != 0) {
        api->mem_free(stream);
        return -3;
    }
    if (g_mp4_sample_to_annexb(sample_data, sample.size,
                               image->video_info.nal_length_size,
                               stream + config_size, stream_size - config_size,
                               &sample_size) != 0) {
        api->mem_free(stream);
        return -4;
    }
    result = g_h264_decoder_decode(image->video_decoder, stream,
                                   config_size + sample_size, &frame);
    api->mem_free(stream);
    image->video_configured = 1;
    image->video_sample++;
    if (result < 0) return -6;
    if(result==0) {
        image->video_frame=frame;
        /* Decoder output is presentation ordered, including delayed B-frames. */
        image->video_frame_ms=video_sample_ms(image,image->video_output_sample++);
        image->video_frame_ready=1;
    }
    return result == 0 ? 0 : 1;
}

static int restart_video_decoder(const struct KernelApi* api,
                                 struct BrowserImage* image) {
    if (!api || !image || !g_h264_decoder_create || !g_h264_decoder_destroy) return 0;
    if (image->video_decoder) g_h264_decoder_destroy(image->video_decoder);
    image->video_decoder = g_h264_decoder_create(api);
    image->video_sample = 0U;
    image->video_output_sample = 0U;
    image->video_frame_ready = 0;
    image->video_catchup_checked = 0U;
    image->video_configured = 0;
    return image->video_decoder != 0;
}

static int header_name_at(const char* text, usize length, usize offset,
                          const char* name) {
    usize i = 0U;
    while (name[i]) {
        char a;
        char b;
        if (offset + i >= length) return 0;
        a = text[offset + i];
        b = name[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return 0;
        i++;
    }
    return 1;
}

static int parse_content_range(const char* headers, usize headers_length,
                               usize* out_start, usize* out_end,
                               usize* out_total) {
    static const char name[] = "content-range:";
    usize i;
    if (!headers || !out_start || !out_end || !out_total) return 0;
    for (i = 0U; i + sizeof(name) - 1U < headers_length; i++) {
        usize at;
        usize start = 0U;
        usize end = 0U;
        usize total = 0U;
        if (i > 0U && headers[i - 1U] != '\n') continue;
        if (!header_name_at(headers, headers_length, i, name)) continue;
        at = i + sizeof(name) - 1U;
        while (at < headers_length &&
               (headers[at] == ' ' || headers[at] == '\t')) at++;
        if (!header_name_at(headers, headers_length, at, "bytes")) return 0;
        at += 5U;
        while (at < headers_length && headers[at] == ' ') at++;
        if (at >= headers_length || headers[at] < '0' || headers[at] > '9') {
            return 0;
        }
        while (at < headers_length && headers[at] >= '0' &&
               headers[at] <= '9') {
            usize digit=(usize)(headers[at++] - '0');
            if(start>(0xFFFFFFFFU-digit)/10U)return 0;
            start = start * 10U + digit;
        }
        if (at >= headers_length || headers[at++] != '-') return 0;
        if(at>=headers_length || headers[at]<'0' || headers[at]>'9')return 0;
        while (at < headers_length && headers[at] >= '0' &&
               headers[at] <= '9') {
            usize digit=(usize)(headers[at++] - '0');
            if(end>(0xFFFFFFFFU-digit)/10U)return 0;
            end = end * 10U + digit;
        }
        if (at >= headers_length || headers[at++] != '/') return 0;
        if (at >= headers_length || headers[at] < '0' || headers[at] > '9') {
            return 0;
        }
        while (at < headers_length && headers[at] >= '0' &&
               headers[at] <= '9') {
            usize digit=(usize)(headers[at++] - '0');
            if(total>(0xFFFFFFFFU-digit)/10U)return 0;
            total = total * 10U + digit;
        }
        if (at<headers_length && headers[at]!='\r' && headers[at]!='\n' && headers[at]!=' ')return 0;
        if (end < start || total == 0U || end >= total) return 0;
        *out_start = start;
        *out_end = end;
        *out_total = total;
        return 1;
    }
    return 0;
}

static u32 media_duration_seconds(const struct BrowserImage* image) {
    u32 seconds;
    if (!image || !image->video_info.timescale) return 0U;
    seconds = image->video_info.duration / image->video_info.timescale;
    if (image->video_info.duration % image->video_info.timescale) seconds++;
    return seconds ? seconds : 1U;
}

static usize media_bytes_per_second(const struct BrowserImage* image) {
    u32 seconds = media_duration_seconds(image);
    usize bytes;
    if (!image || !seconds) return 0U;
    if (image->video_info.fragmented && image->video_size) {
        bytes = image->video_size / seconds;
        if (image->video_size % seconds) bytes++;
        return bytes ? bytes : 1U;
    }
    if (!image->media_total_size) return 0U;
    bytes = image->media_total_size / seconds;
    if (image->media_total_size % seconds) bytes++;
    return bytes ? bytes : 1U;
}

static u32 media_buffered_seconds(const struct BrowserImage* image) {
    usize bytes_per_second = media_bytes_per_second(image);
    if (image && image->video_info.fragmented) {
        return media_duration_seconds(image);
    }
    if (!bytes_per_second) return 0U;
    return (u32)(image->video_size / bytes_per_second);
}

static u32 media_video_lead_seconds(const struct BrowserImage* image) {
    u32 lead=0U;
    struct Mp4VideoSample last;
    if(image->media_video_samples && image->video_info.timescale &&
       media_video_sample(image,image->media_video_samples-1U,&last)==0) {
        u32 end=last.decode_time+last.duration;
        lead=end>image->video_position ?
             (end-image->video_position)/image->video_info.timescale : 0U;
    }
    return lead;
}
static u32 media_audio_lead_seconds(const struct BrowserImage* image) {
    if(image->audio_info.track_id && image->audio_info.timescale && g_mp4_get_audio_sample) {
        struct Mp4AudioSample audio;
        u32 audio_lead=0U;
        if(image->media_audio_samples && media_audio_sample(image,image->media_audio_samples-1U,&audio)==0) {
            u32 end=playback_scale(audio.decode_time+audio.duration,
                                   image->audio_info.timescale,1000U);
            u32 position=image->video_clock.milliseconds;
            audio_lead=end>position ? (end-position)/1000U : 0U;
        }
        return audio_lead;
    }
    return media_video_lead_seconds(image);
}
static u32 media_buffer_lead_seconds(const struct BrowserImage* image) {
    u32 lead=media_video_lead_seconds(image),audio=media_audio_lead_seconds(image);
    if(audio<lead)lead=audio;
    return lead;
}

static int media_prebuffer_ready(const struct BrowserImage* image) {
    if(!image->media_video_samples)return 0;
    return image->media_range_state==2 ||
        media_buffer_lead_seconds(image)>=BROWSER_MEDIA_PREBUFFER_SECONDS;
}
static int start_buffered_video(const struct KernelApi*,struct BrowserImage*);

static void configure_media_range(struct BrowserImage* image) {
    usize bytes_per_second;
    usize wanted;
    if (!image) return;
    if(image->media_download_all) {
        image->media_range_size=image->media_cache && image->media_cache->ready?
            BROWSER_MEDIA_RANGE_MAX:BROWSER_MEDIA_RANGE_MIN;
        return;
    }
    bytes_per_second = media_bytes_per_second(image);
    if (!bytes_per_second) return;
    /* Playback receives each body fragment immediately. Larger ranges now
       amortize TLS setup without hiding data until the response completes. */
    u32 seconds=image->video_loaded && (g_media_stream_available ||
                ci_starts(image->media_url,"file://"))?20U:4U;
    if(!image->video_loaded) {
        u32 lead=media_buffer_lead_seconds(image);
        if(lead<BROWSER_MEDIA_PREBUFFER_SECONDS && BROWSER_MEDIA_PREBUFFER_SECONDS-lead<seconds)
            seconds=BROWSER_MEDIA_PREBUFFER_SECONDS-lead;
    }
    if (bytes_per_second > BROWSER_MEDIA_RANGE_MAX / seconds) {
        wanted = BROWSER_MEDIA_RANGE_MAX;
    } else {
        wanted = bytes_per_second * seconds;
    }
    if (wanted < BROWSER_MEDIA_RANGE_MIN) wanted = BROWSER_MEDIA_RANGE_MIN;
    if (wanted > BROWSER_MEDIA_RANGE_MAX) wanted = BROWSER_MEDIA_RANGE_MAX;
    image->media_range_size = wanted;
}

static void refresh_mp4_stream_metadata(struct BrowserImage* image) {
    struct Mp4VideoInfo video_info;
    struct Mp4AudioInfo audio_info;
    if (!image || (!image->video_data && !image->media_cache) || !g_mp4_get_video_info) return;
    if (media_video_info(image,&video_info) == 0 &&
        (!image->video_info.track_id || video_info.track_id == image->video_info.track_id)) {
        image->video_info = video_info;
    }
    if (g_mp4_get_audio_info &&
        media_audio_info(image,&audio_info) == 0 &&
        (!image->audio_info.track_id || audio_info.track_id == image->audio_info.track_id)) {
        image->audio_info = audio_info;
    }
    /* Sample-table duration can include media bytes not downloaded yet.
       Find the readable prefix separately for each interleaved track. */
    u32 low=0U,high=image->video_info.sample_count;
    while(low<high) {
        u32 mid=low+(high-low)/2U; struct Mp4VideoSample sample;
        if(media_video_sample(image,mid,&sample)==0 && sample.offset<=image->video_size &&
           sample.size<=image->video_size-sample.offset) low=mid+1U;
        else high=mid;
    }
    image->media_video_samples=low;
    low=0U;high=image->audio_info.sample_count;
    while(low<high && g_mp4_get_audio_sample) {
        u32 mid=low+(high-low)/2U; struct Mp4AudioSample sample;
        if(media_audio_sample(image,mid,&sample)==0 && sample.offset<=image->video_size &&
           sample.size<=image->video_size-sample.offset) low=mid+1U;
        else high=mid;
    }
    image->media_audio_samples=low;
}

/* Returns 1 when complete, 0 when another range is needed, and -1 on error. */
static int media_fail(struct BrowserImage* image, int error) {
    image->media_error=error;
    return -1;
}

static usize media_capacity(usize current, usize needed) {
    if (needed > BROWSER_VIDEO_RESOURCE_MAX) return 0U;
    if (current >= needed) return current;
    /* Avoid doubling an 80 MiB movie into a 128 MiB allocation, and leave
       memory for reference frames and audio decoding. */
    usize step=needed>8U*1024U*1024U?1024U*1024U:BROWSER_MEDIA_RANGE_MIN;
    if(current>8U*1024U*1024U && needed<current+current/2U)needed=current+current/2U;
    usize capacity=(needed+step-1U)/step*step;
    return capacity>BROWSER_VIDEO_RESOURCE_MAX?BROWSER_VIDEO_RESOURCE_MAX:capacity;
}

static int reserve_media_cache(const struct KernelApi* api,struct BrowserImage* image,
                               usize needed,usize total) {
    if(needed>BROWSER_VIDEO_RESOURCE_MAX) return 0;
    if(image->video_capacity>=needed) return 1;
    usize capacity=media_capacity(image->video_capacity,needed);
    /* Reserve the known compressed file size once, rather than repeatedly
       copying tens of MiB during playback. Fall back on smaller RAM machines. */
    usize preferred=total>=needed && total<=BROWSER_VIDEO_RESOURCE_MAX ? total : capacity;
    u8* next=image->video_data ? api->mem_realloc(image->video_data,preferred) :
                               api->mem_alloc(preferred);
    if(!next && preferred!=capacity) {
        preferred=capacity;
        next=image->video_data ? api->mem_realloc(image->video_data,preferred) :
                                api->mem_alloc(preferred);
    }
    if(!next) return 0;
    image->video_data=next;image->video_capacity=preferred;
    return 1;
}

static void media_error_status(struct BrowserImage* image) {
    const char* reason=image->media_error==-10001?(image->media_cache?
        "Video exceeds the 32-bit file address range":"Media exceeds contiguous buffer limit"):
        image->media_error==-10002?"Not enough RAM for the video cache":
        image->media_error==-10003?"Invalid or inconsistent HTTP byte range":
        image->media_error==-10004?"Video file read failed":
        image->media_error==-10005?"HTTP media library unavailable":
        image->media_error==-10006?"Invalid MP4 streaming metadata":
        image->media_error==-10007?"Server ignored Range; movie cannot fit in RAM":"Video transfer failed";
    str_copy(g_status,reason,sizeof(g_status));
    str_append(g_status,sizeof(g_status)," (HTTP ");
    append_usize_text(g_status,sizeof(g_status),(usize)image->media_http_status);
    str_append(g_status,sizeof(g_status),", code ");
    if(image->media_error<0)str_append(g_status,sizeof(g_status),"-");
    append_usize_text(g_status,sizeof(g_status),image->media_error<0?
        0U-(u32)image->media_error:(u32)image->media_error);
    str_append(g_status,sizeof(g_status),")");
}

static u32 media_audio_at_ms(const struct BrowserImage* image,u32 ms) {
    u32 low=0U,high=image->audio_info.sample_count;
    while(low<high) {
        struct Mp4AudioSample sample;u32 mid=low+(high-low)/2U;
        if(media_audio_sample(image,mid,&sample)!=0 ||
           playback_scale(sample.decode_time,image->audio_info.timescale,1000U)>ms)high=mid;
        else low=mid+1U;
    }
    return low?low-1U:0U;
}

static void discard_played_media(struct BrowserImage* image) {
    struct MediaCache* c=image->media_cache;
    if(!c || !image->video_loaded || image->media_download_all)return;
    u32 before=c->end;
    struct Mp4VideoSample v;
    if(media_video_sample(image,image->video_sample,&v)==0 && v.offset<before)before=v.offset;
    if(image->video_has_audio) {
        struct Mp4AudioSample a;
        if(media_audio_sample(image,image->audio_sample,&a)==0 && a.offset<before)before=a.offset;
        /* Keep the queued audio's compressed packets for pause/resume, not
           just packets after the decoder's ten-second-ahead position. */
        u32 ms=image->video_clock.milliseconds;
        if(ms>1000U)ms-=1000U;else ms=0U;
        if(media_audio_sample(image,media_audio_at_ms(image,ms),&a)==0 && a.offset<before)before=a.offset;
    }
    if(c->scan<before)before=c->scan;
    media_cache_discard(c,before);
}

static int accept_rolling_media(struct BrowserImage* image,const u8* data,u32 size,u32 total) {
    struct MediaCache* c=image->media_cache;
    int was_ready=c->ready;
    if(image->media_download_all && total>c->limit)return media_fail(image,-10001);
    if(!media_cache_append(c,data,size))return media_fail(image,-10002);
    image->media_total_size=total;
    if(!media_cache_parse(c,total))return media_fail(image,-10006);
    /* A non-fast-start MP4 may have its moov after a multi-gigabyte mdat.
       Read root headers/metadata first instead of filling RAM with undecodable
       payload. Once moov is known, fetch the first samples, not the file again. */
    if(!image->media_download_all && !c->ready && c->scan>c->end && c->scan<total) {
        media_cache_clear(c,c->scan);
    } else if(!image->media_download_all && !was_ready && c->ready) {
        struct Mp4VideoSample v;struct Mp4AudioSample a;
        u32 first=c->end;
        if(c->mp4->video_sample(c->index,0U,&v)==0 && v.offset<first)first=v.offset;
        if(c->mp4->audio_sample(c->index,0U,&a)==0 && a.offset<first)first=a.offset;
        if(first<c->base)media_cache_clear(c,first);
    }
    image->video_size=c->end;
    image->video_capacity=c->end-c->base;
    image->media_range_state=c->end==total?2:1;
    image->media_failures=0U;
    return image->media_range_state==2?1:0;
}

struct MediaReceive {
    const struct KernelApi* api;
    struct BrowserImage* image;
    u32 start, limit, end, total, last_report, metadata_end;
    int accepted;
    int whole_response;
};
static int media_content_length(const struct HttpResponse* response,u32* length) {
    for(usize i=0;i<response->headers_length;i++) {
        if(i && response->headers[i-1]!='\n')continue;
        if(!header_name_at(response->headers,response->headers_length,i,"content-length:"))continue;
        usize at=i+15U;u32 n=0U;int digits=0;
        while(at<response->headers_length && (response->headers[at]==' ' || response->headers[at]=='\t'))at++;
        while(at<response->headers_length && response->headers[at]>='0' && response->headers[at]<='9') {
            u32 digit=(u32)(response->headers[at++]-'0');
            if(n>(0xffffffffU-digit)/10U)return -1;
            n=n*10U+digit;digits=1;
        }
        if(!digits)return -1;
        *length=n;return 1;
    }
    return 0;
}
static void media_download_status(struct BrowserImage* image) {
    g_status[0]=0;
    if(!image->video_loaded) {
        str_append(g_status,sizeof(g_status),"Prebuffer: ");
        u32 seconds=media_buffer_lead_seconds(image);
        if(seconds>BROWSER_MEDIA_PREBUFFER_SECONDS)seconds=BROWSER_MEDIA_PREBUFFER_SECONDS;
        append_usize_text(g_status,sizeof(g_status),seconds);
        str_append(g_status,sizeof(g_status)," / 30s. ");
    } else str_append(g_status,sizeof(g_status),"Downloading in background: ");
    append_usize_text(g_status,sizeof(g_status),image->video_size/1024U);
    if(image->media_total_size) {
        str_append(g_status,sizeof(g_status)," / ");
        append_usize_text(g_status,sizeof(g_status),image->media_total_size/1024U);
    }
    str_append(g_status,sizeof(g_status)," KiB");
    g_status_color=image->video_loaded?34U:214U;g_media_progress_dirty=1;
}
static void publish_media_download(const struct KernelApi* api,struct BrowserImage* image) {
    refresh_mp4_stream_metadata(image);
    if(image->media_download_all) {
        /* Codecs were loaded before opening HTTP. This starts decoding only,
           never a nested request, even if the server sends a single HTTP 200. */
        if(g_h264_decoder_create)(void)start_buffered_video(api,image);
        if(!image->video_error)media_download_status(image);
    }
}
static int media_receive_headers(void* context,const struct HttpResponse* response) {
    struct MediaReceive* rx=context;usize start,end,total;
    rx->image->media_http_status=response->status;
    if(rx->image->media_download_all && response->status==200 && rx->start==0U) {
        /* A server need not support Range. Stream its entire response into
           paged RAM, bounded by the same memory budget as ranged downloads. */
        rx->end=rx->image->media_cache->limit;rx->total=0U;
        int known=media_content_length(response,&rx->total);
        if(known<0 || (known && (!rx->total || rx->total>rx->end))) {
            rx->image->media_error=known<0?-10003:-10001;return -1;
        }
        if(known)rx->end=rx->total;
        rx->image->media_total_size=rx->total;
        rx->accepted=1;rx->whole_response=1;return 0;
    }
    if(response->status!=206 || !parse_content_range(response->headers,response->headers_length,&start,&end,&total) ||
       start!=rx->start || end<start || end-start>=rx->limit || end>=total ||
       (rx->image->media_total_size && total!=rx->image->media_total_size)) {
        rx->image->media_error=-10003;return -1;
    }
    if(rx->image->media_download_all && total>rx->image->media_cache->limit) {
        rx->image->media_error=-10001;return -1;
    }
    rx->end=end+1U;rx->total=total;rx->accepted=1;return 0;
}
static int media_receive_data(void* context,const u8* data,usize size) {
    struct MediaReceive* rx=context;struct BrowserImage* image=rx->image;
    if(!rx->accepted || image->media_cache->end>rx->end || size>rx->end-image->media_cache->end) {
        image->media_error=rx->whole_response?-10001:-10003;return -1;
    }
    if(accept_rolling_media(image,data,size,rx->total)<0)return -1;
    /* Avoid walking MP4 sample tables for every 1 KiB TCP read. Bytes are
       committed immediately; publish newly readable samples in small batches. */
    if(image->video_size-rx->metadata_end>=16384U || image->video_size==rx->end) {
        publish_media_download(rx->api,image);rx->metadata_end=image->video_size;
    }
    if(image->media_download_all) {
        service_stream_playback(rx->api);
        return 0;
    }
    u32 now=video_clock_ms(rx->api);
    if((u32)(now-rx->last_report)>=500U) {
        rx->last_report=now;g_status[0]=0;
        str_append(g_status,sizeof(g_status),"Buffer: video ");
        append_usize_text(g_status,sizeof(g_status),media_video_lead_seconds(image));
        str_append(g_status,sizeof(g_status),"s, audio ");
        append_usize_text(g_status,sizeof(g_status),media_audio_lead_seconds(image));
        str_append(g_status,sizeof(g_status),"s, PCM ");
        append_usize_text(g_status,sizeof(g_status),rx->api->audio_buffered_frames && image->audio_info.sample_rate?
            rx->api->audio_buffered_frames()/image->audio_info.sample_rate:0U);
        str_append(g_status,sizeof(g_status),"s (fetching)");g_status_color=34U;
    }
    return 0;
}
static int download_rolling_media(const struct KernelApi* api,struct BrowserImage* image) {
    struct MediaCache* c=image->media_cache;
    if(image->media_range_state==2)return 1;
    discard_played_media(image);
    u32 chunk=image->media_range_size?image->media_range_size:BROWSER_MEDIA_RANGE_MIN;
    u32 room=media_cache_room(c);
    if(!room)return image->media_download_all?media_fail(image,-10001):0;
    if(chunk>room)chunk=room;
    if(chunk>0xffffffffU-c->end)chunk=0xffffffffU-c->end;
    if(image->media_total_size && chunk>image->media_total_size-c->end)
        chunk=image->media_total_size-c->end;
    if(!chunk)return media_fail(image,-10003);
    if(ci_starts(image->media_url,"file://")) {
        char path[BROWSER_URL_MAX];usize total=0U,loaded=0U;
        if(!file_url_to_path(image->media_url,path,sizeof(path)) || !api->fs_get_file_size ||
           !api->fs_read_area || api->fs_get_file_size(path,&total)!=0 || c->end>=total)
            return media_fail(image,-10004);
        if(chunk>total-c->end)chunk=total-c->end;
        if(image->media_download_all && total>c->limit)return media_fail(image,-10001);
        int incremental=image->video_loaded || image->media_download_all;
        u8* buffer=api->mem_alloc(incremental?16384U:chunk);
        if(!buffer)return media_fail(image,-10002);
        u32 at=0U,start=c->end;
        g_media_receiving=image;
        while(at<chunk) {
            u32 n=chunk-at;if(n>16384U)n=16384U;
            service_stream_playback(api);
            u8* destination=incremental?buffer:buffer+at;
            if(api->fs_read_area(path,start+at,destination,n,&loaded)!=0 || loaded!=n)break;
            if(incremental) {
                if(accept_rolling_media(image,buffer,n,total)<0)break;
                publish_media_download(api,image);
            }
            at+=n;
        }
        g_media_receiving=0;
        int rc=at==chunk?(incremental?(image->media_range_state==2?1:0):
               accept_rolling_media(image,buffer,chunk,total)):media_fail(image,-10004);
        api->mem_free(buffer);return rc;
    }
    char headers[4200];int handle;
    headers[0]=0;
    (void)browser_request_headers_for(image->media_url,g_url,BROWSER_DEST_VIDEO,0,0,1,headers,sizeof(headers));
    str_append(headers,sizeof(headers),"Range: bytes=");
    append_usize_text(headers,sizeof(headers),c->end);
    str_append(headers,sizeof(headers),"-");
    append_usize_text(headers,sizeof(headers),c->end+chunk-1U);
    str_append(headers,sizeof(headers),"\r\n");
    if(!open_media_http(api,&handle))return media_fail(image,-10005);
    struct HttpResponse response;response_init(&response);
    g_playback_io.api=*api;g_playback_io.real=api;g_playback_io.service=service_stream_playback;
    g_playback_io.api.net_tcp_recv=browser_cooperative_recv;
    browser_active_io=&g_playback_io;
    if((image->video_loaded || image->media_download_all) && g_media_stream_request) {
        struct MediaReceive rx={api,image,c->end,chunk,0U,0U,0U,c->end,0,0};
        struct HttpStreamSink sink={&rx,media_receive_headers,media_receive_data};
        g_media_receiving=image;
        unsigned log=browser_net_begin(image->media_url);
        int rc=browser_tls_stream(&g_playback_io.api,g_media_stream_request,image->media_url,headers,1,&sink,&response,
            browser_tls_resource(&browser_tls,g_url,image->media_url));
        browser_net_end(log,response.status,rc,response.body_length);
        g_media_receiving=0;browser_active_io=0;
        if(!rc && rx.whole_response && c->end) {
            rx.end=c->end;rx.total=c->end;
            image->media_total_size=c->end;image->media_range_state=2;
            if(!media_cache_parse(c,c->end))rc=-10006;
        }
        if(response.final_url[0])str_copy(image->media_url,response.final_url,sizeof(image->media_url));
        if(rc || !rx.accepted || c->end!=rx.end) {
            if(image->media_error>-10000)image->media_error=rc?rc:-10003;
            image->media_failures++;
            rc=image->media_error<=-10000 || rx.whole_response?-1:(image->media_failures<3U?-2:-1);
            /* Retain validated bytes from interrupted responses. The next
               request starts at the new end, never at the old range start. */
        } else { image->media_failures=0U;rc=image->media_range_state==2?1:0; }
        g_media_response_free(api,&response);close_media_http(api,handle);return rc;
    }
    int rc=browser_http_ex(&g_playback_io.api,g_media_request_ex,"GET",image->media_url,0,0,0U,headers,1,&response);
    browser_active_io=0;image->media_http_status=response.status;
    if(!rc && response.body && response.body_length) {
        usize start=0U,end=0U,total=0U;
        if(response.status==206 && parse_content_range(response.headers,response.headers_length,&start,&end,&total) &&
           start==c->end && end>=start && end-start<chunk && end<total &&
           response.body_length==end-start+1U && (!image->media_total_size || total==image->media_total_size)) {
            rc=accept_rolling_media(image,(const u8*)response.body,response.body_length,total);
        } else if(response.status==200 && c->base==0U && response.body_length<=c->limit) {
            media_cache_clear(c,0U);
            rc=accept_rolling_media(image,(const u8*)response.body,response.body_length,response.body_length);
        } else rc=media_fail(image,response.status==200?-10007:-10003);
        if(response.final_url[0])str_copy(image->media_url,response.final_url,sizeof(image->media_url));
    } else {
        image->media_error=rc?rc:-10003;
        image->media_failures++;
        rc=image->media_failures<3U?-2:-1;
    }
    g_media_response_free(api,&response);close_media_http(api,handle);
    return rc;
}

static int download_media_step(const struct KernelApi* api,
                               struct BrowserImage* image) {
    struct HttpResponse response;
    char request_headers[4200];
    char range_line[96];
    usize requested_start;
    usize requested_end;
    usize range_start = 0U;
    usize range_end = 0U;
    usize range_total = 0U;
    usize needed;
    int handle;
    int result;

    if (!api || !image || !image->media_url[0]) return -1;
    if(image->media_cache)return download_rolling_media(api,image);
    if(image->media_range_state==2) return 1;
    if (ci_starts(image->media_url, "file://")) {
        char path[BROWSER_URL_MAX];
        usize total = 0U;
        usize chunk;
        usize loaded = 0U;
        if (!file_url_to_path(image->media_url, path, sizeof(path)) ||
            !api->fs_get_file_size || !api->fs_read_area ||
            api->fs_get_file_size(path, &total) != 0) return media_fail(image,-10004);
        if(total>BROWSER_VIDEO_RESOURCE_MAX) return media_fail(image,-10001);
        if (image->video_size >= total) {
            image->media_total_size = total;
            image->media_range_state = 2;
            return 1;
        }
        chunk = total - image->video_size;
        if (chunk > (image->media_range_size ? image->media_range_size :
                                               BROWSER_MEDIA_RANGE_MIN)) {
            chunk = image->media_range_size ? image->media_range_size :
                                              BROWSER_MEDIA_RANGE_MIN;
        }
        needed = image->video_size + chunk;
        if(!reserve_media_cache(api,image,needed,total)) return media_fail(image,-10002);
        while(chunk) {
            usize slice=chunk>16384U?16384U:chunk;
            service_stream_playback(api);
            if(api->fs_read_area(path,image->video_size,
                image->video_data+image->video_size,slice,&loaded)!=0 || loaded!=slice) return media_fail(image,-10004);
            image->video_size+=loaded; chunk-=loaded;
        }
        image->media_total_size = total;
        image->media_range_state = image->video_size >= total ? 2 : 1;
        image->media_failures = 0U;
        return image->video_size >= total ? 1 : 0;
    }
    requested_start = image->video_size;
    requested_end = requested_start +
        (image->media_range_size ? image->media_range_size :
                                   BROWSER_MEDIA_RANGE_MIN) - 1U;
    if (image->media_total_size && requested_end >= image->media_total_size) {
        requested_end = image->media_total_size - 1U;
    }
    request_headers[0] = 0;
    (void)browser_request_headers_for(image->media_url, g_url, BROWSER_DEST_VIDEO, 0, 0, 1,
                                      request_headers, sizeof(request_headers));
    range_line[0] = 0;
    str_append(range_line, sizeof(range_line), "Range: bytes=");
    append_usize_text(range_line, sizeof(range_line), requested_start);
    str_append(range_line, sizeof(range_line), "-");
    append_usize_text(range_line, sizeof(range_line), requested_end);
    str_append(range_line, sizeof(range_line), "\r\n");
    str_append(request_headers, sizeof(request_headers), range_line);

    if (!open_media_http(api, &handle)) return media_fail(image,-10005);
    response_init(&response);
    g_playback_io.api=*api;
    g_playback_io.real=api;
    g_playback_io.service=service_stream_playback;
    g_playback_io.api.net_tcp_recv=browser_cooperative_recv;
    browser_active_io=&g_playback_io;
    result = browser_http_ex(&g_playback_io.api, g_media_request_ex, "GET", image->media_url, 0, 0, 0U,
                                request_headers, 1, &response);
    browser_active_io=0;
    image->media_http_status=response.status;
    if (result != 0 || !response.body || response.body_length == 0U) {
        image->media_error=result?result:-10003;
        g_media_response_free(api, &response);
        close_media_http(api, handle);
        image->media_failures++;
        return image->media_failures < 3U ? -2 : -1;
    }
    if (response.final_url[0]) {
        str_copy(image->media_url, response.final_url,
                 sizeof(image->media_url));
    }

    if (response.status == 200) {
        if (response.body_length > BROWSER_VIDEO_RESOURCE_MAX) {
            g_media_response_free(api, &response);
            close_media_http(api, handle);
            return media_fail(image,-10001);
        }
        if (image->video_data) api->mem_free(image->video_data);
        image->video_data = (u8*)response.body;
        image->video_size = response.body_length;
        image->video_capacity = response.body_capacity;
        image->media_total_size = response.body_length;
        image->media_range_state = 2;
        image->media_failures = 0U;
        response.body = 0;
        response.body_owned = 0;
        g_media_response_free(api, &response);
        close_media_http(api, handle);
        return 1;
    }
    if (response.status != 206 ||
        !parse_content_range(response.headers, response.headers_length,
                             &range_start, &range_end, &range_total) ||
        range_start != requested_start ||
        range_end < range_start || range_end > requested_end ||
        range_end >= range_total ||
        (image->media_total_size && image->media_total_size != range_total) ||
        response.body_length != range_end - range_start + 1U ||
        range_total > BROWSER_VIDEO_RESOURCE_MAX) {
        image->media_error=range_total>BROWSER_VIDEO_RESOURCE_MAX?-10001:-10003;
        g_media_response_free(api, &response);
        close_media_http(api, handle);
        image->media_failures++;
        return image->media_error==-10001?-1:(image->media_failures < 3U ? -2 : -1);
    }

    needed = image->video_size + response.body_length;
    if(!reserve_media_cache(api,image,needed,range_total)) {
        g_media_response_free(api, &response);
        close_media_http(api, handle);
        return media_fail(image,-10002);
    }
    byte_copy(image->video_data + image->video_size, response.body,
              response.body_length);
    image->video_size = needed;
    image->media_total_size = range_total;
    image->media_range_state = image->video_size >= range_total ? 2 : 1;
    image->media_failures = 0U;
    g_media_response_free(api, &response);
    close_media_http(api, handle);

    g_status[0] = 0;
    str_append(g_status, sizeof(g_status), "Streaming media: ");
    append_usize_text(g_status, sizeof(g_status), image->video_size / 1024U);
    str_append(g_status, sizeof(g_status), "/");
    append_usize_text(g_status, sizeof(g_status), range_total / 1024U);
    str_append(g_status, sizeof(g_status), " KiB, buffer ");
    append_usize_text(g_status, sizeof(g_status), media_buffered_seconds(image));
    str_append(g_status, sizeof(g_status), " sec");
    g_status_color = 214U;
    return image->video_size >= range_total ? 1 : 0;
}

static void prefetch_media_index(const struct KernelApi* api,struct BrowserImage* image) {
    struct MediaCache* c=image->media_cache;
    if(!c || c->ready || image->media_index_probed || c->scan<=c->end ||
       !image->media_total_size || c->scan>=image->media_total_size)return;
    image->media_index_probed=1;
    /* Non-fast-start MP4 stores moov after mdat. Fetch only that metadata in
       a separate cache; keep the sequential movie prefix and its next offset. */
    struct BrowserImage* probe=api->mem_alloc(sizeof(*probe));
    if(!probe)return;
    *probe=(struct BrowserImage){0};
    probe->media_cache=media_cache_create(api,g_mp4_stream);
    if(!probe->media_cache){api->mem_free(probe);return;}
    str_copy(probe->media_url,image->media_url,sizeof(probe->media_url));
    probe->media_total_size=image->media_total_size;
    probe->media_download_all=1;probe->media_range_size=256U*1024U;
    probe->media_cache->base=probe->media_cache->end=probe->media_cache->scan=c->scan;
    for(u32 tries=0;tries<32U && !probe->media_cache->ready;tries++) {
        int rc=download_media_step(api,probe);
        if(rc<0 || probe->media_range_state==2)break;
        if(probe->media_cache->scan>probe->media_cache->end &&
           probe->media_cache->scan<image->media_total_size)
            media_cache_clear(probe->media_cache,probe->media_cache->scan);
    }
    if(probe->media_cache->ready) {
        void* index=c->index;c->index=probe->media_cache->index;
        probe->media_cache->index=index;c->ready=1;c->scan=probe->media_cache->scan;
        refresh_mp4_stream_metadata(image);
    }
    media_cache_destroy(probe->media_cache);api->mem_free(probe);
    /* Unsupported Range or a failed metadata look-ahead is not fatal. The
       normal sequential download still eventually reaches the same moov. */
}

static int create_mp4_audio_decoder(const struct KernelApi* api,
                                    struct BrowserImage* image,
                                    u32 position_ms) {
    u8 config[64];
    usize config_size = 0U;
    u32 sample;
    if (!api || !image || !g_mp4_get_audio_info ||
        !g_mp4_get_audio_config || !g_mp4_get_audio_sample ||
        !g_aac_decoder_create_raw || !g_aac_decoder_decode ||
        !g_aac_decoder_destroy ||
        media_audio_info(image,&image->audio_info) != 0 ||
        image->audio_info.codec[0] != 'm' ||
        image->audio_info.codec[1] != 'p' ||
        image->audio_info.codec[2] != '4' ||
        image->audio_info.codec[3] != 'a' ||
        image->audio_info.object_type != SDOS_AAC_LC_OBJECT_TYPE ||
        image->audio_info.channels == 0U ||
        image->audio_info.channels > 2U ||
        media_config(image,1,config,sizeof(config),&config_size) != 0) {
        return 0;
    }
    if (image->audio_decoder) {
        g_aac_decoder_destroy(image->audio_decoder);
        image->audio_decoder = 0;
    }
    image->audio_decoder = g_aac_decoder_create_raw(api, config, config_size);
    if (!image->audio_decoder) return 0;
    sample = 0U;
    if(position_ms) {
        u32 low=0U,high=image->media_audio_samples;
        while(low<high) {
            struct Mp4AudioSample at;
            u32 middle=low+(high-low)/2U;
            if(media_audio_sample(image,middle,&at)!=0 ||
               playback_scale(at.decode_time,image->audio_info.timescale,1000U)>position_ms)
                high=middle;
            else low=middle+1U;
        }
        sample=low ? low-1U : 0U;
    }
    image->audio_sample = sample;
    image->audio_frames_submitted = 0U;
    image->audio_start_ms = position_ms;
    image->audio_sync_tick = video_clock_ms(api);
    image->media_buffering = 0;
    struct Mp4AudioSample start;
    if(media_audio_sample(image,sample,&start)==0)
        image->audio_start_ms=playback_scale(start.decode_time,image->audio_info.timescale,1000U);
    image->video_has_audio = 1;
    if (api->audio_open &&
        api->audio_open(image->audio_info.sample_rate,
                        image->audio_info.channels, 16U) != 0) {
        g_aac_decoder_destroy(image->audio_decoder);
        image->audio_decoder = 0;
        image->video_has_audio = 0;
        return 0;
    }
    return 1;
}

static int advance_mp4_audio(const struct KernelApi* api,
                             struct BrowserImage* image) {
    u32 attempts;
    if (!api || !image || !image->video_has_audio || !image->audio_decoder ||
        !g_mp4_get_audio_sample || !g_aac_decoder_decode ||
        !api->audio_write) return 0;
    if (api->audio_poll) api->audio_poll();
    u32 target=api->audio_writable_frames ?
        image->audio_info.sample_rate*BROWSER_AUDIO_QUEUE_SECONDS : 2048U;
    if (api->audio_buffered_frames &&
        api->audio_buffered_frames() >= target) return 1;
    for (attempts = 0U; attempts < 64U; attempts++) {
        struct Mp4AudioSample sample;
        short pcm[2048];
        usize frames = 0U;
        u32 rate = 0U;
        u8 channels = 0U;
        int result;
        /* Never decode a packet we cannot submit, or block the network/UI
           waiting for a small sound-device queue to drain. */
        if(api->audio_writable_frames) {
            usize writable=api->audio_writable_frames();
            if(!writable && api->audio_buffered_frames && !api->audio_buffered_frames()) return -2;
            if(writable<1024U) break;
        }
        if (image->audio_sample >= image->audio_info.sample_count)
            return image->media_range_state==2 ? 1 : -1;
        result = media_audio_sample(image,image->audio_sample,&sample);
        if (result == -4 && image->media_range_state != 2) return -1;
        if (result != 0) return -2;
        const u8* sample_data=media_sample_data(image,sample.offset,sample.size);
        if(!sample_data)return image->media_range_state!=2?-1:-2;
        result = g_aac_decoder_decode(image->audio_decoder,
                                      sample_data,
                                      sample.size, pcm, 1024U, &frames,
                                      &rate, &channels);
        if (result <= 0 || !frames || rate != image->audio_info.sample_rate ||
            channels != image->audio_info.channels) return -2;
        if (api->audio_write(pcm, frames) != (int)frames) return -2;
        image->audio_frames_submitted+=frames;
        image->audio_sample++;
        if (api->audio_buffered_frames &&
            api->audio_buffered_frames() >= target) break;
    }
    return 1;
}

static int start_buffered_video(const struct KernelApi* api,
                               struct BrowserImage* image) {
    int result;
    u32 attempts;
    if(!api || !image || image->video_error || !image->video_playing)return 0;
    if(image->video_loaded)return 1;
    refresh_mp4_stream_metadata(image);
    if(!media_prebuffer_ready(image) && image->media_range_state!=2)return 0;
    if (media_video_info(image,&image->video_info) != 0) {
        if (image->media_range_state != 2) {
            str_copy(g_status, "Buffering MP4 metadata...", sizeof(g_status));
            g_status_color = 214U;
            return 0;
        }
        str_copy(g_status, "Video is not a supported MP4 stream.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    refresh_mp4_stream_metadata(image);
    configure_media_range(image);
    if (image->video_info.codec[0] != 'a' ||
        image->video_info.codec[1] != 'v' ||
        image->video_info.codec[2] != 'c') {
        str_copy(g_status, "Video is not an AVC/H.264 MP4 stream.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    if (image->video_info.sample_count == 0U) {
        str_copy(g_status, "MP4 contains no readable video samples.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    if (image->video_info.profile != 66U && image->video_info.profile != 77U &&
        image->video_info.profile != 100U) {
        str_copy(g_status,"H.264 requires 8-bit Baseline, Main or High profile.",sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    if(g_video_clock_state!=3) {
        (void)video_clock_ms(api);
        str_copy(g_status,"Synchronizing playback clock with RTC...",sizeof(g_status));
        g_status_color=214U;
        return 0;
    }
    image->video_decoder = g_h264_decoder_create(api);
    if (!image->video_decoder) {
        str_copy(g_status, "H.264 decoder allocation failed.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    image->video_loaded = 1;
    configure_media_range(image);
    image->video_clock=(struct PlaybackTimeline){0};
    for (attempts = 0U; attempts < 16U &&
         image->video_sample < image->video_info.sample_count; attempts++) {
        result = decode_next_video_sample(api, image);
        if (result == 0) {
            if(!video_frame_to_bitmap(api,image,&image->video_frame)) return 0;
            image->video_frame_ready=0;
            (void)create_mp4_audio_decoder(api,image,0U);
            str_copy(g_status, image->media_range_state == 2 ?
                     "H.264 video loaded." : "H.264 video streaming.",
                     sizeof(g_status));
            g_status_color = 34U;
            return 1;
        }
        if (result == -2 && image->media_range_state != 2) {
            str_copy(g_status, "Buffering next video frame...", sizeof(g_status));
            g_status_color = 214U;
            return 1;
        }
        if (result < 0) break;
    }
    str_copy(g_status, "H.264 frame decode failed or needs unsupported features.",
             sizeof(g_status));
    g_status_color = 196U;
    image->video_error = 1;
    image->video_playing = 0;
    return 0;
}

static int load_video_resource(const struct KernelApi* api,struct BrowserImage* image) {
    if(!api || !image || !image->media_url[0])return 0;
    image->media_download_all=1;
    configure_media_range(image);
    if(!image->media_cache) {
        media_download_status(image);g_media_progress_dirty=2;
        service_stream_playback(api);
        if(!open_video_codecs(api) || !g_mp4_stream) {
            str_copy(g_status,"Updated MP4 streaming library is required.",sizeof(g_status));
            image->video_error=1;return 0;
        }
        image->media_cache=media_cache_create(api,g_mp4_stream);
        if(!image->media_cache) {
            media_fail(image,-10002);media_error_status(image);
            image->video_error=1;return 0;
        }
    }
    if(start_buffered_video(api,image))return 1;
    if(image->video_error || image->media_range_state==2)return 0;
    int result=download_media_step(api,image);
    if(result==-2) {
        str_copy(g_status,"Video request interrupted; resuming download...",sizeof(g_status));
        g_status_color=214U;return image->video_loaded;
    }
    if(result<0) {
        media_error_status(image);g_status_color=196U;image->video_error=1;
        image->video_playing=0;
        if(image->video_has_audio && api->audio_stop)api->audio_stop();
        return 0;
    }
    if(!image->video_loaded)prefetch_media_index(api,image);
    configure_media_range(image);
    if(start_buffered_video(api,image))return 1;
    if(!image->video_error && g_video_clock_state==3)media_download_status(image);
    return 0;
}

static int load_audio_resource(const struct KernelApi* api,
                               struct BrowserImage* image) {
    struct Mp3StreamInfo mp3_info;
    struct AacStreamInfo aac_info;
    u32 sample_rate = 0U;
    u32 duration_ms = 0U;
    u32 frame_count = 0U;
    u8 channels = 0U;
    int result;
    if (!api || !image || !image->media_url[0]) return 0;
    result = download_media_step(api, image);
    if (result == -2) {
        str_copy(g_status, "Audio chunk failed; retrying...", sizeof(g_status));
        g_status_color = 214U;
        return 0;
    }
    if (result == 0) return 0;
    if (result < 0) {
        str_copy(g_status, "Audio request failed.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    image->audio_codec = 0;
    if (open_aac_codec(api) &&
        g_aac_probe(image->video_data, image->video_size, &aac_info)) {
        image->audio_codec = 2;
        sample_rate = aac_info.sample_rate;
        channels = aac_info.channels;
        duration_ms = aac_info.duration_ms;
        frame_count = aac_info.frame_count;
    } else if (open_audio_codec(api) &&
               g_mp3_probe(image->video_data, image->video_size, &mp3_info)) {
        image->audio_codec = 1;
        sample_rate = mp3_info.sample_rate;
        channels = mp3_info.channels;
        duration_ms = mp3_info.duration_ms;
        frame_count = mp3_info.frame_count;
    } else {
        str_copy(g_status, "Audio is not a supported MP3 or AAC-LC stream.",
                 sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    if (!api->audio_open || !api->audio_write ||
        api->audio_open(sample_rate, channels, 16U) != 0) {
        str_copy(g_status, "Audio decoded, but no PCM audio driver is available.",
                 sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    if (image->audio_codec == 2) {
        image->video_decoder = g_aac_decoder_create(
            api, image->video_data, image->video_size);
    } else {
        image->video_decoder = g_mp3_decoder_create(
            api, image->video_data, image->video_size);
    }
    if (!image->video_decoder) {
        str_copy(g_status, "Audio decoder allocation failed.", sizeof(g_status));
        g_status_color = 196U;
        image->video_error = 1;
        return 0;
    }
    image->video_info.timescale = 1000U;
    image->video_info.duration = duration_ms;
    image->video_info.sample_count = frame_count;
    image->audio_info.sample_rate = sample_rate;
    image->audio_info.channels = channels;
    image->video_loaded = 1;
    image->video_position = 0U;
    str_copy(g_status, image->audio_codec == 2 ?
             "AAC-LC audio loaded." : "MP3 audio loaded.", sizeof(g_status));
    g_status_color = 34U;
    return 1;
}

static void advance_audio_image(const struct KernelApi* api,
                                struct BrowserImage* image) {
    u32 attempts;
    if (!api || !image || !image->video_decoder || !api->audio_write) return;
    if (api->audio_poll) api->audio_poll();
    for (attempts = 0U; attempts < 3U; attempts++) {
        short pcm[2304];
        usize frames = 0U;
        u32 rate = 0U;
        u8 channels = 0U;
        int result;
        if (api->audio_buffered_frames &&
            api->audio_buffered_frames() >= 3072U) return;
        if (image->audio_codec == 2) {
            if (!g_aac_decoder_decode) return;
            result = g_aac_decoder_decode(image->video_decoder, 0, 0U, pcm,
                                          1152U, &frames, &rate, &channels);
        } else {
            if (!g_mp3_decoder_decode) return;
            result = g_mp3_decoder_decode(image->video_decoder, pcm, 1152U,
                                          &frames, &rate, &channels);
        }
        if (result == 0) {
            if (image->video_loop) {
                if (image->audio_codec == 1 && g_mp3_decoder_seek &&
                    g_mp3_decoder_seek(image->video_decoder, 0U) == 0) {
                    image->video_position = 0U;
                    return;
                }
                if (image->audio_codec == 2 && g_aac_decoder_destroy &&
                    g_aac_decoder_create) {
                    g_aac_decoder_destroy(image->video_decoder);
                    image->video_decoder = g_aac_decoder_create(
                        api, image->video_data, image->video_size);
                    if (image->video_decoder) {
                        image->video_position = 0U;
                        return;
                    }
                }
            }
            image->video_playing = 0;
            if (api->audio_drain) (void)api->audio_drain();
            if (api->audio_stop) api->audio_stop();
            str_copy(g_status, "Audio ended.", sizeof(g_status));
            g_status_color = 244U;
            return;
        }
        if (result < 0 || !frames || !rate ||
            api->audio_write(pcm, frames) < 0) {
            image->video_playing = 0;
            image->video_error = 1;
            if (api->audio_stop) api->audio_stop();
            str_copy(g_status, image->audio_codec == 2 ?
                     "AAC-LC playback failed." : "MP3 playback failed.",
                     sizeof(g_status));
            g_status_color = 196U;
            return;
        }
        image->video_position += (u32)((frames * 1000U) / rate);
        if (image->video_position > image->video_info.duration) {
            image->video_position = image->video_info.duration;
        }
    }
}

static void synchronize_video_audio(const struct KernelApi* api,struct BrowserImage* image) {
    u32 now=video_clock_ms(api);
    if(!image->video_has_audio || !api->audio_buffered_frames ||
       (u32)(now-image->audio_sync_tick)<1000U) return;
    image->audio_sync_tick=now;
    u32 desired=image->video_clock.milliseconds;
    u32 queued=api->audio_buffered_frames();
    u32 heard=playback_audio_position(image->audio_start_ms,image->audio_frames_submitted,
                                     queued,image->audio_info.sample_rate);
    u32 drift=heard>desired ? heard-desired : desired-heard;
    if(drift<=250U || !queued || !image->audio_frames_submitted) return;
    /* RTC still advances time between checks. Correct the picture's epoch,
       not the DMA stream: reopening HDA/AAC here discards queued music. */
    playback_seek(&image->video_clock,heard,now);
    image->video_sync_ms=heard;
    image->video_position=playback_scale(heard,1000U,image->video_info.timescale);
}

static int wait_for_media_buffer(const struct KernelApi* api,struct BrowserImage* image) {
    if(!image->video_has_audio || !api->audio_buffered_frames) return 0;
    u32 queued=api->audio_buffered_frames(),now=video_clock_ms(api);
    if(!queued && image->audio_frames_submitted &&
       (image->audio_sample<image->audio_info.sample_count || image->media_range_state!=2)) {
        if(!image->media_buffering) {
            u32 heard=playback_audio_position(image->audio_start_ms,
                image->audio_frames_submitted,0U,image->audio_info.sample_rate);
            playback_seek(&image->video_clock,heard,now);
            image->video_position=playback_scale(heard,1000U,image->video_info.timescale);
            image->video_sync_ms=heard;
            image->media_buffering=1;
        }
    }
    if(!image->media_buffering) return 0;
    image->video_clock.last_tick=now;
    image->audio_sync_tick=now;
    if(image->media_range_state!=2 &&
       media_buffer_lead_seconds(image)<1U) {
        str_copy(g_status,"Buffering video and audio...",sizeof(g_status));
        g_status_color=214U;
        return 1;
    }
    image->media_buffering=0;
    return 0;
}

static void refill_video_audio(const struct KernelApi* api,struct BrowserImage* image) {
    if(!image->video_has_audio) return;
    int result=advance_mp4_audio(api,image);
    if(result==-1) {
        str_copy(g_status,"Buffering AAC audio...",sizeof(g_status));
        g_status_color=214U;
    } else if(result<0) {
        image->video_has_audio=0;
        if(image->audio_decoder && g_aac_decoder_destroy)
            g_aac_decoder_destroy(image->audio_decoder);
        image->audio_decoder=0;
        if(api->audio_stop) api->audio_stop();
        str_copy(g_status,"AAC audio stopped; video continues.",sizeof(g_status));
        g_status_color=196U;
    }
}

static void catch_up_video(const struct KernelApi* api,struct BrowserImage* image) {
    u32 now=image->video_sync_ms;
    u32 next=video_sample_ms(image,image->video_output_sample);
    if(next==0xffffffffU || now<=next || now-next<1000U) return;
    u32 low=image->video_sample,high=image->media_video_samples;
    while(low<high) {
        u32 middle=low+(high-low)/2U;
        if(video_sample_ms(image,middle)>now) high=middle;
        else low=middle+1U;
    }
    if(!low || low<=image->video_catchup_checked ||
       (image->video_catchup_checked && low-image->video_catchup_checked<25U)) return;
    image->video_catchup_checked=low;
    /* Never drop dependent H.264 packets arbitrarily. Rejoin only at a
       container-marked random-access frame that is already downloaded. */
    for(u32 at=low-1U;at>image->video_sample;at--) {
        struct Mp4VideoSample sample;
        if(media_video_sample(image,at,&sample)!=0 || !media_sample_ready(image,sample.offset,sample.size)) break;
        if(sample.keyframe) {
            if(restart_video_decoder(api,image)) {
                image->video_sample=at;image->video_output_sample=at;
                image->video_catchup_checked=low;
            } else image->video_error=1;
            break;
        }
    }
}

static void advance_video_images(const struct KernelApi* api) {
    /* EOF/errors clear video_playing; preserve their final repaint, also for
       advancement from a receive callback rather than the outer UI loop. */
    for(usize i=0;i<g_image_count;i++)if(g_images[i].video_playing){browser_paint_invalidate(1);break;}
    (void)video_clock_ms(api);
    for(usize i=0;i<g_image_count;i++) {
        struct BrowserImage* image=&g_images[i];
        if(!image->video || !image->video_playing || !image->video_loaded || image->video_error) continue;
        if(image->audio) {advance_audio_image(api,image);continue;}
        if(wait_for_media_buffer(api,image)) continue;
        update_video_clock(api,image);
        synchronize_video_audio(api,image);
        refill_video_audio(api,image);
        update_video_clock(api,image);
        /* A low download reserve is not a reason to freeze available frames.
           The receive service has a time budget; only missing samples wait. */
        /* Build toward ten seconds, but don't starve video while merely
           topping up an already substantial sound reserve. */
        if(!image->media_download_all && image->video_has_audio && api->audio_writable_frames &&
           api->audio_buffered_frames &&
           api->audio_buffered_frames()+1024U<image->audio_info.sample_rate*6U &&
           api->audio_writable_frames()>=1024U &&
           image->audio_sample<image->media_audio_samples) continue;
        if(!browser_active_io && !g_media_receiving && image->media_range_state==2 && image->video_clock.milliseconds>=
           playback_scale(image->video_info.duration,image->video_info.timescale,1000U)) {
            image->video_position=image->video_info.duration;
            /* Container video and audio durations can differ. Do not throw
               away the tail of an already queued AAC track at video EOF. */
            if(image->video_has_audio && image->audio_decoder &&
               (image->audio_sample<image->audio_info.sample_count ||
                (api->audio_buffered_frames && api->audio_buffered_frames()))) continue;
            if(image->video_has_audio && api->audio_stop) api->audio_stop();
            struct Mp4VideoSample first;
            int evicted=image->media_cache && media_video_sample(image,0U,&first)==0 &&
                !media_sample_ready(image,first.offset,first.size);
            if(image->video_loop && evicted) {
                /* Schedule replay through the ordinary loader. This can run
                   inside an HTTP receive callback: never start nested I/O. */
                u32 start=first.offset;struct Mp4AudioSample audio;
                if(media_audio_sample(image,0U,&audio)==0 && audio.offset<start)start=audio.offset;
                media_cache_clear(image->media_cache,start);
                image->video_size=start;image->media_range_state=1;
                if(image->video_decoder)g_h264_decoder_destroy(image->video_decoder);
                if(image->audio_decoder)g_aac_decoder_destroy(image->audio_decoder);
                image->video_decoder=image->audio_decoder=0;
                image->video_loaded=image->video_has_audio=image->media_buffering=0;
                image->video_sample=image->video_output_sample=0U;
                image->video_configured=image->video_frame_ready=0;
                image->audio_sample=image->audio_frames_submitted=0U;
                playback_seek(&image->video_clock,0U,video_clock_ms(api));
                image->video_position=0U;
            } else if(image->video_loop && restart_video_decoder(api,image)) {
                playback_seek(&image->video_clock,0U,video_clock_ms(api));
                image->video_position=0U;
                if(image->video_has_audio) (void)create_mp4_audio_decoder(api,image,0U);
            } else {
                image->video_playing=0;
                str_copy(g_status,"Video ended.",sizeof(g_status));g_status_color=244U;
            }
            continue;
        }
        catch_up_video(api,image);
        u32 start=video_clock_ms(api);
        for(u32 work=0;work<8U && !image->video_error;work++) {
            /* Present only the latest due frame, not every stale frame in a
               catch-up batch. Decode delay never shifts the media clock. */
            u32 next=video_sample_ms(image,image->video_output_sample);
            if(image->video_frame_ready &&
               (next>image->video_sync_ms || work==7U ||
                (u32)(video_clock_ms(api)-start)>=20U)) {
                if(!video_frame_to_bitmap(api,image,&image->video_frame)) image->video_error=1;
                image->video_frame_ready=0;
                break;
            }
            if(next>image->video_sync_ms) break;
            int result;
            if(image->video_sample>=image->video_info.sample_count) {
                if(image->media_range_state!=2) break;
                result=g_h264_decoder_decode(image->video_decoder,0,0,&image->video_frame);
                if(result==0) {
                    image->video_frame_ms=next;image->video_output_sample++;
                    image->video_frame_ready=1;
                } else if(result>0) break;
            } else result=decode_next_video_sample(api,image);
            if(result==-2 && image->media_range_state!=2) break;
            if(result<0) {image->video_error=1;break;}
            refill_video_audio(api,image);
            update_video_clock(api,image);
        }
        if(image->video_error) {
            image->video_playing=0;
            if(image->video_has_audio && api->audio_stop) api->audio_stop();
            str_copy(g_status,"H.264 frame decode failed.",sizeof(g_status));
            if(g_h264_last_error && g_h264_last_error()[0])
                str_copy(g_status,g_h264_last_error(),sizeof(g_status));
            g_status_color=196U;
        }
    }
}

static void service_stream_playback(const struct KernelApi* api) {
    static u32 last_service;
    static u32 last_progress;
    static int busy;
    if(busy || !g_ui_canvas || !g_ui_mouse_x || !g_ui_mouse_y) return;
    if(api->audio_poll) api->audio_poll();
    u32 now=video_clock_ms(api);
    if(g_media_progress_dirty!=2 && (u32)(now-last_service)<33U) return;
    last_service=now;busy=1;
    u32 before=0,after=0;
    for(usize i=0;i<g_image_count;i++) {
        struct BrowserImage* image=&g_images[i];
        before+=image->video_output_sample+playback_scale(image->video_position,image->video_info.timescale,10U);
    }
    advance_video_images(api);
    for(usize i=0;i<g_image_count;i++) {
        struct BrowserImage* image=&g_images[i];
        after+=image->video_output_sample+playback_scale(image->video_position,image->video_info.timescale,10U);
    }
    int mx=*g_ui_mouse_x,my=*g_ui_mouse_y;
    struct GuiMouseInput input;
    if(gui_mouse_sample(g_ui_canvas,api,0,&input)==0) {
        *g_ui_mouse_x=input.screen_x; *g_ui_mouse_y=input.screen_y;
    }
    int progress=g_media_progress_dirty &&
        (g_media_progress_dirty==2 || (u32)(now-last_progress)>=250U);
    if(before!=after || mx!=*g_ui_mouse_x || my!=*g_ui_mouse_y || progress) {
        draw_browser(g_ui_canvas,*g_ui_wx,*g_ui_wy,*g_ui_ww,*g_ui_wh,*g_ui_mouse_x,*g_ui_mouse_y);
        gui_present(g_ui_canvas);
        if(progress){last_progress=now;g_media_progress_dirty=0;}
    }
    /* Leave a receive budget after expensive software decoding/presentation;
       otherwise every 1 KiB TCP read immediately triggers another frame. */
    last_service=video_clock_ms(api);
    busy=0;
}

static int hit_video_box(int mouse_x, int mouse_y, int content_x,
                         int content_y, int content_width) {
    usize i;
    for (i = 0U; i < g_image_count; i++) {
        struct BrowserImage* image = &g_images[i];
        int available_width;
        int box_width;
        int x;
        int y;
        if (!image->video) continue;
        available_width = content_width - image->indent_px;
        if (available_width < 1) available_width = 1;
        box_width = image->box_width;
        if (box_width > available_width) box_width = available_width;
        x = content_x + image->indent_px;
        if (image->align == 1) x += (available_width - box_width) / 2;
        else if (image->align == 2) x += available_width - box_width;
        y = content_y + (image->line - (int)g_scroll) * 9;
        if (mouse_x >= x && mouse_x < x + box_width &&
            mouse_y >= y && mouse_y < y + image->box_height) return (int)i;
    }
    return -1;
}

static int prepare_media_seek(const struct KernelApi* api,struct BrowserImage* image,
                              u32 first,u32 target) {
    if(!image->media_cache)return 1;
    struct Mp4VideoSample v,t;struct Mp4AudioSample a;
    if(media_video_sample(image,first,&v)!=0 || media_video_sample(image,target,&t)!=0)return 0;
    u32 start=v.offset,end=t.offset+t.size;
    u32 ms=playback_scale(t.decode_time,image->video_info.timescale,1000U);
    if(image->video_has_audio && media_audio_sample(image,media_audio_at_ms(image,ms),&a)==0) {
        if(a.offset<start)start=a.offset;
        if(a.offset+a.size>end)end=a.offset+a.size;
    }
    struct MediaCache* c=image->media_cache;
    if(end<start || end-start>c->limit-MEDIA_PAGE_SIZE)return 0;
    if(media_cache_has(c,start,end-start))return 1;
    if(image->media_download_all)return 0;
    int playing=image->video_playing,loaded=image->video_loaded;
    image->video_playing=0;image->video_loaded=0;
    media_cache_clear(c,start);image->video_size=start;image->media_range_state=1;
    str_copy(g_status,"Fetching selected video position...",sizeof(g_status));
    int rc=0;
    while(c->end<end) {
        rc=download_media_step(api,image);
        if(rc==-2)continue;
        if(rc<0 || (rc==1 && c->end<end))break;
    }
    image->video_playing=playing;image->video_loaded=loaded;
    refresh_mp4_stream_metadata(image);
    return rc>=0 && media_cache_has(c,start,end-start);
}

static void toggle_video(const struct KernelApi* api, int index) {
    struct BrowserImage* image;
    if (index < 0 || (usize)index >= g_image_count) return;
    image = &g_images[index];
    if (!image->video || image->video_error || !image->media_url[0]) return;
    if (image->audio) {
        usize i;
        for (i = 0U; i < g_image_count; i++) {
            if (i != (usize)index && g_images[i].audio) {
                g_images[i].video_playing = 0;
            }
        }
        if (!image->video_loaded) {
            image->video_playing = 1;
            (void)load_audio_resource(api, image);
            return;
        }
        image->video_playing = !image->video_playing;
        if (image->video_playing) {
            if (api->audio_open) {
                (void)api->audio_open(image->audio_info.sample_rate,
                                      image->audio_info.channels, 16U);
            }
            str_copy(g_status, "Audio playing.", sizeof(g_status));
            g_status_color = 34U;
        } else {
            if (api->audio_stop) api->audio_stop();
            str_copy(g_status, "Audio paused.", sizeof(g_status));
            g_status_color = 244U;
        }
        return;
    }
    if (!image->video_loaded) {
        for(usize i=0;i<g_image_count;i++) {
            struct BrowserImage* other=&g_images[i];
            if(other!=image && other->video && other->video_playing) {
                if(other->video_loaded)update_video_clock(api,other);
                other->video_playing=0;
                if(other->video_has_audio && api->audio_stop)api->audio_stop();
            }
        }
        image->video_playing = 1;
        (void)load_video_resource(api, image);
        return;
    }
    if (image->media_range_state==2 && image->video_position>=image->video_info.duration) {
        if(!prepare_media_seek(api,image,0U,0U))return;
        if (!restart_video_decoder(api, image)) return;
        playback_seek(&image->video_clock,0U,video_clock_ms(api));
        image->video_position=0U;
    }
    if(image->video_playing) update_video_clock(api,image);
    image->video_playing = !image->video_playing;
    if (image->video_playing) {
        playback_seek(&image->video_clock,image->video_clock.milliseconds,video_clock_ms(api));
        /* Pausing discards the DMA queue, so rebuild AAC at the consumed
           position rather than silently skipping the queued 750 ms. */
        if(image->video_has_audio)
            (void)create_mp4_audio_decoder(api,image,image->video_clock.milliseconds);
        str_copy(g_status, "Video playing.", sizeof(g_status));
        g_status_color = 34U;
    } else {
        if (image->video_has_audio && api->audio_stop) api->audio_stop();
        str_copy(g_status, "Video paused.", sizeof(g_status));
        g_status_color = 244U;
    }
}

static int video_control_track(const struct BrowserImage* image,
                               int* out_x, int* out_width) {
    int time_width;
    int width;
    if (!image || !out_x || !out_width) return 0;
    width = image->video_control_width;
    time_width = width >= 132 && image->video_loaded ? 92 : 0;
    *out_x = image->video_control_x + 20;
    *out_width = width - 28 - time_width;
    return *out_width > 0;
}

static void seek_video(const struct KernelApi* api, int index, int mouse_x) {
    struct BrowserImage* image;
    struct Mp4VideoSample sample;
    u32 target;
    u32 decode_start;
    int track_x;
    int track_width;
    int was_playing;
    int result;

    if (!api || index < 0 || (usize)index >= g_image_count) return;
    image = &g_images[index];
    if (image->audio) {
        u32 position;
        if (image->audio_codec != 1) {
            str_copy(g_status, "Timeline seeking is not available for AAC yet.",
                     sizeof(g_status));
            g_status_color = 244U;
            return;
        }
        if (!image->video_loaded || !g_mp3_decoder_seek ||
            !video_control_track(image, &track_x, &track_width)) return;
        if (mouse_x < track_x) mouse_x = track_x;
        if (mouse_x >= track_x + track_width) mouse_x = track_x + track_width - 1;
        position = (u32)(((u32)(mouse_x - track_x) *
                         image->video_info.duration) / (u32)track_width);
        if (g_mp3_decoder_seek(image->video_decoder, position) == 0) {
            image->video_position = position;
            str_copy(g_status, "Audio position changed.", sizeof(g_status));
            g_status_color = 34U;
        }
        return;
    }
    if (!image->video_loaded || image->video_error ||
        image->video_info.sample_count == 0U ||
        !video_control_track(image, &track_x, &track_width)) return;
    if (mouse_x < track_x) mouse_x = track_x;
    if (mouse_x >= track_x + track_width) mouse_x = track_x + track_width - 1;
    target = playback_scale((u32)(mouse_x-track_x),(u32)track_width,image->video_info.sample_count);
    if (target >= image->video_info.sample_count) {
        target = image->video_info.sample_count - 1U;
    }

    decode_start = target;
    while (decode_start > 0U) {
        if (media_video_sample(image,decode_start,&sample) != 0) return;
        if (sample.keyframe) break;
        decode_start--;
    }

    was_playing = image->video_playing;
    if(image->video_has_audio && api->audio_stop) api->audio_stop();
    if(!prepare_media_seek(api,image,decode_start,target)) {
        str_copy(g_status,"Could not fetch selected video position.",sizeof(g_status));
        image->video_playing=0;return;
    }
    if (!restart_video_decoder(api, image)) return;
    image->video_sample = decode_start;
    image->video_output_sample = decode_start;
    while (image->video_sample <= target) {
        result = decode_next_video_sample(api, image);
        if (result < 0) {
            image->video_error = 1;
            image->video_playing = 0;
            str_copy(g_status, "Video seek failed.", sizeof(g_status));
            g_status_color = 196U;
            return;
        }
    }
    if(image->video_frame_ready) {
        (void)video_frame_to_bitmap(api,image,&image->video_frame);
        image->video_frame_ready=0;
    }
    u32 target_ms=video_sample_ms(image,target);
    playback_seek(&image->video_clock,target_ms,video_clock_ms(api));
    image->video_position=playback_scale(target_ms,1000U,image->video_info.timescale);
    if (image->video_has_audio) {
        (void)create_mp4_audio_decoder(api,image,target_ms);
    }
    image->video_playing = was_playing;
    str_copy(g_status, "Video position changed.", sizeof(g_status));
    g_status_color = 34U;
}

static void handle_video_click(const struct KernelApi* api, int index,
                               int mouse_x, int mouse_y) {
    struct BrowserImage* image;
    int track_x;
    int track_width;
    if (index < 0 || (usize)index >= g_image_count) return;
    image = &g_images[index];
    if (image->video_loaded &&
        mouse_y >= image->video_control_y &&
        mouse_y < image->video_control_y + 15 &&
        video_control_track(image, &track_x, &track_width) &&
        mouse_x >= track_x && mouse_x < track_x + track_width) {
        seek_video(api, index, mouse_x);
        return;
    }
    toggle_video(api, index);
}
