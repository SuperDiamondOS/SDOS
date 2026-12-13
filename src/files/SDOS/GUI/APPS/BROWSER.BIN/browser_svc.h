#ifndef SDOS_BROWSER_SVC_H
#define SDOS_BROWSER_SVC_H
/* BROWSVC.LIB: browser services kept outside the fixed 256 KiB i686 BROWSER.BIN
   slot (0x140000-0x180000). BROWSER.BIN's build.conf defines SDOS_BROWSER_SVC
   on i686 only; x86_64 and arm32 compile the same sources into BROWSER.BIN.

   Contents: cookie jar (browser_cookie.c), built-in PNG/GIF/BMP/ICO decoders
   (browser_image.c), the media engine (browser_media.h), DevTools
   (browser_devtools.h) and the private QuickJS ELF loader (browser_module.h).

   Only code lives in the library. Every piece of browser state it touches is
   owned by BROWSER.BIN and reached through BrowserSvcHost, so tab switching
   (browser_tabs.h) keeps swapping the very same variables. The only library
   globals are the cookie jar, codec entry points and the A/V clock, which are
   per process in both builds (the kernel keeps one library instance per
   process). Pointers handed across must never leave this process.

   BROWSER.BIN opens the library once at start-up; when it is missing or from
   another build, every service degrades to "unavailable" with a status
   message instead of crashing. Bump BROWSER_SVC_VERSION whenever either
   struct, BrowserImage, BdState or BrowserCooperativeIo changes layout. */
#include "browser_shared.h"
#include "browser_cookie.h"

#define BROWSER_SVC_LIBRARY "/SDOS/LIBS/WEB/BROWSVC.LIB"
#define BROWSER_SVC_VERSION 1U
#define BROWSER_SVC_STATUS_MAX 96U

struct GuiCanvas;
struct KeyboardEvent;
struct BdState;
struct BrowserTlsState;
struct BrowserCooperativeIo;
struct BrowserModule;
struct BrowserFetchInfo;

/* BROWSER.BIN state and helpers used by the library's media engine/DevTools. */
struct BrowserSvcHost {
    u32 version, size;
    u32 image_size, cooperative_size;
    /* Media engine state (tab-swapped variables are reached by address). */
    struct BrowserImage** images;
    usize* image_count;
    usize* scroll;
    char (*status)[BROWSER_SVC_STATUS_MAX];
    u8* status_color;
    char (*url)[BROWSER_URL_MAX];
    int* media_progress_dirty;
    struct BrowserImage** media_receiving;
    const struct KernelApi** media_api;
    http_request_alloc_t* media_request;
    http_request_ex_alloc_t* media_request_ex;
    http_response_free_t* media_response_free;
    http_request_stream_t* media_stream_request;
    int* media_stream_available;
    h264_decoder_destroy_t* h264_decoder_destroy;
    mp3_decoder_destroy_t* mp3_decoder_destroy;
    aac_decoder_destroy_t* aac_decoder_destroy;
    struct BrowserCooperativeIo** active_io;
    struct BrowserTlsState* tls;
    struct GuiCanvas** ui_canvas;
    int** ui_wx; int** ui_wy; int** ui_ww; int** ui_wh;
    int** ui_mouse_x; int** ui_mouse_y;
    /* DevTools state pointer (tab-swapped). */
    struct BdState** bd_state;
    /* Browser functions. */
    void (*draw_browser)(struct GuiCanvas*,int,int,int,int,int,int);
    void (*paint_invalidate)(int);
    unsigned (*net_begin)(const char*);
    void (*net_end)(unsigned,int,int,usize);
    int (*http_ex)(const struct KernelApi*,http_request_ex_alloc_t,const char*,const char*,
                   const char*,const void*,usize,const char*,int,struct HttpResponse*);
    usize (*request_headers_for)(const char*,const char*,int,unsigned,const char*,int,char*,usize);
    const struct HttpTlsPolicy* (*tls_resource)(const struct BrowserTlsState*,const char*,const char*);
    int (*tls_stream)(const struct KernelApi*,http_request_stream_t,const char*,const char*,int,
                      const struct HttpStreamSink*,struct HttpResponse*,const struct HttpTlsPolicy*);
    int (*file_url_to_path)(const char*,char*,usize);
    void (*response_init)(struct HttpResponse*);
    int (*open_media_http)(const struct KernelApi*,int*);
    void (*close_media_http)(const struct KernelApi*,int);
};

/* Library entry points. A missing member means "service unavailable". */
struct BrowserSvcApi {
    u32 version, size;
    /* Cookies (browser_cookie.h). */
    int (*cookies_load)(const struct KernelApi*);
    void (*cookies_shutdown)(const struct KernelApi*);
    usize (*cookies_build_header)(const char*,char*,usize);
    usize (*cookies_get_document)(const char*,char*,usize);
    int (*cookies_set_document)(const struct KernelApi*,const char*,const char*);
    int (*cookies_store_response)(const struct KernelApi*,const char*,const char*,usize);
    /* Built-in image decoders (browser_image.h). */
    int (*image_decode)(const struct KernelApi*,const u8*,usize,struct BrowserBitmap*);
    int (*gif_decode_animation)(const struct KernelApi*,const u8*,usize,struct BrowserAnimation*);
    int (*png_decode_scaled)(const struct KernelApi*,const u8*,usize,u32,u32,struct BrowserBitmap*);
    int (*image_dimensions)(const u8*,usize,u32*,u32*);  /* browser_image_probe.h */
    /* Media engine (browser_media.h). */
    void (*close_video_codecs)(const struct KernelApi*);
    void (*close_audio_codec)(const struct KernelApi*);
    void (*update_video_clock)(const struct KernelApi*,struct BrowserImage*);
    void (*media_error_status)(struct BrowserImage*);
    int (*download_media_step)(const struct KernelApi*,struct BrowserImage*);
    int (*load_video_resource)(const struct KernelApi*,struct BrowserImage*);
    int (*load_audio_resource)(const struct KernelApi*,struct BrowserImage*);
    void (*refill_video_audio)(const struct KernelApi*,struct BrowserImage*);
    u32 (*media_buffer_lead_seconds)(const struct BrowserImage*);
    void (*configure_media_range)(struct BrowserImage*);
    void (*refresh_mp4_stream_metadata)(struct BrowserImage*);
    void (*advance_video_images)(const struct KernelApi*);
    void (*service_stream_playback)(const struct KernelApi*);
    int (*hit_video_box)(int,int,int,int,int);
    void (*handle_video_click)(const struct KernelApi*,int,int,int);
    /* DevTools (browser_devtools.h); state stays in BROWSER.BIN. */
    int (*bd_init)(const struct KernelApi*,void (*)(const char*));
    void (*bd_shutdown)(void);
    void (*bd_log)(const char*,const char*);
    u32 (*bd_net_begin)(const char*);
    void (*bd_net_update)(u32,usize);
    void (*bd_net_end)(u32,int,const char*,usize);
    int (*bd_key)(const struct KeyboardEvent*);
    int (*bd_pointer)(int,int,unsigned,unsigned);
    void (*bd_draw)(struct GuiCanvas*,int,int,int,int);
    /* Private per-tab QuickJS loader (browser_module.h). */
    int (*module_open)(const struct KernelApi*,struct BrowserModule*);
    /* CSS Color 4 named colours (browser_css_colors.h). */
    int (*css_named_color)(const char*,unsigned*);
    /* Extensions (browser_extensions.h); enabled state is per process. */
    void (*ext_load)(const struct KernelApi*);
    usize (*ext_headers)(const struct BrowserFetchInfo*,char*,usize);
    const char* (*ext_navigator_script)(void);
    void (*ext_page_loaded)(const char*,int);
    void (*ext_command)(const struct KernelApi*,const char*,const char*);
    void (*ext_page)(char*,usize);
    /* HTML parser and DOM tree operations (browser_dom.h). */
    int (*dom_parse)(struct BrowserDomDocument*,const struct KernelApi*,const char*,usize);
    void (*dom_destroy)(struct BrowserDomDocument*);
    const char* (*dom_attr)(const struct BrowserDomNode*,const char*);
    int (*dom_is)(const struct BrowserDomNode*,const char*);
    usize (*dom_text)(const struct BrowserDomNode*,char*,usize);
    struct BrowserDomNode* (*dom_create)(struct BrowserDomDocument*,const char*,int);
    int (*dom_set_text)(struct BrowserDomDocument*,struct BrowserDomNode*,const char*);
    int (*dom_set_attribute)(struct BrowserDomDocument*,struct BrowserDomNode*,const char*,const char*);
    int (*dom_append)(struct BrowserDomNode*,struct BrowserDomNode*);
    int (*dom_insert)(struct BrowserDomNode*,struct BrowserDomNode*,struct BrowserDomNode*);
    void (*dom_remove)(struct BrowserDomNode*);
    const struct BrowserDomNode* (*dom_scope)(const struct BrowserDomNode*);
    int (*dom_connected)(const struct BrowserDomNode*);
    int (*dom_attach_shadow)(struct BrowserDomNode*,struct BrowserDomNode*);
    const struct BrowserDomNode* (*dom_render_first)(const struct BrowserDomNode*);
    const struct BrowserDomNode* (*dom_render_next)(const struct BrowserDomNode*);
};

/* The library's only KLIB export. Returns 0 if host is incompatible. */
typedef const struct BrowserSvcApi* (*browser_svc_open_t)(const struct BrowserSvcHost*);

#endif
