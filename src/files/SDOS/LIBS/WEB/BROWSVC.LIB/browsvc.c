/* BROWSVC.LIB: i686 browser services (see BROWSER.BIN/browser_svc.h).
   The browser sources are compiled here unchanged; their references to
   BROWSER.BIN state and helpers are mapped onto the host table below. */
#include "user_api.h"
#include "keyboard_event.h"
#include "gui_common.h"
#include "browser_svc.h"
#include "browser_text.h"
#include "browser_extensions.h"
#include "browser_css_colors.h"
#include "browser_image_probe.h"
#include "browser_module.h"

static const struct BrowserSvcHost* bsvc_host;

/* BROWSER.BIN variables (several are swapped per tab by browser_tabs.h). */
#define BROWSER_COOPERATIVE_IO_EXTERNAL
#define browser_active_io (*bsvc_host->active_io)
#include "cooperative_io.h"
#define g_images (*bsvc_host->images)
#define g_image_count (*bsvc_host->image_count)
#define g_scroll (*bsvc_host->scroll)
#define g_status (*bsvc_host->status)
#define g_status_color (*bsvc_host->status_color)
#define g_url (*bsvc_host->url)
#define g_media_progress_dirty (*bsvc_host->media_progress_dirty)
#define g_media_receiving (*bsvc_host->media_receiving)
#define g_media_api (*bsvc_host->media_api)
#define g_media_request (*bsvc_host->media_request)
#define g_media_request_ex (*bsvc_host->media_request_ex)
#define g_media_response_free (*bsvc_host->media_response_free)
#define g_media_stream_request (*bsvc_host->media_stream_request)
#define g_media_stream_available (*bsvc_host->media_stream_available)
#define g_h264_decoder_destroy (*bsvc_host->h264_decoder_destroy)
#define g_mp3_decoder_destroy (*bsvc_host->mp3_decoder_destroy)
#define g_aac_decoder_destroy (*bsvc_host->aac_decoder_destroy)
#define browser_tls (*bsvc_host->tls)
#define g_ui_canvas (*bsvc_host->ui_canvas)
#define g_ui_wx (*bsvc_host->ui_wx)
#define g_ui_wy (*bsvc_host->ui_wy)
#define g_ui_ww (*bsvc_host->ui_ww)
#define g_ui_wh (*bsvc_host->ui_wh)
#define g_ui_mouse_x (*bsvc_host->ui_mouse_x)
#define g_ui_mouse_y (*bsvc_host->ui_mouse_y)
/* BROWSER.BIN functions. */
#define draw_browser (bsvc_host->draw_browser)
#define browser_paint_invalidate (bsvc_host->paint_invalidate)
#define browser_net_begin (bsvc_host->net_begin)
#define browser_net_end (bsvc_host->net_end)
#define browser_http_ex (bsvc_host->http_ex)
#define browser_request_headers_for (bsvc_host->request_headers_for)
#define browser_tls_resource (bsvc_host->tls_resource)
#define browser_tls_stream (bsvc_host->tls_stream)
#define file_url_to_path (bsvc_host->file_url_to_path)
#define response_init (bsvc_host->response_init)
#define open_media_http (bsvc_host->open_media_http)
#define close_media_http (bsvc_host->close_media_http)

#include "browser_media.h"

#define BD_STATE_EXTERNAL
#define bd_state (*bsvc_host->bd_state)
#include "browser_devtools.h"

static const struct BrowserSvcApi bsvc_api = {
    .version = BROWSER_SVC_VERSION,
    .size = sizeof(struct BrowserSvcApi),
    .cookies_load = browser_cookies_load,
    .cookies_shutdown = browser_cookies_shutdown,
    .cookies_build_header = browser_cookies_build_header,
    .cookies_get_document = browser_cookies_get_document,
    .cookies_set_document = browser_cookies_set_document,
    .cookies_store_response = browser_cookies_store_response,
    .image_decode = browser_image_decode,
    .gif_decode_animation = browser_gif_decode_animation,
    .png_decode_scaled = browser_png_decode_scaled,
    .image_dimensions = js_lazy_dimensions,
    .close_video_codecs = close_video_codecs,
    .close_audio_codec = close_audio_codec,
    .update_video_clock = update_video_clock,
    .media_error_status = media_error_status,
    .download_media_step = download_media_step,
    .load_video_resource = load_video_resource,
    .load_audio_resource = load_audio_resource,
    .refill_video_audio = refill_video_audio,
    .media_buffer_lead_seconds = media_buffer_lead_seconds,
    .configure_media_range = configure_media_range,
    .refresh_mp4_stream_metadata = refresh_mp4_stream_metadata,
    .advance_video_images = advance_video_images,
    .service_stream_playback = service_stream_playback,
    .hit_video_box = hit_video_box,
    .handle_video_click = handle_video_click,
    .bd_init = bd_init,
    .bd_shutdown = bd_shutdown,
    .bd_log = bd_log,
    .bd_net_begin = bd_net_begin,
    .bd_net_update = bd_net_update,
    .bd_net_end = bd_net_end,
    .bd_key = bd_key,
    .bd_pointer = bd_pointer,
    .bd_draw = bd_draw,
    .module_open = browser_module_open,
    .css_named_color = css_named_color_lookup,
    .ext_load = browser_extensions_load,
    .ext_headers = browser_extensions_headers,
    .ext_navigator_script = browser_extensions_navigator_script,
    .ext_page_loaded = browser_extensions_page_loaded,
    .ext_command = browser_extensions_command,
    .ext_page = browser_extensions_page,
    .dom_parse = browser_dom_parse,
    .dom_destroy = browser_dom_destroy,
    .dom_attr = browser_dom_attr,
    .dom_is = browser_dom_is,
    .dom_text = browser_dom_text,
    .dom_create = browser_dom_create,
    .dom_set_text = browser_dom_set_text,
    .dom_set_attribute = browser_dom_set_attribute,
    .dom_append = browser_dom_append,
    .dom_insert = browser_dom_insert,
    .dom_remove = browser_dom_remove,
    .dom_scope = browser_dom_scope,
    .dom_connected = browser_dom_connected,
    .dom_attach_shadow = browser_dom_attach_shadow,
    .dom_render_first = browser_dom_render_first,
    .dom_render_next = browser_dom_render_next,
};

const struct BrowserSvcApi* browsvc_open_impl(const struct BrowserSvcHost* host) {
    if (!host || host->version != BROWSER_SVC_VERSION || host->size != sizeof(*host) ||
        host->image_size != sizeof(struct BrowserImage) ||
        host->cooperative_size != sizeof(struct BrowserCooperativeIo)) return 0;
    bsvc_host = host;
    return &bsvc_api;
}
