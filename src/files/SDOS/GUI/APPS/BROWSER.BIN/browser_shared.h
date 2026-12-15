#ifndef SDOS_BROWSER_SHARED_H
#define SDOS_BROWSER_SHARED_H
/* Limits, library entry-point types and the media/image slot shared by
   main.c and the i686 BROWSVC.LIB service library (see browser_svc.h). */
#include "browser_dom.h"
#include "browser_image.h"
#include "http_client.h"
#include "video_lib.h"
#include "audio_lib.h"
#include "aac_lib.h"
#include "playback_clock.h"
#include "media_cache.h"

/* A small diagnostic page remains available even if response allocation fails. */
#define BROWSER_ERROR_PAGE_MAX 8192U
#define BROWSER_URL_MAX 512U
#define BROWSER_LINE_COUNT 1024
#define BROWSER_LINE_CHARS 100
#define BROWSER_LINK_COUNT 24
#define BROWSER_FIELD_COUNT 32
#define BROWSER_FORM_COUNT 6
/* Selectors (comma-separated parts count separately) across the page, its
   frames and shadow roots. Heap-allocated per tab. Widgets such as
   Cloudflare Turnstile ship several hundred rules in one shadow root. */
#define BROWSER_CSS_COUNT 2048
#define BROWSER_CSS_COUNT_TEXT "2048"
/* One selector (comma part). Hashed class names (Cloudflare uses 24-hex
   names) make compound selectors long; truncation silently broke them. */
#define BROWSER_CSS_SELECTOR_MAX 160
#define BROWSER_FIELD_VALUE_MAX 256
#define BROWSER_IMAGE_COUNT 32
#define BROWSER_OPTION_COUNT 128
#define BROWSER_OPTION_TEXT_MAX 64
#define BROWSER_FORM_BODY_MAX 8192U
#define BROWSER_STYLESHEET_COUNT 8U
#define BROWSER_IFRAME_COUNT 4U
#define BROWSER_IFRAME_MAX_DEPTH 2
#define BROWSER_SUBRESOURCE_MAX (512U * 1024U)
#define BROWSER_FRAME_DOCUMENT_MAX (8U * 1024U * 1024U)
#define BROWSER_IMAGE_RESOURCE_MAX (4U * 1024U * 1024U)
#define BROWSER_VIDEO_RESOURCE_MAX (256U * 1024U * 1024U)
#define BROWSER_MEDIA_RANGE_MIN (256U * 1024U)
#define BROWSER_MEDIA_RANGE_MAX (8U * 1024U * 1024U)
#define BROWSER_MEDIA_PREBUFFER_SECONDS 30U
#define BROWSER_MEDIA_LOW_WATER_SECONDS 10U
#define BROWSER_MEDIA_TARGET_SECONDS 30U
#define BROWSER_AUDIO_QUEUE_SECONDS 10U

typedef int (*http_request_alloc_t)(const struct KernelApi*, const char*, int,
                                    struct HttpResponse*);
typedef int (*http_request_body_alloc_t)(const struct KernelApi*, const char*,
                                         const char*, const char*, const void*,
                                         usize, int, struct HttpResponse*);
typedef int (*http_request_ex_alloc_t)(const struct KernelApi*, const char*,
                                       const char*, const char*, const void*,
                                       usize, const char*, int,
                                       struct HttpResponse*);
typedef void (*http_response_free_t)(const struct KernelApi*, struct HttpResponse*);
typedef int (*http_request_stream_t)(const struct KernelApi*,const char*,const char*,int,
                                     const struct HttpStreamSink*,struct HttpResponse*);
typedef int (*image_decode_t)(const struct KernelApi*, const u8*, usize,
                              struct BrowserBitmap*);
typedef int (*image_decode_scaled_t)(const struct KernelApi*, const u8*, usize,
                                     u32, u32, struct BrowserBitmap*);
typedef int (*mp4_get_video_info_t)(const u8*, usize, struct Mp4VideoInfo*);
typedef int (*mp4_get_avc_config_t)(const u8*, usize, u8*, usize, usize*);
typedef int (*mp4_get_video_sample_t)(const u8*, usize, u32,
                                      struct Mp4VideoSample*);
typedef int (*mp4_sample_to_annexb_t)(const u8*, usize, u8, u8*, usize,
                                      usize*);
typedef int (*mp4_get_audio_info_t)(const u8*, usize, struct Mp4AudioInfo*);
typedef int (*mp4_get_audio_config_t)(const u8*, usize, u8*, usize, usize*);
typedef int (*mp4_get_audio_sample_t)(const u8*, usize, u32,
                                      struct Mp4AudioSample*);
typedef void* (*h264_decoder_create_t)(const struct KernelApi*);
typedef int (*h264_decoder_decode_t)(void*, const u8*, usize,
                                     struct H264DecodedFrame*);
typedef void (*h264_decoder_destroy_t)(void*);
typedef int (*mp3_probe_t)(const u8*, usize, struct Mp3StreamInfo*);
typedef void* (*mp3_decoder_create_t)(const struct KernelApi*, const u8*, usize);
typedef int (*mp3_decoder_decode_t)(void*, short*, usize, usize*, u32*, u8*);
typedef int (*mp3_decoder_seek_t)(void*, u32);
typedef void (*mp3_decoder_destroy_t)(void*);
typedef void* (*aac_decoder_create_raw_t)(const struct KernelApi*, const u8*,
                                          usize);
typedef int (*aac_probe_t)(const u8*, usize, struct AacStreamInfo*);
typedef void* (*aac_decoder_create_t)(const struct KernelApi*, const u8*,
                                      usize);
typedef int (*aac_decoder_decode_t)(void*, const u8*, usize, short*, usize,
                                    usize*, u32*, u8*);
typedef void (*aac_decoder_destroy_t)(void*);

#define BROWSER_IMAGE_PENDING 0
#define BROWSER_IMAGE_READY 1
#define BROWSER_IMAGE_FAILED 2
struct BrowserImage {
    const struct BrowserDomNode* layout_node;
    int line;
    int indent_px;
    int align;
    int display_width;
    int display_height;
    int box_width;
    int box_height;
    int width_requested;
    int height_requested;
    int state;
    int animated;
    int video;
    int audio;
    int audio_codec;
    int video_loaded;
    int video_playing;
    int video_loop;
    int video_configured;
    int video_error;
    u32 animation_frame;
    u32 animation_ticks;
    u32 video_sample;
    u32 video_position;
    struct PlaybackTimeline video_clock;
    u32 video_output_sample;
    u32 video_catchup_checked;
    struct H264DecodedFrame video_frame;
    u32 video_frame_ms;
    int video_frame_ready;
    u32 audio_sample;
    u32 audio_frames_submitted;
    u32 audio_start_ms;
    u32 audio_sync_tick;
    int media_buffering;
    u32 video_sync_ms;
    int video_control_x;
    int video_control_y;
    int video_control_width;
    char url[BROWSER_URL_MAX];
    char media_url[BROWSER_URL_MAX];
    char alt[64];
    u8* video_data;
    struct MediaCache* media_cache;
    usize video_size;
    usize video_capacity;
    usize media_total_size;
    usize media_range_size;
    int media_error;
    int media_http_status;
    int media_range_state;
    int media_download_all;
    int media_index_probed;
    u8 media_failures;
    u32 media_video_samples;
    u32 media_audio_samples;
    int video_has_audio;
    void* video_decoder;
    void* audio_decoder;
    struct Mp4VideoInfo video_info;
    struct Mp4AudioInfo audio_info;
    struct BrowserBitmap bitmap;
    struct BrowserAnimation animation;
};

#endif
