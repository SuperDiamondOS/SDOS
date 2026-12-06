#include "gui_common.h"
#include "browser_dom.h"
#include "browser_image.h"
#include "browser_cookie.h"
#include "browser_http_headers.h"
#include "browser_unicode.h"
#include "http_client.h"
#include "browser_tls.h"
static struct BrowserTlsState browser_tls;
#include "video_lib.h"
#include "audio_lib.h"
#include "aac_lib.h"
#include "playback_clock.h"
#include "media_cache.h"
static int browser_tab_row_height;
struct KeyboardEvent;
static int browser_tabs_key(const struct KeyboardEvent*);
static void browser_tabs_key_reset(void);
static void browser_tabs_record(const char*,int);
static void browser_tabs_draw(struct GuiCanvas*,int,int,int);
static void browser_js_stop(void);
static void browser_js_start(const struct KernelApi*);
static int browser_js_canvas_layout(const struct BrowserDomNode*);
static void browser_js_box(const struct BrowserDomNode*,int,int,int,int,int,int);
static void browser_js_draw(struct GuiCanvas*,int,int,int,int);
struct BrowserStyle;
static void browser_js_draw_overlays(struct GuiCanvas*,int,int,int,int);
static int browser_js_defer(const struct BrowserDomNode*,const struct BrowserStyle*,int);
static void browser_frame_defer(const struct BrowserDomNode*,const struct BrowserDomDocument*,int,int);
static int browser_frame_root_style(const struct BrowserDomNode*,struct BrowserStyle*);
static void browser_tools_start(const struct KernelApi*);
static void browser_tools_stop(void);
static char browser_input_read(const struct KernelApi*);
static int browser_debug_pointer(int,int,int,int);
static void browser_devtools_draw(struct GuiCanvas*,int,int,int,int);
static unsigned browser_net_begin(const char*);
static void browser_net_end(unsigned,int,int,usize);
static void browser_paint_record(struct GuiCanvas*,int,int,int,int,int,int);
static void browser_paint_invalidate(int);

/* A small diagnostic page remains available even if response allocation fails. */
#define BROWSER_ERROR_PAGE_MAX 8192U
#define BROWSER_URL_MAX 512U
#define BROWSER_LINE_COUNT 1024
#define BROWSER_LINE_CHARS 100
#define BROWSER_LINK_COUNT 24
#define BROWSER_FIELD_COUNT 32
#define BROWSER_FORM_COUNT 6
#define BROWSER_CSS_COUNT 256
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
static int browser_http_ex(const struct KernelApi*,http_request_ex_alloc_t,
                          const char*,const char*,const char*,const void*,usize,
                          const char*,int,struct HttpResponse*);
typedef void (*http_response_free_t)(const struct KernelApi*, struct HttpResponse*);
static int browser_http_policy(const struct KernelApi*,http_request_ex_alloc_t,
    const char*,const char*,const char*,const void*,usize,const char*,int,struct HttpResponse*,
    const struct HttpTlsPolicy*);
typedef int (*http_request_stream_t)(const struct KernelApi*,const char*,const char*,int,
                                     const struct HttpStreamSink*,struct HttpResponse*);
#include "browser_tls_transport.h"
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

struct BrowserStyle {
    u8 foreground;
    u8 background;
    int align;
    int bold;
    int underline;
    int block;
    int margin_top;
    int margin_right;
    int margin_bottom;
    int margin_left;
    int padding_top;
    int padding_right;
    int padding_bottom;
    int padding_left;
    int width;
    int height;
    int has_foreground;
    int has_background;
    int has_align;
    int has_bold;
    int has_underline;
    int has_block;
    int has_margin_top;
    int has_margin_right;
    int has_margin_bottom;
    int has_margin_left;
    int has_padding_top;
    int has_padding_right;
    int has_padding_bottom;
    int has_padding_left;
    int has_width;
    int has_height;
    int hidden;
    int has_hidden;
    int invisible, has_invisible;
    int position, has_position, z, has_z, center, has_center;
    int left,top,right,bottom,edges;
    int pointer_none,has_pointer_events;
    int object_fit,has_object_fit;
    const struct BrowserCssValue *box_background, *box_width, *box_height;
    const struct BrowserCssValue *box_radius, *box_animation, *box_shadow;
    unsigned box_flags, border_color;
    int border_width, margin_auto, border_box, painted, overflow_hidden;
    int font_scale,has_font_scale;
};

struct BrowserLine {
    /* ASCII cell metadata stays byte-sized for controls/legacy layout.
       DEL marks a cell whose authoritative scalar is in codepoints[]. */
    char text[BROWSER_LINE_CHARS];
    u32 codepoints[BROWSER_LINE_CHARS];
    u8 foreground[BROWSER_LINE_CHARS];
    u8 background[BROWSER_LINE_CHARS];
    u8 bold[BROWSER_LINE_CHARS];
    u8 underline[BROWSER_LINE_CHARS];
    u8 transparent[BROWSER_LINE_CHARS];
    int content_width;
    int font_scale;
    int align;
    int indent_px;
    usize length;
};

struct BrowserLink {
    int start_line;
    int end_line;
    usize start;
    usize end;
    char url[BROWSER_URL_MAX];
};

struct BrowserForm {
    char action[BROWSER_URL_MAX];
    char method[8];
    char enctype[64];
};

struct BrowserField {
    unsigned js_id;
    int form;
    int line;
    usize start;
    usize width;
    usize height;
    usize cursor;
    int submit;
    int hidden;
    int password;
    int multiline;
    int select;
    usize option_start;
    usize option_count;
    usize selected_option;
    char name[32];
    char value[BROWSER_FIELD_VALUE_MAX];
    char placeholder[64];
};

struct BrowserOption {
    int field;
    char value[BROWSER_OPTION_TEXT_MAX];
    char label[BROWSER_OPTION_TEXT_MAX];
};

struct BrowserCssRule {
    char selector[80];
    struct BrowserStyle style;
    int specificity;
    const struct BrowserDomNode* scope;
    const struct BrowserDomNode* source;
};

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

struct BrowserIframeBox {
    int top_line;
    int bottom_line;
    int indent_px;
    int width_px;
    int y_px,height_px;
    const struct BrowserDomNode* node;
};

static char* g_error_page;
static char* g_page;
static usize g_page_capacity = BROWSER_ERROR_PAGE_MAX;
static usize g_page_length;
static char g_url[BROWSER_URL_MAX];
static char g_address[BROWSER_URL_MAX];
static char g_status[96];
static u8 g_status_color = 151;
static struct BrowserLine* g_lines;
static usize g_line_count;
static struct BrowserLink* g_links;
static usize g_link_count;
static struct BrowserForm* g_forms;
static int g_form_count;
static struct BrowserField* g_fields;
static usize g_field_count;
static struct BrowserOption* g_options;
static usize g_option_count;
static int g_open_select = -1;
static struct BrowserCssRule* g_css;
static usize g_css_count;
static const struct BrowserDomNode* g_style_scope;
static const struct BrowserDomNode* g_style_source;
static struct BrowserCssVariable {char name[32],value[128];const struct BrowserDomNode* scope;} *g_css_variables;
static unsigned g_css_variable_count;
static int g_css_view_height=400;
static usize g_normal_lines;
static usize g_js_scroll_lines;
static int g_paint_start,g_paint_end=BROWSER_LINE_COUNT;
static int g_field_clip_top,g_field_clip_bottom;
#ifdef SDOS_BROWSER_TEST
static struct BrowserImage browser_test_images[BROWSER_IMAGE_COUNT];
static struct BrowserImage* g_images=browser_test_images;
#else
static struct BrowserImage* g_images;
#endif
static usize g_image_count;
static struct HttpResponse g_response;
static int g_http_loader_error;
static struct BrowserDomDocument g_document;
static int g_dom_ready;
static char g_page_title[64] = "SDOS Browser";
static int g_active_form = -1;
static int g_active_link = -1;
static int g_active_field = -1;
static int g_address_focus;
static usize g_address_cursor;
static usize g_scroll;
static http_request_alloc_t g_media_request;
static http_request_ex_alloc_t g_media_request_ex;
static http_response_free_t g_media_response_free;
static const struct KernelApi* g_media_api;
static u8 g_page_background = 231;
static int g_layout_indent_px;
static char* g_form_body;
static struct GuiCanvas* g_ui_canvas;
static int* g_ui_wx;
static int* g_ui_wy;
static int* g_ui_ww;
static int* g_ui_wh;
static int* g_ui_mouse_x;
static int* g_ui_mouse_y;
static usize g_stylesheet_fetch_count;
static usize g_iframe_count;
static int g_iframe_depth;
static struct BrowserIframeBox g_iframe_boxes[BROWSER_IFRAME_COUNT];
static usize g_layout_columns = 72U;
static u32 g_media_idle_frames;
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
static http_request_stream_t g_media_stream_request;
static int g_media_stream_available;
static struct BrowserImage* g_media_receiving;
static const struct Mp4StreamApi* g_mp4_stream;
static h264_decoder_create_t g_h264_decoder_create;
static h264_decoder_decode_t g_h264_decoder_decode;
static h264_decoder_destroy_t g_h264_decoder_destroy;
static const char* (*g_h264_last_error)(void);
static mp3_probe_t g_mp3_probe;
static mp3_decoder_create_t g_mp3_decoder_create;
static mp3_decoder_decode_t g_mp3_decoder_decode;
static mp3_decoder_seek_t g_mp3_decoder_seek;
static mp3_decoder_destroy_t g_mp3_decoder_destroy;
static aac_decoder_create_raw_t g_aac_decoder_create_raw;
static aac_probe_t g_aac_probe;
static aac_decoder_create_t g_aac_decoder_create;
static aac_decoder_decode_t g_aac_decoder_decode;
static aac_decoder_destroy_t g_aac_decoder_destroy;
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
#include "cooperative_io.h"
static struct BrowserCooperativeIo g_playback_io;
static void service_stream_playback(const struct KernelApi* api);

static void draw_browser(struct GuiCanvas* canvas, int wx, int wy, int ww, int wh,
                         int mouse_x, int mouse_y);
static void render_dom_node(const struct BrowserDomNode* node,
                            const struct BrowserStyle* inherited, int form);

static usize str_len(const char* text) {
    usize n = 0;
    while (text && text[n]) {
        n++;
    }
    return n;
}

static void str_copy(char* dst, const char* src, usize cap) {
    usize i = 0;
    if (!dst || cap == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void byte_copy(void* destination, const void* source, usize length) {
    u8* out = (u8*)destination;
    const u8* in = (const u8*)source;
    usize i;
    for (i = 0U; i < length; i++) out[i] = in[i];
}

static void str_append(char* dst, usize cap, const char* src) {
    usize used = str_len(dst);
    usize i = 0;
    while (src && src[i] && used + 1U < cap) {
        dst[used++] = src[i++];
    }
    if (cap > 0U) {
        dst[used] = 0;
    }
}

static void image_slot_reset(struct BrowserImage* image) {
    if (!image) return;
    image->layout_node = 0;
    image->line = 0;
    image->indent_px = 0;
    image->align = 0;
    image->display_width = 0;
    image->display_height = 0;
    image->box_width = 0;
    image->box_height = 0;
    image->width_requested = 0;
    image->height_requested = 0;
    image->state = BROWSER_IMAGE_PENDING;
    image->animated = 0;
    image->video = 0;
    image->audio = 0;
    image->video_loaded = 0;
    image->video_playing = 0;
    image->video_loop = 0;
    image->video_configured = 0;
    image->video_error = 0;
    image->animation_frame = 0U;
    image->animation_ticks = 0U;
    image->video_sample = 0U;
    image->video_position = 0U;
    image->video_clock = (struct PlaybackTimeline){0};
    image->video_output_sample = 0U;
    image->video_catchup_checked = 0U;
    image->video_frame = (struct H264DecodedFrame){0};
    image->video_frame_ms = 0U;
    image->video_frame_ready = 0;
    image->video_control_x = 0;
    image->video_control_y = 0;
    image->video_control_width = 0;
    image->url[0] = 0;
    image->media_url[0] = 0;
    image->alt[0] = 0;
    image->video_data = 0;
    image->media_cache = 0;
    image->video_size = 0U;
    image->video_capacity = 0U;
    image->media_total_size = 0U;
    image->media_range_size = 0U;
    image->media_error = 0;
    image->media_http_status = 0;
    image->media_failures = 0U;
    image->media_video_samples = 0U;
    image->media_audio_samples = 0U;
    image->audio_sample = 0U;
    image->audio_frames_submitted = 0U;
    image->audio_start_ms = 0U;
    image->audio_sync_tick = 0U;
    image->media_buffering = 0;
    image->video_sync_ms = 0U;
    image->audio_codec = 0;
    image->video_has_audio = 0;
    image->audio_decoder = 0;
    image->audio_info = (struct Mp4AudioInfo){0};
    image->media_range_state = 0;
    image->media_download_all = 0;
    image->media_index_probed = 0;
    image->video_decoder = 0;
    image->video_info.track_id = 0U;
    image->video_info.width = 0U;
    image->video_info.height = 0U;
    image->video_info.timescale = 0U;
    image->video_info.duration = 0U;
    image->video_info.sample_count = 0U;
    image->video_info.codec[0] = 0;
    image->video_info.nal_length_size = 0U;
    image->video_info.profile = 0U;
    image->video_info.compatibility = 0U;
    image->video_info.level = 0U;
    image->video_info.fragmented = 0U;
    image->bitmap.width = 0U;
    image->bitmap.height = 0U;
    image->bitmap.pixels = 0;
    image->bitmap.alpha = 0;
    image->animation.width = 0U;
    image->animation.height = 0U;
    image->animation.frame_count = 0U;
    image->animation.pixels = 0;
    image->animation.alpha = 0;
    image->animation.delay_cs = 0;
}

static int ci_char(char a, char b) {
    if (a >= 'a' && a <= 'z') {
        a = (char)(a - ('a' - 'A'));
    }
    if (b >= 'a' && b <= 'z') {
        b = (char)(b - ('a' - 'A'));
    }
    return a == b;
}

static int ci_equal(const char* a, const char* b) {
    usize i = 0;
    while (a && b && a[i] && b[i] && ci_char(a[i], b[i])) {
        i++;
    }
    return a && b && a[i] == 0 && b[i] == 0;
}

static int ci_starts(const char* text, const char* prefix) {
    usize i = 0;
    while (prefix && prefix[i]) {
        if (!text || !text[i] || !ci_char(text[i], prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static const char* ci_find(const char* text, const char* needle) {
    usize i;
    usize j;
    if (!text || !needle || !needle[0]) {
        return text;
    }
    for (i = 0; text[i]; i++) {
        for (j = 0; needle[j] && text[i + j] &&
                    ci_char(text[i + j], needle[j]); j++) {
        }
        if (!needle[j]) {
            return text + i;
        }
    }
    return 0;
}

static int html_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static char lower_char(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static u8 rgb_palette(int r, int g, int b) {
    r = (r * 5 + 127) / 255;
    g = (g * 5 + 127) / 255;
    b = (b * 5 + 127) / 255;
    return (u8)(16 + r * 36 + g * 6 + b);
}

static int css_decimal(const char** input, int* found) {
    const char* p = *input;
    int value = 0;
    *found = 0;
    while (html_space(*p)) p++;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p++ - '0');
        *found = 1;
        if (value > 100000) break;
    }
    *input = p;
    return value;
}

static u8 css_color(const char* value, u8 fallback) {
    int r = -1;
    int g = -1;
    int b = -1;
    if (!value) return fallback;
    while (html_space(*value)) value++;
    if (value[0] == '#' && str_len(value) >= 4U) {
        int r0 = hex_digit(value[1]);
        int g0;
        int b0;
        if (str_len(value) >= 7U) {
            int r1 = hex_digit(value[2]);
            int g1 = hex_digit(value[4]);
            int b1 = hex_digit(value[6]);
            g0 = hex_digit(value[3]);
            b0 = hex_digit(value[5]);
            if (r0 >= 0 && r1 >= 0 && g0 >= 0 && g1 >= 0 && b0 >= 0 && b1 >= 0) {
                r = r0 * 16 + r1;
                g = g0 * 16 + g1;
                b = b0 * 16 + b1;
            }
        } else {
            g0 = hex_digit(value[2]);
            b0 = hex_digit(value[3]);
            if (r0 >= 0 && g0 >= 0 && b0 >= 0) {
                r = r0 * 17;
                g = g0 * 17;
                b = b0 * 17;
            }
        }
    } else if (ci_starts(value, "rgb(" ) || ci_starts(value, "rgba(")) {
        const char* p = value + (ci_starts(value, "rgba(") ? 5 : 4);
        int found;
        r = css_decimal(&p, &found);
        if (!found) r = -1;
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
        g = css_decimal(&p, &found);
        if (!found) g = -1;
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
        b = css_decimal(&p, &found);
        if (!found) b = -1;
    }
    if (r >= 0 && r <= 255 && g >= 0 && g <= 255 && b >= 0 && b <= 255) {
        return rgb_palette(r, g, b);
    }
    if (ci_equal(value, "black")) return 0;
    if (ci_equal(value, "white")) return 231;
    if (ci_equal(value, "red")) return 196;
    if (ci_equal(value, "green")) return 34;
    if (ci_equal(value, "blue")) return 27;
    if (ci_equal(value, "navy")) return 18;
    if (ci_equal(value, "yellow")) return 226;
    if (ci_equal(value, "cyan") || ci_equal(value, "aqua")) return 51;
    if (ci_equal(value, "magenta") || ci_equal(value, "fuchsia")) return 201;
    if (ci_equal(value, "silver")) return 250;
    if (ci_equal(value, "gray") || ci_equal(value, "grey")) return 244;
    if (ci_equal(value, "maroon")) return 88;
    if (ci_equal(value, "purple")) return 90;
    if (ci_equal(value, "orange")) return 208;
    return fallback;
}

static void style_default(struct BrowserStyle* style) {
    style->foreground = 0;
    style->background = 231;
    style->align = 0;
    style->bold = 0;
    style->underline = 0;
    style->block = 0;
    style->margin_top = 0;
    style->margin_right = 0;
    style->margin_bottom = 0;
    style->margin_left = 0;
    style->padding_top = 0;
    style->padding_right = 0;
    style->padding_bottom = 0;
    style->padding_left = 0;
    style->width = 0;
    style->height = 0;
    style->has_foreground = 0;
    style->has_background = 0;
    style->has_align = 0;
    style->has_bold = 0;
    style->has_underline = 0;
    style->has_block = 0;
    style->has_margin_top = 0;
    style->has_margin_right = 0;
    style->has_margin_bottom = 0;
    style->has_margin_left = 0;
    style->has_padding_top = 0;
    style->has_padding_right = 0;
    style->has_padding_bottom = 0;
    style->has_padding_left = 0;
    style->has_width = 0;
    style->has_height = 0;
    style->hidden = 0;
    style->has_hidden = 0;
    style->invisible=style->has_invisible=0;
    style->position=style->has_position=style->z=style->has_z=0;
    style->center=style->has_center=0;
    style->left=style->top=style->right=style->bottom=style->edges=0;
    style->pointer_none=style->has_pointer_events=0;
    style->object_fit=style->has_object_fit=0;
    style->box_background=style->box_width=style->box_height=0;
    style->box_radius=style->box_animation=style->box_shadow=0;
    style->box_flags=style->border_color=0;
    style->border_width=style->margin_auto=style->border_box=style->painted=0;
    style->overflow_hidden=0;
    style->font_scale=1;style->has_font_scale=0;
}

static void trim_copy(char*,usize,const char*,const char*);
static int css_view_width;
static int browser_css_length(const char*,int,int,int);
static int css_length_base(const char* value, int fallback,int base) {
    if(value&&(ci_starts(value,"min(")||ci_starts(value,"max(")||ci_starts(value,"clamp(")))
        return browser_css_length(value,fallback,base,0);
    const char* p = value;
    int whole = 0;
    int fraction = 0;
    int divisor = 1;
    int sign = 1;
    int found = 0;
    while (p && html_space(*p)) p++;
    if (p && *p == '-') { sign = -1; p++; }
    while (p && *p >= '0' && *p <= '9') {
        if(whole<10000)whole = whole * 10 + (*p - '0');
        if(whole>10000)whole=10000;
        p++;
        found = 1;
    }
    if (p && *p == '.') {
        p++;
        while (*p >= '0' && *p <= '9' && divisor < 100) {
            fraction = fraction * 10 + (*p++ - '0');
            divisor *= 10;
            found = 1;
        }
    }
    if (!found) return fallback;
    whole = whole * 100 + (fraction * 100) / divisor;
    if (*p=='%') whole=(whole*base)/10000;
    else if (ci_starts(p,"dvh")||ci_starts(p,"vh")) whole=whole*g_css_view_height/10000;
    else if (ci_starts(p,"vw")) whole=whole*(css_view_width?css_view_width:(int)g_layout_columns*8)/10000;
    else if (ci_starts(p, "em")||ci_starts(p,"rem")) whole = (whole * 9) / 100;
    else if (ci_starts(p, "pt")) whole = (whole * 4) / 300;
    else whole /= 100;
    whole *= sign;
    if (whole < 0) whole = 0;
    return whole > 2048 ? 2048 : whole;
}
static int css_length(const char* value,int fallback) {
    return css_length_base(value,fallback,(int)g_layout_columns*8);
}
static void css_expand(const char* value,char* out,usize cap,int depth) {
    usize used=0;
    while(*value&&used+1<cap) {
        if(ci_starts(value,"var(")&&depth<4) {
            const char* end=value+4;while(*end&&*end!=')')end++;
            char name[32],replacement[256];trim_copy(name,sizeof(name),value+4,end);
            const char* found="";
            for(unsigned i=0;i<g_css_variable_count;i++)if(g_css_variables[i].scope==g_style_scope&&ci_equal(name,g_css_variables[i].name))found=g_css_variables[i].value;
            css_expand(found,replacement,sizeof(replacement),depth+1);
            for(usize i=0;replacement[i]&&used+1<cap;i++)out[used++]=replacement[i];
            value=*end?end+1:end;
        }else out[used++]=*value++;
    }
    out[used]=0;
}
static int css_specificity(const char* selector) {
    int score=0,start=1;
    for(const char* p=selector;*p;p++) {
        if(*p=='#')score+=100;
        else if(*p=='.'||*p=='['||*p==':')score+=10;
        else if(start&&((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')))score++;
        start=html_space(*p)||*p=='>'||*p=='+'||*p=='~';
    }
    return score;
}

static const char* css_next_value(const char* p, char* out, usize cap) {
    usize used = 0U;
    int depth=0;
    while (*p && html_space(*p)) p++;
    while (*p && (depth||!html_space(*p)) && *p != ';') {
        if(*p=='(')depth++;
        if(*p==')'&&depth)depth--;
        if(used+1U<cap)out[used++]=*p;
        p++;
    }
    out[used] = 0;
    return p;
}

static void css_box(const char* value, int* top, int* right,
                    int* bottom, int* left) {
    char parts[4][96];
    int count = 0;
    const char* p = value;
    while (*p && count < 4) {
        p = css_next_value(p, parts[count], sizeof(parts[count]));
        if (parts[count][0]) count++;
        while (*p && html_space(*p)) p++;
    }
    if (count == 0) return;
    *top = css_length(parts[0], *top);
    *right = css_length(parts[count >= 2 ? 1 : 0], *right);
    *bottom = css_length(parts[count >= 3 ? 2 : 0], *bottom);
    *left = css_length(parts[count >= 4 ? 3 : (count >= 2 ? 1 : 0)], *left);
}

static void trim_copy(char* out, usize cap, const char* begin, const char* end) {
    usize n = 0;
    while (begin < end && html_space(*begin)) begin++;
    while (end > begin && html_space(end[-1])) end--;
    while (begin < end && n + 1U < cap) {
        out[n++] = *begin++;
    }
    if (cap > 0U) out[n] = 0;
}

#include "browser_css_box.h"

static void css_font_shorthand(struct BrowserStyle* style,const char* value) {
    const char* p=value;char token[128];int bold=0;
    while(*p){
        p=css_next_value(p,token,sizeof(token));
        const char* unit=token;int number=0;
        if((*unit>='0'&&*unit<='9')||*unit=='.'){
            (void)css_number(&unit);number=1;
        }
        int size=ci_starts(token,"clamp(")||ci_starts(token,"min(")||ci_starts(token,"max(")||
            (number&&(ci_starts(unit,"px")||ci_starts(unit,"pt")||ci_starts(unit,"em")||
             ci_starts(unit,"rem")||ci_starts(unit,"vw")||ci_starts(unit,"vh")||
             ci_starts(unit,"dvh")||*unit=='%'));
        if(size){
            /* css_next_value keeps balanced functions (including spaces)
               together. css_length stops at /line-height after the size. */
            style->font_scale=gui_max_int(1,gui_min_int(5,(css_length(token,9)+3)/8));
            style->has_font_scale=1;style->bold=bold;style->has_bold=1;return;
        }
        if(ci_equal(token,"bold")||ci_equal(token,"bolder"))bold=1;
        else if(number&&!*unit){const char* weight=token;bold=css_number(&weight)>=600000;}
        else if(!ci_equal(token,"normal")&&!ci_equal(token,"italic")&&
                !ci_equal(token,"oblique")&&!ci_equal(token,"small-caps"))return;
        while(html_space(*p))p++;
    }
}

static void style_declarations(struct BrowserStyle* style,
                               const char* begin, const char* end) {
    const char* p = begin;
    char property[32];
    char value[512],raw[512];
    while (p < end) {
        const char* colon = p;
        const char* semi;
        while (colon < end && *colon != ':' && *colon != ';') colon++;
        if (colon >= end || *colon != ':') break;
        semi = colon + 1;
        while (semi < end && *semi != ';') semi++;
        trim_copy(property, sizeof(property), p, colon);
        trim_copy(raw, sizeof(raw), colon + 1, semi);
        if(property[0]=='-'&&property[1]=='-') {
            unsigned i=0;while(i<g_css_variable_count&&(g_css_variables[i].scope!=g_style_scope||!ci_equal(property,g_css_variables[i].name)))i++;
            if(i<32){if(i==g_css_variable_count)g_css_variable_count++;g_css_variables[i].scope=g_style_scope;str_copy(g_css_variables[i].name,property,sizeof(g_css_variables[i].name));str_copy(g_css_variables[i].value,raw,sizeof(g_css_variables[i].value));}
        }
        css_expand(raw,value,sizeof(value),0);
        css_box_declaration(style,property,value);
        if (ci_equal(property, "color")) {
            style->foreground = css_color(value, style->foreground);
            style->has_foreground = 1;
        } else if (ci_equal(property, "background") ||
                   ci_equal(property, "background-color")) {
            style->background = css_color(value, style->background);
            /* Palette fallback if bounded box raster allocation fails. */
            if(ci_find(value,"gradient("))for(const char* p=value;*p;p++)if(*p=='#')style->background=css_color(p,style->background);
            style->has_background = 1;
        } else if (ci_equal(property, "text-align")) {
            style->align = ci_starts(value, "center") ? 1 :
                          (ci_starts(value, "right") ? 2 : 0);
            style->has_align = 1;
        } else if (ci_equal(property, "font-weight")) {
            style->bold = ci_starts(value, "bold") || ci_starts(value, "600") ||
                          ci_starts(value, "700") || ci_starts(value, "800") ||
                          ci_starts(value, "900");
            style->has_bold = 1;
        } else if(ci_equal(property,"font-size")) {
            style->font_scale=gui_max_int(1,gui_min_int(5,(css_length(value,9)+3)/8));
            style->has_font_scale=1;
        } else if (ci_equal(property, "font")) {
            css_font_shorthand(style,value);
        } else if (ci_equal(property, "text-decoration")) {
            style->underline = ci_find(value, "underline") != 0;
            style->has_underline = 1;
        } else if (ci_equal(property, "display")) {
            style->hidden = ci_starts(value, "none");
            style->has_hidden = 1;
            if (!style->hidden) {
                style->block = ci_starts(value, "block") ||
                               ci_starts(value, "flex") ||
                               ci_starts(value, "grid") ||
                               ci_starts(value, "table");
                style->has_block = 1;
            }
        } else if (ci_equal(property, "visibility")) {
            style->invisible = ci_starts(value, "hidden") || ci_starts(value, "collapse");
            style->has_invisible = 1;
        } else if(ci_equal(property,"position")) {
            style->position=ci_starts(value,"absolute")?2:ci_starts(value,"fixed")?3:ci_starts(value,"relative")?1:0;style->has_position=1;
        } else if(ci_equal(property,"pointer-events")) {
            style->pointer_none=ci_starts(value,"none");style->has_pointer_events=1;
        } else if(ci_equal(property,"object-fit")) {
            const char* fits[]={"fill","contain","cover","none","scale-down"};
            for(int fit=0;fit<5;fit++)if(ci_equal(value,fits[fit])) {
                style->object_fit=fit;style->has_object_fit=1;break;
            }
        } else if(ci_equal(property,"z-index")) {
            style->z=css_length(value,0);style->has_z=1;
        } else if(ci_equal(property,"place-items")||ci_equal(property,"align-items")) {
            style->center=ci_starts(value,"center");style->has_center=1;
        } else if(ci_equal(property,"inset")) {
            css_box(value,&style->top,&style->right,&style->bottom,&style->left);style->edges=15;
        } else if(ci_equal(property,"left")) {
            style->left=css_length(value,0);style->edges|=1;
        } else if(ci_equal(property,"top")) {
            style->top=css_length_base(value,0,g_css_view_height);style->edges|=2;
        } else if(ci_equal(property,"right")) {
            style->right=css_length(value,0);style->edges|=4;
        } else if(ci_equal(property,"bottom")) {
            style->bottom=css_length_base(value,0,g_css_view_height);style->edges|=8;
        } else if (ci_equal(property, "margin")) {
            css_box(value, &style->margin_top, &style->margin_right,
                    &style->margin_bottom, &style->margin_left);
            style->has_margin_top = 1;
            style->has_margin_right = 1;
            style->has_margin_bottom = 1;
            style->has_margin_left = 1;
        } else if (ci_equal(property, "margin-top")) {
            style->margin_top = css_length(value, style->margin_top);
            style->has_margin_top = 1;
        } else if (ci_equal(property, "margin-bottom")) {
            style->margin_bottom = css_length(value, style->margin_bottom);
            style->has_margin_bottom = 1;
        } else if (ci_equal(property, "margin-left")) {
            style->margin_left = css_length(value, style->margin_left);
            style->has_margin_left = 1;
        } else if (ci_equal(property, "margin-right")) {
            style->margin_right = css_length(value, style->margin_right);
            style->has_margin_right = 1;
        } else if (ci_equal(property, "padding")) {
            css_box(value, &style->padding_top, &style->padding_right,
                    &style->padding_bottom, &style->padding_left);
            style->has_padding_top = 1;
            style->has_padding_right = 1;
            style->has_padding_bottom = 1;
            style->has_padding_left = 1;
        } else if (ci_equal(property, "padding-top")) {
            style->padding_top = css_length(value, style->padding_top);
            style->has_padding_top = 1;
        } else if (ci_equal(property, "padding-bottom")) {
            style->padding_bottom = css_length(value, style->padding_bottom);
            style->has_padding_bottom = 1;
        } else if (ci_equal(property, "padding-left")) {
            style->padding_left = css_length(value, style->padding_left);
            style->has_padding_left = 1;
        } else if (ci_equal(property, "padding-right")) {
            style->padding_right = css_length(value, style->padding_right);
            style->has_padding_right = 1;
        } else if (ci_equal(property, "width") || ci_equal(property, "min-width")) {
            style->width = css_length(value, style->width);
            style->has_width = style->width > 0;
        } else if (ci_equal(property, "height") || ci_equal(property, "min-height")) {
            style->height = css_length_base(value, style->height,g_css_view_height);
            style->has_height = style->height > 0;
        }
        p = semi < end ? semi + 1 : end;
    }
}

static void store_css_rule(const char* begin, const char* end,
                           const struct BrowserStyle* style) {
    char selector[80];
    trim_copy(selector, sizeof(selector), begin, end);
    if (!selector[0] || selector[0] == '@' || selector[0] == '/') return;
    if (g_css_count >= BROWSER_CSS_COUNT) return;
    int score=css_specificity(selector);usize at=g_css_count;
    while(at&&g_css[at-1].specificity>score){g_css[at]=g_css[at-1];at--;}
    str_copy(g_css[at].selector, selector,sizeof(g_css[at].selector));
    g_css[at].style = *style;g_css[at].specificity=score;
    g_css[at].scope=g_style_scope;
    g_css[at].source=g_style_source;
    g_css_count++;
}

static void parse_css_rules(const char* begin, const char* end) {
    const char* p = begin;
    while (p && p < end) {
        const char* brace = p;
        const char* end_brace;
        const char* selector_begin;
        struct BrowserStyle parsed;
        while (p < end && html_space(*p)) p++;
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            const char* comment_end = ci_find(p + 2, "*/");
            p = comment_end && comment_end < end ? comment_end + 2 : end;
            continue;
        }
        while (brace < end && *brace != '{') brace++;
        if (brace >= end) break;
        end_brace = brace + 1;
        int nesting=1;char quote=0;
        for(;end_brace<end;end_brace++) {
            char c=*end_brace;
            if(quote){if(c=='\\'&&end_brace+1<end)end_brace++;else if(c==quote)quote=0;continue;}
            if(c=='\''||c=='"'){quote=c;continue;}
            if(c=='{')nesting++;if(c=='}'&&!--nesting)break;
        }
        if (end_brace >= end) break;
        if(ci_starts(p,"@keyframes"))css_parse_keyframe(p,brace,end_brace);
        /* Unsupported conditional blocks are skipped as a whole. */
        if(*p=='@'){p=end_brace+1;continue;}
        style_default(&parsed);
        style_declarations(&parsed, brace + 1, end_brace);
        selector_begin = p;
        while (selector_begin < brace) {
            const char* comma = selector_begin;
            while (comma < brace && *comma != ',') comma++;
            store_css_rule(selector_begin, comma, &parsed);
            selector_begin = comma < brace ? comma + 1 : brace;
        }
        p = end_brace + 1;
    }
}

static void parse_css(void) {
    const char* p = g_page;
    g_css_count = 0U;g_css_variable_count=0;
    while ((p = ci_find(p, "<style")) != 0) {
        const char* open_end = p;
        const char* close;
        while (*open_end && *open_end != '>') open_end++;
        if (!*open_end) break;
        close = ci_find(open_end + 1, "</style>");
        if (!close) break;
        parse_css_rules(open_end + 1, close);
        p = close + 8;
    }
}

static int attr_value(const char* tag, const char* wanted, char* out, usize cap) {
    const char* p = tag;
    usize wanted_len = str_len(wanted);
    out[0] = 0;
    while (*p) {
        usize i = 0;
        while (html_space(*p)) p++;
        if (!*p || *p == '/') break;
        while (i < wanted_len && p[i] && ci_char(p[i], wanted[i])) i++;
        if (i == wanted_len && (html_space(p[i]) || p[i] == '=')) {
            p += i;
            while (html_space(*p)) p++;
            if (*p != '=') return 0;
            p++;
            while (html_space(*p)) p++;
            if (*p == '\'' || *p == '"') {
                char quote = *p++;
                usize n = 0;
                while (*p && *p != quote && n + 1U < cap) out[n++] = *p++;
                out[n] = 0;
                return 1;
            }
            {
                usize n = 0;
                while (*p && !html_space(*p) && *p != '>' && n + 1U < cap) {
                    out[n++] = *p++;
                }
                out[n] = 0;
                return 1;
            }
        }
        while (*p && !html_space(*p) && *p != '>') p++;
    }
    return 0;
}

static void tag_name(const char* tag, char* out, usize cap, int* closing) {
    const char* p = tag;
    usize n = 0;
    *closing = 0;
    while (html_space(*p)) p++;
    if (*p == '/') {
        *closing = 1;
        p++;
    }
    while (html_space(*p)) p++;
    while (*p && ((p[0] >= 'a' && p[0] <= 'z') ||
                  (p[0] >= 'A' && p[0] <= 'Z')) && n + 1U < cap) {
        out[n++] = lower_char(*p++);
    }
    out[n] = 0;
}

static void apply_inline_style(struct BrowserStyle* style, const char* tag, const char* end) {
    const char* p = tag;
    while (p < end) {
        if (p + 6 < end && ci_char(p[0], 's') && ci_char(p[1], 't') &&
            ci_char(p[2], 'y') && ci_char(p[3], 'l') && ci_char(p[4], 'e') &&
            p[5] == '=') {
            char quote = p[6];
            const char* begin = p + 7;
            const char* value_end = begin;
            if (quote == '\'' || quote == '"') {
                begin++;
                value_end = begin;
                while (value_end < end && *value_end != quote) value_end++;
            } else {
                begin = p + 6;
                while (begin < end && *begin != '=') begin++;
                if (begin < end) begin++;
                value_end = begin;
                while (value_end < end && !html_space(*value_end)) value_end++;
            }
            style_declarations(style, begin, value_end);
            return;
        }
        p++;
    }
}

static void tag_style(const char* tag, const char* end, struct BrowserStyle* out) {
    char name[24];
    char class_name[32];
    char id_name[32];
    usize n;
    int closing;
    style_default(out);
    tag_name(tag, name, sizeof(name), &closing);
    (void)closing;
    if (ci_equal(name, "a")) out->foreground = 60;
    if (ci_equal(name, "h1") || ci_equal(name, "h2") || ci_equal(name, "h3")) {
        out->foreground = 151;
    }
    if (ci_equal(name, "input") || ci_equal(name, "button")) {
        out->foreground = 0;
        out->background = 244;
    }
    for (n = 0; n < g_css_count; n++) {
        int match = ci_equal(g_css[n].selector, name);
        if (!match && g_css[n].selector[0] == '.') {
            class_name[0] = 0;
            if (attr_value(tag, "class", class_name, sizeof(class_name))) {
                match = ci_equal(g_css[n].selector + 1, class_name);
            }
        }
        if (!match && g_css[n].selector[0] == '#') {
            id_name[0] = 0;
            if (attr_value(tag, "id", id_name, sizeof(id_name))) {
                match = ci_equal(g_css[n].selector + 1, id_name);
            }
        }
        if (match) {
            if (g_css[n].style.has_foreground) {
                out->foreground = g_css[n].style.foreground;
            }
            if (g_css[n].style.has_background) {
                out->background = g_css[n].style.background;
            }
            if (g_css[n].style.has_align) {
                out->align = g_css[n].style.align;
            }
            if (g_css[n].style.has_hidden) {
                out->hidden = g_css[n].style.hidden;
            }
        }
    }
    apply_inline_style(out, tag, end);
}

static void clear_images(const struct KernelApi* api) {
    usize i;
    int had_sound=0;
    for (i = 0U; i < g_image_count; i++) {
        if(g_images[i].audio || g_images[i].video_has_audio) had_sound=1;
        if (g_images[i].video_decoder && g_images[i].audio &&
            g_images[i].audio_codec == 2 && g_aac_decoder_destroy) {
            g_aac_decoder_destroy(g_images[i].video_decoder);
            g_images[i].video_decoder = 0;
        } else if (g_images[i].video_decoder && g_images[i].audio &&
                   g_mp3_decoder_destroy) {
            g_mp3_decoder_destroy(g_images[i].video_decoder);
            g_images[i].video_decoder = 0;
        } else if (g_images[i].video_decoder && g_h264_decoder_destroy) {
            g_h264_decoder_destroy(g_images[i].video_decoder);
            g_images[i].video_decoder = 0;
        }
        if (g_images[i].audio_decoder && g_aac_decoder_destroy) {
            g_aac_decoder_destroy(g_images[i].audio_decoder);
            g_images[i].audio_decoder = 0;
        }
        if(g_images[i].media_cache) {
            media_cache_destroy(g_images[i].media_cache);
            g_images[i].media_cache=0;
        }
        if (g_images[i].video_data && api && api->mem_free) {
            api->mem_free(g_images[i].video_data);
            g_images[i].video_data = 0;
            g_images[i].video_size = 0U;
            g_images[i].video_capacity = 0U;
        }
        if (g_images[i].animated) {
            browser_animation_destroy(api, &g_images[i].animation);
        } else {
            browser_bitmap_destroy(api, &g_images[i].bitmap);
        }
    }
    if(had_sound && api && api->audio_stop) api->audio_stop();
    g_image_count = 0U;
}

static void reset_page_layout(void) {
    usize i;
    browser_paint_invalidate(1);
    browser_css_reset_layout();
    if(g_ui_ww)css_view_width=css_containing_w=gui_max_int(1,*g_ui_ww-29);
    g_page_background = 231;
    g_line_count = 1;
    g_layout_indent_px = 0;
    g_lines[0].length = 0;
    g_lines[0].align = 0;
    g_lines[0].indent_px = 0;
    g_lines[0].content_width = 0;
    g_lines[0].font_scale = 1;
    for (i = 1; i < BROWSER_LINE_COUNT; i++) {
        g_lines[i].length = 0;
        g_lines[i].align = 0;
        g_lines[i].indent_px = 0;
        g_lines[i].content_width = 0;
        g_lines[i].font_scale = 1;
    }
    g_link_count = 0;
    g_field_count = 0;
    g_option_count = 0U;
    g_open_select = -1;
    g_image_count = 0U;
    g_form_count = 0;
    g_active_form = -1;
    g_active_link = -1;
    g_active_field = -1;
    g_scroll = 0;
    g_stylesheet_fetch_count = 0U;
    g_iframe_count = 0U;
    g_iframe_depth = 0;
    g_media_idle_frames = 0U;
}

static struct BrowserLine* current_line(void) {
    return &g_lines[g_line_count - 1U];
}

static void new_line(void) {
    int rows=g_line_count&&g_lines[g_line_count-1].length?g_lines[g_line_count-1].font_scale:1;
    if(rows<1)rows=1;
    while (rows-- > 0 && g_line_count < BROWSER_LINE_COUNT) {
        g_lines[g_line_count].length = 0;
        g_lines[g_line_count].align = 0;
        g_lines[g_line_count].indent_px = g_layout_indent_px;
        g_lines[g_line_count].content_width = css_content_width;
        g_lines[g_line_count].font_scale=1;
        g_line_count++;
    }
}

static void add_vertical_space(int pixels) {
    int rows = (pixels + 4) / 9;
    while (rows-- > 0 && g_line_count < BROWSER_LINE_COUNT) new_line();
}

static u32 browser_line_codepoint(const struct BrowserLine* line, usize col) {
    return (u8)line->text[col] == 127 ? line->codepoints[col] : (u8)line->text[col];
}

static void put_char(u32 c, const struct BrowserStyle* style) {
    if (sdos_font_ignorable(c)) return;
    if (!sdos_unicode_scalar(c) || !c) c = 0xFFFD;
    struct BrowserLine* line = current_line();
    usize indent_columns = g_layout_indent_px > 0 ?
                           (usize)(g_layout_indent_px / 8) : 0U;
    usize line_limit = g_layout_columns > indent_columns ?
                       g_layout_columns - indent_columns : 1U;
    if(style->font_scale>1)line_limit/=(usize)style->font_scale;
    if (line_limit >= BROWSER_LINE_CHARS) line_limit = BROWSER_LINE_CHARS - 1U;
    if (line_limit < 1U) line_limit = 1U;
    if (line->length >= line_limit) {
        new_line();
        line = current_line();
    }
    if (line->length == 0U) line->align = style->align;
    line->foreground[line->length] = style->foreground;
    line->background[line->length] = style->background;
    line->bold[line->length] = (u8)(style->bold != 0);
    line->underline[line->length] = (u8)(style->underline != 0);
    line->transparent[line->length] = (u8)(style->painted != 0);
    line->content_width=css_content_width;
    if(style->font_scale>line->font_scale)line->font_scale=style->font_scale;
    line->codepoints[line->length] = c;
    line->text[line->length++] = c < 127 ? (char)c : 127;
    line->text[line->length] = 0;
}

static void put_text(const char* text, const struct BrowserStyle* style) {
    if (!text) return;
    const char* end = text + str_len(text);
    while (text < end) {
        u32 cp = decode_utf8(&text, end);
        if (cp == '\n') new_line();
        else put_char(cp, style);
    }
}

static usize positive_number(const char* text, usize fallback) {
    usize value = 0U;
    int found = 0;
    while (text && *text >= '0' && *text <= '9') {
        value = value * 10U + (usize)(*text++ - '0');
        found = 1;
        if (value > 1000U) return 1000U;
    }
    return found ? value : fallback;
}

static void absolute_url_from(const char* base, const char* raw,
                              char* out, usize cap) {
    const char* scheme;
    const char* host;
    const char* origin_end;
    const char* path_end;
    const char* last_slash;
    usize origin_len;
    usize i;
    out[0] = 0;
    if (!raw || !raw[0]) {
        str_copy(out, base, cap);
        return;
    }
    if (ci_starts(raw, "http://") || ci_starts(raw, "https://") ||
        ci_starts(raw, "file://")) {
        str_copy(out, raw, cap);
        return;
    }
    if (ci_starts(base, "file://")) {
        const char* base_end = base;
        const char* file_slash = base + 7;
        while (*base_end && *base_end != '?' && *base_end != '#') base_end++;
        if (raw[0] == '/') {
            str_copy(out, "file://", cap);
            str_append(out, cap, raw);
            return;
        }
        last_slash = file_slash;
        for (i = 7U; base + i < base_end; i++) {
            if (base[i] == '/') last_slash = base + i + 1U;
        }
        for (i = 0U; base + i < last_slash && i + 1U < cap; i++) {
            out[i] = base[i];
        }
        out[i] = 0;
        str_append(out, cap, raw);
        return;
    }
    scheme = ci_find(base, "://");
    host = scheme ? scheme + 3 : base;
    origin_end = host;
    while (*origin_end && *origin_end != '/' && *origin_end != '?' &&
           *origin_end != '#') origin_end++;
    origin_len = (usize)(origin_end - base);
    if (raw[0] == '/' && raw[1] == '/') {
        usize scheme_len = scheme ? (usize)(scheme - base) : 4U;
        for (i = 0U; i < scheme_len && i + 1U < cap; i++) out[i] = base[i];
        out[i] = 0;
        str_append(out, cap, ":");
        str_append(out, cap, raw);
        return;
    }
    if (raw[0] == '/') {
        for (i = 0U; i < origin_len && i + 1U < cap; i++) out[i] = base[i];
        out[i] = 0;
        str_append(out, cap, raw);
        return;
    }
    path_end = base;
    while (*path_end && *path_end != '?' && *path_end != '#') path_end++;
    last_slash = origin_end;
    for (i = (usize)(origin_end - base); base + i < path_end; i++) {
        if (base[i] == '/') last_slash = base + i + 1U;
    }
    if (last_slash == origin_end) {
        last_slash = origin_end;
    }
    for (i = 0U; base + i < last_slash && i + 1U < cap; i++) out[i] = base[i];
    if (last_slash == origin_end && i + 1U < cap) out[i++] = '/';
    out[i] = 0;
    str_append(out, cap, raw);
}

static void absolute_url(const char* raw, char* out, usize cap) {
    absolute_url_from(g_url, raw, out, cap);
}

static void add_link(const char* url) {
    if (g_link_count >= BROWSER_LINK_COUNT) return;
    g_links[g_link_count].start_line = (int)(g_line_count - 1U);
    g_links[g_link_count].end_line = (int)(g_line_count - 1U);
    g_links[g_link_count].start = current_line()->length;
    g_links[g_link_count].end = current_line()->length;
    str_copy(g_links[g_link_count].url, url, sizeof(g_links[g_link_count].url));
    g_active_link = (int)g_link_count++;
}

static void close_link(void) {
    if (g_active_link >= 0 && (usize)g_active_link < g_link_count) {
        g_links[g_active_link].end_line = (int)(g_line_count - 1U);
        g_links[g_active_link].end = current_line()->length;
        g_active_link = -1;
    }
}

static void render_field(int form, int submit, int hidden, int password,
                         int multiline, const char* name, const char* value,
                         const char* placeholder, usize width, usize height) {
    struct BrowserStyle style;
    char text[80];
    struct BrowserField* field;
    usize i;
    usize row;
    usize field_start;
    int field_align = current_line()->align;
    if (g_field_count >= BROWSER_FIELD_COUNT) return;
    if (hidden) {
        width = 0U;
        height = 0U;
    } else {
        if (submit) width = str_len(value) + 2U;
        if (width < 5U) width = 5U;
        if (width + 1U > g_layout_columns) {
            width = g_layout_columns > 1U ? g_layout_columns - 1U : 1U;
        }
        if (height < 1U) height = 1U;
        if (height > 5U) height = 5U;
        if (multiline && current_line()->length > 0U) new_line();
        if (current_line()->length + width >= g_layout_columns) new_line();
    }

    field = &g_fields[g_field_count++];
    field->js_id = 0;
    field->form = form;
    field->line = hidden ? -1 : (int)(g_line_count - 1U);
    field->start = hidden ? 0U : current_line()->length;
    field->width = width;
    field->height = height;
    field->submit = submit;
    field->hidden = hidden;
    field->password = password;
    field->multiline = multiline;
    field->select = 0;
    field->option_start = 0U;
    field->option_count = 0U;
    field->selected_option = 0U;
    str_copy(field->name, name ? name : "", sizeof(field->name));
    str_copy(field->value, value ? value : "", sizeof(field->value));
    str_copy(field->placeholder, placeholder ? placeholder : "",
             sizeof(field->placeholder));
    field->cursor = str_len(field->value);
    if (hidden) return;

    style_default(&style);
    style.foreground = 0;
    style.background = submit ? 244 : 231;
    style.align = field_align;
    style.has_foreground = 1;
    style.has_background = 1;
    style.has_align = 0;
    field_start = field->start;
    for (row = 0U; row < height; row++) {
        if (row > 0U) {
            new_line();
            for (i = 0U; i < field_start; i++) put_char(' ', &style);
        }
        text[0] = '[';
        for (i = 0; i < width - 2U; i++) text[i + 1U] = submit ? ' ' : '_';
        text[width - 1U] = ']';
        text[width] = 0;
        put_text(text, &style);
    }
}

static void parse_page_legacy(void) {
    usize i = 0;
    int in_script = 0;
    int in_style = 0;
    int in_head = 0;
    struct BrowserStyle style;
    char tag[256];
    char name[24];
    char href[BROWSER_URL_MAX];
    char action[BROWSER_URL_MAX];
    char input_type[24];
    char input_name[32];
    char input_value[BROWSER_FIELD_VALUE_MAX];
    char input_raw[BROWSER_FIELD_VALUE_MAX];
    char input_placeholder[64];
    char input_size[16];
    char input_rows[16];
    style_default(&style);
    reset_page_layout();
    parse_css();

    while (i < g_page_length && g_line_count < BROWSER_LINE_COUNT) {
        if (g_page[i] == '<') {
            usize start = i + 1U;
            usize end = start;
            usize length;
            int closing;
            while (end < g_page_length && g_page[end] != '>') end++;
            if (end >= g_page_length) break;
            length = end - start;
            if (length >= sizeof(tag)) length = sizeof(tag) - 1U;
            for (i = 0; i < length; i++) tag[i] = g_page[start + i];
            tag[length] = 0;
            tag_name(tag, name, sizeof(name), &closing);
            if (ci_equal(name, "script")) {
                in_script = closing ? 0 : 1;
            } else if (ci_equal(name, "style")) {
                in_style = closing ? 0 : 1;
            } else if (ci_equal(name, "head")) {
                in_head = closing ? 0 : 1;
            } else if (!in_script && !in_style && !in_head) {
                if (closing) {
                    if (ci_equal(name, "a")) close_link();
                    if (ci_equal(name, "form")) g_active_form = -1;
                    if (ci_equal(name, "p") || ci_equal(name, "div") ||
                        ci_equal(name, "li") || ci_equal(name, "h1") ||
                        ci_equal(name, "h2") || ci_equal(name, "h3")) new_line();
                    style_default(&style);
                } else {
                    style_default(&style);
                    tag_style(tag, tag + length, &style);
                    if (ci_equal(name, "br")) {
                        new_line();
                    } else if (ci_equal(name, "hr")) {
                        put_text("--------------------------------", &style);
                        new_line();
                    } else if (ci_equal(name, "form")) {
                        action[0] = 0;
                        if (!attr_value(tag, "action", action, sizeof(action))) {
                            str_copy(action, g_url, sizeof(action));
                        }
                        if (g_form_count < BROWSER_FORM_COUNT) {
                            str_copy(g_forms[g_form_count].action, action,
                                     sizeof(g_forms[g_form_count].action));
                            g_active_form = g_form_count++;
                        }
                        new_line();
                    } else if (ci_equal(name, "a")) {
                        href[0] = 0;
                        if (attr_value(tag, "href", href, sizeof(href))) {
                            char absolute[BROWSER_URL_MAX];
                            absolute_url(href, absolute, sizeof(absolute));
                            add_link(absolute);
                        }
                    } else if (ci_equal(name, "input") || ci_equal(name, "button")) {
                        input_type[0] = 0;
                        input_name[0] = 0;
                        input_value[0] = 0;
                        input_raw[0] = 0;
                        input_placeholder[0] = 0;
                        input_size[0] = 0;
                        attr_value(tag, "type", input_type, sizeof(input_type));
                        attr_value(tag, "name", input_name, sizeof(input_name));
                        if (attr_value(tag, "value", input_raw, sizeof(input_raw))) {
                            decode_entities(input_value, sizeof(input_value), input_raw,
                                            str_len(input_raw));
                        }
                        if (attr_value(tag, "placeholder", input_raw, sizeof(input_raw))) {
                            decode_entities(input_placeholder, sizeof(input_placeholder),
                                            input_raw, str_len(input_raw));
                        }
                        attr_value(tag, "size", input_size, sizeof(input_size));
                        if (ci_equal(name, "button") || ci_equal(input_type, "submit") ||
                            ci_equal(input_type, "button") || ci_equal(input_type, "reset") ||
                            ci_equal(input_type, "image")) {
                            if (!input_value[0]) str_copy(input_value, "Submit", sizeof(input_value));
                            render_field(g_active_form, 1, 0, 0, 0, input_name,
                                         input_value, "", 0U, 1U);
                        } else if (ci_equal(input_type, "hidden")) {
                            render_field(g_active_form, 0, 1, 0, 0, input_name,
                                         input_value, "", 0U, 0U);
                        } else if (!input_type[0] || ci_equal(input_type, "text") ||
                                   ci_equal(input_type, "search") ||
                                   ci_equal(input_type, "password") ||
                                   ci_equal(input_type, "email") ||
                                   ci_equal(input_type, "url") ||
                                   ci_equal(input_type, "tel") ||
                                   ci_equal(input_type, "number")) {
                            usize columns = positive_number(input_size, 18U);
                            render_field(g_active_form, 0, 0,
                                         ci_equal(input_type, "password"), 0,
                                         input_name, input_value, input_placeholder,
                                         columns + 2U, 1U);
                        }
                    } else if (ci_equal(name, "textarea")) {
                        const char* body = &g_page[end + 1U];
                        const char* close = ci_find(body, "</textarea");
                        const char* close_end;
                        usize columns;
                        usize rows;
                        input_name[0] = 0;
                        input_value[0] = 0;
                        input_placeholder[0] = 0;
                        input_size[0] = 0;
                        input_rows[0] = 0;
                        attr_value(tag, "name", input_name, sizeof(input_name));
                        attr_value(tag, "cols", input_size, sizeof(input_size));
                        attr_value(tag, "rows", input_rows, sizeof(input_rows));
                        if (attr_value(tag, "placeholder", input_raw, sizeof(input_raw))) {
                            decode_entities(input_placeholder, sizeof(input_placeholder),
                                            input_raw, str_len(input_raw));
                        }
                        if (close) {
                            decode_entities(input_value, sizeof(input_value), body,
                                            (usize)(close - body));
                        }
                        columns = positive_number(input_size, 30U);
                        rows = positive_number(input_rows, 3U);
                        render_field(g_active_form, 0, 0, 0, 1, input_name,
                                     input_value, input_placeholder, columns + 2U, rows);
                        if (close) {
                            close_end = close;
                            while (*close_end && *close_end != '>') close_end++;
                            i = *close_end ? (usize)(close_end - g_page) + 1U : g_page_length;
                            continue;
                        }
                    } else if (ci_equal(name, "img")) {
                        put_text("[image]", &style);
                    } else if (ci_equal(name, "p") || ci_equal(name, "div") ||
                               ci_equal(name, "li") || ci_equal(name, "h1") ||
                               ci_equal(name, "h2") || ci_equal(name, "h3")) {
                        if (current_line()->length > 0U) new_line();
                    }
                }
            }
            i = end + 1U;
            continue;
        }
        if (in_script || in_style || in_head) {
            i++;
            continue;
        }
        if (g_page[i] == '&') {
            const char* next = &g_page[i];
            u32 decoded = decode_entity(&next, g_page + g_page_length);
            if (decoded != ' ' || current_line()->length > 0U) put_char(decoded, &style);
            i = (usize)(next - g_page);
        } else {
            if (html_space(g_page[i])) {
                if (current_line()->length > 0U) put_char(' ', &style);
                while (i < g_page_length && html_space(g_page[i])) i++;
            } else {
                const char* next = &g_page[i];
                put_char(decode_utf8(&next, g_page + g_page_length), &style);
                i = (usize)(next - g_page);
            }
        }
    }
    while (g_line_count > 1U && g_lines[g_line_count - 1U].length == 0U) g_line_count--;
}

static int class_has(const char* classes, const char* wanted) {
    const char* p = classes;
    usize wanted_len = str_len(wanted);
    while (p && *p) {
        usize length;
        while (html_space(*p)) p++;
        length = 0U;
        while (p[length] && !html_space(p[length])) length++;
        if (length == wanted_len) {
            usize i = 0U;
            while (i < length && ci_char(p[i], wanted[i])) i++;
            if (i == length) return 1;
        }
        p += length;
    }
    return 0;
}

static int selector_span_equal(const char* begin, const char* end,
                               const char* value) {
    usize i = 0U;
    usize length = (usize)(end - begin);
    if (!value || str_len(value) != length) return 0;
    while (i < length && ci_char(begin[i], value[i])) i++;
    return i == length;
}

#include "browser_selectors.h"

static void merge_style(struct BrowserStyle* target, const struct BrowserStyle* source) {
    css_merge_box(target,source);
    if(source->has_font_scale){target->font_scale=source->font_scale;target->has_font_scale=1;}
    if (source->has_foreground) { target->foreground = source->foreground; target->has_foreground = 1; }
    if (source->has_background) { target->background = source->background; target->has_background = 1; }
    if (source->has_align) { target->align = source->align; target->has_align = 1; }
    if (source->has_bold) { target->bold = source->bold; target->has_bold = 1; }
    if (source->has_underline) { target->underline = source->underline; target->has_underline = 1; }
    if (source->has_block) { target->block = source->block; target->has_block = 1; }
    if (source->has_margin_top) { target->margin_top = source->margin_top; target->has_margin_top = 1; }
    if (source->has_margin_right) { target->margin_right = source->margin_right; target->has_margin_right = 1; }
    if (source->has_margin_bottom) { target->margin_bottom = source->margin_bottom; target->has_margin_bottom = 1; }
    if (source->has_margin_left) { target->margin_left = source->margin_left; target->has_margin_left = 1; }
    if (source->has_padding_top) { target->padding_top = source->padding_top; target->has_padding_top = 1; }
    if (source->has_padding_right) { target->padding_right = source->padding_right; target->has_padding_right = 1; }
    if (source->has_padding_bottom) { target->padding_bottom = source->padding_bottom; target->has_padding_bottom = 1; }
    if (source->has_padding_left) { target->padding_left = source->padding_left; target->has_padding_left = 1; }
    if (source->has_width) { target->width = source->width; target->has_width = 1; }
    if (source->has_height) { target->height = source->height; target->has_height = 1; }
    if (source->has_hidden) { target->hidden = source->hidden; target->has_hidden = 1; }
    if(source->has_invisible){target->invisible=source->invisible;target->has_invisible=1;}
    if(source->has_pointer_events){target->pointer_none=source->pointer_none;target->has_pointer_events=1;}
    if(source->has_object_fit){target->object_fit=source->object_fit;target->has_object_fit=1;}
    if(source->has_position){target->position=source->position;target->has_position=1;}
    if(source->has_z){target->z=source->z;target->has_z=1;}
    if(source->has_center){target->center=source->center;target->has_center=1;}
    if(source->edges&1)target->left=source->left;
    if(source->edges&2)target->top=source->top;
    if(source->edges&4)target->right=source->right;
    if(source->edges&8)target->bottom=source->bottom;
    target->edges|=source->edges;
}

static void dom_style(const struct BrowserDomNode* node,
                      const struct BrowserStyle* inherited,
                      struct BrowserStyle* out) {
    const char* inline_style;
    const char* align;
    usize i;
    const struct BrowserDomNode* previous_scope=g_style_scope;g_style_scope=browser_dom_scope(node);
    style_default(out);
    out->foreground = inherited->foreground;
    out->background = inherited->background;
    out->align = inherited->align;
    out->bold = inherited->bold;
    out->underline = inherited->underline;
    out->hidden = inherited->hidden;
    out->invisible = inherited->invisible;
    out->pointer_none = inherited->pointer_none;
    out->painted = inherited->painted;
    out->font_scale = inherited->font_scale;
    if (browser_dom_is(node, "iframe")) {
        out->border_width = 2;
        out->border_color = 0xff808080U;
        out->box_flags |= CSS_BORDER;
    }
    if (browser_dom_is(node, "a")) {
        out->foreground = 27;
        out->underline = 1;
    }
    if (browser_dom_is(node, "h1") || browser_dom_is(node, "h2") ||
        browser_dom_is(node, "h3")) {
        out->bold = 1;
    }
    if (browser_dom_is(node, "b") || browser_dom_is(node, "strong") ||
        browser_dom_is(node, "em")) out->bold = 1;
    for (i = 0U; i < g_css_count; i++) {
        if ((!g_css[i].scope||g_css[i].scope==browser_dom_scope(node))&&selector_matches(node, g_css[i].selector)) {
            merge_style(out, &g_css[i].style);
        }
    }
    inline_style = browser_dom_attr(node, "style");
    if (inline_style) {
        style_declarations(out, inline_style, inline_style + str_len(inline_style));
    }
    align = browser_dom_attr(node, "align");
    if (align) {
        if (ci_equal(align, "center")) out->align = 1;
        else if (ci_equal(align, "right")) out->align = 2;
        else out->align = 0;
    }
    if (browser_dom_is(node, "center")) out->align = 1;
    if (browser_dom_attr(node, "hidden")) out->hidden = 1;
    {
        const char* bgcolor = browser_dom_attr(node, "bgcolor");
        const char* color = browser_dom_attr(node, "color");
        if (bgcolor) out->background = css_color(bgcolor, out->background);
        if (color) out->foreground = css_color(color, out->foreground);
    }
    css_resolve_box(out,inherited);
    g_style_scope=previous_scope;
}

static void put_dom_text(const char* text, const struct BrowserStyle* style) {
    const char* p = text;
    const char* end = text + str_len(text);
    while (p < end) {
        u32 codepoint;
        if (*p == '&') {
            codepoint = decode_entity(&p, end);
        } else {
            codepoint = decode_utf8(&p, end);
        }
        if (codepoint == 9U || codepoint == 10U || codepoint == 13U ||
            codepoint == 32U || codepoint == 160U) {
            struct BrowserLine* line = current_line();
            if (line->length > 0U && line->text[line->length - 1U] != ' ') {
                put_char(' ', style);
            }
        } else {
            struct BrowserLine* line=current_line();
            if(style->font_scale>1&&line->length&&line->text[line->length-1]==' '){
                const char* next=p;usize word=1;
                while(next<end&&!html_space(*next)){(void)decode_utf8(&next,end);word++;}
                usize columns=g_layout_columns>(usize)(g_layout_indent_px/8)?g_layout_columns-(usize)(g_layout_indent_px/8):1;
                columns/=(usize)style->font_scale;
                if(word<=columns&&line->length+word>columns){line->text[--line->length]=0;new_line();}
            }
            put_char(codepoint, style);
        }
    }
}

static int dom_block(const struct BrowserDomNode* node) {
    return browser_dom_is(node, "address") || browser_dom_is(node, "article") ||
           browser_dom_is(node, "aside") || browser_dom_is(node, "blockquote") ||
           browser_dom_is(node, "body") || browser_dom_is(node, "center") ||
           browser_dom_is(node, "details") || browser_dom_is(node, "div") ||
           browser_dom_is(node, "dl") || browser_dom_is(node, "figure") ||
           browser_dom_is(node, "figcaption") || browser_dom_is(node, "pre") ||
           browser_dom_is(node, "fieldset") || browser_dom_is(node, "footer") ||
           browser_dom_is(node, "form") || browser_dom_is(node, "h1") ||
           browser_dom_is(node, "h2") || browser_dom_is(node, "h3") ||
           browser_dom_is(node, "h4") || browser_dom_is(node, "header") ||
           browser_dom_is(node, "li") || browser_dom_is(node, "main") ||
           browser_dom_is(node, "nav") || browser_dom_is(node, "ol") ||
           browser_dom_is(node, "p") || browser_dom_is(node, "section") ||
           browser_dom_is(node, "summary") ||
           browser_dom_is(node, "table") || browser_dom_is(node, "tr") ||
           browser_dom_is(node, "ul");
}

static void finish_dom_box(const struct BrowserStyle* style, int is_block,
                           usize first_line) {
    if (is_block && current_line()->length > 0U) new_line();
    if (is_block && style->has_height) {
        usize wanted_rows = (usize)((style->height + 8) / 9);
        usize used_rows = g_line_count > first_line ? g_line_count - first_line : 1U;
        while (used_rows < wanted_rows && g_line_count < BROWSER_LINE_COUNT) {
            new_line();
            used_rows++;
        }
    }
    add_vertical_space(style->margin_bottom + style->padding_bottom);
}

static void dom_attr_text(const struct BrowserDomNode* node, const char* name,
                          char* out, usize cap) {
    const char* raw = browser_dom_attr(node, name);
    if (!raw) {
        if (cap > 0U) out[0] = 0;
        return;
    }
    decode_entities(out, cap, raw, str_len(raw));
}

static void render_dom_input(const struct BrowserDomNode* node, int form,
                             const struct BrowserStyle* style) {
    char type[24];
    char name[32];
    char value[BROWSER_FIELD_VALUE_MAX];
    char placeholder[64];
    char size[16];
    dom_attr_text(node, "type", type, sizeof(type));
    dom_attr_text(node, "name", name, sizeof(name));
    dom_attr_text(node, "value", value, sizeof(value));
    dom_attr_text(node, "placeholder", placeholder, sizeof(placeholder));
    dom_attr_text(node, "size", size, sizeof(size));
    current_line()->align = style->align;
    if (ci_equal(type, "submit") || ci_equal(type, "button") ||
        ci_equal(type, "reset") || ci_equal(type, "image")) {
        if (!value[0]) str_copy(value, ci_equal(type, "image") ? "Go" : "Submit",
                                sizeof(value));
        render_field(form, 1, 0, 0, 0, name, value, "", 0U, 1U);
    } else if (ci_equal(type, "hidden")) {
        render_field(form, 0, 1, 0, 0, name, value, "", 0U, 0U);
    } else if (!type[0] || ci_equal(type, "text") || ci_equal(type, "search") ||
               ci_equal(type, "password") || ci_equal(type, "email") ||
               ci_equal(type, "url") || ci_equal(type, "tel") ||
               ci_equal(type, "number")) {
        usize columns = style->has_width ? (usize)((style->width + 7) / 8) :
                                          positive_number(size, 18U);
        render_field(form, 0, 0, ci_equal(type, "password"), 0, name, value,
                     placeholder, columns + 2U, 1U);
    }
}

static void collect_select_options(const struct BrowserDomNode* node,
                                   int field_index, usize* selected,
                                   int* have_selected, usize* longest) {
    const struct BrowserDomNode* child = node ? node->first_child : 0;
    while (child && g_option_count < BROWSER_OPTION_COUNT) {
        if (browser_dom_is(child, "option")) {
            struct BrowserOption* option = &g_options[g_option_count];
            char raw[BROWSER_OPTION_TEXT_MAX];
            option->field = field_index;
            dom_attr_text(child, "value", option->value, sizeof(option->value));
            browser_dom_text(child, raw, sizeof(raw));
            decode_entities(option->label, sizeof(option->label), raw, str_len(raw));
            if (!option->value[0]) {
                str_copy(option->value, option->label, sizeof(option->value));
            }
            if (str_len(option->label) > *longest) *longest = str_len(option->label);
            if (browser_dom_attr(child, "selected") || !*have_selected) {
                *selected = g_option_count;
                *have_selected = 1;
            }
            g_option_count++;
        } else if (browser_dom_is(child, "optgroup")) {
            collect_select_options(child, field_index, selected,
                                   have_selected, longest);
        }
        child = child->next_sibling;
    }
}

static void render_dom_select(const struct BrowserDomNode* node, int form,
                              const struct BrowserStyle* style) {
    char name[32];
    char size_text[16];
    usize option_start = g_option_count;
    usize selected = option_start;
    usize longest = 8U;
    usize width;
    int have_selected = 0;
    int field_index = (int)g_field_count;
    dom_attr_text(node, "name", name, sizeof(name));
    dom_attr_text(node, "size", size_text, sizeof(size_text));
    collect_select_options(node, field_index, &selected, &have_selected, &longest);
    width = style->has_width ? (usize)((style->width + 7) / 8) : longest + 4U;
    if (positive_number(size_text, 1U) > 1U) width = longest + 4U;
    render_field(form, 0, 0, 0, 0, name,
                 have_selected ? g_options[selected].value : "", "", width, 1U);
    if ((usize)field_index < g_field_count) {
        struct BrowserField* field = &g_fields[field_index];
        field->select = 1;
        field->option_start = option_start;
        field->option_count = g_option_count - option_start;
        field->selected_option = selected;
    }
}

static int base64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int decode_data_image(const struct KernelApi* api, const char* uri,
                             u8** out_data, usize* out_size) {
    const char* comma;
    const char* p;
    usize encoded;
    usize capacity;
    usize used = 0U;
    u32 accumulator = 0U;
    int bits = 0;
    u8* data;
    if (!api || !api->mem_alloc || !uri || !out_data || !out_size ||
        !ci_starts(uri, "data:image/")) return 0;
    comma = ci_find(uri, ",");
    if (!comma || !ci_find(uri, ";base64")) return 0;
    encoded = str_len(comma + 1);
    capacity = (encoded / 4U) * 3U + 3U;
    data = (u8*)api->mem_alloc(capacity ? capacity : 1U);
    if (!data) return 0;
    for (p = comma + 1; *p && *p != '#'; p++) {
        int value;
        if (*p == '=') break;
        if (html_space(*p)) continue;
        value = base64_value(*p);
        if (value < 0) {
            api->mem_free(data);
            return 0;
        }
        accumulator = (accumulator << 6) | (u32)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            data[used++] = (u8)(accumulator >> bits);
            if (bits == 0) accumulator = 0U;
            else accumulator &= (1U << bits) - 1U;
        }
    }
    *out_data = data;
    *out_size = used;
    return used > 0U;
}

static void response_init(struct HttpResponse* response) {
    if (!response) return;
    response->status = 0;
    response->error = 0;
    response->body_length = 0U;
    response->redirects = 0U;
    response->location[0] = 0;
    response->final_url[0] = 0;
    response->body = 0;
    response->body_capacity = 0U;
    response->body_owned = 0;
    response->headers = 0;
    response->headers_length = 0U;
    response->headers_capacity = 0U;
    response->headers_owned = 0;
}

static int file_url_to_path(const char* url, char* out, usize capacity) {
    const char* source;
    usize used = 0U;
    if (!url || !out || capacity < 2U || !ci_starts(url, "file://")) return 0;
    source = url + 7;
    if (*source != '/') out[used++] = '/';
    while (*source && *source != '?' && *source != '#' && used + 1U < capacity) {
        if (*source == '%' && hex_digit(source[1]) >= 0 &&
            hex_digit(source[2]) >= 0) {
            out[used++] = (char)((hex_digit(source[1]) << 4) |
                                 hex_digit(source[2]));
            source += 3;
        } else {
            out[used++] = *source++;
        }
    }
    out[used] = 0;
    return out[0] == '/';
}

static void local_response_free(const struct KernelApi* api,
                                struct HttpResponse* response) {
    if (!response) return;
    if (api && api->mem_free) {
        if (response->body_owned && response->body) api->mem_free(response->body);
        if (response->headers_owned && response->headers) api->mem_free(response->headers);
    }
    response_init(response);
}

static int read_local_response(const struct KernelApi* api, const char* url,
                               usize max_bytes, struct HttpResponse* response) {
    char path[BROWSER_URL_MAX];
    usize size = 0U;
    usize loaded = 0U;
    char* data;
    if (!api || !api->mem_alloc || !api->fs_get_file_size ||
        !api->fs_read_file || !response ||
        !file_url_to_path(url, path, sizeof(path)) ||
        api->fs_get_file_size(path, &size) != 0 || size > max_bytes) return -2;
    data = (char*)api->mem_alloc(size + 1U);
    if (!data) return -1;
    if (api->fs_read_file(path, data, size, &loaded) != 0 || loaded != size) {
        api->mem_free(data);
        return -2;
    }
    data[size] = 0;
    response_init(response);
    response->status = 200;
    response->body = data;
    response->body_length = size;
    response->body_capacity = size + 1U;
    response->body_owned = 1;
    str_copy(response->final_url, url, sizeof(response->final_url));
    return 0;
}

static int fetch_resource_from(const char* base_url, const char* resource,
                               usize max_bytes, struct HttpResponse* response,
                               char* resolved, usize resolved_cap) {
    char url[BROWSER_URL_MAX];
    char cookie_header[4096];
    int result;
    if (!g_media_api || !resource || !resource[0] || !response) return -1;
    absolute_url_from(base_url, resource, url, sizeof(url));
    if (!url[0]) return -1;
    response_init(response);
    if (ci_starts(url, "file://")) {
        result = read_local_response(g_media_api, url, max_bytes, response);
        if (result == 0 && resolved && resolved_cap > 0U) {
            str_copy(resolved, url, resolved_cap);
        }
        return result;
    }
    if (!g_media_request_ex || !g_media_response_free) return -1;
    (void)browser_request_headers(url, 1, cookie_header, sizeof(cookie_header));
    result = browser_http_ex(g_media_api, g_media_request_ex, "GET", url, 0, 0, 0U,
                                cookie_header, 1, response);
    if (response->headers && response->headers_length) {
        (void)browser_cookies_store_response(
            g_media_api, response->final_url[0] ? response->final_url : url,
            response->headers, response->headers_length);
    }
    if (result != 0 || response->status < 200 || response->status >= 300 ||
        !response->body || response->body_length == 0U ||
        response->body_length > max_bytes) {
        g_media_response_free(g_media_api, response);
        response_init(response);
        return result != 0 ? result : -2;
    }
    if (resolved && resolved_cap > 0U) {
        str_copy(resolved, response->final_url[0] ? response->final_url : url,
                 resolved_cap);
    }
    return 0;
}

static int decode_image_with_library(const struct KernelApi* api,
                                     const u8* data, usize size,
                                     u32 max_width, u32 max_height,
                                     struct BrowserBitmap* bitmap) {
    const char* path = 0;
    int handle;
    image_decode_t decode;
    image_decode_scaled_t decode_scaled;
    int result;
    int is_png = size >= 8U && data && data[0] == 137U && data[1] == 'P' &&
                 data[2] == 'N' && data[3] == 'G';
    if (!api || !data || !bitmap || size < 2U || !api->lib_open ||
        !api->lib_get_export || !api->lib_close) {
        if (is_png) {
            return browser_png_decode_scaled(api, data, size, max_width,
                                             max_height, bitmap);
        }
        return browser_image_decode(api, data, size, bitmap);
    }
    if (is_png) {
        path = "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB";
    } else if (data[0] == 0xFFU && data[1] == 0xD8U) {
        path = "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB";
    }
    if (!path) return browser_image_decode(api, data, size, bitmap);
    handle = api->lib_open(path);
    if (handle < 0) {
        return is_png ?
            browser_png_decode_scaled(api, data, size, max_width, max_height,
                                      bitmap) :
            browser_image_decode(api, data, size, bitmap);
    }
    decode_scaled = (image_decode_scaled_t)
        api->lib_get_export(handle, "image_decode_scaled");
    if (decode_scaled) {
        result = decode_scaled(api, data, size, max_width, max_height, bitmap);
        api->lib_close(handle);
        if (result == 0) return 0;
        return is_png ?
            browser_png_decode_scaled(api, data, size, max_width, max_height,
                                      bitmap) :
            browser_image_decode(api, data, size, bitmap);
    }
    decode = (image_decode_t)api->lib_get_export(handle, "image_decode");
    if (!decode) {
        api->lib_close(handle);
        return is_png ?
            browser_png_decode_scaled(api, data, size, max_width, max_height,
                                      bitmap) :
            browser_image_decode(api, data, size, bitmap);
    }
    result = decode(api, data, size, bitmap);
    api->lib_close(handle);
    if (result == 0) return 0;
    if (is_png) {
        return browser_png_decode_scaled(api, data, size, max_width, max_height,
                                         bitmap);
    }
    return browser_image_decode(api, data, size, bitmap);
}

static void image_fit_to_box(struct BrowserImage* image) {
    u32 source_width;
    u32 source_height;
    int width;
    int height;
    if (!image) return;
    source_width = image->animated ? image->animation.width : image->bitmap.width;
    source_height = image->animated ? image->animation.height : image->bitmap.height;
    if (source_width == 0U || source_height == 0U) return;
    width = image->box_width;
    height = (int)(((u32)width * source_height) / source_width);
    if (height > image->box_height) {
        height = image->box_height;
        width = (int)(((u32)height * source_width) / source_height);
    }
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    image->display_width = width;
    image->display_height = height;
}

static int decode_loaded_image(const struct KernelApi* api,
                               struct BrowserImage* image,
                               const u8* data, usize size) {
    if (!api || !image || !data || size < 2U) return -1;
    if (size >= 6U && data[0] == 'G' && data[1] == 'I' && data[2] == 'F') {
        if (browser_gif_decode_animation(api, data, size, &image->animation) == 0) {
            image->animated = image->animation.frame_count > 1U;
            image->animation_frame = 0U;
            image->animation_ticks = 0U;
            image->bitmap.width = image->animation.width;
            image->bitmap.height = image->animation.height;
            image->bitmap.pixels = image->animation.pixels;
            image->bitmap.alpha = image->animation.alpha;
            if (!image->animated) {
                /* Keep the allocation owner unambiguous for cleanup. */
                image->animated = 1;
            }
            image_fit_to_box(image);
            return 0;
        }
    }
    if (decode_image_with_library(api, data, size, (u32)image->box_width,
                                  (u32)image->box_height,
                                  &image->bitmap) != 0) return -1;
    image_fit_to_box(image);
    return 0;
}

static const char* browser_node_base(const struct BrowserDomNode* node);
static int render_dom_image(const struct BrowserDomNode* node,
                            const struct BrowserStyle* style) {
    struct BrowserImage* image;
    char source[BROWSER_URL_MAX];
    char width_text[16];
    char height_text[16];
    const char* raw_src;
    usize row;
    usize copy_at = 0U;
    int available_width = (int)g_layout_columns * 8 - g_layout_indent_px;
    if (!g_media_api || g_image_count >= BROWSER_IMAGE_COUNT) return 0;
    raw_src = browser_dom_attr(node, "src");
    if (!raw_src || !raw_src[0]) raw_src = browser_dom_attr(node, "data-src");
    if (!raw_src || !raw_src[0]) raw_src = browser_dom_attr(node, "srcset");
    if (!raw_src || !raw_src[0]) return 0;
    while (raw_src[copy_at] && !html_space(raw_src[copy_at]) &&
           raw_src[copy_at] != ',' && copy_at + 1U < sizeof(source)) {
        source[copy_at] = raw_src[copy_at];
        copy_at++;
    }
    source[copy_at] = 0;
    if (!source[0]) return 0;
    if (available_width < 32) available_width = 32;
    if (current_line()->length > 0U) new_line();
    image = &g_images[g_image_count++];
    image_slot_reset(image);
    image->layout_node = node;
    image->line = (int)(g_line_count - 1U);
    image->indent_px = g_layout_indent_px;
    image->align = style->align;
    dom_attr_text(node, "alt", image->alt, sizeof(image->alt));
    dom_attr_text(node, "width", width_text, sizeof(width_text));
    dom_attr_text(node, "height", height_text, sizeof(height_text));
    image->width_requested = style->has_width || width_text[0];
    image->height_requested = style->has_height || height_text[0];
    image->box_width = style->has_width ? style->width :
                       (int)positive_number(width_text, 160U);
    image->box_height = style->has_height ? style->height :
                        (int)positive_number(height_text, 120U);
    if (image->width_requested && !image->height_requested) {
        image->box_height = image->box_width;
    } else if (!image->width_requested && image->height_requested) {
        image->box_width = (image->box_height * 4) / 3;
    }
    if (image->box_width < 16) image->box_width = 16;
    if (image->box_height < 16) image->box_height = 16;
    if (image->box_width > available_width) image->box_width = available_width;
    if (image->box_height > 270) image->box_height = 270;
    image->display_width = image->box_width;
    image->display_height = image->box_height;
    if (ci_starts(source, "data:")) {
        u8* inline_data = 0;
        usize inline_size = 0U;
        str_copy(image->url, "data:image", sizeof(image->url));
        if (decode_data_image(g_media_api, raw_src, &inline_data, &inline_size) &&
            decode_loaded_image(g_media_api, image, inline_data, inline_size) == 0) {
            image->state = BROWSER_IMAGE_READY;
        } else {
            image->state = BROWSER_IMAGE_FAILED;
        }
        if (inline_data) g_media_api->mem_free(inline_data);
    } else {
        absolute_url_from(browser_node_base(node),source, image->url, sizeof(image->url));
    }
    for (row = 0U; row < ((usize)image->box_height + 8U) / 9U &&
         g_line_count < BROWSER_LINE_COUNT; row++) {
        current_line()->align = style->align;
        new_line();
    }
    return 1;
}

static const char* video_source(const struct BrowserDomNode* node) {
    const struct BrowserDomNode* child;
    const char* source = browser_dom_attr(node, "src");
    if (source && source[0]) return source;
    child = node ? node->first_child : 0;
    while (child) {
        if (browser_dom_is(child, "source")) {
            source = browser_dom_attr(child, "src");
            if (source && source[0]) return source;
        }
        child = child->next_sibling;
    }
    return 0;
}

static void render_dom_video(const struct BrowserDomNode* node,
                             const struct BrowserStyle* style) {
    const char* source = video_source(node);
    const char* poster = browser_dom_attr(node, "poster");
    char width_text[16];
    char height_text[16];
    struct BrowserImage* image;
    usize row;
    int maximum_width = (int)g_layout_columns * 8 - g_layout_indent_px;
    if (g_image_count >= BROWSER_IMAGE_COUNT) {
        put_text("[Video omitted: media limit]", style);
        new_line();
        return;
    }
    if (current_line()->length > 0U) new_line();
    image = &g_images[g_image_count++];
    image_slot_reset(image);
    image->layout_node = node;
    image->video = 1;
    image->line = (int)(g_line_count - 1U);
    image->indent_px = g_layout_indent_px;
    image->align = style->align;
    dom_attr_text(node, "width", width_text, sizeof(width_text));
    dom_attr_text(node, "height", height_text, sizeof(height_text));
    image->box_width = style->has_width ? style->width :
                       (int)positive_number(width_text, 320U);
    image->box_height = style->has_height ? style->height :
                        (int)positive_number(height_text, 180U);
    if (image->box_width > maximum_width) image->box_width = maximum_width;
    if (image->box_height > 270) image->box_height = 270;
    if (image->box_width < 80) image->box_width = 80;
    if (image->box_height < 45) image->box_height = 45;
    image->display_width = image->box_width;
    image->display_height = image->box_height;
    str_copy(image->alt, source && source[0] ? "Video - click the playback bar" :
             "Video source missing", sizeof(image->alt));
    if (source && source[0]) absolute_url_from(browser_node_base(node),source, image->media_url,
                                          sizeof(image->media_url));
    image->video_playing = browser_dom_attr(node, "autoplay") != 0;
    image->video_loop = browser_dom_attr(node, "loop") != 0;
    if (poster && poster[0]) {
        absolute_url_from(browser_node_base(node),poster, image->url, sizeof(image->url));
        image->state = BROWSER_IMAGE_PENDING;
    } else {
        image->state = BROWSER_IMAGE_FAILED;
    }
    for (row = 0U; row < ((usize)image->box_height + 8U) / 9U &&
         g_line_count < BROWSER_LINE_COUNT; row++) new_line();
    put_text("[Video] ", style);
    if (source && source[0]) put_text(source, style);
    else put_text("No source", style);
    new_line();
    put_text("MP4/H.264 baseline playback: click the video bar to play or pause.", style);
    new_line();
}

static void render_dom_audio(const struct BrowserDomNode* node,
                             const struct BrowserStyle* style) {
    const char* source = video_source(node);
    struct BrowserImage* image;
    int maximum_width = (int)g_layout_columns * 8 - g_layout_indent_px;
    usize row;
    if (g_image_count >= BROWSER_IMAGE_COUNT) {
        put_text("[Audio omitted: media limit]", style);
        new_line();
        return;
    }
    if (current_line()->length > 0U) new_line();
    image = &g_images[g_image_count++];
    image_slot_reset(image);
    image->layout_node = node;
    image->video = 1;
    image->audio = 1;
    image->line = (int)(g_line_count - 1U);
    image->indent_px = g_layout_indent_px;
    image->align = style->align;
    image->box_width = maximum_width > 360 ? 360 : maximum_width;
    image->box_height = 40;
    if (image->box_width < 120) image->box_width = 120;
    image->display_width = image->box_width;
    image->display_height = image->box_height;
    str_copy(image->alt, source && source[0] ? source : "Audio source missing",
             sizeof(image->alt));
    if (source && source[0]) {
        absolute_url_from(browser_node_base(node),source, image->media_url, sizeof(image->media_url));
    }
    image->video_playing = browser_dom_attr(node, "autoplay") != 0;
    image->video_loop = browser_dom_attr(node, "loop") != 0;
    image->state = BROWSER_IMAGE_FAILED;
    for (row = 0U; row < ((usize)image->box_height + 8U) / 9U &&
         g_line_count < BROWSER_LINE_COUNT; row++) new_line();
    put_text("[Audio] ", style);
    put_text(source && source[0] ? source : "No source", style);
    new_line();
}

static int rel_contains_stylesheet(const char* rel) {
    const char* p = rel;
    if (!p) return 0;
    while (*p) {
        const char* begin;
        usize length;
        while (*p && html_space(*p)) p++;
        begin = p;
        while (*p && !html_space(*p)) p++;
        length = (usize)(p - begin);
        if (length == 10U && ci_starts(begin, "stylesheet")) return 1;
    }
    return 0;
}

static void load_document_styles(const struct BrowserDomNode* node,
                                 const char* base_url) {
    const struct BrowserDomNode* child;
    if (!node || g_css_count >= BROWSER_CSS_COUNT) return;
    if (browser_dom_is(node, "style")) {
        const struct BrowserDomNode* previous_scope=g_style_scope;g_style_scope=browser_dom_scope(node);
        const struct BrowserDomNode* previous_source=g_style_source;g_style_source=node;
        child = node->first_child;
        while (child) {
            if (child->type == BROWSER_DOM_TEXT && child->text) {
                parse_css_rules(child->text, child->text + str_len(child->text));
            }
            child = child->next_sibling;
        }
        g_style_scope=previous_scope;g_style_source=previous_source;return;
    }
    /* An iframe owns its document and styles; fallback children must not leak
       rules into the containing page. */
    if (browser_dom_is(node, "iframe")) return;
    if (browser_dom_is(node, "link") &&
        rel_contains_stylesheet(browser_dom_attr(node, "rel")) &&
        g_stylesheet_fetch_count < BROWSER_STYLESHEET_COUNT) {
        const char* href = browser_dom_attr(node, "href");
        if (href && href[0]) {
            struct HttpResponse response;
            char resolved[BROWSER_URL_MAX];
            g_stylesheet_fetch_count++;
            if (fetch_resource_from(base_url, href, BROWSER_SUBRESOURCE_MAX,
                                    &response, resolved, sizeof(resolved)) == 0) {
                const struct BrowserDomNode* previous_scope=g_style_scope;g_style_scope=browser_dom_scope(node);
                parse_css_rules(response.body,
                                response.body + response.body_length);
                g_style_scope=previous_scope;
                g_media_response_free(g_media_api, &response);
            }
        }
    }
    child = node->first_child;
    while (child) {
        load_document_styles(child, base_url);
        child = child->next_sibling;
    }
}

static int svg_integer(const char* text, int fallback) {
    int sign = 1;
    int value = 0;
    int found = 0;
    while (text && html_space(*text)) text++;
    if (text && *text == '-') {
        sign = -1;
        text++;
    }
    while (text && *text >= '0' && *text <= '9') {
        value = value * 10 + (*text++ - '0');
        found = 1;
        if (value > 100000) break;
    }
    return found ? value * sign : fallback;
}

static int svg_attr_integer(const struct BrowserDomNode* node,
                            const char* name, int fallback) {
    const char* text = browser_dom_attr(node, name);
    return svg_integer(text, fallback);
}

static void svg_pixel(struct BrowserBitmap* bitmap, int x, int y, u8 color) {
    usize index;
    if (x < 0 || y < 0 || (u32)x >= bitmap->width || (u32)y >= bitmap->height) return;
    index = (usize)y * bitmap->width + (usize)x;
    bitmap->pixels[index] = color;
    bitmap->alpha[index] = 255U;
}

static int svg_map(int value, int origin, int span, int output_span) {
    if (span <= 0) return 0;
    return ((value - origin) * output_span) / span;
}

static int render_svg_nodes(const struct BrowserDomNode* node,
                            struct BrowserBitmap* bitmap,
                            int view_x, int view_y, int view_w, int view_h,
                            u8 inherited_fill) {
    const struct BrowserDomNode* child;
    const char* fill_text;
    const char* stroke_text;
    u8 fill = inherited_fill;
    int rendered = 0;
    fill_text = browser_dom_attr(node, "fill");
    if (fill_text && !ci_equal(fill_text, "none")) fill = css_color(fill_text, fill);
    if (browser_dom_is(node, "rect") && (!fill_text || !ci_equal(fill_text, "none"))) {
        int x = svg_map(svg_attr_integer(node, "x", 0), view_x, view_w, (int)bitmap->width);
        int y = svg_map(svg_attr_integer(node, "y", 0), view_y, view_h, (int)bitmap->height);
        int w = svg_map(svg_attr_integer(node, "width", view_w), 0, view_w, (int)bitmap->width);
        int h = svg_map(svg_attr_integer(node, "height", view_h), 0, view_h, (int)bitmap->height);
        int py;
        for (py = 0; py < h; py++) {
            int px;
            for (px = 0; px < w; px++) svg_pixel(bitmap, x + px, y + py, fill);
        }
        rendered = 1;
    } else if (browser_dom_is(node, "circle") && (!fill_text || !ci_equal(fill_text, "none"))) {
        int cx = svg_map(svg_attr_integer(node, "cx", 0), view_x, view_w, (int)bitmap->width);
        int cy = svg_map(svg_attr_integer(node, "cy", 0), view_y, view_h, (int)bitmap->height);
        int rx = svg_map(svg_attr_integer(node, "r", 1), 0, view_w, (int)bitmap->width);
        int ry = svg_map(svg_attr_integer(node, "r", 1), 0, view_h, (int)bitmap->height);
        int py;
        if (rx < 1) rx = 1;
        if (ry < 1) ry = 1;
        for (py = -ry; py <= ry; py++) {
            int px;
            for (px = -rx; px <= rx; px++) {
                if ((px * px * 100) / (rx * rx) +
                    (py * py * 100) / (ry * ry) <= 100) {
                    svg_pixel(bitmap, cx + px, cy + py, fill);
                }
            }
        }
        rendered = 1;
    } else if (browser_dom_is(node, "line")) {
        int x0 = svg_map(svg_attr_integer(node, "x1", 0), view_x, view_w, (int)bitmap->width);
        int y0 = svg_map(svg_attr_integer(node, "y1", 0), view_y, view_h, (int)bitmap->height);
        int x1 = svg_map(svg_attr_integer(node, "x2", view_w), view_x, view_w, (int)bitmap->width);
        int y1 = svg_map(svg_attr_integer(node, "y2", view_h), view_y, view_h, (int)bitmap->height);
        int dx = x1 > x0 ? x1 - x0 : x0 - x1;
        int sx = x0 < x1 ? 1 : -1;
        int dy_abs = y1 > y0 ? y1 - y0 : y0 - y1;
        int dy = -dy_abs;
        int sy = y0 < y1 ? 1 : -1;
        int error = dx + dy;
        u8 stroke = fill;
        stroke_text = browser_dom_attr(node, "stroke");
        if (stroke_text && !ci_equal(stroke_text, "none")) {
            stroke = css_color(stroke_text, stroke);
        }
        for (;;) {
            int twice;
            svg_pixel(bitmap, x0, y0, stroke);
            if (x0 == x1 && y0 == y1) break;
            twice = error * 2;
            if (twice >= dy) { error += dy; x0 += sx; }
            if (twice <= dx) { error += dx; y0 += sy; }
        }
        rendered = 1;
    }
    child = node->first_child;
    while (child) {
        if (child->type == BROWSER_DOM_ELEMENT) {
            if (render_svg_nodes(child, bitmap, view_x, view_y,
                                 view_w, view_h, fill)) rendered = 1;
        }
        child = child->next_sibling;
    }
    return rendered;
}

static int render_dom_svg(const struct BrowserDomNode* node,
                          const struct BrowserStyle* style) {
    struct BrowserBitmap bitmap;
    struct BrowserImage* image;
    const struct KernelApi* api = g_document.api;
    const char* view_box = browser_dom_attr(node, "viewbox");
    int view_x = 0;
    int view_y = 0;
    int view_w;
    int view_h;
    int width = svg_attr_integer(node, "width", 160);
    int height = svg_attr_integer(node, "height", 90);
    usize pixels;
    usize i;
    usize rows;
    if (!api || !api->mem_alloc || !api->mem_free || g_image_count >= BROWSER_IMAGE_COUNT) return 0;
    if (width < 1) width = 160;
    if (height < 1) height = 90;
    view_w = width;
    view_h = height;
    if(style->has_width)width=gui_max_int(0,style->width-(style->border_box?2*style->border_width+style->padding_left+style->padding_right:0));
    if(style->has_height)height=gui_max_int(0,style->height-(style->border_box?2*style->border_width+style->padding_top+style->padding_bottom:0));
    if(width<1||height<1)return 0;
    int display_width=width,display_height=height;
    if (width > 360) { height = gui_max_int(1,(height * 360) / width); width = 360; }
    if (height > 180) { width = gui_max_int(1,(width * 180) / height); height = 180; }
    if (view_box) {
        const char* p = view_box;
        view_x = svg_integer(p, 0);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_y = svg_integer(p, 0);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_w = svg_integer(p, width);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_h = svg_integer(p, height);
    }
    if (view_w <= 0 || view_h <= 0) return 0;
    pixels = (usize)width * (usize)height;
    bitmap.width = (u32)width;
    bitmap.height = (u32)height;
    bitmap.pixels = (u8*)api->mem_alloc(pixels);
    bitmap.alpha = (u8*)api->mem_alloc(pixels);
    if (!bitmap.pixels || !bitmap.alpha) {
        browser_bitmap_destroy(api, &bitmap);
        return 0;
    }
    for (i = 0U; i < pixels; i++) {
        bitmap.pixels[i] = 0U;
        bitmap.alpha[i] = 0U;
    }
    if (!render_svg_nodes(node, &bitmap, view_x, view_y, view_w, view_h, 0U)) {
        browser_bitmap_destroy(api, &bitmap);
        return 0;
    }
    if (current_line()->length > 0U) new_line();
    image = &g_images[g_image_count++];
    image_slot_reset(image);
    image->layout_node = node;
    image->line = (int)(g_line_count - 1U);
    image->indent_px = g_layout_indent_px;
    image->align = style->align;
    image->display_width = display_width;
    image->display_height = display_height;
    image->box_width = display_width;
    image->box_height = display_height;
    image->state = BROWSER_IMAGE_READY;
    image->bitmap = bitmap;
    rows = ((usize)display_height + 8U) / 9U;
    for (i = 0U; i < rows && g_line_count < BROWSER_LINE_COUNT; i++) new_line();
    return 1;
}

static const struct BrowserDomNode* find_svg_root(
    const struct BrowserDomNode* node
) {
    const struct BrowserDomNode* child;
    const struct BrowserDomNode* found;
    if (!node) return 0;
    if (browser_dom_is(node, "svg")) return node;
    child = node->first_child;
    while (child) {
        found = find_svg_root(child);
        if (found) return found;
        child = child->next_sibling;
    }
    return 0;
}

static int decode_external_svg(const struct KernelApi* api,
                               struct BrowserImage* image,
                               const char* data, usize size) {
    struct BrowserDomDocument document;
    const struct BrowserDomNode* root;
    const char* view_box;
    int view_x = 0;
    int view_y = 0;
    int view_w;
    int view_h;
    usize pixels;
    usize i;
    if (!api || !image || !data || size == 0U ||
        browser_dom_parse(&document, api, data, size) < 0) return -1;
    root = find_svg_root(document.root);
    if (!root) {
        browser_dom_destroy(&document);
        return -1;
    }
    image->bitmap.width = (u32)image->box_width;
    image->bitmap.height = (u32)image->box_height;
    view_w = svg_attr_integer(root, "width", image->box_width);
    view_h = svg_attr_integer(root, "height", image->box_height);
    view_box = browser_dom_attr(root, "viewbox");
    if (view_box) {
        const char* p = view_box;
        view_x = svg_integer(p, 0);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_y = svg_integer(p, 0);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_w = svg_integer(p, view_w);
        while (*p && !html_space(*p) && *p != ',') p++;
        while (*p && (html_space(*p) || *p == ',')) p++;
        view_h = svg_integer(p, view_h);
    }
    if (view_w <= 0 || view_h <= 0) {
        browser_dom_destroy(&document);
        return -1;
    }
    pixels = (usize)image->bitmap.width * image->bitmap.height;
    image->bitmap.pixels = (u8*)api->mem_alloc(pixels);
    image->bitmap.alpha = (u8*)api->mem_alloc(pixels);
    if (!image->bitmap.pixels || !image->bitmap.alpha) {
        browser_bitmap_destroy(api, &image->bitmap);
        browser_dom_destroy(&document);
        return -1;
    }
    for (i = 0U; i < pixels; i++) {
        image->bitmap.pixels[i] = 0U;
        image->bitmap.alpha[i] = 0U;
    }
    if (!render_svg_nodes(root, &image->bitmap, view_x, view_y,
                          view_w, view_h, 0U)) {
        browser_bitmap_destroy(api, &image->bitmap);
        browser_dom_destroy(&document);
        return -1;
    }
    browser_dom_destroy(&document);
    image_fit_to_box(image);
    return 0;
}

static const struct BrowserDomDocument* browser_frame_document(const struct BrowserDomNode*);
static void browser_frame_geometry(const struct BrowserDomNode*,int,int,int,int);
static int css_cursor_y(void);
static void css_advance_to(int);
static void render_dom_iframe(const struct BrowserDomNode* node,
                              const struct BrowserStyle* inherited) {
    const struct BrowserDomDocument* document=browser_frame_document(node);
    char height_text[16];
    char width_text[16];
    struct BrowserIframeBox* box;
    if (g_iframe_count >= BROWSER_IFRAME_COUNT) return;
    dom_attr_text(node, "height", height_text, sizeof(height_text));
    dom_attr_text(node, "width", width_text, sizeof(width_text));
    if (current_line()->length > 0U) new_line();
    css_advance_to(css_cursor_y()+inherited->margin_top);
    box = &g_iframe_boxes[g_iframe_count++];
    box->node=node;
    box->top_line = (int)(g_line_count - 1U);
    box->y_px=css_cursor_y();
    box->indent_px=g_layout_indent_px+inherited->margin_left;
    box->width_px=css_outer_size(inherited,1,inherited->has_width?inherited->width:(int)positive_number(width_text,300));
    box->height_px=css_outer_size(inherited,0,inherited->has_height?inherited->height:(int)positive_number(height_text,150));
    int width=gui_max_int(0,box->width_px-2*inherited->border_width-inherited->padding_left-inherited->padding_right);
    int height=gui_max_int(0,box->height_px-2*inherited->border_width-inherited->padding_top-inherited->padding_bottom);
    browser_frame_geometry(node,box->indent_px+inherited->border_width+inherited->padding_left,
        box->y_px+inherited->border_width+inherited->padding_top,width,height);
    /* Child rows belong to a separate layer. Clipping must not truncate and
       reuse the shared line storage, leaving CSS boxes and fields dangling. */
    if(document&&document->root&&width&&height)browser_frame_defer(node,document,width,height);
    css_advance_to(box->y_px+box->height_px+inherited->margin_bottom);
    box->bottom_line=(int)g_line_count-1;
}

static void render_dom_node_body(const struct BrowserDomNode* node,
                            const struct BrowserStyle* inherited, int form) {
    const struct BrowserDomNode* child;
    struct BrowserStyle style;
    int is_block;
    int child_form = form;
    int link_started = 0;
    int previous_indent;
    usize box_start;
    if (!node || g_line_count >= BROWSER_LINE_COUNT) return;
    if(node->type==BROWSER_DOM_COMMENT)return;
    if (node->type == BROWSER_DOM_TEXT) {
        put_dom_text(node->text ? node->text : "", inherited);
        return;
    }
    if (node->type == BROWSER_DOM_DOCUMENT||node->type==BROWSER_DOM_FRAGMENT) {
        child = browser_dom_render_first(node);
        while (child) {
            render_dom_node(child, inherited, form);
            child = browser_dom_render_next(child);
        }
        return;
    }
    if (browser_dom_is(node, "head") || browser_dom_is(node, "script") ||
        browser_dom_is(node, "style") || browser_dom_is(node, "title") ||
        browser_dom_is(node, "template")) return;
    dom_style(node, inherited, &style);
    if (style.hidden||style.invisible) return;
    if(browser_dom_is(node,"canvas")&&browser_js_canvas_layout(node))return;
    if (browser_dom_is(node, "iframe")) {
        render_dom_iframe(node, &style);
        return;
    }
    is_block = dom_block(node) || style.block;
    if (browser_dom_is(node, "span")&&!style.block) is_block = 0;
    if (is_block && current_line()->length > 0U) new_line();
    if (style.margin_top + style.padding_top > 0) {
        if (current_line()->length > 0U) new_line();
        add_vertical_space(style.margin_top + style.padding_top);
    }
    box_start = g_line_count - 1U;
    previous_indent = g_layout_indent_px;
    if (is_block) {
        g_layout_indent_px += style.margin_left + style.padding_left;
        if (g_layout_indent_px > 320) g_layout_indent_px = 320;
        current_line()->indent_px = g_layout_indent_px;
    }
    current_line()->align = style.align;
    if (browser_dom_is(node, "br")) {
        new_line();
        finish_dom_box(&style, 0, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "hr")) {
        put_text("------------------------------------------------", &style);
        new_line();
        finish_dom_box(&style, 0, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "li")) put_text("* ", &style);
    if (browser_dom_is(node, "form")) {
        char action[BROWSER_URL_MAX];
        char method[8];
        char enctype[64];
        dom_attr_text(node, "action", action, sizeof(action));
        dom_attr_text(node, "method", method, sizeof(method));
        dom_attr_text(node, "enctype", enctype, sizeof(enctype));
        if (!action[0]) str_copy(action, browser_node_base(node), sizeof(action));
        if (!method[0]) str_copy(method, "GET", sizeof(method));
        if (!enctype[0]) {
            str_copy(enctype, "application/x-www-form-urlencoded", sizeof(enctype));
        }
        if (g_form_count < BROWSER_FORM_COUNT) {
            str_copy(g_forms[g_form_count].action, action,
                     sizeof(g_forms[g_form_count].action));
            str_copy(g_forms[g_form_count].method, method,
                     sizeof(g_forms[g_form_count].method));
            str_copy(g_forms[g_form_count].enctype, enctype,
                     sizeof(g_forms[g_form_count].enctype));
            child_form = g_form_count++;
        }
    }
    if (browser_dom_is(node, "a")) {
        char href[BROWSER_URL_MAX];
        dom_attr_text(node, "href", href, sizeof(href));
        if (href[0]) {
            char absolute[BROWSER_URL_MAX];
            absolute_url_from(browser_node_base(node),href, absolute, sizeof(absolute));
            add_link(absolute);
            link_started = g_active_link >= 0;
        }
    }
    if (browser_dom_is(node, "input")) {
        render_dom_input(node, child_form, &style);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "select")) {
        render_dom_select(node, child_form, &style);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "button")) {
        char type[24];
        char name[32];
        char value[BROWSER_FIELD_VALUE_MAX];
        dom_attr_text(node, "type", type, sizeof(type));
        dom_attr_text(node, "name", name, sizeof(name));
        dom_attr_text(node, "value", value, sizeof(value));
        if (!value[0]) {
            char raw[BROWSER_FIELD_VALUE_MAX];
            browser_dom_text(node, raw, sizeof(raw));
            decode_entities(value, sizeof(value), raw, str_len(raw));
        }
        if (!value[0]) str_copy(value, "Submit", sizeof(value));
        render_field(child_form, 1, 0, 0, 0, name, value, "", 0U, 1U);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "textarea")) {
        char name[32];
        char placeholder[64];
        char cols[16];
        char rows[16];
        char raw[BROWSER_FIELD_VALUE_MAX];
        char value[BROWSER_FIELD_VALUE_MAX];
        dom_attr_text(node, "name", name, sizeof(name));
        dom_attr_text(node, "placeholder", placeholder, sizeof(placeholder));
        dom_attr_text(node, "cols", cols, sizeof(cols));
        dom_attr_text(node, "rows", rows, sizeof(rows));
        browser_dom_text(node, raw, sizeof(raw));
        decode_entities(value, sizeof(value), raw, str_len(raw));
        if(browser_dom_attr(node,"value"))dom_attr_text(node,"value",value,sizeof(value));
        render_field(child_form, 0, 0, 0, 1, name, value, placeholder,
                     positive_number(cols, 30U) + 2U, positive_number(rows, 3U));
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "video")) {
        render_dom_video(node, &style);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "audio")) {
        render_dom_audio(node, &style);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "img")) {
        char alt[64];
        if (!render_dom_image(node, &style)) {
            dom_attr_text(node, "alt", alt, sizeof(alt));
            if (alt[0]) {
                put_text("[", &style);
                put_text(alt, &style);
                put_text("]", &style);
            }
        }
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    if (browser_dom_is(node, "svg")) {
        (void)render_dom_svg(node, &style);
        finish_dom_box(&style, is_block, box_start);
        g_layout_indent_px = previous_indent;
        return;
    }
    child = browser_dom_render_first(node);
    while (child) {
        render_dom_node(child, &style, child_form);
        child = browser_dom_render_next(child);
    }
    if (link_started) {
        const struct BrowserLink* link = &g_links[g_active_link];
        if (link->start_line == (int)(g_line_count - 1U) &&
            link->start == current_line()->length) {
            char label[64];
            dom_attr_text(node, "title", label, sizeof(label));
            if (!label[0]) dom_attr_text(node, "aria-label", label, sizeof(label));
            if (!label[0]) str_copy(label, "Continue", sizeof(label));
            put_text(label, &style);
        }
        close_link();
    }
    if (browser_dom_is(node, "td") || browser_dom_is(node, "th")) put_text("  ", &style);
    if (browser_dom_is(node, "body")) g_page_background = style.background;
    finish_dom_box(&style, is_block, box_start);
    g_layout_indent_px = previous_indent;
}

static int css_container_node(const struct BrowserDomNode* node,const struct BrowserStyle* style) {
    return browser_dom_is(node,"html")||browser_dom_is(node,"body")||
        browser_dom_is(node,"div")||browser_dom_is(node,"section")||
        browser_dom_is(node,"main")||browser_dom_is(node,"article")||
        browser_dom_is(node,"header")||browser_dom_is(node,"footer")||
        browser_dom_is(node,"aside")||browser_dom_is(node,"nav")||
        (browser_dom_is(node,"span")&&style->block);
}
static int css_cursor_y(void) {return ((int)g_line_count-1)*9+css_y_adjust;}
static void css_advance_to(int y) {
    if(y<css_cursor_y())return;
    while(((int)g_line_count)*9<=y&&g_line_count<BROWSER_LINE_COUNT)new_line();
    css_y_adjust=y-((int)g_line_count-1)*9;
    if(css_y_adjust>8)css_y_adjust=8;
}
static void render_css_container(const struct BrowserDomNode* node,
                                 const struct BrowserStyle* s,
                                 const struct BrowserStyle* inherited,int form,int record) {
    if(current_line()->length)new_line();
    css_advance_to(css_cursor_y()+s->margin_top);
    int available=css_containing_w>=0?css_containing_w:(int)g_layout_columns*8-g_layout_indent_px;
    int inset=s->border_width*2+s->padding_left+s->padding_right;
    int w=s->has_width?s->width:gui_max_int(0,available-s->margin_left-s->margin_right);
    if(s->has_width&&!s->border_box)w=gui_min_int(2048,w+inset);
    int cw=gui_max_int(0,w-inset),x=g_layout_indent_px+s->margin_left,y=css_cursor_y();
    if((s->margin_auto||inherited->center)&&w<available)x=g_layout_indent_px+(available-w)/2;
    int vertical=s->border_width*2+s->padding_top+s->padding_bottom;
    int h=s->has_height?s->height+(s->border_box?0:vertical):0;
    h=gui_min_int(2048,h);
    int old_w=css_containing_w,old_h=css_containing_h,old_content=css_content_width;
    int old_indent=g_layout_indent_px,old_parent=css_parent;usize columns=g_layout_columns;
    /* An auto-height ancestor is not a percentage-height containing block.
       Zero remains definite; viewport units are resolved independently. */
    css_containing_w=cw;css_containing_h=s->has_height?gui_max_int(0,h-vertical):-1;
    css_content_width=cw;css_parent=record>=0?record:old_parent;
    g_layout_indent_px=x+s->border_width+s->padding_left;
    g_layout_columns=(usize)gui_max_int(1,(g_layout_indent_px+cw+7)/8);
    css_advance_to(y+s->border_width+s->padding_top);
    current_line()->indent_px=g_layout_indent_px;current_line()->content_width=cw;
    int content_y=css_cursor_y();
    for(const struct BrowserDomNode* child=browser_dom_render_first(node);child;child=browser_dom_render_next(child)){
        usize first_field=g_field_count;render_dom_node(child,s,form);
        if(first_field<g_field_count){
            int bottom=browser_css_size_field(child,first_field,cw,css_containing_h);
            if(bottom>=0)css_advance_to(((bottom+8)/9)*9);
        }
    }
    if(current_line()->length)new_line();
    if(!s->has_height){
        int bottom=css_cursor_y();
        /* Replaced elements may reserve rounded text rows but retain exact
           pixel height. Their containing box must not be shorter (hit tests
           prefer the smallest box at a given stacking depth). */
        if(record>=0)for(unsigned i=(unsigned)record+1;i<css_box_count;i++)
            if(css_boxes[i].parent==record)bottom=gui_max_int(bottom,css_boxes[i].y+css_boxes[i].h);
        h=bottom-content_y+vertical;
        h=css_outer_size(s,0,css_constraint(s,gui_max_int(0,h-(s->border_box?0:vertical)),0,old_h));
    }
    if(h<0)h=0;
    if(record>=0){css_boxes[record].x=x;css_boxes[record].y=y;css_boxes[record].w=w;css_boxes[record].h=h;}
    browser_js_box(node,x,y,w,h,0,!s->pointer_none);
    css_advance_to(y+h+s->margin_bottom);
    g_layout_columns=columns;g_layout_indent_px=old_indent;css_containing_w=old_w;css_containing_h=old_h;
    css_content_width=old_content;css_parent=old_parent;
    if(!current_line()->length){current_line()->indent_px=old_indent;current_line()->content_width=old_content;}
    if(browser_dom_is(node,"body"))g_page_background=s->background;
}
static void render_dom_node(const struct BrowserDomNode* node,const struct BrowserStyle* inherited,int form) {
    struct BrowserStyle style=*inherited;
    int record=-1;
    if(node&&node->type==BROWSER_DOM_DOCUMENT&&browser_frame_root_style(node,&style)){
        u8 background=g_page_background;
        record=css_record_box(node,&style);
        render_css_container(node,&style,&style,-1,record);
        g_page_background=background;
        return;
    }
    if(node&&node->type==BROWSER_DOM_ELEMENT){
        dom_style(node,inherited,&style);
        if(style.hidden||style.invisible)return;
        if(browser_js_defer(node,&style,form))return;
        if(browser_dom_is(node,"head")||browser_dom_is(node,"script")||browser_dom_is(node,"style")||browser_dom_is(node,"title")||browser_dom_is(node,"template"))return;
        record=css_record_box(node,&style);
        if(css_container_node(node,&style)){render_css_container(node,&style,inherited,form,record);return;}
    }
    int y=(int)(g_line_count-1)*9,x=g_layout_indent_px;
    usize field=g_field_count,iframe=g_iframe_count,media=g_image_count;
    render_dom_node_body(node,inherited,form);
    if(node&&node->type==BROWSER_DOM_ELEMENT){
        if(field<g_field_count&&(browser_dom_is(node,"button")||browser_dom_is(node,"input")||browser_dom_is(node,"textarea")||browser_dom_is(node,"select"))){
            struct BrowserField* f=&g_fields[field];
            f->js_id=node->js_id;
            browser_js_box(node,g_lines[f->line].indent_px+(int)f->start*8,f->line*9,(int)f->width*8,15,0,!style.pointer_none);
        }else browser_js_box(node,x,y,(int)g_layout_columns*8-x,(int)g_line_count*9-y,0,!style.pointer_none);
        if(record>=0){css_boxes[record].x=x;css_boxes[record].y=y;css_boxes[record].w=style.has_width?style.width:(int)g_layout_columns*8-x;css_boxes[record].h=style.has_height?style.height:(int)g_line_count*9-y;}
        if(media<g_image_count&&g_images[media].layout_node==node){
            struct BrowserImage* image=&g_images[media];
            int width=image->box_width+2*style.border_width+style.padding_left+style.padding_right;
            int height=image->box_height+2*style.border_width+style.padding_top+style.padding_bottom;
            int top=image->line*9+css_y_adjust;
            browser_js_box(node,image->indent_px,top,width,height,0,!style.pointer_none);
            if(record>=0){css_boxes[record].x=image->indent_px;css_boxes[record].y=top;css_boxes[record].w=width;css_boxes[record].h=height;}
        }
        if(browser_dom_is(node,"iframe")&&iframe<g_iframe_count){struct BrowserIframeBox* box=&g_iframe_boxes[iframe];
            browser_js_box(node,box->indent_px,box->y_px,box->width_px,box->height_px,0,!style.pointer_none);
            if(record>=0){css_boxes[record].x=box->indent_px;css_boxes[record].y=box->y_px;css_boxes[record].w=box->width_px;css_boxes[record].h=box->height_px;css_boxes[record].style.overflow_hidden=1;}
        }
    }
}
static const struct BrowserDomNode* find_dom_element(
    const struct BrowserDomNode* node, const char* name
) {
    const struct BrowserDomNode* child;
    const struct BrowserDomNode* found;
    if (!node) return 0;
    if (browser_dom_is(node, name)) return node;
    child = node->first_child;
    while (child) {
        found = find_dom_element(child, name);
        if (found) return found;
        child = child->next_sibling;
    }
    return 0;
}

static void normalize_submit_rows(void) {
    usize i = 0U;
    while (i < g_field_count) {
        usize end;
        usize total = 0U;
        usize at;
        int base_line;
        int previous_line;
        int align;
        struct BrowserLine* line;
        if (!g_fields[i].submit || g_fields[i].hidden || g_fields[i].line < 0) {
            i++;
            continue;
        }
        end = i + 1U;
        previous_line = g_fields[i].line;
        while (end < g_field_count && g_fields[end].submit &&
               !g_fields[end].hidden &&
               g_fields[end].form == g_fields[i].form &&
               g_fields[end].line >= previous_line &&
               g_fields[end].line <= previous_line + 1) {
            previous_line = g_fields[end].line;
            end++;
        }
        if (end - i < 2U) {
            i = end;
            continue;
        }
        for (at = i; at < end; at++) {
            total += g_fields[at].width;
            if (at + 1U < end) total++;
        }
        if (total >= BROWSER_LINE_CHARS) {
            i = end;
            continue;
        }
        base_line = g_fields[i].line;
        align = g_lines[(usize)base_line].align;
        for (at = i + 1U; at < end; at++) {
            int old_line = g_fields[at].line;
            if (old_line != base_line && old_line >= 0 &&
                (usize)old_line < g_line_count) {
                g_lines[(usize)old_line].length = 0U;
                g_lines[(usize)old_line].text[0] = 0;
            }
        }
        line = &g_lines[(usize)base_line];
        line->length = total;
        line->align = align;
        for (at = 0U; at < total; at++) {
            line->text[at] = ' ';
            line->foreground[at] = 0U;
            line->background[at] = 231U;
            line->bold[at] = 0U;
            line->underline[at] = 0U;
        }
        line->text[total] = 0;
        total = 0U;
        for (at = i; at < end; at++) {
            g_fields[at].line = base_line;
            g_fields[at].start = total;
            total += g_fields[at].width + 1U;
        }
        i = end;
    }
}

static void parse_page(const struct KernelApi* api) {
    browser_js_stop();
    browser_css_clear();
    const struct BrowserDomNode* title;
    char raw_title[128];
    struct BrowserStyle root_style;
    clear_images(api);
    if (g_dom_ready) {
        browser_dom_destroy(&g_document);
        g_dom_ready = 0;
    }
    if (browser_dom_parse(&g_document, api, g_page, g_page_length) >= 0) {
        g_dom_ready = 1;
    }
    str_copy(g_page_title, "SDOS Browser", sizeof(g_page_title));
    if (g_dom_ready) {
        title = find_dom_element(g_document.root, "title");
        if (title && browser_dom_text(title, raw_title, sizeof(raw_title)) > 0U) {
            decode_entities(g_page_title, sizeof(g_page_title), raw_title,
                            str_len(raw_title));
        }
    }
    if (!g_dom_ready) {
        parse_page_legacy();
        return;
    }
    reset_page_layout();
    g_css_count = 0U;g_css_variable_count=0;
    load_document_styles(g_document.root, g_url);
    style_default(&root_style);
    render_dom_node(g_document.root, &root_style, -1);
    normalize_submit_rows();
    while (g_line_count > 1U && g_lines[g_line_count - 1U].length == 0U) {
        g_line_count--;
    }
}

static void set_status(const char* text) {
    str_copy(g_status, text, sizeof(g_status));
    g_status_color = 151;
    browser_paint_invalidate(0);
}

static void page_append_escaped(const char* text) {
    usize i;
    for (i = 0U; text && text[i]; i++) {
        if (text[i] == '&') str_append(g_page, g_page_capacity, "&amp;");
        else if (text[i] == '<') str_append(g_page, g_page_capacity, "&lt;");
        else if (text[i] == '>') str_append(g_page, g_page_capacity, "&gt;");
        else if (text[i] == '"') str_append(g_page, g_page_capacity, "&quot;");
        else {
            char one[2];
            one[0] = text[i];
            one[1] = 0;
            str_append(g_page, g_page_capacity, one);
        }
    }
}

static void page_append_u32(u32 value) {
    char digits[11];
    usize n = 0U;
    if (value == 0U) {
        str_append(g_page, g_page_capacity, "0");
        return;
    }
    while (value > 0U && n < sizeof(digits)) {
        digits[n++] = (char)('0' + value % 10U);
        value /= 10U;
    }
    while (n > 0U) {
        char one[2];
        one[0] = digits[--n];
        one[1] = 0;
        str_append(g_page, g_page_capacity, one);
    }
}

static void page_append_int(int value) {
    u32 magnitude;
    if (value < 0) {
        str_append(g_page, g_page_capacity, "-");
        magnitude = (u32)(-(value + 1)) + 1U;
    } else {
        magnitude = (u32)value;
    }
    page_append_u32(magnitude);
}

static void page_append_hex(u32 value, usize digits) {
    static const char hex[] = "0123456789ABCDEF";
    while (digits > 0U) {
        char one[2];
        usize shift = (digits - 1U) * 4U;
        one[0] = hex[(value >> shift) & 0x0FU];
        one[1] = 0;
        str_append(g_page, g_page_capacity, one);
        digits--;
    }
}

static const char* request_error_name(int error) {
    if (error == -1) return "Invalid HTTP request arguments";
    if (error == -2) return "Malformed, unsupported, or overlong URL";
    if (error == -3) return "DNS resolution or TCP connection failed";
    if (error == -4) return "TCP connection closed or timed out during transfer";
    if (error == -5) return "TLS runtime could not be loaded";
    if (error == -6) return "Redirect limit reached or Location was invalid";
    if (error == -7) return "Not enough memory for the response";
    if (error == -9) return "TCP.LIB transport could not be loaded or acquired";
    if (error <= -1000) return "TLS handshake or certificate validation failed";
    return "Unknown HTTP.LIB failure";
}

static const char* request_error_action(int error) {
    int tls_error = error <= -1000 ? -error - 1000 : 0;
    if (error == -2) return "Check the scheme, host name, path, and URL length.";
    if (error == -3) return "Check NET DEBUG, DNS, the adapter, and gateway connectivity.";
    if (error == -4 || tls_error == 31) return "Retry, then inspect RX errors and overflows below.";
    if (error == -5) return "Verify HTTP.LIB and BEARSSL.LIB exist and can be loaded.";
    if (error == -6) return "Open the last Location manually or check the redirect chain.";
    if (error == -7) return "Close unused apps or retry with a smaller page.";
    if (error == -9) return "Check /SDOS/LIBS/NET/TCP.LIB; rebuild the kernel and network libraries together.";
    if (tls_error == 56) return "The certificate does not match this host name.";
    if (tls_error == 62) return "Verify the Mozilla trust store in /SDOS/CONFIG/CA/TLS/.";
    if (tls_error == 53 || tls_error == 54) return "Check the RTC date/time and certificate validity dates.";
    if (tls_error >= 256 && tls_error < 512) return "The remote server sent a fatal TLS alert.";
    if (tls_error >= 512 && tls_error < 768) return "The local TLS stack sent a fatal alert.";
    return "Retry once, then compare this report with CURL -L -v for the same URL.";
}

static void render_request_error(const struct KernelApi* api, const char* url,
                                 int error, const char* stage) {
    struct NetInfo info = {0};
    struct NetDebugInfo debug = {0};
    int have_info = api && api->net_get_info && api->net_get_info(&info) == 0;
    int have_debug = api && api->net_get_debug && api->net_get_debug(&debug) == 0;
    usize i;

    g_page = g_error_page;
    g_page_capacity = BROWSER_ERROR_PAGE_MAX;
    g_page[0] = 0;
    str_append(g_page, g_page_capacity,
               "<html><body style=\"color:#202020;background:#E8EEF4\">"
               "<h1 style=\"color:#B02020\">Page request failed</h1>"
               "<p>The browser could not complete this request. This diagnostic page "
               "contains the transport state captured immediately after the failure.</p><hr>"
               "<h2>Request</h2><p>URL: ");
    page_append_escaped(url && url[0] ? url : "(empty)");
    str_append(g_page, g_page_capacity, "</p><p>Failure stage: ");
    page_append_escaped(stage ? stage : "HTTP request");
    str_append(g_page, g_page_capacity, "</p><p>HTTP.LIB code: ");
    page_append_int(error);
    if (g_http_loader_error) {
        str_append(g_page,g_page_capacity,"</p><p>Kernel library loader code: ");
        page_append_int(g_http_loader_error);
        str_append(g_page,g_page_capacity," (-2: file read failed; -3: table full; -4: memory exhausted; -5: invalid library)");
    }
    str_append(g_page, g_page_capacity, "</p><p>Meaning: ");
    page_append_escaped(request_error_name(error));
    str_append(g_page, g_page_capacity, "</p>");

    if (error <= -1000) {
        str_append(g_page, g_page_capacity, "<p>TLS error code: ");
        page_append_int(-error - 1000);
        str_append(g_page, g_page_capacity, "</p>");
    }
    str_append(g_page, g_page_capacity, "<p>HTTP status before failure: ");
    page_append_int(g_response.status);
    str_append(g_page, g_page_capacity, "</p><p>Redirects followed: ");
    page_append_u32((u32)g_response.redirects);
    str_append(g_page, g_page_capacity, "</p><p>Response bytes retained: ");
    page_append_u32((u32)g_response.body_length);
    str_append(g_page, g_page_capacity, "</p>");
    if (g_response.location[0]) {
        str_append(g_page, g_page_capacity, "<p>Last Location: ");
        page_append_escaped(g_response.location);
        str_append(g_page, g_page_capacity, "</p>");
    }
    str_append(g_page, g_page_capacity, "<h2>Suggested action</h2><p>");
    page_append_escaped(request_error_action(error));
    str_append(g_page, g_page_capacity, "</p><h2>Network state</h2>");

    if (!have_info) {
        str_append(g_page, g_page_capacity, "<p>NET info API unavailable.</p>");
    } else {
        str_append(g_page, g_page_capacity, "<p>Adapter available: ");
        str_append(g_page, g_page_capacity, info.available ? "yes" : "no");
        str_append(g_page, g_page_capacity, "</p><p>MAC: ");
        for (i = 0U; i < 6U; i++) {
            if (i > 0U) str_append(g_page, g_page_capacity, ":");
            page_append_hex(info.mac[i], 2U);
        }
        str_append(g_page, g_page_capacity, "</p><p>RX packets: ");
        page_append_u32(info.rx_packets);
        str_append(g_page, g_page_capacity, "  TX packets: ");
        page_append_u32(info.tx_packets);
        str_append(g_page, g_page_capacity, "</p>");
    }
    if (have_debug) {
        str_append(g_page, g_page_capacity, "<p>I/O base: 0x");
        page_append_hex(debug.io_base, 4U);
        str_append(g_page, g_page_capacity, "  CR: 0x");
        page_append_hex(debug.cr, 2U);
        str_append(g_page, g_page_capacity, "  ISR: 0x");
        page_append_hex(debug.isr, 4U);
        str_append(g_page, g_page_capacity, "  CAPR: 0x");
        page_append_hex(debug.capr, 4U);
        str_append(g_page, g_page_capacity, "</p><p>RX offset: 0x");
        page_append_hex(debug.rx_offset, 8U);
        str_append(g_page, g_page_capacity, "  Last RX status: 0x");
        page_append_hex(debug.last_rx_status, 4U);
        str_append(g_page, g_page_capacity, "  Last RX length: ");
        page_append_u32(debug.last_rx_length);
        str_append(g_page, g_page_capacity, "</p><p>RX errors: ");
        page_append_u32(debug.rx_errors);
        str_append(g_page, g_page_capacity, "  RX overflows: ");
        page_append_u32(debug.rx_overflows);
        str_append(g_page, g_page_capacity, "</p>");
    }
    str_append(g_page, g_page_capacity, "<hr><p>Use Up/Down to scroll and Reload to retry.</p></body></html>");

    g_page_length = str_len(g_page);
    str_copy(g_url, url ? url : "", sizeof(g_url));
    str_copy(g_address, url ? url : "", sizeof(g_address));
    g_address_cursor = str_len(g_address);
    parse_page(api);
    g_status[0] = 0;
    str_append(g_status, sizeof(g_status), "Request failed: ");
    {
        char code[12];
        usize n = 0U;
        u32 value = error < 0 ? (u32)(-(error + 1)) + 1U : (u32)error;
        if (error < 0) str_append(g_status, sizeof(g_status), "-");
        if (value == 0U) code[n++] = '0';
        while (value > 0U && n < sizeof(code)) {
            code[n++] = (char)('0' + value % 10U);
            value /= 10U;
        }
        while (n > 0U) {
            char one[2] = {code[--n], 0};
            str_append(g_status, sizeof(g_status), one);
        }
    }
    str_append(g_status, sizeof(g_status), " - ");
    str_append(g_status, sizeof(g_status), request_error_name(error));
    g_status_color = 196;
}

static int is_google_url(const char* url) {
    const char* host;
    const char* end;
    const char* p;
    const char* scheme;
    if (!url) return 0;
    scheme = ci_find(url, "://");
    host = scheme ? scheme + 3 : url;
    end = host;
    while (*end && *end != '/' && *end != '?' && *end != '#' && *end != ':') end++;
    for (p = host; p + 7U <= end; p++) {
        if ((p == host || p[-1] == '.') && ci_char(p[0], 'g') &&
            ci_char(p[1], 'o') && ci_char(p[2], 'o') &&
            ci_char(p[3], 'g') && ci_char(p[4], 'l') &&
            ci_char(p[5], 'e') && p[6] == '.') return 1;
    }
    return 0;
}

static int url_has_parameter(const char* url, const char* name) {
    const char* p = url;
    usize length = str_len(name);
    while (p && *p) {
        if (*p == '?' || *p == '&') {
            usize i = 0U;
            while (i < length && p[1 + i] && ci_char(p[1 + i], name[i])) i++;
            if (i == length && p[1 + length] == '=') return 1;
        }
        p++;
    }
    return 0;
}

static void append_url_parameter(char* url, usize cap,
                                 const char* name, const char* value) {
    str_append(url, cap, ci_find(url, "?") ? "&" : "?");
    str_append(url, cap, name);
    str_append(url, cap, "=");
    str_append(url, cap, value);
}

static void apply_site_compatibility(char* url, usize cap) {
    static const char http_wiki[] = "http://wikipedia.org";
    static const char https_wiki[] = "https://wikipedia.org";
    const char* wiki_prefix = 0;
    const char* wiki_replacement = 0;
    usize prefix_length = 0U;
    if (ci_starts(url, http_wiki)) {
        wiki_prefix = http_wiki;
        wiki_replacement = "http://www.wikipedia.org";
    } else if (ci_starts(url, https_wiki)) {
        wiki_prefix = https_wiki;
        wiki_replacement = "https://www.wikipedia.org";
    }
    if (wiki_prefix) {
        char original[BROWSER_URL_MAX];
        prefix_length = str_len(wiki_prefix);
        if (url[prefix_length] == 0 || url[prefix_length] == '/' ||
            url[prefix_length] == '?' || url[prefix_length] == '#') {
            str_copy(original, url, sizeof(original));
            str_copy(url, wiki_replacement, cap);
            str_append(url, cap, original + prefix_length);
        }
    }
    if (is_google_url(url)) {
        if (!url_has_parameter(url, "hl")) append_url_parameter(url, cap, "hl", "en");
        if (!url_has_parameter(url, "gbv")) append_url_parameter(url, cap, "gbv", "1");
    }
}

static int find_meta_refresh(char* out, usize cap) {
    usize at = 0U;
    char tag[768];
    char name[24];
    char equiv[32];
    char content[640];
    char decoded[BROWSER_URL_MAX];
    int closing;

    if (!out || cap == 0U || !g_page) return 0;
    out[0] = 0;
    while (at < g_page_length) {
        usize end;
        usize length;
        const char* target;
        const char* target_end;
        if (g_page[at++] != '<') continue;
        end = at;
        while (end < g_page_length && g_page[end] != '>') end++;
        if (end >= g_page_length) break;
        length = end - at;
        if (length >= sizeof(tag)) length = sizeof(tag) - 1U;
        {
            usize i;
            for (i = 0U; i < length; i++) tag[i] = g_page[at + i];
            tag[length] = 0;
        }
        at = end + 1U;
        tag_name(tag, name, sizeof(name), &closing);
        if (closing || !ci_equal(name, "meta")) continue;
        equiv[0] = 0;
        content[0] = 0;
        if (!attr_value(tag, "http-equiv", equiv, sizeof(equiv)) ||
            !ci_equal(equiv, "refresh") ||
            !attr_value(tag, "content", content, sizeof(content))) continue;
        target = ci_find(content, "url");
        if (!target) continue;
        target += 3;
        while (html_space(*target)) target++;
        if (*target != '=') continue;
        target++;
        while (html_space(*target)) target++;
        if (*target == '\'' || *target == '"') {
            char quote = *target++;
            target_end = target;
            while (*target_end && *target_end != quote) target_end++;
        } else {
            target_end = target + str_len(target);
            while (target_end > target &&
                   (html_space(target_end[-1]) || target_end[-1] == ';')) {
                target_end--;
            }
        }
        if (target_end <= target) continue;
        decode_entities(decoded, sizeof(decoded), target,
                        (usize)(target_end - target));
        if (!decoded[0]) continue;
        absolute_url(decoded, out, cap);
        return out[0] != 0;
    }
    return 0;
}

static void show_loading_page(const struct KernelApi* api, const char* url,
                              const char* operation) {
    struct BrowserStyle style;
    browser_js_stop();
    browser_css_clear();
    if (!g_ui_canvas || !g_ui_wx || !g_ui_wy || !g_ui_ww || !g_ui_wh ||
        !g_ui_mouse_x || !g_ui_mouse_y) return;
    clear_images(api);
    if (g_dom_ready) {
        browser_dom_destroy(&g_document);
        g_dom_ready = 0;
    }
    reset_page_layout();
    str_copy(g_page_title, "Loading...", sizeof(g_page_title));
    str_copy(g_status, operation ? operation : "Loading...", sizeof(g_status));
    g_status_color = 214;
    g_page_background = 231;
    style_default(&style);
    style.foreground = 25;
    style.background = 231;
    style.bold = 1;
    put_text(operation ? operation : "Loading...", &style);
    new_line();
    style.foreground = 240;
    style.bold = 0;
    put_text(url, &style);
    draw_browser(g_ui_canvas, *g_ui_wx, *g_ui_wy, *g_ui_ww, *g_ui_wh,
                 *g_ui_mouse_x, *g_ui_mouse_y);
    gui_present(g_ui_canvas);
}

static int load_page_internal(const struct KernelApi* api, const char* url,
                              const char* method, const char* content_type,
                              const void* body, usize body_length,
                              int meta_redirects) {
    char normalized[BROWSER_URL_MAX];
    char request_url[BROWSER_URL_MAX];
    char next_url[BROWSER_URL_MAX];
    char last_location[BROWSER_URL_MAX];
    char active_method[8];
    int handle;
    int result;
    int last_status = 0;
    int restricted_redirects=0;
    int final_unverified=0;
    struct HttpTlsPolicy navigation_policy={0};
    usize redirects = 0U;
    const char* active_content_type = content_type;
    const void* active_body = body;
    usize active_body_length = body_length;
    http_request_alloc_t request;
    http_request_body_alloc_t body_request;
    http_request_ex_alloc_t request_ex;
    http_response_free_t response_free;
    usize length;
    g_http_loader_error = 0;
    if (!api) {
        render_request_error(api, url, -5, "Kernel library API");
        return -1;
    }
    browser_tls_discard(api,&browser_tls);browser_tls.security=BROWSER_TLS_UNKNOWN;
    if (ci_starts(url, "http://") || ci_starts(url, "https://") ||
        ci_starts(url, "file://")) {
        str_copy(normalized, url, sizeof(normalized));
    } else {
        str_copy(normalized, "http://", sizeof(normalized));
        str_append(normalized, sizeof(normalized), url);
    }
    apply_site_compatibility(normalized, sizeof(normalized));
    const struct HttpTlsPolicy* approved=meta_redirects?
        browser_tls_resource(&browser_tls,g_url,normalized):browser_tls_request(&browser_tls,normalized,0,0);
    if(approved)navigation_policy=*approved;
    browser_tabs_record(normalized,meta_redirects!=0);
    str_copy(request_url, normalized, sizeof(request_url));
    str_copy(active_method, method ? method : "GET", sizeof(active_method));
    last_location[0] = 0;
    show_loading_page(api, normalized,
                      method && ci_equal(method, "POST") ?
                      "Submitting form..." : "Loading...");
    if (ci_starts(normalized, "file://")) {
        response_init(&g_response);
        result = read_local_response(api, normalized,
                                     BROWSER_VIDEO_RESOURCE_MAX, &g_response);
        if (result != 0) {
            render_request_error(api, normalized, result, "Reading local file");
            return -1;
        }
        g_page = g_response.body;
        g_page_capacity = g_response.body_capacity;
        g_page_length = g_response.body_length;
        str_copy(g_url, normalized, sizeof(g_url));
        str_copy(g_address, normalized, sizeof(g_address));
        g_address_cursor = str_len(g_address);
        {
            char meta_url[BROWSER_URL_MAX];
            if (find_meta_refresh(meta_url, sizeof(meta_url))) {
                local_response_free(api, &g_response);
                g_page = g_error_page;
                g_page_capacity = BROWSER_ERROR_PAGE_MAX;
                g_page_length = 0U;
                if (meta_redirects >= 5) {
                    render_request_error(api, normalized, -4,
                                         "HTML meta-refresh redirect limit");
                    return -1;
                }
                return load_page_internal(api, meta_url, "GET", 0, 0, 0U,
                                          meta_redirects + 1);
            }
        }
        g_media_api = api;
        g_media_response_free = local_response_free;
        parse_page(api);
        g_media_api = 0;
        g_media_response_free = 0;
        str_copy(g_status, "Local file", sizeof(g_status));
        g_status_color = 34U;
        local_response_free(api, &g_response);
        g_page = g_error_page;
        g_page_capacity = BROWSER_ERROR_PAGE_MAX;
        g_page_length = 0U;
        browser_js_start(api);
        return 0;
    }
    if (!api->lib_open || !api->lib_get_export || !api->lib_close) {
        render_request_error(api, normalized, -5, "Kernel library API");
        return -1;
    }
    g_http_loader_error=0;
    handle = api->lib_open("/SDOS/LIBS/NET/HTTP/CLIENT.LIB");
    if (handle <= 0) handle = api->lib_open("/SDOS/LIBS/NET/HTTP.LIB");
    if (handle <= 0) {
        g_http_loader_error=handle;
        render_request_error(api, normalized, -5, "Loading HTTP/CLIENT.LIB");
        return -1;
    }
    request = (http_request_alloc_t)api->lib_get_export(handle, "http_request_alloc");
    body_request = (http_request_body_alloc_t)
                   api->lib_get_export(handle, "http_request_body_alloc");
    request_ex = (http_request_ex_alloc_t)
                 api->lib_get_export(handle, "http_request_ex_alloc");
    response_free = (http_response_free_t)api->lib_get_export(handle, "http_response_free");
    if (!request || !body_request || !request_ex || !response_free) {
        api->lib_close(handle);
        render_request_error(api, normalized, -5, "Resolving dynamic HTTP exports");
        return -1;
    }
    for (;;) {
        char cookie_header[4096];
        g_response.status = 0;
        g_response.error = 0;
        g_response.body_length = 0;
        g_response.redirects = redirects;
        g_response.location[0] = 0;
        g_response.final_url[0] = 0;
        g_response.body = 0;
        g_response.body_capacity = 0U;
        g_response.body_owned = 0;
        g_response.headers = 0;
        g_response.headers_length = 0U;
        g_response.headers_capacity = 0U;
        g_response.headers_owned = 0;
        (void)browser_request_headers(request_url, 1, cookie_header,
                                           sizeof(cookie_header));
        const struct HttpTlsPolicy* policy=navigation_policy.flags?&navigation_policy:0;
        final_unverified=policy!=0;
        if(policy)restricted_redirects=1;
        result = browser_http_policy(api, request_ex, active_method, request_url,
                            active_content_type, active_body, active_body_length,
                            cookie_header, 0,
                            &g_response, policy);
        if (result != 0) {
            if (redirects > 0U) {
                g_response.status = last_status;
                str_copy(g_response.location, last_location,
                         sizeof(g_response.location));
                g_response.redirects = redirects;
            }
            response_free(api, &g_response);
            api->lib_close(handle);
            if(browser_tls_warn(&browser_tls,request_url,result,!ci_equal(active_method,"GET"))&&
                !browser_tls_hold(api,&browser_tls,request_url,active_method,active_content_type,active_body,active_body_length))
                browser_tls.warning=0;
            render_request_error(api, request_url,
                                 g_response.error != 0 ? g_response.error : result,
                                 "HTTP request / redirects");
            return -1;
        }
        if (g_response.headers && g_response.headers_length) {
            (void)browser_cookies_store_response(
                api, request_url, g_response.headers, g_response.headers_length);
        }
        if (!(g_response.status == 301 || g_response.status == 302 ||
              g_response.status == 303 || g_response.status == 307 ||
              g_response.status == 308) || !g_response.location[0]) break;
        if (redirects >= 8U) {
            g_response.error = -6;
            response_free(api, &g_response);
            api->lib_close(handle);
            render_request_error(api, request_url, -6,
                                 "HTTP redirect limit");
            return -1;
        }
        absolute_url_from(request_url, g_response.location,
                          next_url, sizeof(next_url));
        apply_site_compatibility(next_url, sizeof(next_url));
        if(restricted_redirects&&!ci_starts(next_url,"https://")) {
            response_free(api,&g_response);api->lib_close(handle);
            render_request_error(api,next_url,-2,"HTTPS exception: insecure redirect blocked");
            return -1;
        }
        if (!next_url[0]) {
            g_response.error = -2;
            response_free(api, &g_response);
            api->lib_close(handle);
            render_request_error(api, request_url, -2,
                                 "Resolving redirect URL");
            return -1;
        }
        last_status = g_response.status;
        str_copy(last_location, g_response.location, sizeof(last_location));
        if (g_response.status == 301 || g_response.status == 302 ||
            g_response.status == 303) {
            str_copy(active_method, "GET", sizeof(active_method));
            active_content_type = 0;
            active_body = 0;
            active_body_length = 0U;
        }
        if(!browser_tls_same_origin(request_url,next_url)) {
            navigation_policy.flags=0;
            if(restricted_redirects&&!ci_equal(active_method,"GET")) {
                response_free(api,&g_response);api->lib_close(handle);
                render_request_error(api,next_url,-2,"Cross-origin form redirect blocked");return -1;
            }
        }
        response_free(api, &g_response);
        str_copy(request_url, next_url, sizeof(request_url));
        redirects++;
    }
    g_response.redirects = redirects;
    str_copy(g_response.final_url, request_url, sizeof(g_response.final_url));
    g_page = g_response.body;
    g_page_capacity = g_response.body_capacity;
    length = g_response.body_length;
    if (length == 0U) length = str_len(g_page);
    if (length >= g_page_capacity) length = g_page_capacity - 1U;
    g_page[length] = 0;
    g_page_length = length;
    str_copy(g_url, g_response.final_url[0] ? g_response.final_url : normalized,
             sizeof(g_url));
    str_copy(g_address, g_url, sizeof(g_address));
    browser_tls.security=ci_starts(g_url,"https://")?
        (final_unverified?BROWSER_TLS_UNVERIFIED:BROWSER_TLS_VERIFIED):BROWSER_TLS_HTTP;
    g_address_cursor = str_len(g_address);
    {
        char meta_url[BROWSER_URL_MAX];
        if (find_meta_refresh(meta_url, sizeof(meta_url))) {
            response_free(api, &g_response);
            api->lib_close(handle);
            g_page = g_error_page;
            g_page_capacity = BROWSER_ERROR_PAGE_MAX;
            g_page_length = 0U;
            if (meta_redirects >= 5) {
                render_request_error(api, normalized, -4,
                                     "HTML meta-refresh redirect limit");
                return -1;
            }
            return load_page_internal(api, meta_url, "GET", 0, 0, 0U,
                                      meta_redirects + 1);
        }
    }
    g_media_api = api;
    g_media_request = request;
    g_media_request_ex = request_ex;
    g_media_response_free = response_free;
    parse_page(api);
    g_media_api = 0;
    g_media_request = 0;
    g_media_request_ex = 0;
    g_media_response_free = 0;
    g_status[0] = 0;
    str_append(g_status, sizeof(g_status), "HTTP ");
    {
        char digits[12];
        usize n = 0;
        u32 value = (u32)g_response.status;
        if (value == 0U) digits[n++] = '0';
        while (value > 0U && n < sizeof(digits)) {
            digits[n++] = (char)('0' + value % 10U);
            value /= 10U;
        }
        while (n > 0U) {
            char one[2];
            one[0] = digits[--n];
            one[1] = 0;
            str_append(g_status, sizeof(g_status), one);
        }
    }
    str_append(g_status, sizeof(g_status), "  ");
    if (g_response.status >= 200 && g_response.status < 300) g_status_color = 34;
    else if (g_response.status >= 300 && g_response.status < 400) g_status_color = 214;
    else g_status_color = 196;
    if(final_unverified) {
        str_copy(g_status,"UNVERIFIED HTTPS - full use approved for this origin in this tab",sizeof(g_status));
        g_status_color=196;
    }
    response_free(api, &g_response);
    api->lib_close(handle);
    g_page = g_error_page;
    g_page_capacity = BROWSER_ERROR_PAGE_MAX;
    g_page_length = 0U;
    browser_js_start(api);
    return 0;
}

static int load_page(const struct KernelApi* api, const char* url) {
    return load_page_internal(api, url, "GET", 0, 0, 0U, 0);
}
static int browser_tls_retry_pending(const struct KernelApi* api) {
    struct BrowserTlsRetry* r=browser_tls.retry;
    struct HttpTlsPolicy origin;
    if(!r||!browser_tls_origin(r->url,&origin)||
       !http_tls_policy_matches(&browser_tls.pending,origin.host,origin.port)||!browser_tls_continue(&browser_tls))return -1;
    browser_tls.retry=0;
    int rc=load_page_internal(api,r->url,r->method,r->type[0]?r->type:0,
        r->length?r->body:0,r->length,0);
    browser_tls_retry_free(api,r);return rc;
}

static int open_media_http(const struct KernelApi* api, int* out_handle) {
    int handle;
    if (!api || !api->lib_open || !api->lib_get_export || !api->lib_close) return 0;
    handle = api->lib_open("/SDOS/LIBS/NET/HTTP/CLIENT.LIB");
    if (handle <= 0) handle = api->lib_open("/SDOS/LIBS/NET/HTTP.LIB");
    if (handle <= 0) return 0;
    g_media_request = (http_request_alloc_t)
        api->lib_get_export(handle, "http_request_alloc");
    g_media_request_ex = (http_request_ex_alloc_t)
        api->lib_get_export(handle, "http_request_ex_alloc");
    g_media_stream_request=(http_request_stream_t)api->lib_get_export(handle,"http_request_stream");
    g_media_stream_available=g_media_stream_request!=0;
    g_media_response_free = (http_response_free_t)
        api->lib_get_export(handle, "http_response_free");
    if (!g_media_request || !g_media_request_ex || !g_media_response_free) {
        api->lib_close(handle);
        g_media_stream_request=0;g_media_stream_available=0;
        g_media_request = 0;
        g_media_request_ex = 0;
        g_media_response_free = 0;
        return 0;
    }
    g_media_api = api;
    *out_handle = handle;
    return 1;
}

static void close_media_http(const struct KernelApi* api, int handle) {
    g_media_stream_request=0;
    g_media_api = 0;
    g_media_request = 0;
    g_media_request_ex = 0;
    g_media_response_free = 0;
    if (api && api->lib_close) api->lib_close(handle);
}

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

static void append_usize_text(char* text, usize capacity, usize value) {
    char digits[16];
    usize count = 0U;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value && count < sizeof(digits));
    while (count) {
        char one[2];
        one[0] = digits[--count];
        one[1] = 0;
        str_append(text, capacity, one);
    }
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
static int g_media_progress_dirty;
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
    (void)browser_request_headers(image->media_url,1,headers,sizeof(headers));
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
    (void)browser_request_headers(image->media_url, 1, request_headers,
                                       sizeof(request_headers));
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

static int image_data_is_svg(const char* data, usize size) {
    usize i = 0U;
    if (!data) return 0;
    while (i < size && html_space(data[i])) i++;
    if (i + 4U < size && ci_starts(data + i, "<svg")) return 1;
    if (i + 5U < size && ci_starts(data + i, "<?xml")) {
        return ci_find(data + i, "<svg") != 0;
    }
    return 0;
}

static int image_data_is_webp(const u8* data, usize size) {
    return size >= 12U && data[0] == 'R' && data[1] == 'I' &&
           data[2] == 'F' && data[3] == 'F' && data[8] == 'W' &&
           data[9] == 'E' && data[10] == 'B' && data[11] == 'P';
}

static int image_data_is_avif(const u8* data, usize size) {
    return size >= 12U && data[4] == 'f' && data[5] == 't' &&
           data[6] == 'y' && data[7] == 'p' &&
           ((data[8] == 'a' && data[9] == 'v' && data[10] == 'i' && data[11] == 'f') ||
            (data[8] == 'a' && data[9] == 'v' && data[10] == 'i' && data[11] == 's'));
}

static void load_pending_image(const struct KernelApi* api,
                               struct BrowserImage* image) {
    struct HttpResponse response;
    char resolved[BROWSER_URL_MAX];
    int handle;
    int result;
    int unsupported_format = 0;
    if (!image || image->state != BROWSER_IMAGE_PENDING || !image->url[0]) return;
    image->state = BROWSER_IMAGE_FAILED;
    str_copy(g_status, "Loading one image...", sizeof(g_status));
    g_status_color = 214U;
    handle = -1;
    if (ci_starts(image->url, "file://")) {
        g_media_api = api;
        g_media_response_free = local_response_free;
    } else {
        if (!open_media_http(api, &handle)) {
            str_copy(g_status, "Image load failed: HTTP.LIB unavailable.", sizeof(g_status));
            g_status_color = 196U;
            return;
        }
    }
    result = fetch_resource_from(image->url, image->url,
                                 BROWSER_IMAGE_RESOURCE_MAX, &response,
                                 resolved, sizeof(resolved));
    if (result != 0) {
        if (handle >= 0) close_media_http(api, handle);
        else { g_media_api = 0; g_media_response_free = 0; }
        str_copy(g_status, "Image request failed; continuing page.", sizeof(g_status));
        g_status_color = 196U;
        return;
    }
    if (image_data_is_svg(response.body, response.body_length)) {
        result = decode_external_svg(api, image, response.body, response.body_length);
    } else if (image_data_is_webp((const u8*)response.body, response.body_length)) {
        result = -2;
        unsupported_format = 1;
        str_copy(g_status, "WEBP image skipped: decoder not installed.", sizeof(g_status));
    } else if (image_data_is_avif((const u8*)response.body, response.body_length)) {
        result = -2;
        unsupported_format = 1;
        str_copy(g_status, "AVIF image skipped: decoder not installed.", sizeof(g_status));
    } else {
        result = decode_loaded_image(api, image, (const u8*)response.body,
                                     response.body_length);
    }
    g_media_response_free(api, &response);
    if (handle >= 0) close_media_http(api, handle);
    else { g_media_api = 0; g_media_response_free = 0; }
    if (result == 0) {
        image->state = BROWSER_IMAGE_READY;
        str_copy(g_status, image->animated && image->animation.frame_count > 1U ?
                 "Animated GIF loaded." : "Image loaded.", sizeof(g_status));
        g_status_color = 34U;
    } else {
        image->state = BROWSER_IMAGE_FAILED;
        if (!unsupported_format) {
            str_copy(g_status, "Unsupported or damaged image; continuing page.",
                     sizeof(g_status));
        }
        g_status_color = 196U;
    }
}

static int process_next_visible_image(const struct KernelApi* api,
                                      usize scroll, int visible_lines) {
    usize i;
    int first = scroll > 4U ? (int)(scroll - 4U) : 0;
    int last = (int)scroll + visible_lines + 12;
    int urgent_media=0;
    for(i=0;i<g_image_count;i++) {
        struct BrowserImage* image=&g_images[i];
        /* Keep page-image downloads and other autoplay videos from starting
           blocking HTTP/TLS work while a RAM-resident movie is playing. */
        if(image->media_download_all && image->video_loaded &&
           (image->video_playing || image->media_range_state!=2) &&
           !image->video_error)urgent_media=1;
        if(image->video && !image->audio && image->video_playing && !image->video_error &&
           image->media_range_state!=2 && (!image->video_loaded ||
           media_buffer_lead_seconds(image)<BROWSER_MEDIA_TARGET_SECONDS))urgent_media=1;
    }
    for (i = 0U; i < g_image_count; i++) {
        int bottom = g_images[i].line + (g_images[i].box_height + 8) / 9;
        if (!urgent_media && g_images[i].state == BROWSER_IMAGE_PENDING &&
            bottom >= first && g_images[i].line <= last) {
            load_pending_image(api, &g_images[i]);
            return 1;
        }
    }
    for (i = 0U; i < g_image_count; i++) {
        if (g_images[i].video && (g_images[i].video_playing ||
            (g_images[i].media_download_all && g_images[i].video_loaded && g_images[i].media_range_state!=2)) &&
            !g_images[i].video_error) {
            if (g_images[i].audio) {
                if (!g_images[i].video_loaded) {
                    (void)load_audio_resource(api, &g_images[i]);
                }
            } else {
                if (!g_images[i].video_loaded) {
                    (void)load_video_resource(api, &g_images[i]);
                } else if (g_images[i].media_range_state != 2) {
                    int download_result;
                    /* TLS setup and disk-backed library loading cannot yield
                       at every instruction. Queue the available audio first,
                       rather than entering a handshake with one AAC batch. */
                    struct BrowserImage* playing=&g_images[i];
                    if(!playing->media_download_all && playing->video_has_audio && api->audio_buffered_frames &&
                       api->audio_writable_frames && api->audio_writable_frames()>=1024U &&
                       api->audio_buffered_frames()+1024U<playing->audio_info.sample_rate*BROWSER_AUDIO_QUEUE_SECONDS &&
                       playing->audio_sample<playing->media_audio_samples) {
                        refill_video_audio(api,playing);
                        return 1;
                    }
                    /* Keep filling the cache while playing, even with ample
                       lead, so later network stalls can use the entire movie. */
                    download_result = download_media_step(api, &g_images[i]);
                    if (download_result == -2) {
                        str_copy(g_status, "Video chunk failed; retrying...",
                                 sizeof(g_status));
                        g_status_color = 214U;
                    } else if (download_result < 0) {
                        g_images[i].video_error = 1;
                        g_images[i].video_playing = 0;
                        if(playing->video_has_audio && api->audio_stop)api->audio_stop();
                        media_error_status(playing);
                        g_status_color = 196U;
                    } else {
                        refresh_mp4_stream_metadata(&g_images[i]);
                        configure_media_range(&g_images[i]);
                        if(playing->media_range_state==2) {
                            str_copy(g_status,"Video fully downloaded; playback from RAM.",sizeof(g_status));
                            g_status_color=34U;
                        }
                    }
                } else {
                    continue;
                }
            }
            return 1;
        }
    }
    return 0;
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

static void advance_animated_images(void) {
    usize i;
    for (i = 0U; i < g_image_count; i++) {
        struct BrowserImage* image = &g_images[i];
        usize frame_pixels;
        u32 delay_frames;
        if (image->state != BROWSER_IMAGE_READY || !image->animated ||
            image->animation.frame_count < 2U) continue;
        delay_frames = (image->animation.delay_cs[image->animation_frame] + 9U) / 10U;
        if (delay_frames < 1U) delay_frames = 1U;
        if (++image->animation_ticks < delay_frames) continue;
        image->animation_ticks = 0U;
        image->animation_frame++;
        if (image->animation_frame >= image->animation.frame_count) {
            image->animation_frame = 0U;
        }
        frame_pixels = (usize)image->animation.width * image->animation.height;
        image->bitmap.pixels = image->animation.pixels +
                               frame_pixels * image->animation_frame;
        image->bitmap.alpha = image->animation.alpha +
                              frame_pixels * image->animation_frame;
        browser_paint_invalidate(1);
    }
}

static int query_append(char* out, usize cap, char c) {
    static const char hex[] = "0123456789ABCDEF";
    char encoded[4];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
        encoded[0] = c;
        encoded[1] = 0;
    } else if (c == ' ') {
        encoded[0] = '+';
        encoded[1] = 0;
    } else {
        encoded[0] = '%';
        encoded[1] = hex[((u8)c >> 4) & 0x0F];
        encoded[2] = hex[(u8)c & 0x0F];
        encoded[3] = 0;
    }
    if (str_len(out) + str_len(encoded) + 1U > cap) return 0;
    str_append(out, cap, encoded);
    return 1;
}

static int append_form_text(char* out, usize cap, const char* text) {
    usize i;
    for (i = 0U; text && text[i]; i++) {
        if (!query_append(out, cap, text[i])) return 0;
    }
    return 1;
}

static void submit_form(const struct KernelApi* api, int form_id,
                        int submit_field) {
    char url[BROWSER_URL_MAX];
    int i;
    int first = 1;
    if (form_id < 0 || form_id >= g_form_count) {
        set_status("No form selected.");
        return;
    }
    absolute_url(g_forms[form_id].action, url, sizeof(url));
    g_form_body[0] = 0;
    for (i = 0; i < (int)g_field_count; i++) {
        if (g_fields[i].form != form_id ||
            (g_fields[i].submit && i != submit_field) ||
            !g_fields[i].name[0]) continue;
        if (!first) str_append(g_form_body, BROWSER_FORM_BODY_MAX, "&");
        first = 0;
        if (!append_form_text(g_form_body, BROWSER_FORM_BODY_MAX, g_fields[i].name)) {
            set_status("Form data is too large.");
            return;
        }
        str_append(g_form_body, BROWSER_FORM_BODY_MAX, "=");
        if (is_google_url(url) && ci_equal(g_fields[i].name, "hl")) {
            if (!append_form_text(g_form_body, BROWSER_FORM_BODY_MAX, "en")) return;
        } else if (!append_form_text(g_form_body, BROWSER_FORM_BODY_MAX,
                                     g_fields[i].value)) {
            set_status("Form data is too large.");
            return;
        }
    }
    g_active_field = -1;
    if (ci_equal(g_forms[form_id].method, "POST")) {
        if (!ci_starts(g_forms[form_id].enctype,
                       "application/x-www-form-urlencoded")) {
            set_status("Only URL-encoded POST forms are supported.");
            return;
        }
        load_page_internal(api, url, "POST",
                           "application/x-www-form-urlencoded",
                           g_form_body, str_len(g_form_body), 0);
    } else {
        if (g_form_body[0]) {
            str_append(url, sizeof(url), ci_find(url, "?") ? "&" : "?");
            if (str_len(url) + str_len(g_form_body) + 1U > sizeof(url)) {
                set_status("GET form URL is too large.");
                return;
            }
            str_append(url, sizeof(url), g_form_body);
        }
        load_page(api, url);
    }
}

static int hit_link(int line, usize column) {
    usize i;
    for (i = 0; i < g_link_count; i++) {
        const struct BrowserLink* link = &g_links[i];
        if (line < link->start_line || line > link->end_line) continue;
        if (link->start_line == link->end_line &&
            (column < link->start || column > link->end)) continue;
        if (line == link->start_line && column < link->start) continue;
        if (line == link->end_line && column > link->end) continue;
        return (int)i;
    }
    return -1;
}

static usize field_display_offset(const struct BrowserField* field);

static int hit_field(int line, usize column) {
    usize i;
    for (i = 0; i < g_field_count; i++) {
        int first_line = g_fields[i].line;
        int last_line = first_line + (int)g_fields[i].height;
        if (!g_fields[i].hidden && line >= first_line && line < last_line &&
            column >= g_fields[i].start &&
            column < g_fields[i].start + g_fields[i].width) return (int)i;
    }
    return -1;
}

static void field_place_cursor(struct BrowserField* field, int line, usize column) {
    usize interior;
    usize position;
    usize length;
    if (!field || field->hidden || field->submit || field->width < 3U) return;
    interior = field->width - 2U;
    if (column <= field->start) {
        position = 0U;
    } else {
        usize row = line > field->line ? (usize)(line - field->line) : 0U;
        usize col = column - field->start - 1U;
        if (col >= interior) col = interior - 1U;
        position = field_display_offset(field) + row * interior + col;
    }
    length = str_len(field->value);
    field->cursor = position < length ? position : length;
}

static int browser_line_x(int content_x, int content_w, usize line_index) {
    struct BrowserLine* line = &g_lines[line_index];
    int available = content_w - line->indent_px;
    if(line->content_width>0&&line->content_width<available)available=line->content_width;
    int x = content_x + line->indent_px;
    if (available < 8) available = 8;
    int scale=line->font_scale>0?line->font_scale:1;
    if (line->align == 1) x += (available - (int)line->length * 8*scale) / 2;
    if (line->align == 2) x += available - (int)line->length * 8*scale;
    return x < content_x ? content_x : x;
}

static usize field_display_offset(const struct BrowserField* field) {
    usize interior;
    usize visible;
    if (!field || field->width < 3U || field->height == 0U) return 0U;
    interior = field->width - 2U;
    visible = interior * field->height;
    if (field->cursor >= visible) return field->cursor - visible + 1U;
    return 0U;
}

static void draw_fields(struct GuiCanvas* canvas, int content_x, int content_y,
                        int content_w, int visible_lines) {
    usize i;
    for (i = 0; i < g_field_count; i++) {
        struct BrowserField* field = &g_fields[i];
        if(field->line<g_paint_start||field->line>=g_paint_end)continue;
        usize interior;
        usize offset;
        usize value_len;
        const char* display_value;
        int screen_row;
        int line_x;
        int x;
        int y;
        int w;
        int h;
        if (field->hidden || field->width == 0U || field->height == 0U) continue;
        interior = field->width > 2U ? field->width - 2U : 0U;
        offset = field_display_offset(field);
        value_len = str_len(field->value);
        display_value = field->value;
        if (field->select && field->option_count > 0U &&
            field->selected_option >= field->option_start &&
            field->selected_option < field->option_start + field->option_count) {
            display_value = g_options[field->selected_option].label;
            value_len = str_len(display_value);
            offset = 0U;
        }
        if (value_len == 0U && (int)i != g_active_field && field->placeholder[0]) {
            display_value = field->placeholder;
            value_len = str_len(display_value);
            offset = 0U;
        }
        screen_row = field->line - (int)g_scroll;
        line_x = browser_line_x(content_x, content_w, (usize)field->line);
        x = line_x + (int)field->start * 8;
        y = content_y + screen_row * 9;
        w = (int)field->width * 8;
        h=gui_max_int(15,(int)field->height*9);
        const struct BrowserStyle* control=browser_css_field_geometry(field,content_x,content_y,&x,&y,&w,&h);
        if(!control&&(screen_row+(int)field->height<0||screen_row>=visible_lines))continue;
        if(w<=0||h<=0)continue;
        int x0=x,y0=y,x1=x+w,y1=y+h;
        if(control&&!browser_css_clip_field(field,x,y,&x0,&y0,&x1,&y1))continue;
        if(g_field_clip_bottom){y0=gui_max_int(y0,g_field_clip_top);y1=gui_min_int(y1,g_field_clip_bottom);}
        if(!gui_clip_bounds_view(canvas,&x0,&y0,&x1,&y1)||x0>=x1||y0>=y1)continue;
        struct GuiCanvas* destination=canvas;struct GuiCanvas clipped=*canvas;
        gui_clip_rect(&clipped,x0,y0,x1-x0,y1-y0);canvas=&clipped;
        int skinned=control&&(control->box_background||control->border_width);
        int left=control?control->border_width+control->padding_left:4;
        int right=control?control->border_width+control->padding_right:4;
        int top=control?control->border_width+control->padding_top:3;
        int bottom=control?control->border_width+control->padding_bottom:3;
        int text_y=y+top+gui_max_int(0,(h-top-bottom-8)/2);
        u8 foreground=control?control->foreground:0;
        if (field->submit) {
            usize text_length = sdos_utf8_cells(display_value,display_value+value_len);
            int text_x;
            if(!skinned){
            gui_fill_rect(canvas, x, y, w, h, 244);
            gui_fill_rect(canvas, x, y, w, 1, 255);
            gui_fill_rect(canvas, x, y, 1, h, 255);
            gui_fill_rect(canvas, x, y + h-1, w, 1, 240);
            gui_fill_rect(canvas, x + w - 1, y, 1, h, 240);
            }
            text_x=x+left+gui_max_int(0,(w-left-right-(int)text_length*8)/2);
            gui_draw_text(canvas, text_x, text_y, foreground, display_value);
        } else if (field->select) {
            usize col;
            usize maximum = field->width > 4U ? field->width - 4U : 0U;
            gui_fill_rect(canvas, x, y, w, 15, 231);
            gui_fill_rect(canvas, x, y, w, 1, (int)i == g_active_field ? 27 : 255);
            gui_fill_rect(canvas, x, y, 1, 15, (int)i == g_active_field ? 27 : 255);
            gui_fill_rect(canvas, x, y + 14, w, 1, 240);
            gui_fill_rect(canvas, x + w - 1, y, 1, 15, 240);
            gui_fill_rect(canvas, x + w - 15, y + 1, 14, 13, 244);
            gui_draw_char(canvas, x + w - 12, y + 3, 0,
                          g_open_select == (int)i ? '^' : 'v');
            for (col = 0U; col < maximum && col < value_len; col++) {
                gui_draw_char(canvas, x + 4 + (int)col * 8, y + 3, 0,
                              display_value[col]);
            }
        } else {
            usize row;
            if(!skinned){
            gui_fill_rect(canvas, x, y, w, h, 231);
            gui_fill_rect(canvas, x, y, w, 1, (int)i == g_active_field ? 27 : 240);
            gui_fill_rect(canvas, x, y, 1, h, (int)i == g_active_field ? 27 : 240);
            gui_fill_rect(canvas, x, y + h - 1, w, 1, (int)i == g_active_field ? 27 : 250);
            gui_fill_rect(canvas, x + w - 1, y, 1, h, (int)i == g_active_field ? 27 : 250);
            }
            usize rows=field->multiline?field->height:1U;
            int input_y=field->multiline?y+top:text_y;
            for (row = 0U; row < rows; row++) {
                usize col;
                for (col = 0U; col < interior; col++) {
                    usize value_index = offset + row * interior + col;
                    char ch;
                    if (value_index >= value_len) break;
                    ch = field->password && display_value == field->value ? '*' :
                         (display_value[value_index] == '\n' ? ' ' : display_value[value_index]);
                    gui_draw_char(canvas, x + left + (int)col * 8,
                                  input_y + (int)row * 9, foreground, ch);
                }
            }
            if ((int)i == g_active_field && field->cursor >= offset && interior) {
                usize caret = field->cursor - offset;
                usize row = caret / interior;
                usize col = caret % interior;
                if (row < rows) {
                    gui_fill_rect(canvas, x + left + (int)col * 8,
                                  input_y - 1 + (int)row * 9, 1, 10, 25);
                }
            }
        }
        canvas=destination;
    }
    if (g_open_select >= 0 && (usize)g_open_select < g_field_count) {
        struct BrowserField* field = &g_fields[g_open_select];
        usize shown = field->option_count > 8U ? 8U : field->option_count;
        int screen_row = field->line - (int)g_scroll;
        int line_x = browser_line_x(content_x, content_w, (usize)field->line);
        int x = line_x + (int)field->start * 8;
        int y = content_y + screen_row * 9 + 15;
        int w = (int)field->width * 8;
        usize option;
        if (y + (int)shown * 15 > content_y + visible_lines * 9) {
            y = content_y + screen_row * 9 - (int)shown * 15;
        }
        for (option = 0U; option < shown; option++) {
            usize index = field->option_start + option;
            u8 background = index == field->selected_option ? 27U : 231U;
            u8 foreground = index == field->selected_option ? 231U : 0U;
            usize col;
            gui_fill_rect(canvas, x, y + (int)option * 15, w, 15, background);
            gui_fill_rect(canvas, x, y + (int)option * 15, w, 1, 245);
            for (col = 0U; col + 2U < field->width &&
                 g_options[index].label[col]; col++) {
                gui_draw_char(canvas, x + 4 + (int)col * 8,
                              y + (int)option * 15 + 3, foreground,
                              g_options[index].label[col]);
            }
        }
        gui_fill_rect(canvas, x, y, 1, (int)shown * 15, 240);
        gui_fill_rect(canvas, x + w - 1, y, 1, (int)shown * 15, 240);
    }
}

static void select_choose(struct BrowserField* field, usize option_index) {
    if (!field || !field->select || option_index < field->option_start ||
        option_index >= field->option_start + field->option_count) return;
    field->selected_option = option_index;
    str_copy(field->value, g_options[option_index].value, sizeof(field->value));
    field->cursor = str_len(field->value);
}

static int hit_open_select_option(int mouse_x, int mouse_y, int content_x,
                                  int content_y, int content_w,
                                  int visible_lines, usize* out_option) {
    struct BrowserField* field;
    usize shown;
    int screen_row;
    int line_x;
    int x;
    int y;
    int w;
    int row;
    if (g_open_select < 0 || (usize)g_open_select >= g_field_count) return 0;
    field = &g_fields[g_open_select];
    shown = field->option_count > 8U ? 8U : field->option_count;
    screen_row = field->line - (int)g_scroll;
    line_x = browser_line_x(content_x, content_w, (usize)field->line);
    x = line_x + (int)field->start * 8;
    y = content_y + screen_row * 9 + 15;
    w = (int)field->width * 8;
    if (y + (int)shown * 15 > content_y + visible_lines * 9) {
        y = content_y + screen_row * 9 - (int)shown * 15;
    }
    if (mouse_x < x || mouse_x >= x + w || mouse_y < y ||
        mouse_y >= y + (int)shown * 15) return 0;
    row = (mouse_y - y) / 15;
    *out_option = field->option_start + (usize)row;
    return 1;
}

static usize browser_max_scroll(int visible_lines) {
    usize lines=g_normal_lines?g_normal_lines:g_line_count;
    if(g_js_scroll_lines>lines)lines=g_js_scroll_lines;
    if (visible_lines < 1 || lines <= (usize)visible_lines) return 0U;
    return lines - (usize)visible_lines;
}

static void scrollbar_geometry(int wy, int wh, int visible_lines,
                               int* out_track_y, int* out_track_h,
                               int* out_thumb_y, int* out_thumb_h) {
    int content_y = wy + 47 + browser_tab_row_height;
    int content_h = wh - 58 - browser_tab_row_height;
    int track_y = content_y + 11;
    int track_h = content_h - 22;
    int thumb_h = track_h;
    int thumb_y = track_y;
    usize max_scroll = browser_max_scroll(visible_lines);
    if (track_h < 1) track_h = 1;
    if (max_scroll > 0U) {
        thumb_h = (int)(((usize)track_h * (usize)visible_lines) / g_line_count);
        if (thumb_h < 12) thumb_h = 12;
        if (thumb_h > track_h) thumb_h = track_h;
        thumb_y = track_y + (int)((g_scroll * (usize)(track_h - thumb_h)) / max_scroll);
    }
    *out_track_y = track_y;
    *out_track_h = track_h;
    *out_thumb_y = thumb_y;
    *out_thumb_h = thumb_h;
}

static void browser_tls_lock(struct GuiCanvas* canvas,int x,int y) {
    int state=css_same(g_address,g_url)?browser_tls.security:BROWSER_TLS_UNKNOWN;
    if(state==BROWSER_TLS_UNKNOWN)return;
    int color=state==BROWSER_TLS_VERIFIED?34:state==BROWSER_TLS_HTTP?231:196;
    gui_fill_rect(canvas,x,y,18,16,238);
    gui_fill_rect(canvas,x+4,y+3,2,5,color);
    gui_fill_rect(canvas,x+10,y+3,2,5,color);
    gui_fill_rect(canvas,x+4,y+2,8,2,color);
    gui_fill_rect(canvas,x+3,y+7,10,7,color);
    gui_fill_rect(canvas,x+7,y+9,2,3,238);
    if(state!=BROWSER_TLS_VERIFIED)for(int i=0;i<14;i++){
        gui_fill_rect(canvas,x+1+i,y+14-i,2,2,238);
        gui_fill_rect(canvas,x+1+i,y+13-i,1,1,color);
    }
}
static void draw_address_bar(struct GuiCanvas* canvas, int x, int y, int w) {
    usize length = str_len(g_address);
    usize columns = w > 28 ? (usize)((w - 28) / 8) : 1U;
    usize offset = 0U;
    usize i;
    if (columns < 1U) columns = 1U;
    if (g_address_cursor > length) g_address_cursor = length;
    if (g_address_cursor >= columns) offset = g_address_cursor - columns + 1U;
    gui_fill_rect(canvas, x, y, w, 16, 255);
    gui_fill_rect(canvas, x, y + 15, w, 1, 240);
    browser_tls_lock(canvas,x,y);
    for (i = 0U; i < columns && offset + i < length; i++) {
        gui_draw_char(canvas, x + 24 + (int)i * 8, y + 4, 0, g_address[offset + i]);
    }
    if (g_address_focus && g_address_cursor >= offset &&
        g_address_cursor - offset < columns) {
        int caret_x = x + 24 + (int)(g_address_cursor - offset) * 8;
        gui_fill_rect(canvas, caret_x, y + 3, 1, 10, 25);
    }
}

static void video_time_text(const struct BrowserImage* image, char out[12]) {
    u32 current = 0U;
    u32 total = 0U;
    if (image && image->video_info.timescale != 0U) {
        current = image->video_position / image->video_info.timescale;
        total = image->video_info.duration / image->video_info.timescale;
    }
    if (current > 5999U) current = 5999U;
    if (total > 5999U) total = 5999U;
    out[0] = (char)('0' + (current / 60U) / 10U);
    out[1] = (char)('0' + (current / 60U) % 10U);
    out[2] = ':';
    out[3] = (char)('0' + (current % 60U) / 10U);
    out[4] = (char)('0' + (current % 60U) % 10U);
    out[5] = '/';
    out[6] = (char)('0' + (total / 60U) / 10U);
    out[7] = (char)('0' + (total / 60U) % 10U);
    out[8] = ':';
    out[9] = (char)('0' + (total % 60U) / 10U);
    out[10] = (char)('0' + (total % 60U) % 10U);
    out[11] = 0;
}

static void draw_video_controls(struct GuiCanvas* canvas,
                                struct BrowserImage* image,
                                int x, int y, int width) {
    int track_x;
    int track_width;
    int played_width = 0;
    int marker_x;
    int time_width;
    char time_text[12];
    u32 position;
    u32 duration;

    if (!canvas || !image || width <= 0) return;
    gui_fill_rect(canvas, x, y, width, 15, 234);
    gui_draw_char(canvas, x + 6, y + 3, 231,
                  image->video_playing ? '|' : '>');

    image->video_control_x = x;
    image->video_control_y = y;
    image->video_control_width = width;
    time_width = width >= 132 && image->video_loaded ? 92 : 0;
    track_x = x + 20;
    track_width = width - 28 - time_width;
    if (track_width <= 0) return;
    gui_fill_rect(canvas, track_x, y + 7, track_width, 2, 240);

    duration = image->video_info.duration;
    position = image->video_position;
    if (duration != 0U) {
        if (position >= duration) {
            played_width = track_width;
        } else {
            played_width = (int)((position * (u32)track_width) / duration);
        }
    }
    if (played_width > 0) {
        gui_fill_rect(canvas, track_x, y + 7, played_width, 2, 33);
    }
    marker_x = track_x + played_width;
    if (marker_x >= track_x + track_width) marker_x = track_x + track_width - 1;
    gui_fill_rect(canvas, marker_x, y + 5, 2, 6, 255);
    if (time_width != 0) {
        video_time_text(image, time_text);
        gui_draw_text(canvas, x + width - 90, y + 3, 231, time_text);
    }
}

static void draw_video_download(struct GuiCanvas* canvas,const struct BrowserImage* image,
                                int x,int y,int w,int h,int clip_y,int clip_h) {
    if(!image->media_download_all || image->video_loaded || image->video_error ||
       !image->video_playing || w<48 || h<40)return;
    int bar_w=w-16;if(bar_w>280)bar_w=280;
    int left=x+(w-bar_w)/2,top=y+h/2-16;
    if(top<clip_y || top+34>clip_y+clip_h)return;
    gui_fill_rect(canvas,left-3,top-3,bar_w+6,34,234);
    gui_fill_rect(canvas,left,top+15,bar_w,10,240);
    char label[64];label[0]=0;
    if(image->media_video_samples) {
        u32 seconds=media_buffer_lead_seconds(image);
        if(seconds>BROWSER_MEDIA_PREBUFFER_SECONDS)seconds=BROWSER_MEDIA_PREBUFFER_SECONDS;
        u32 percent=seconds*100U/BROWSER_MEDIA_PREBUFFER_SECONDS;
        if(image->media_range_state==2)percent=100U;
        str_append(label,sizeof(label),"Buffering ");
        append_usize_text(label,sizeof(label),seconds);
        str_append(label,sizeof(label)," / 30s");
        gui_fill_rect(canvas,left+1,top+16,(int)(percent*(u32)(bar_w-2)/100U),8,33);
    } else if(image->media_total_size) {
        u32 percent=playback_scale(image->video_size,image->media_total_size,100U);
        if(percent>100U)percent=100U;
        append_usize_text(label,sizeof(label),percent);
        str_append(label,sizeof(label),"% downloaded");
        gui_fill_rect(canvas,left+1,top+16,(int)(percent*(u32)(bar_w-2)/100U),8,33);
    } else {
        append_usize_text(label,sizeof(label),image->video_size/1024U);
        str_append(label,sizeof(label)," KiB downloaded");
        int segment=bar_w/5;
        int at=(int)((image->video_size/16384U)%(u32)(bar_w-segment));
        gui_fill_rect(canvas,left+at,top+16,segment,8,33);
    }
    for(usize i=0;label[i] && i<(usize)bar_w/8U;i++)
        gui_draw_char(canvas,left+(int)i*8,top+3,231,label[i]);
}

static void draw_images(struct GuiCanvas* canvas, int content_x, int content_y,
                         int content_w, int content_h, int layer) {
    usize i;
    struct GuiCanvas* destination=canvas;
    for (i = 0U; i < g_image_count; i++) {
        struct GuiCanvas clipped=*destination;canvas=&clipped;
        struct BrowserImage* image = &g_images[i];
        int width = image->display_width;
        int height = image->display_height;
        int box_width = image->box_width;
        int box_height = image->box_height;
        int available_width = content_w - image->indent_px;
        int x = content_x + image->indent_px;
        int y = content_y + (image->line - (int)g_scroll) * 9;
        int py;
        if (available_width < 1) available_width = 1;
        if (box_width > available_width) box_width = available_width;
        if (image->align == 1) x += (available_width - box_width) / 2;
        else if (image->align == 2) x += available_width - box_width;
        if(!browser_css_image_geometry(image,layer,content_x,content_y,content_w,content_h,
                                       canvas,&x,&y,&box_width,&box_height))continue;
        if (y >= content_y + content_h || y + box_height <= content_y) continue;
        if (image->state != BROWSER_IMAGE_READY || !image->bitmap.pixels ||
            !image->bitmap.alpha || image->bitmap.width == 0U ||
            image->bitmap.height == 0U) {
            const char* label = image->state == BROWSER_IMAGE_PENDING ?
                                "Loading image..." :
                                (image->alt[0] ? image->alt : "Unsupported image");
            int border = image->state == BROWSER_IMAGE_PENDING ? 214 : 196;
            gui_fill_rect(canvas, x, y, box_width, box_height,
                          image->video ? 16 : 250);
            gui_fill_rect(canvas, x, y, box_width, 1, border);
            gui_fill_rect(canvas, x, y, 1, box_height, border);
            gui_fill_rect(canvas, x, y + box_height - 1, box_width, 1, border);
            gui_fill_rect(canvas, x + box_width - 1, y, 1, box_height, border);
            if (image->audio && box_width >= 64 && box_height >= 28) {
                gui_draw_text(canvas, x + 5, y + 5, 231, "MP3 audio");
            }
            if (image->video && box_width >= 48 && box_height >= 36) {
                draw_video_controls(canvas, image, x, y + box_height - 15,
                                    box_width);
            } else if (box_width >= 64 && box_height >= 14) {
                usize character;
                usize maximum = (usize)(box_width - 8) / 8U;
                for (character = 0U; character < maximum && label[character];
                     character++) {
                    gui_draw_char(canvas, x + 4 + (int)character * 8,
                                  y + 4, 0, label[character]);
                }
            }
            draw_video_download(canvas,image,x,y,box_width,box_height,content_y,content_h);
            continue;
        }
        if (width > box_width) {
            height = (height * box_width) / width;
            width = box_width;
        }
        if (height > box_height) {
            width = (width * box_height) / height;
            height = box_height;
        }
        x += (box_width - width) / 2;
        y += (box_height - height) / 2;
        int clip_x0=x,clip_y0=y,clip_x1=x+width,clip_y1=y+height;
        gui_clip_bounds_view(canvas,&clip_x0,&clip_y0,&clip_x1,&clip_y1);
        for (py = clip_y0-y; py < clip_y1-y; py++) {
            u32 source_y;
            int px;
            int draw_y = y + py;
            if (draw_y < content_y || draw_y >= content_y + content_h) continue;
            source_y = ((u32)py * image->bitmap.height) / (u32)height;
            for (px = clip_x0-x; px < clip_x1-x; px++) {
                u32 source_x = ((u32)px * image->bitmap.width) / (u32)width;
                usize source = (usize)source_y * image->bitmap.width + source_x;
                if (image->bitmap.alpha[source] >= 96U) {
                    gui_fill_rect(canvas, x + px, draw_y, 1, 1,
                                  image->bitmap.pixels[source]);
                }
            }
        }
        if (image->video) {
            int control_y = y + height - 15;
            draw_video_controls(canvas, image, x, control_y, width);
            draw_video_download(canvas,image,x,y,width,height,content_y,content_h);
        }
    }
}

static void draw_iframe_outlines(struct GuiCanvas* canvas, int content_x,
                                 int content_y, int content_w, int content_h) {
    usize i;
    int clip_right = content_x + content_w;
    int clip_bottom = content_y + content_h;
    for (i = 0U; i < g_iframe_count; i++) {
        const struct BrowserIframeBox* box = &g_iframe_boxes[i];
        if(css_scratch&&box->node->js_id&&css_node_record[box->node->js_id])continue;
        int left = content_x + box->indent_px;
        int right = left + box->width_px;
        int top = content_y + (box->top_line - (int)g_scroll) * 9;
        int bottom = content_y + (box->bottom_line - (int)g_scroll) * 9 + 8;
        int vertical_top;
        int vertical_bottom;
        if (left < content_x) left = content_x;
        if (right > clip_right) right = clip_right;
        if (right <= left || bottom < content_y || top >= clip_bottom) continue;
        if (top >= content_y && top < clip_bottom) {
            gui_fill_rect(canvas, left, top, right - left, 1, 0);
        }
        if (bottom >= content_y && bottom < clip_bottom) {
            gui_fill_rect(canvas, left, bottom, right - left, 1, 0);
        }
        vertical_top = top < content_y ? content_y : top;
        vertical_bottom = bottom >= clip_bottom ? clip_bottom - 1 : bottom;
        if (vertical_bottom >= vertical_top) {
            gui_fill_rect(canvas, left, vertical_top, 1,
                          vertical_bottom - vertical_top + 1, 0);
            gui_fill_rect(canvas, right - 1, vertical_top, 1,
                          vertical_bottom - vertical_top + 1, 0);
        }
    }
}

#include "browser_cursor.h"
#include "browser_tls_ui.h"
static int browser_tls_button(int mx,int my,int x,int y,int w,int h) {
    if(mx<x+4||mx>=x+w-4)return 0;
    if(my>=y+h-38&&my<y+h-22)return 1;
    if(my>=y+h-19&&my<y+h-3)return 2;
    return 0;
}
static void draw_browser(struct GuiCanvas* canvas, int wx, int wy, int ww, int wh,
                         int mouse_x, int mouse_y) {
    browser_cursor_restore(canvas);
    int content_x = wx + 8;
    int content_y = wy + 47 + browser_tab_row_height;
    int content_w = ww - 29;
    int content_h = wh - 58 - browser_tab_row_height;
    int visible = content_h / 9;
    int scrollbar_x = wx + ww - 18;
    int track_y;
    int track_h;
    int thumb_y;
    int thumb_h;
    int row;
    if (visible < 1) visible = 1;
    gui_clear(canvas, 17);
    gui_window_draw_standard(canvas, wx, wy, ww, wh, g_page_title, 250, 25);
    browser_tabs_draw(canvas,wx,wy,ww);
    draw_address_bar(canvas, wx + 8, wy + 18 + browser_tab_row_height, ww - 104);
    gui_fill_rect(canvas, wx + ww - 90, wy + 18 + browser_tab_row_height, 34, 16, 34);
    gui_draw_text(canvas, wx + ww - 82, wy + 22 + browser_tab_row_height, 231, "GO");
    gui_fill_rect(canvas, wx + ww - 50, wy + 18 + browser_tab_row_height, 42, 16, 52);
    gui_draw_text(canvas, wx + ww - 46, wy + 22 + browser_tab_row_height, 231, "RELOAD");
    gui_fill_rect(canvas, content_x, content_y, content_w, content_h,
                  g_page_background);
    browser_css_paint_layer(canvas,content_x,content_y,content_w,content_h,0);
    draw_images(canvas, content_x, content_y, content_w, content_h, 0);
    g_field_clip_top=content_y;g_field_clip_bottom=content_y+content_h;
    for (row = 0; row < visible; row++) {
        usize index = g_scroll + (usize)row;
        struct BrowserLine* line;
        int text_x;
        usize col;
        if (index >= (g_normal_lines?g_normal_lines:g_line_count)) break;
        line = &g_lines[index];
        text_x = browser_line_x(content_x, content_w, index);
        if(browser_css_draw_scaled_line(canvas,line,text_x,content_y+row*9,content_x,content_y,content_w,content_h))continue;
        for (col = 0; col < line->length; col++) {
            if(!line->transparent[col])gui_fill_rect(canvas, text_x + (int)col * 8, content_y + row * 9,
                          8, 8, line->background[col]);
            gui_draw_char(canvas, text_x + (int)col * 8, content_y + row * 9,
                          line->foreground[col], browser_line_codepoint(line,col));
            if (line->bold[col]) {
                gui_draw_char(canvas, text_x + (int)col * 8 + 1,
                              content_y + row * 9,
                              line->foreground[col], browser_line_codepoint(line,col));
            }
            if (line->underline[col]) {
                gui_fill_rect(canvas, text_x + (int)col * 8,
                              content_y + row * 9 + 7, 8, 1,
                              line->foreground[col]);
            }
        }
    }
    draw_fields(canvas, content_x, content_y, content_w, visible);
    draw_iframe_outlines(canvas, content_x, content_y, content_w, content_h);
    browser_js_draw(canvas,content_x,content_y,content_w,content_h);
    browser_js_draw_overlays(canvas,content_x,content_y,content_w,content_h);
    scrollbar_geometry(wy, wh, visible, &track_y, &track_h, &thumb_y, &thumb_h);
    gui_fill_rect(canvas, scrollbar_x, content_y, 10, content_h, 250);
    gui_fill_rect(canvas, scrollbar_x, content_y, 10, 10, 244);
    gui_draw_char(canvas, scrollbar_x + 1, content_y + 1, 0, '^');
    gui_fill_rect(canvas, scrollbar_x, content_y + content_h - 10, 10, 10, 244);
    gui_draw_char(canvas, scrollbar_x + 1, content_y + content_h - 9, 0, 'v');
    gui_fill_rect(canvas, scrollbar_x + 1, track_y, 8, track_h, 238);
    gui_fill_rect(canvas, scrollbar_x + 1, thumb_y, 8, thumb_h, 245);
    gui_fill_rect(canvas, scrollbar_x + 2, thumb_y + 2, 6, thumb_h - 4, 244);
    /* Status is a single bounded row; full multiline diagnostics live in
       DevTools, not outside the window's status-bar damage region. */
    const char* status=g_status[0]?g_status:"Enter a URL and press Enter.";
    for(int col=0;status[col]&&col<(ww-16)/8;col++)
        gui_draw_char(canvas,wx+8+col*8,wy+wh-10,g_status_color,
                      (unsigned char)status[col]<32?' ':status[col]);
    browser_devtools_draw(canvas,content_x,content_y,content_w,content_h);
    browser_tls_draw(canvas,content_x,content_y,content_w,content_h);
    browser_cursor_draw(canvas, mouse_x, mouse_y);
    if(!canvas->clip_enabled)browser_paint_record(canvas,wx,wy,ww,wh,mouse_x,mouse_y);
}

static void edit_text(char* text, usize cap, usize* cursor, char key) {
    usize length = str_len(text);
    usize i;
    if (*cursor > length) *cursor = length;
    if (key == KEY_LEFT) {
        if (*cursor > 0U) (*cursor)--;
    } else if (key == KEY_RIGHT) {
        if (*cursor < length) (*cursor)++;
    } else if (key == '\b') {
        if (*cursor > 0U) {
            for (i = *cursor - 1U; i < length; i++) text[i] = text[i + 1U];
            (*cursor)--;
        }
    } else if (key >= 32 && key <= 126 && length + 1U < cap) {
        for (i = length + 1U; i > *cursor; i--) text[i] = text[i - 1U];
        text[(*cursor)++] = key;
    }
}

static void edit_field(struct BrowserField* field, char key) {
    usize length;
    usize i;
    if (!field || field->hidden || field->submit || field->select) return;
    length = str_len(field->value);
    if (field->cursor > length) field->cursor = length;
    if (key == KEY_LEFT) {
        if (field->cursor > 0U) field->cursor--;
    } else if (key == KEY_RIGHT) {
        if (field->cursor < length) field->cursor++;
    } else if (key == '\b') {
        if (field->cursor > 0U) {
            for (i = field->cursor - 1U; i < length; i++) {
                field->value[i] = field->value[i + 1U];
            }
            field->cursor--;
        }
    } else if ((key >= 32 && key <= 126) || (field->multiline && key == '\n')) {
        if (length + 1U < sizeof(field->value)) {
            for (i = length + 1U; i > field->cursor; i--) {
                field->value[i] = field->value[i - 1U];
            }
            field->value[field->cursor++] = key;
        }
    }
}

static void focus_next_text_field(void) {
    usize step;
    usize start = g_active_field >= 0 ? (usize)g_active_field + 1U : 0U;
    g_open_select = -1;
    for (step = 0U; step < g_field_count; step++) {
        usize index = (start + step) % g_field_count;
        if (!g_fields[index].hidden && !g_fields[index].submit) {
            g_active_field = (int)index;
            g_fields[index].cursor = str_len(g_fields[index].value);
            g_address_focus = 0;
            return;
        }
    }
}

#include "browser_script.h"
#include "browser_css_paint.h"
#include "browser_damage.h"
#include "browser_tabs.h"
void app_main(const struct KernelApi* api) {
    struct GuiCanvas canvas;
    const char* startup_url;
    int view_w = GUI_DEFAULT_WIDTH;
    int view_h = GUI_DEFAULT_HEIGHT;
    int wx;
    int wy;
    int ww;
    int wh;
    int mouse_x;
    int mouse_y;
    int previous_left = 0;
    int dragging = 0;
    int drag_x = 0;
    int drag_y = 0;
    int desktop_task = -1;
    struct BrowserResizeDrag resize_drag = {0};
    int scrollbar_dragging = 0;
    int scrollbar_drag_offset = 0;
    int running = 1;
    int restore_text = 0;

    if (!api || !api->video_set_mode || !api->mouse_get_state ||
        !api->read_char_nonblock || !api->mem_alloc || !api->mem_free) {
        if (api && api->print) api->print("GUI browser APIs unavailable.\n");
        return;
    }
    struct VideoInfo previous_video = {0};
    browser_tls=(struct BrowserTlsState){0};
    if (api->video_get_info && !api->video_get_info(&previous_video))
        restore_text = previous_video.mode == VIDEO_MODE_TEXT;
    g_lines = (struct BrowserLine*)api->mem_alloc(
        sizeof(struct BrowserLine) * BROWSER_LINE_COUNT);
    g_links = (struct BrowserLink*)api->mem_alloc(
        sizeof(struct BrowserLink) * BROWSER_LINK_COUNT);
    g_forms = (struct BrowserForm*)api->mem_alloc(
        sizeof(struct BrowserForm) * BROWSER_FORM_COUNT);
    g_fields = (struct BrowserField*)api->mem_alloc(
        sizeof(struct BrowserField) * BROWSER_FIELD_COUNT);
    g_options = (struct BrowserOption*)api->mem_alloc(
        sizeof(struct BrowserOption) * BROWSER_OPTION_COUNT);
    g_css = (struct BrowserCssRule*)api->mem_alloc(
        sizeof(struct BrowserCssRule) * BROWSER_CSS_COUNT);
    g_images = api->mem_alloc(sizeof(*g_images) * BROWSER_IMAGE_COUNT);
    g_css_variables=api->mem_alloc(sizeof(*g_css_variables)*32);
    g_error_page = (char*)api->mem_alloc(BROWSER_ERROR_PAGE_MAX);
    g_form_body = (char*)api->mem_alloc(BROWSER_FORM_BODY_MAX);
    if (!g_lines || !g_links || !g_forms || !g_fields || !g_options || !g_css || !g_images ||
        !g_error_page || !g_form_body || !g_css_variables) {
        api->mem_free(g_css_variables);g_css_variables=0;
        if (g_lines) api->mem_free(g_lines);
        if (g_links) api->mem_free(g_links);
        if (g_forms) api->mem_free(g_forms);
        if (g_fields) api->mem_free(g_fields);
        if (g_options) api->mem_free(g_options);
        if (g_css) api->mem_free(g_css);
        if (g_images) api->mem_free(g_images);
        if (g_error_page) api->mem_free(g_error_page);
        if (g_form_body) api->mem_free(g_form_body);
        g_lines = 0;
        g_links = 0;
        g_forms = 0;
        g_fields = 0;
        g_options = 0;
        g_css = 0;
        g_images = 0;
        g_error_page = 0;
        g_form_body = 0;
        api->print("GUI browser layout allocation failed.\n");
        return;
    }
    g_error_page[0] = 0;
    g_form_body[0] = 0;
    g_page = g_error_page;
    g_page_capacity = BROWSER_ERROR_PAGE_MAX;
    (void)browser_cookies_load(api);
    gui_load_resolution(api, &view_w, &view_h);
    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        api->mem_free(g_css_variables);g_css_variables=0;
        browser_cookies_shutdown(api);
        api->mem_free(g_lines);
        api->mem_free(g_links);
        api->mem_free(g_forms);
        api->mem_free(g_fields);
        api->mem_free(g_options);
        api->mem_free(g_css);
        api->mem_free(g_images);
        api->mem_free(g_error_page);
        api->mem_free(g_form_body);
        g_lines = 0;
        g_links = 0;
        g_forms = 0;
        g_fields = 0;
        g_options = 0;
        g_css = 0;
        g_images = 0;
        g_error_page = 0;
        g_form_body = 0;
        g_page = 0;
        api->print("Could not enter graphics mode.\n");
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    wx = 8;
    wy = 8;
    ww = canvas.view_w - 16;
    wh = canvas.view_h - 16;
    if (ww > canvas.view_w) ww = canvas.view_w;
    if (wh > canvas.view_h) wh = canvas.view_h;
    if (ww < 240) ww = canvas.view_w;
    if (wh < 120) wh = canvas.view_h;
    gui_window_clamp_to_view(&canvas, &wx, &wy, ww, wh);
    browser_resize_viewport(ww - 29, wh - 58);
    gui_sync_mouse_bounds(&canvas);
    mouse_x = canvas.screen_w / 2;
    mouse_y = canvas.screen_h / 2;
    g_ui_canvas = &canvas;
    g_ui_wx = &wx;
    g_ui_wy = &wy;
    g_ui_ww = &ww;
    g_ui_wh = &wh;
    g_ui_mouse_x = &mouse_x;
    g_ui_mouse_y = &mouse_y;
    if(browser_tabs_adopt(api))set_status("Tabs unavailable: out of memory.");
    browser_resize_viewport(ww-29,wh-58-browser_tab_row_height);
    browser_tools_start(api);
    g_address[0] = 0;
    g_address_cursor = 0U;
    g_address_focus = 1;
    g_active_field = -1;
    set_status("Type a URL and press Enter.");
    reset_page_layout();
    {
        struct BrowserStyle style;
        style_default(&style);
        style.foreground = 151;
        style.background = 232;
        put_text("SDOS Browser", &style);
        new_line();
        style.foreground = 231;
        put_text("No page loaded yet.", &style);
    }
    startup_url = api->get_command_line ? api->get_command_line() : 0;
    if (startup_url && startup_url[0]) {
        str_copy(g_address, startup_url, sizeof(g_address));
        /* File associations quote the single URL, including local paths with spaces. */
        usize quoted_length=0;while(g_address[quoted_length])quoted_length++;
        if(quoted_length>=2&&g_address[0]=='"'&&g_address[quoted_length-1]=='"'){
            for(usize i=1;i<quoted_length-1;i++)g_address[i-1]=g_address[i];
            g_address[quoted_length-2]=0;
        }
        g_address_cursor = str_len(g_address);
        load_page(api, g_address);
        g_address_focus = 0;
    }

    while (running) {
        struct GuiMouseInput input;
        if (browser_resize_desktop(&canvas, &desktop_task, &wx, &wy, &ww, &wh)) {
            dragging = scrollbar_dragging = 0;
        }
        /* Reacquiring capture starts a new event stream; its old key-up may be lost. */
        if (!js_keys) browser_tabs_key_reset();
        char key = browser_input_read(api);
        int tab_action=browser_tabs_dispatch(api);
        if(tab_action<0)break;
        if(tab_action){dragging=scrollbar_dragging=0;continue;}
        if(key)browser_paint_invalidate(1);
        if (gui_mouse_sample(&canvas, api, previous_left ? MOUSE_BTN_LEFT : 0,
                             &input) == 0) {
            int mx = input.view_x;
            int my = input.view_y;
            int left = (input.buttons & MOUSE_BTN_LEFT) != 0;
            if(left!=previous_left)browser_paint_invalidate(1);
            int resizing = browser_resize_pointer(&canvas, &resize_drag, mx, my,
                                                  left, previous_left, &wx, &wy, &ww, &wh);
            if (resizing) { dragging = scrollbar_dragging = 0; mx = my = -10000; }
            int content_y = wy + 47 + browser_tab_row_height;
            int content_h = wh - 58 - browser_tab_row_height;
            int visible = content_h / 9;
            int scrollbar_x = wx + ww - 18;
            int track_y;
            int track_h;
            int thumb_y;
            int thumb_h;
            usize max_scroll;
            scrollbar_geometry(wy, wh, visible, &track_y, &track_h, &thumb_y, &thumb_h);
            max_scroll = browser_max_scroll(visible);
            mouse_x = input.screen_x;
            mouse_y = input.screen_y;
            js_io_buttons=input.buttons;
            if(left&&!previous_left&&!resizing){
                int tab_click=browser_tabs_pointer(api,mx,my,wx,wy,ww);
                if(tab_click<0){running=0;break;}
                if(tab_click){previous_left=left;dragging=scrollbar_dragging=0;continue;}
            }
            if(browser_debug_pointer(mx,my,left,previous_left)) {mx=my=-10000;left=0;}
            if(browser_tls.warning&&mx>=wx+8&&mx<wx+ww-21&&my>=content_y&&my<content_y+content_h) {
                int button=browser_tls_button(mx,my,wx+8,content_y,ww-29,content_h);
                if(left&&!previous_left&&button==2) {
                    (void)browser_tls_retry_pending(api);
                    browser_paint_invalidate(1);
                } else if(left&&!previous_left&&button==1) {
                    browser_tls_discard(api,&browser_tls);browser_tls=(struct BrowserTlsState){0};
                    browser_paint_invalidate(1);
                }
                previous_left=left;mx=my=-10000;
            }
            if(mx>=wx+8&&mx<wx+ww-21&&my>=content_y&&my<content_y+content_h)
                browser_js_pointer(mx-wx-8,my-content_y,left,previous_left);
            if (left && !previous_left && !canvas.managed && !resizing &&
                !gui_window_hit_close(mx, my, wx, wy, ww) && gui_window_hit_title(mx, my, wx, wy, ww)) {
                dragging = 1;
                drag_x = mx - wx;
                drag_y = my - wy;
            } else if (!left) {
                dragging = 0;
                scrollbar_dragging = 0;
            }
            if (dragging) {
                wx = mx - drag_x;
                wy = my - drag_y;
                gui_window_clamp_to_view(&canvas, &wx, &wy, ww, wh);
            }
            if (scrollbar_dragging && left && max_scroll > 0U && track_h > thumb_h) {
                int position = my - track_y - scrollbar_drag_offset;
                if (position < 0) position = 0;
                if (position > track_h - thumb_h) position = track_h - thumb_h;
                g_scroll = ((usize)position * max_scroll) / (usize)(track_h - thumb_h);
            }
            if (left && !previous_left && !resizing) {
                usize selected_option;
                if (hit_open_select_option(mx, my, wx + 8, content_y,
                                           ww - 29, visible,
                                           &selected_option)) {
                    select_choose(&g_fields[g_open_select], selected_option);
                    browser_form_sync(&g_fields[g_open_select]);
                    g_open_select = -1;
                } else if (gui_window_hit_close(mx, my, wx, wy, ww)) {
                    running = 0;
                } else if (gui_in_rect(mx, my, wx + 8, wy + 18 + browser_tab_row_height, ww - 104, 16)) {
                    g_address_focus = 1;
                    g_active_field = -1;
                    {
                        usize offset = 0U;
                        usize columns = (usize)((ww - 132) / 8);
                        usize length = str_len(g_address);
                        if (columns < 1U) columns = 1U;
                        if (g_address_cursor >= columns) {
                            offset = g_address_cursor - columns + 1U;
                        }
                        int clicked_column = (mx - wx - 32) / 8;
                        if (clicked_column < 0) clicked_column = 0;
                        g_address_cursor = offset + (usize)clicked_column;
                        if (g_address_cursor > length) g_address_cursor = length;
                    }
                } else if (gui_in_rect(mx, my, wx + ww - 90, wy + 18 + browser_tab_row_height, 34, 16)) {
                    load_page(api, g_address);
                    g_address_focus = 0;
                } else if (gui_in_rect(mx, my, wx + ww - 50, wy + 18 + browser_tab_row_height, 42, 16)) {
                    load_page(api, g_url[0] ? g_url : g_address);
                } else if (gui_in_rect(mx, my, scrollbar_x, content_y, 10, content_h)) {
                    if (my < content_y + 11) {
                        if (g_scroll > 0U) g_scroll--;
                    } else if (my >= content_y + content_h - 11) {
                        if (g_scroll < max_scroll) g_scroll++;
                    } else if (my >= thumb_y && my < thumb_y + thumb_h) {
                        scrollbar_dragging = 1;
                        scrollbar_drag_offset = my - thumb_y;
                    } else if (my < thumb_y) {
                        usize amount = visible > 1 ? (usize)(visible - 1) : 1U;
                        g_scroll = g_scroll > amount ? g_scroll - amount : 0U;
                    } else {
                        usize amount = visible > 1 ? (usize)(visible - 1) : 1U;
                        g_scroll = g_scroll + amount < max_scroll ? g_scroll + amount : max_scroll;
                    }
                } else if(js&&my>=content_y&&my<content_y+content_h&&mx>=wx+8) {
                    /* The DOM click default runs on release, after page handlers. */
                    g_address_focus=0;
                    int video=hit_video_box(mx,my,wx+8,content_y,ww-29);
                    if(video>=0)handle_video_click(api,video,mx,my);
                } else if (my >= content_y && my < wy + wh - 12 && mx >= wx + 8) {
                    int line = (my - content_y) / 9 + (int)g_scroll;
                    int line_x = line >= 0 && (usize)line < g_line_count ?
                                 browser_line_x(wx + 8, ww - 29, (usize)line) : wx + 8;
                    usize column = mx >= line_x ? (usize)((mx - line_x) / 8) : 0U;
                    int field = mx >= line_x ? hit_field(line, column) : -1;
                    int video = hit_video_box(mx, my, wx + 8, content_y, ww - 29);
                    g_address_focus = 0;
                    g_active_field = video >= 0 ? -1 : field;
                    if (video >= 0) {
                        g_open_select = -1;
                        handle_video_click(api, video, mx, my);
                    } else if (field >= 0 && g_fields[field].submit) {
                        g_open_select = -1;
                        submit_form(api, g_fields[field].form, field);
                    } else if (field >= 0 && g_fields[field].select) {
                        g_open_select = g_open_select == field ? -1 : field;
                    } else if (field >= 0) {
                        g_open_select = -1;
                        field_place_cursor(&g_fields[field], line, column);
                    } else if (field < 0) {
                        int link = hit_link(line, column);
                        g_open_select = -1;
                        if (link >= 0) load_page(api, g_links[link].url);
                    }
                }
            }
            previous_left = left;
        }
        if (key == 27) {
            /* Escape belongs to page dialogs/games, never window lifetime. */
            g_open_select = -1;
        } else if (key == '\t') {
            focus_next_text_field();
            if(js&&g_active_field>=0&&g_fields[g_active_field].js_id){double focus[]={g_fields[g_active_field].js_id};js->call("__fieldFocus","",focus,1,0,0);}
        } else if (key == KEY_UP) {
            if (g_active_field >= 0 && g_fields[g_active_field].select &&
                g_fields[g_active_field].option_count > 0U) {
                struct BrowserField* field = &g_fields[g_active_field];
                if (field->selected_option > field->option_start) {
                    select_choose(field, field->selected_option - 1U);
                    browser_form_sync(field);
                }
                g_open_select = g_active_field;
            } else if (g_active_field >= 0 && g_fields[g_active_field].multiline) {
                usize step = g_fields[g_active_field].width - 2U;
                if (g_fields[g_active_field].cursor >= step) {
                    g_fields[g_active_field].cursor -= step;
                }
            } else if (g_scroll > 0U) {
                g_scroll--;
            }
        } else if (key == KEY_DOWN) {
            if (g_active_field >= 0 && g_fields[g_active_field].select &&
                g_fields[g_active_field].option_count > 0U) {
                struct BrowserField* field = &g_fields[g_active_field];
                if (field->selected_option + 1U <
                    field->option_start + field->option_count) {
                    select_choose(field, field->selected_option + 1U);
                    browser_form_sync(field);
                }
                g_open_select = g_active_field;
            } else if (g_active_field >= 0 && g_fields[g_active_field].multiline) {
                usize step = g_fields[g_active_field].width - 2U;
                usize length = str_len(g_fields[g_active_field].value);
                if (g_fields[g_active_field].cursor + step < length) {
                    g_fields[g_active_field].cursor += step;
                } else {
                    g_fields[g_active_field].cursor = length;
                }
            } else if (g_scroll < browser_max_scroll((wh - 58 - browser_tab_row_height) / 9)) {
                g_scroll++;
            }
        } else if (key == '\n') {
            if (g_address_focus) {
                load_page(api, g_address);
                g_address_focus = 0;
            } else if (g_active_field >= 0 && g_fields[g_active_field].select) {
                g_open_select = g_open_select == g_active_field ? -1 : g_active_field;
            } else if (g_active_field >= 0 && g_fields[g_active_field].multiline) {
                browser_form_edit(&g_fields[g_active_field], key);
            } else if (g_active_field >= 0) {
                browser_form_enter(api, &g_fields[g_active_field]);
            }
        } else if (g_address_focus) {
            edit_text(g_address, sizeof(g_address), &g_address_cursor, key);
        } else if (g_active_field >= 0 && !g_fields[g_active_field].submit) {
            browser_form_edit(&g_fields[g_active_field], key);
        }
        browser_js_keyboard(!g_address_focus&&g_active_field<0);
        if(js_exit_requested)running=0;
        browser_js_tick();
        if(browser_form_navigate())continue;
        browser_io_paint();
        advance_animated_images();
        advance_video_images(api);
        browser_js_network();
        if (++g_media_idle_frames >= 2U) {
            g_media_idle_frames = 0U;
            if(process_next_visible_image(api, g_scroll, (wh - 58 - browser_tab_row_height) / 9))browser_paint_invalidate(1);
        }
        gui_idle(api);
    }
    if(browser_tab_row_height)browser_tabs_shutdown(api);
    else {
    browser_js_stop();
    browser_tls_discard(api,&browser_tls);
    browser_tools_stop();
    browser_css_clear();
    clear_images(api);
    if (g_dom_ready) {
        browser_dom_destroy(&g_document);
        g_dom_ready = 0;
    }
    api->mem_free(g_lines);
    api->mem_free(g_css_variables);g_css_variables=0;
    api->mem_free(g_links);
    api->mem_free(g_forms);
    api->mem_free(g_fields);
    api->mem_free(g_options);
    api->mem_free(g_css);
    api->mem_free(g_images);
    api->mem_free(g_error_page);
    api->mem_free(g_form_body);
    g_lines = 0;
    g_links = 0;
    g_forms = 0;
    g_fields = 0;
    g_options = 0;
    g_css = 0;
    g_images = 0;
    g_error_page = 0;
    g_form_body = 0;
    g_page = 0;
    }
    gui_canvas_close(&canvas);
    close_video_codecs(api);
    close_audio_codec(api);
    browser_storage_shutdown(api);
    browser_cookies_shutdown(api);
    g_ui_canvas = 0;
    g_ui_wx = 0;
    g_ui_wy = 0;
    g_ui_ww = 0;
    g_ui_wh = 0;
    g_ui_mouse_x = 0;
    g_ui_mouse_y = 0;
    /* A standalone browser owns its mode switch, but a desktop window does not. */
    if (restore_text && !canvas.managed &&
        (!api->desktop_start || api->desktop_start(DESKTOP_STATUS) <= 0))
        (void)api->video_set_mode(VIDEO_MODE_TEXT);
}
