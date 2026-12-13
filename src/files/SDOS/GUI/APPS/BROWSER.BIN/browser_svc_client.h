/* i686 only (SDOS_BROWSER_SVC): BROWSER.BIN side of BROWSVC.LIB. Included by
   main.c in place of browser_media.h. Every wrapper degrades to the same result
   as an unavailable feature when the library is missing or incompatible, so the
   browser keeps rendering pages without cookies/video/audio/DevTools. */
#include "browser_svc.h"

static const struct BrowserSvcApi* g_svc;
static const char* g_svc_error = "Browser services not loaded";
static struct BdState* bd_state;  /* owned here, tab-swapped; DevTools code is in the library */

static void browser_svc_start(const struct KernelApi* api) {
    static struct BrowserSvcHost host;
    host.version = BROWSER_SVC_VERSION;
    host.size = sizeof(host);
    host.image_size = sizeof(struct BrowserImage);
    host.cooperative_size = sizeof(struct BrowserCooperativeIo);
    host.images = &g_images;
    host.image_count = &g_image_count;
    host.scroll = &g_scroll;
    host.status = &g_status;
    host.status_color = &g_status_color;
    host.url = &g_url;
    host.media_progress_dirty = &g_media_progress_dirty;
    host.media_receiving = &g_media_receiving;
    host.media_api = &g_media_api;
    host.media_request = &g_media_request;
    host.media_request_ex = &g_media_request_ex;
    host.media_response_free = &g_media_response_free;
    host.media_stream_request = &g_media_stream_request;
    host.media_stream_available = &g_media_stream_available;
    host.h264_decoder_destroy = &g_h264_decoder_destroy;
    host.mp3_decoder_destroy = &g_mp3_decoder_destroy;
    host.aac_decoder_destroy = &g_aac_decoder_destroy;
    host.active_io = &browser_active_io;
    host.tls = &browser_tls;
    host.ui_canvas = &g_ui_canvas;
    host.ui_wx = &g_ui_wx; host.ui_wy = &g_ui_wy; host.ui_ww = &g_ui_ww; host.ui_wh = &g_ui_wh;
    host.ui_mouse_x = &g_ui_mouse_x; host.ui_mouse_y = &g_ui_mouse_y;
    host.bd_state = &bd_state;
    host.draw_browser = draw_browser;
    host.paint_invalidate = browser_paint_invalidate;
    host.net_begin = browser_net_begin;
    host.net_end = browser_net_end;
    host.http_ex = browser_http_ex;
    host.request_headers_for = browser_request_headers_for;
    host.tls_resource = browser_tls_resource;
    host.tls_stream = browser_tls_stream;
    host.file_url_to_path = file_url_to_path;
    host.response_init = response_init;
    host.open_media_http = open_media_http;
    host.close_media_http = close_media_http;
    g_svc = 0;
    if (!api->lib_open || !api->lib_get_export) {
        g_svc_error = "BROWSVC.LIB unavailable: kernel library API missing";
        return;
    }
    int handle = api->lib_open(BROWSER_SVC_LIBRARY);
    if (handle < 0) {
        g_svc_error = "Missing " BROWSER_SVC_LIBRARY ": no cookies, media or DevTools";
        return;
    }
    browser_svc_open_t open = (browser_svc_open_t)api->lib_get_export(handle, "browsvc_open");
    const struct BrowserSvcApi* svc = open ? open(&host) : 0;
    if (!svc || svc->version != BROWSER_SVC_VERSION || svc->size != sizeof(*svc)) {
        if (api->lib_close) api->lib_close(handle);
        g_svc_error = "BROWSVC.LIB does not match BROWSER.BIN; reinstall both";
        return;
    }
    g_svc = svc;  /* Kept open until the process exits. */
}

/* Cookies: without the jar, requests carry no cookies and nothing is stored. */
int browser_cookies_load(const struct KernelApi* api) {
    return g_svc ? g_svc->cookies_load(api) : 0;
}
void browser_cookies_shutdown(const struct KernelApi* api) {
    if (g_svc) g_svc->cookies_shutdown(api);
}
usize browser_cookies_build_header(const char* url, char* out, usize out_size) {
    if (g_svc) return g_svc->cookies_build_header(url, out, out_size);
    if (out && out_size) out[0] = 0;
    return 0;
}
usize browser_cookies_get_document(const char* url, char* out, usize out_size) {
    if (g_svc) return g_svc->cookies_get_document(url, out, out_size);
    if (out && out_size) out[0] = 0;
    return 0;
}
int browser_cookies_set_document(const struct KernelApi* api, const char* url, const char* value) {
    return g_svc ? g_svc->cookies_set_document(api, url, value) : -1;
}
int browser_cookies_store_response(const struct KernelApi* api, const char* fallback_url,
                                   const char* headers, usize headers_length) {
    return g_svc ? g_svc->cookies_store_response(api, fallback_url, headers, headers_length) : 0;
}

/* HTML parser/DOM: without the library parsing fails, so pages fall back to
   main.c's legacy renderer (g_dom_ready stays 0) and no node ever exists. */
int browser_dom_parse(struct BrowserDomDocument* document, const struct KernelApi* api,
                      const char* html, usize length) {
    return g_svc ? g_svc->dom_parse(document, api, html, length) : -1;
}
void browser_dom_destroy(struct BrowserDomDocument* document) {
    if (g_svc) g_svc->dom_destroy(document);
}
const char* browser_dom_attr(const struct BrowserDomNode* node, const char* name) {
    return g_svc ? g_svc->dom_attr(node, name) : 0;
}
int browser_dom_is(const struct BrowserDomNode* node, const char* name) {
    return g_svc ? g_svc->dom_is(node, name) : 0;
}
usize browser_dom_text(const struct BrowserDomNode* node, char* out, usize cap) {
    if (g_svc) return g_svc->dom_text(node, out, cap);
    if (out && cap) out[0] = 0;
    return 0;
}
struct BrowserDomNode* browser_dom_create(struct BrowserDomDocument* d, const char* name, int text) {
    return g_svc ? g_svc->dom_create(d, name, text) : 0;
}
int browser_dom_set_text(struct BrowserDomDocument* d, struct BrowserDomNode* n, const char* value) {
    return g_svc ? g_svc->dom_set_text(d, n, value) : -1;
}
int browser_dom_set_attribute(struct BrowserDomDocument* d, struct BrowserDomNode* n,
                              const char* name, const char* value) {
    return g_svc ? g_svc->dom_set_attribute(d, n, name, value) : -1;
}
int browser_dom_append(struct BrowserDomNode* p, struct BrowserDomNode* n) {
    return g_svc ? g_svc->dom_append(p, n) : -1;
}
int browser_dom_insert(struct BrowserDomNode* parent, struct BrowserDomNode* node, struct BrowserDomNode* before) {
    return g_svc ? g_svc->dom_insert(parent, node, before) : -1;
}
void browser_dom_remove(struct BrowserDomNode* n) {
    if (g_svc) g_svc->dom_remove(n);
}
const struct BrowserDomNode* browser_dom_scope(const struct BrowserDomNode* n) {
    return g_svc ? g_svc->dom_scope(n) : n;
}
int browser_dom_connected(const struct BrowserDomNode* n) {
    return g_svc ? g_svc->dom_connected(n) : 0;
}
int browser_dom_attach_shadow(struct BrowserDomNode* host, struct BrowserDomNode* root) {
    return g_svc ? g_svc->dom_attach_shadow(host, root) : -1;
}
const struct BrowserDomNode* browser_dom_render_first(const struct BrowserDomNode* node) {
    return g_svc ? g_svc->dom_render_first(node) : 0;
}
const struct BrowserDomNode* browser_dom_render_next(const struct BrowserDomNode* node) {
    return g_svc ? g_svc->dom_render_next(node) : 0;
}

/* Extensions: without the library requests carry the default identity
   (browser_request_headers_for falls back when 0 bytes are written). */
static void browser_extensions_load(const struct KernelApi* api) {
    if (g_svc) g_svc->ext_load(api);
}
static usize browser_extensions_headers(const struct BrowserFetchInfo* info, char* out, usize capacity) {
    if (g_svc) return g_svc->ext_headers(info, out, capacity);
    if (out && capacity) out[0] = 0;
    return 0;
}
static const char* browser_extensions_navigator_script(void) {
    return g_svc ? g_svc->ext_navigator_script() : 0;
}
static void browser_extensions_page_loaded(const char* url, int status) {
    if (g_svc) g_svc->ext_page_loaded(url, status);
}
static void browser_extensions_command(const struct KernelApi* api, const char* url, const char* current) {
    if (g_svc) g_svc->ext_command(api, url, current);
}
static void browser_extensions_page(char* out, usize cap) {
    if (g_svc) { g_svc->ext_page(out, cap); return; }
    if (!cap) return;
    out[0] = 0;
    str_append(out, cap, "<html><head><title>Extensions</title></head><body><h1>Extensions</h1><p>");
    str_append(out, cap, g_svc_error);
    str_append(out, cap, "</p></body></html>");
}

/* CSS named colours: the full CSS Color 4 table is in the library; the
   sixteen CSS 2.1 basic colours remain available without it. */
static int css_named_color(const char* name, unsigned* rgb) {
    static const struct {char name[8];unsigned rgb;} basic[]={
        {"black",0x000000},{"silver",0xc0c0c0},{"gray",0x808080},{"white",0xffffff},
        {"maroon",0x800000},{"red",0xff0000},{"purple",0x800080},{"fuchsia",0xff00ff},
        {"green",0x008000},{"lime",0x00ff00},{"olive",0x808000},{"yellow",0xffff00},
        {"navy",0x000080},{"blue",0x0000ff},{"teal",0x008080},{"aqua",0x00ffff}};
    if (g_svc) return g_svc->css_named_color(name, rgb);
    for (unsigned i = 0; i < sizeof(basic) / sizeof(basic[0]); i++)
        if (ci_equal(name, basic[i].name)) { *rgb = basic[i].rgb; return 1; }
    return 0;
}

/* Built-in decoders (PNG.LIB/JPG.LIB/WEBP.LIB are separate and unaffected). */
int browser_image_decode(const struct KernelApi* api, const u8* data, usize size,
                         struct BrowserBitmap* out) {
    if (g_svc) return g_svc->image_decode(api, data, size, out);
    if (!out) return -1;
    out->width = out->height = 0U;
    out->pixels = out->alpha = 0;
    return -2;
}
int browser_png_decode_scaled(const struct KernelApi* api, const u8* data, usize size,
                              u32 max_width, u32 max_height, struct BrowserBitmap* out) {
    if (g_svc) return g_svc->png_decode_scaled(api, data, size, max_width, max_height, out);
    if (!out) return -1;
    out->width = out->height = 0U;
    out->pixels = out->alpha = 0;
    return -2;
}
int browser_gif_decode_animation(const struct KernelApi* api, const u8* data, usize size,
                                 struct BrowserAnimation* out) {
    return g_svc ? g_svc->gif_decode_animation(api, data, size, out) : -2;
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
void browser_animation_destroy(const struct KernelApi* api, struct BrowserAnimation* animation) {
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

/* Media engine. Without it a media element fails once, visibly, and is not
   retried by the outer loop (video_error stops process_next_visible_image). */
static int browser_svc_media_unavailable(struct BrowserImage* image) {
    if (image) {
        image->video_error = 1;
        image->video_playing = 0;
    }
    str_copy(g_status, g_svc_error, sizeof(g_status));
    g_status_color = 196U;
    browser_paint_invalidate(0);
    return 0;
}
static void close_video_codecs(const struct KernelApi* api) {
    if (g_svc) g_svc->close_video_codecs(api);
}
static void close_audio_codec(const struct KernelApi* api) {
    if (g_svc) g_svc->close_audio_codec(api);
    else if (api && api->audio_stop) api->audio_stop();
}
static void update_video_clock(const struct KernelApi* api, struct BrowserImage* image) {
    if (g_svc) g_svc->update_video_clock(api, image);
}
static void media_error_status(struct BrowserImage* image) {
    if (g_svc) g_svc->media_error_status(image);
    else (void)browser_svc_media_unavailable(image);
}
static int download_media_step(const struct KernelApi* api, struct BrowserImage* image) {
    if (g_svc) return g_svc->download_media_step(api, image);
    (void)browser_svc_media_unavailable(image);
    return -1;
}
static int load_video_resource(const struct KernelApi* api, struct BrowserImage* image) {
    return g_svc ? g_svc->load_video_resource(api, image) : browser_svc_media_unavailable(image);
}
static int load_audio_resource(const struct KernelApi* api, struct BrowserImage* image) {
    return g_svc ? g_svc->load_audio_resource(api, image) : browser_svc_media_unavailable(image);
}
static void refill_video_audio(const struct KernelApi* api, struct BrowserImage* image) {
    if (g_svc) g_svc->refill_video_audio(api, image);
}
static u32 media_buffer_lead_seconds(const struct BrowserImage* image) {
    return g_svc ? g_svc->media_buffer_lead_seconds(image) : 0U;
}
static void configure_media_range(struct BrowserImage* image) {
    if (g_svc) g_svc->configure_media_range(image);
}
static void refresh_mp4_stream_metadata(struct BrowserImage* image) {
    if (g_svc) g_svc->refresh_mp4_stream_metadata(image);
}
static void advance_video_images(const struct KernelApi* api) {
    if (g_svc) g_svc->advance_video_images(api);
}
static void service_stream_playback(const struct KernelApi* api) {
    if (g_svc) g_svc->service_stream_playback(api);
}
static int hit_video_box(int mouse_x, int mouse_y, int content_x, int content_y, int content_width) {
    return g_svc ? g_svc->hit_video_box(mouse_x, mouse_y, content_x, content_y, content_width) : -1;
}
static void handle_video_click(const struct KernelApi* api, int index, int mouse_x, int mouse_y) {
    if (g_svc) g_svc->handle_video_click(api, index, mouse_x, mouse_y);
}
