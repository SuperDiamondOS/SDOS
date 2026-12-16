/* Included after browser helpers: this adapter owns page-local JS resources,
   queues network work outside the JS stack, and exposes no raw kernel API. */
#include "../../../LIBS/LANG/QUICKJS.LIB/web_api.h"
#include "desktop_api.h"
#include "browser_resource.h"
#include "browser_http_headers.h"
#include "browser_retry.h"
#include "browser_devtools.h"
#include "browser_hotkey.h"
#include "browser_module.h"
static void browser_debug_log(int,const char*);
static void browser_status_mirror_skip(void);
static unsigned browser_net_begin(const char*);
static void browser_net_update(unsigned,usize);
static void browser_net_end(unsigned,int,int,usize);
static void browser_js_keyboard(int);
static void js_release_keys(void);
static void browser_js_pointer(int,int,int,int);
static int browser_debug_pointer(int,int,int,int);
static const struct WebApi* js;
static const struct KernelApi* js_kernel;
static int js_library=-1,js_dirty,js_busy,js_audio,js_keys,js_exit_requested;
static struct BrowserModule js_module;
static void* browser_js_export(const char* name) {
    if(js_module.base)return browser_module_export(&js_module,name);
    return js_kernel&&js_library>=0&&js_kernel->lib_get_export?js_kernel->lib_get_export(js_library,name):0;
}
static int js_paint_pending;
#define JS_PAINT_FULL 1
#define JS_PAINT_TOOLS 2
#define JS_PAINT_CSS 4
#define JS_PAINT_STATUS 8
static void browser_paint_invalidate(int full) {js_paint_pending|=full?JS_PAINT_FULL:JS_PAINT_STATUS;}
static void browser_io_paint(void);
static int browser_canvas_visible(void);
static void browser_cursor_service(void);
static u32 js_last_frame;
static int js_http_library=-1,js_image_pins[2]={-1,-1},js_image_pins_tried;
static http_request_stream_t js_http_stream;
static http_request_ex_alloc_t js_http_post;
static int js_http_modern;
struct HttpAsyncRequest;
static int (*js_async_open)(const struct KernelApi*,const char*,const char*,int,const struct HttpStreamSink*,struct HttpResponse*,struct HttpAsyncRequest**);
static int (*js_async_poll)(struct HttpAsyncRequest*,usize);
static void (*js_async_close)(struct HttpAsyncRequest*);
static void js_network_cancel(void);
static void js_network_poll_io(void);
static int js_host_depth;
static u8 js_io_buttons;
static int js_lazy_store(int,struct HttpResponse*,double*);
static int js_lazy_prepare(int);
static void js_lazy_clear(void);
static void js_lazy_clear_range(int,int);
static int js_force_start;
static int js_layout_locked;
static int js_styles_dirty;
static u8 js_held_keys[256];
static struct BrowserHotkey js_hotkeys;
static char browser_key_queue[64];
static unsigned browser_key_read,browser_key_write;
static int js_pointer_x=-9999,js_pointer_y=-9999;
static struct BrowserDomNode** js_nodes;
static unsigned js_count;
struct JsBox {int x,y,w,h,canvas,z,hit,layer;};
static struct JsBox* js_boxes;
struct JsOverlay {const struct BrowserDomNode* node;struct BrowserStyle style;int form,first,end,x,y,w,h,z;};
static struct JsOverlay* js_overlays;
static unsigned js_overlay_count;
static const struct BrowserDomNode* js_layout_root;
static int js_layout_z,js_layout_layer;
struct JsRequest {
    int id,image,method,redirect_error,omit_credentials,realm;
    char url[BROWSER_URL_MAX];char headers[BROWSER_SCRIPT_HEADERS_MAX];
    u8* body;usize body_size;
};
#include "browser_frames.h"
static struct JsRequest* js_requests;
static unsigned js_read,js_write;
static usize js_queued_body_bytes;
static void js_request_release(struct JsRequest* request) {
    if(request->body){js_kernel->mem_free(request->body);js_queued_body_bytes-=request->body_size;}
    request->body=0;request->body_size=0;
}
static void js_requests_clear(void) {
    if(js_requests)while(js_read!=js_write)js_request_release(&js_requests[js_read++%BROWSER_SCRIPT_REQUEST_COUNT]);
}
static struct JsBox js_view_box(unsigned id) {
    struct JsBox box=id<=js_count?js_boxes[id]:(struct JsBox){0};
    if(!box.layer||!css_overlay_fixed[box.layer-1])box.y-=(int)g_scroll*9;
    box.y-=browser_css_scroll_offset(id);
    return box;
}
static void js_append_int(char* text,usize cap,int value) {
    if(value<0){str_append(text,cap,"-");value=-value;}
    append_usize_text(text,cap,(usize)value);
}
static int js_origin(const char* url) {
    /* Until CORS is implemented, scripts are restricted to their own origin.
       Remote documents can never access file:// or kernel filesystem APIs. */
    if(ci_starts(g_url,"file://"))return ci_starts(url,"file://");
    return resource_same_origin(g_url,url);
}
static int js_request_origin(int realm,const char* url) {struct JsFrame* f=js_frame_by_realm(realm);return realm?f&&js_frame_allowed(f,url):js_origin(url);}
static int js_script_origin_in(int realm,const char* url,int classic) {
    struct JsFrame* f=js_frame_by_realm(realm);const char* base=f?f->url:g_url;
    if(realm&&!f)return 0;
    return classic?resource_classic_script_allowed(base,url)||js_request_origin(realm,url):js_request_origin(realm,url);
}
static int js_script_origin(const char* url,int classic) {
    return classic?resource_classic_script_allowed(g_url,url)||js_origin(url):js_origin(url);
}
static void js_log_error(void) {
    /* A guarded native abort may bypass a host callback's normal return. */
    js_host_depth=0;
    if(!js)return;
    const char* error=js->error();
    if(error&&error[0]){str_copy(g_status,"JS: ",sizeof(g_status));str_append(g_status,sizeof(g_status),error);}
    else if(!g_status[0])str_copy(g_status,"JavaScript host operation failed; inspect DevTools Network.",sizeof(g_status));
    g_status_color=196;browser_paint_invalidate(0);browser_debug_log(2,error&&error[0]?error:g_status);
}
static int browser_js_defer(const struct BrowserDomNode* node,const struct BrowserStyle* style,int form) {
    if(!js||!css_scratch||style->position<2||node==js_layout_root)return 0;
    if(js_overlay_count<64){unsigned index=js_overlay_count++;struct JsOverlay* o=&js_overlays[index];
        *o=(struct JsOverlay){0};o->node=node;o->style=*style;o->form=form;o->z=js_layout_z+style->z+1;
        css_overlay_parent[index]=css_parent;
        if(css_parent>=0)css_overlay_inherited[index]=css_boxes[css_parent].style;else style_default(&css_overlay_inherited[index]);
        css_overlay_fixed[index]=(style->position==3&&!node->realm)||(js_layout_layer&&css_overlay_fixed[js_layout_layer-1]);
    }
    return 1;
}
#include "browser_iframe_layout.h"
#include "browser_resize.h"
#include "browser_reflow.h"
static void js_refresh_inline_styles(void) {
    if(!js_styles_dirty||!js_nodes)return;
    js_styles_dirty=0;
    for(usize i=0;i<g_css_count;)if(g_css[i].source){for(usize j=i+1;j<g_css_count;j++)g_css[j-1]=g_css[j];g_css_count--;}else i++;
    for(unsigned i=1;i<=js_count;i++)if(browser_dom_is(js_nodes[i],"style")&&browser_dom_connected(js_nodes[i]))load_document_styles(js_nodes[i],g_url);
}
static void js_relayout(void) {
    if(!js_dirty||!g_dom_ready||js_layout_locked||g_media_receiving)return;
    js_refresh_inline_styles();
    const struct KernelApi* layout_api=g_document.api?g_document.api:js_kernel;
    usize media_count=g_image_count;
    struct BrowserImage* media=browser_reflow_media_save(layout_api);
    if(media_count&&!media)return;
    usize native_count=!js?g_field_count:0;
    struct BrowserField* native_fields=native_count?layout_api->mem_alloc(native_count*sizeof(*native_fields)):0;
    if(native_count&&!native_fields){layout_api->mem_free(media);return;}
    for(usize i=0;i<native_count;i++)native_fields[i]=g_fields[i];
    js_dirty=0;js_paint_pending=1;
    /* DOM-only reflow does not refetch stylesheets or execute scripts again. */
    usize scroll=g_scroll;
    int active=g_active_field,opened=g_open_select;
    unsigned active_id=active>=0?g_fields[active].js_id:0,open_id=opened>=0?g_fields[opened].js_id:0;
    usize cursor=active>=0?g_fields[active].cursor:0;
    const struct KernelApi* media_api=g_media_api;
    g_media_api=layout_api;
    reset_page_layout();
    js_overlay_count=0;js_layout_root=0;js_layout_z=js_layout_layer=0;
    css_view_width=css_containing_w=browser_viewport_width();
    if(js_boxes)for(unsigned i=0;i<=js_count;i++)js_boxes[i]=(struct JsBox){0};
    struct BrowserStyle style;style_default(&style);render_dom_node(g_document.root,&style,-1);
    g_normal_lines=g_js_scroll_lines=g_line_count;
    for(unsigned i=0;i<js_overlay_count;i++) {
        struct JsOverlay* o=&js_overlays[i];struct BrowserStyle* s=&o->style;
        struct CssGeometry cb={0,0,css_view_width,g_css_view_height};
        struct JsFrame* frame=js_frame_by_realm(o->node->realm);
        int saved_view_width=css_view_width,saved_view_height=g_css_view_height;
        if(frame&&frame->id){browser_frame_layout_geometry(frame);css_view_width=frame->width;g_css_view_height=frame->height;}
        if(frame&&frame->id)cb=(struct CssGeometry){frame->x,frame->y,frame->width,frame->height};
        for(int parent=css_overlay_parent[i],depth=0;parent>=0&&depth<64;depth++){
            struct CssBox* b=&css_boxes[parent];const char* transform=css_property(&b->style,CP_TRANSFORM);
            if(b->node->realm!=o->node->realm)break;
            int transformed=transform&&!ci_equal(transform,"none");
            if((s->position!=3&&b->style.position)||transformed){
                struct JsBox box=js_boxes[b->node->js_id];int border=b->style.border_width;
                cb=(struct CssGeometry){box.x+border,box.y+border,gui_max_int(0,box.w-2*border),gui_max_int(0,box.h-2*border)};break;
            }parent=b->parent;
        }
        css_containing_w=cb.w;css_containing_h=cb.h;
        css_resolve_box(s,&css_overlay_inherited[i]);
        int budget=256,preferred=0;
        if(!s->has_width&&(s->edges&5)!=5)preferred=css_preferred_width(o->node,&css_overlay_inherited[i],cb.w,&budget);
        struct CssGeometry geometry=css_positioned_geometry(s,cb,preferred,0);
        o->w=geometry.w;
        new_line();o->first=(int)g_line_count-1;
        js_layout_root=o->node;js_layout_z=o->z;js_layout_layer=(int)i+1;
        usize columns=g_layout_columns;g_layout_columns=(usize)gui_max_int(1,(o->w+7)/8);g_layout_indent_px=0;
        css_parent=css_overlay_parent[i];css_forced_width=o->w;
        css_forced_height=s->has_height||(s->edges&10)==10||css_property(s,CP_RATIO)?geometry.h:-1;css_force_pending=1;
        unsigned first_box=css_box_count;
        render_dom_node(o->node,&css_overlay_inherited[i],o->form);g_layout_columns=columns;
        css_force_pending=0;css_parent=-1;
        o->end=(int)g_line_count;
        struct JsBox root=js_boxes[o->node->js_id];
        geometry=css_positioned_geometry(s,cb,preferred,root.h);
        o->x=geometry.x;o->y=geometry.y;o->w=geometry.w;o->h=geometry.h;
        css_overlay_text_x[i]=-root.x;css_overlay_text_y[i]=o->first*9-root.y;
        int dx=o->x-root.x,dy=o->y-root.y;
        if(!o->node->realm&&s->position!=3&&o->y+o->h>0&&(usize)((o->y+o->h+8)/9)>g_js_scroll_lines)g_js_scroll_lines=(usize)(o->y+o->h+8)/9;
        for(unsigned j=first_box;j<css_box_count;j++){unsigned id=css_boxes[j].node->js_id;
            if(id&&id<=js_count&&js_boxes[id].layer==js_layout_layer){js_boxes[id].x+=dx;js_boxes[id].y+=dy;}
        }
        js_boxes[o->node->js_id]=(struct JsBox){o->x,o->y,o->w,o->h,root.canvas,o->z,!s->pointer_none,js_layout_layer};
        css_view_width=saved_view_width;g_css_view_height=saved_view_height;
    }
    js_layout_root=0;js_layout_z=js_layout_layer=0;g_layout_indent_px=0;
    /* Center/right alignment is only final once the whole line is laid out. */
    for(usize i=0;i<g_field_count;i++) {
        struct BrowserField* f=&g_fields[i];
        if(!f->js_id||f->hidden||f->line<0)continue;
        struct JsBox* b=&js_boxes[f->js_id];
        struct JsOverlay* o=b->layer?&js_overlays[b->layer-1]:0;
        if(!o||o->node!=js_nodes[f->js_id])b->x=(o?o->x+css_overlay_text_x[b->layer-1]:0)+browser_line_x(0,o?o->w:(int)g_layout_columns*8,(usize)f->line)+(int)f->start*8;
    }
    if(js_boxes)browser_css_finish_layout();
    g_media_api=media_api;
    browser_reflow_media_restore(layout_api,media,media_count);
    /* Without a JS host the unchanged DOM has stable field order. */
    for(usize i=0;i<native_count&&i<g_field_count;i++) {
        str_copy(g_fields[i].value,native_fields[i].value,sizeof(g_fields[i].value));
        g_fields[i].cursor=native_fields[i].cursor;
        if(g_fields[i].select)g_fields[i].selected_option=native_fields[i].selected_option;
    }
    if(native_fields)layout_api->mem_free(native_fields);
    for(usize i=0;i<g_field_count;i++) {
        struct BrowserField* field=&g_fields[i];
        if(js&&field->js_id&&field->js_id<=js_count) {
            const char* value=browser_dom_attr(js_nodes[field->js_id],"value");
            if(value) {
                str_copy(field->value,value,sizeof(field->value));
                if(field->select)for(usize option=field->option_start;option<field->option_start+field->option_count;option++)
                    if(browser_reflow_text_equal(value,g_options[option].value)){field->selected_option=option;break;}
            }
        }
        if(active_id?g_fields[i].js_id==active_id:(int)i==active) {
            g_active_field=(int)i;usize length=str_len(g_fields[i].value);
            g_fields[i].cursor=cursor<length?cursor:length;
        }
        if(open_id?g_fields[i].js_id==open_id:(int)i==opened)g_open_select=(int)i;
    }
    css_containing_w=css_view_width;css_containing_h=g_css_view_height;
    g_scroll=scroll<g_js_scroll_lines?scroll:g_js_scroll_lines?g_js_scroll_lines-1:0;
    g_paint_start=0;g_paint_end=(int)g_normal_lines;
}
#include "browser_forms.h"
static int js_canvas_id_allowed(struct JsFrame* owner,int realm,double value,int image_only) {
    if(value<1||value>2147483647.0||value!=(int)value)return 0;
    int id=(int)value,base=100000+(owner?(int)owner->id:0)*100000;
    if(id>=base&&id<base+100000)return 1;
    return !image_only&&(unsigned)id<=js_count&&js_nodes[id]&&js_nodes[id]->realm==realm&&browser_dom_is(js_nodes[id],"canvas");
}
#include "browser_crypto.h"
#include "browser_storage.h"
static char* js_cookie_reply;
#define JS_COOKIE_REPLY_SIZE 40960U
#include "browser_workers.h"
/* Script watchdog. Page JavaScript runs on the browser's own thread, so a long
   script stops painting and input. While a script runs, the runtime calls the
   "pump" host operation about every 16 ms. After JS_BUSY_NOTICE_MS without
   the browser getting control back, a banner with a Stop button is painted
   over the page; after JS_HANG_KILL_MS (or Stop / window close) every script
   in the tab is stopped and the tab shows a crash page. The browser itself
   never stays frozen. */
#define JS_BUSY_NOTICE_MS 3000U
/* Cloudflare Turnstile legitimately runs single chunks of ~20 s on a laptop
   CPU under QuickJS; the banner keeps Stop/close usable meanwhile. */
#define JS_HANG_KILL_MS 60000U
static u32 js_ui_alive,js_busy_painted;
static int js_crash_pending;
static char js_crash_reason[128];
static void browser_js_alive(void){if(js_kernel&&js_kernel->uptime_ms)js_ui_alive=js_kernel->uptime_ms();js_busy_painted=0;}
static void browser_js_crash_request(const char* reason){
    if(!js_crash_pending)str_copy(js_crash_reason,reason,sizeof(js_crash_reason));
    js_crash_pending=1;
}
/* Paints the busy banner; returns 1 when the user asked to stop the page. */
static int browser_busy_banner(u32 stall){
    struct GuiCanvas* c=g_ui_canvas;
    if(!c||!g_ui_wx||!g_ui_wy||!g_ui_ww||!g_ui_wh)return 0;
    int x=*g_ui_wx+8,y=*g_ui_wy+47+browser_tab_row_height,w=*g_ui_ww-29,h=12;
    if(w<120)return 0;
    int stop=0;struct GuiMouseInput mouse;
    if(!gui_mouse_sample(c,js_kernel,js_io_buttons,&mouse)){
        int left=(mouse.buttons&MOUSE_BTN_LEFT)!=0,previous=(js_io_buttons&MOUSE_BTN_LEFT)!=0;
        if(left&&!previous){
            if(gui_window_hit_close(mouse.view_x,mouse.view_y,*g_ui_wx,*g_ui_wy,*g_ui_ww)){js_exit_requested=1;stop=1;}
            else if(mouse.view_x>=x+w-52&&mouse.view_x<x+w&&mouse.view_y>=y&&mouse.view_y<y+h)stop=1;
        }
        js_io_buttons=mouse.buttons;
    }
    char text[96]="Page is busy: a script has run for ";
    js_append_int(text,sizeof(text),(int)(stall/1000U));
    str_append(text,sizeof(text)," s (stopped at ");
    js_append_int(text,sizeof(text),(int)(JS_HANG_KILL_MS/1000U));
    str_append(text,sizeof(text)," s)");
    usize fit=(usize)(w-60)/8U;if(str_len(text)>fit)text[fit]=0;
    gui_clip_rect(c,x,y,w,h);
    gui_fill_rect(c,x,y,w,h,214);gui_draw_text(c,x+4,y+2,16,text);
    gui_fill_rect(c,x+w-52,y+1,50,h-2,196);gui_draw_text(c,x+w-43,y+2,231,"Stop");
    gui_present(c);gui_clip_reset(c);
    js_paint_pending|=JS_PAINT_FULL;
    if(stop)browser_js_crash_request(js_exit_requested?"The browser window was closed while a script was running.":
                                                    "You stopped the page while a script was running.");
    return stop;
}
/* running: wall-clock ms the current JS entry has been executing (from the
   engine's pump). The stall is the shorter of that and the time since the
   browser last painted, so idle gaps between entries never count. */
static int browser_js_watchdog(u32 running){
    if(js_crash_pending)return 1;
    if(!js_kernel||!js_kernel->uptime_ms)return 0;
    u32 now=js_kernel->uptime_ms(),stall=now-js_ui_alive;
    if(running<stall)stall=running;
    if(stall>=JS_HANG_KILL_MS){
        browser_js_crash_request("A script ran for 60 seconds without letting the browser update.");return 1;
    }
    if(stall>=JS_BUSY_NOTICE_MS&&(!js_busy_painted||(u32)(now-js_busy_painted)>=250U)){
        js_busy_painted=now;if(browser_busy_banner(stall))return 1;
    }
    return 0;
}
#include "browser_serial.h"
static int js_host_impl(void* opaque,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* out) {
    struct JsFrame* owner=opaque;int realm=owner?owner->realm:0;
    if(owner&&owner->id&&(owner->disabled||!js_frame_attached(owner)))return -1;
    if(ci_starts(op,"serial-"))return js_serial_host(owner,op,n,count,bytes,size,out);
    if(ci_equal(op,"crypto-random"))return browser_random_reply(n,count,out);
    if(ci_equal(op,"media-matches")){out->kind=1;out->number=css_media_matches(text,text+str_len(text));return 0;}
    if(ci_starts(op,"worker-"))return js_workers_host(owner,op,text,n,count,bytes,size,out);
    if(ci_equal(op,"storage-load")||ci_equal(op,"storage-save")){
        char origin[512];int valid=owner&&!owner->opaque&&resource_http_origin(owner->origin,origin);
        return browser_storage_call(js_kernel,valid?origin:0,!valid,op,text,n,count,out);
    }
    if(ci_equal(op,"cookie-get")||ci_equal(op,"cookie-set")){
        int read=ci_equal(op,"cookie-get");
        out->kind=read?2:1;out->data="";out->length=0;out->number=0;
        /* Cookie scope comes from the native document, not mutable JS location. */
        const char* url=owner?js_frame_document_url(owner):"";
        if(!ci_starts(url,"https://")&&!ci_starts(url,"http://"))return 0;
        if(owner->opaque){out->kind=1;out->number=-1;return 0;}
        if(read){
            if(!js_cookie_reply)js_cookie_reply=js_kernel->mem_alloc(JS_COOKIE_REPLY_SIZE);
            if(!js_cookie_reply)return -1;
            out->length=browser_cookies_get_document(url,js_cookie_reply,JS_COOKIE_REPLY_SIZE);out->data=js_cookie_reply;
        }
        else browser_cookies_set_document(js_kernel,url,text);
        return 0;
    }
    unsigned id=count&&n[0]>0&&n[0]<=js_count?(unsigned)n[0]:0;
    struct BrowserDomNode* node=id?js_nodes[id]:0;
    if(ci_equal(op,"canvas-authorize")){
        int image=ci_equal(text,"image")||ci_equal(text,"image-prepare");
        int allowed=count&&js_canvas_id_allowed(owner,realm,n[0],image);
        if(allowed&&ci_equal(text,"canvas-image"))allowed=count==17&&js_canvas_id_allowed(owner,realm,n[1],0);
        out->kind=1;out->number=allowed;return 0;
    }
    if(ci_starts(op,"frame-"))return js_frame_host(owner,op,text,n,count,bytes,size,out);
    /* dom-create takes a node-kind flag, not an existing node ID. */
    if(ci_starts(op,"dom-")&&!ci_equal(op,"dom-create")&&node&&node->realm!=realm)return -1;
    if(ci_equal(op,"dom-navigate")){
        if(owner&&owner->id){if(count!=1||n[0]!=0||size)return -1;struct BrowserDomNode* frame=js_nodes[owner->id];if(!frame)return -1;struct BrowserDomDocument* document=js_frame_document(js_frame_by_realm(frame->realm));browser_dom_set_attribute(document,frame,"srcdoc",0);int rc=browser_dom_set_attribute(document,frame,"src",text);if(!rc)js_blob_frame_start(owner);return rc;}
        return count==1&&(n[0]==0||n[0]==1)?browser_form_queue(text,(int)n[0],bytes,size):-1;
    }
    if(ci_equal(op,"dom-focus")){browser_form_focus(id);if(js_frame_state&&owner)js_frame_state->focus=owner->id;return 0;}
    if(ci_equal(op,"pump")){js_network_poll_io();browser_cursor_service();
        /* Reply 1 tells the runtime to stop all script in this tab now. */
        if(browser_js_watchdog(count?(u32)n[0]:0U)){out->kind=1;out->number=1;}return 0;}
    if(ci_equal(op,"image-prepare")){int base=100000+(owner?(int)owner->id:0)*100000;return count&&n[0]>=base&&n[0]<base+100000?js_lazy_prepare((int)n[0]):-1;}
    if(ci_equal(op,"log")){set_status(text);browser_status_mirror_skip();browser_debug_log(count?(int)n[0]:0,text);return 0;}
    if(ci_equal(op,"invalidate")){if(browser_canvas_visible())js_paint_pending|=JS_PAINT_FULL;return 0;}
    if(ci_equal(op,"fetch")||ci_equal(op,"image")) {
        int image=ci_equal(op,"image"),method=0,redirect_error=0,omit_credentials=0;
        int image_base=100000+(owner?(int)owner->id:0)*100000;
        if(image&&(!count||n[0]<image_base||n[0]>=image_base+100000))return -1;
        usize header_size=size;
        if(!js_requests||!count||!(n[0]>=1&&n[0]<=2147483647)||n[0]!=(int)n[0]||
           str_len(text)>=BROWSER_URL_MAX||js_write-js_read>=BROWSER_SCRIPT_REQUEST_COUNT)return -1;
        if(count!=1) {
            if(image||count!=5||(n[1]!=0&&n[1]!=1&&n[1]!=2)||!(n[2]>=0&&n[2]<BROWSER_SCRIPT_HEADERS_MAX)||
               n[2]!=(usize)n[2]||(n[3]!=0&&n[3]!=1)||(n[4]!=0&&n[4]!=1))return -1;
            method=(int)n[1];header_size=(usize)n[2];redirect_error=(int)n[3];omit_credentials=(int)n[4];
        }
        if(header_size>size||!resource_request_headers(bytes,header_size))return -1;
        usize body_size=size-header_size;
        if((body_size&&!method)||body_size>BROWSER_SCRIPT_BODY_LIMIT||
           body_size>BROWSER_SCRIPT_QUEUED_BODY_LIMIT-js_queued_body_bytes||(size&&!bytes))return -1;
        if(!js_request_origin(realm,text)){unsigned log=browser_net_begin(text);browser_net_end(log,0,-10004,0);return -1;}
        if(method&&ci_starts(text,"file://"))return -1;
        u8* body=body_size?js_kernel->mem_alloc(body_size):0;if(body_size&&!body)return -1;
        for(usize i=0;i<body_size;i++)body[i]=bytes[header_size+i];
        struct JsRequest* r=&js_requests[js_write++%BROWSER_SCRIPT_REQUEST_COUNT];
        *r=(struct JsRequest){.id=(int)n[0],.image=image,.method=method,.redirect_error=redirect_error,.realm=realm,
            .omit_credentials=omit_credentials,.body=body,.body_size=body_size};
        js_queued_body_bytes+=body_size;str_copy(r->url,text,sizeof(r->url));
        for(usize i=0;i<header_size;i++)r->headers[i]=(char)bytes[i];r->headers[header_size]=0;return 0;
    }
    if(ci_equal(op,"dom-create")) {
        unsigned slot=js_node_slot();if(!slot)return -1;
        node=browser_dom_create(js_frame_document(owner),text,count&&n[0]);if(!node)return -1;node->realm=realm;
        if(ci_equal(text,"#document-fragment")||ci_equal(text,"#shadow-root"))node->type=BROWSER_DOM_FRAGMENT;
        if(ci_equal(text,"#comment"))node->type=BROWSER_DOM_COMMENT;
        node->js_id=slot;js_nodes[slot]=node;out->kind=1;out->number=slot;return 0;
    }
    if(ci_equal(op,"dom-text")){
        if(!node)return -1;
        if(browser_dom_is(node,"style")||browser_dom_is(node->parent,"style"))js_styles_dirty=1;
        const struct BrowserDomNode* t=node->type==BROWSER_DOM_TEXT?node:node->first_child;
        if(t&&t->type==BROWSER_DOM_TEXT&&!t->next_sibling&&t->text){const char* a=t->text;const char* b=text;while(*a&&*a==*b){a++;b++;}if(!*a&&!*b)return 0;}
        js_dirty=1;int rc=browser_dom_set_text(js_frame_document(owner),node,text);js_frames_mark_detached();return rc;
    }
    if(ci_equal(op,"dom-remove")){if(!node)return -1;browser_dom_remove(node);js_frames_mark_detached();js_dirty=js_styles_dirty=1;return 0;}
    if(ci_equal(op,"dom-append")){
        if(!node||count<2||n[1]<1||n[1]>js_count)return -1;
        struct BrowserDomNode* child=js_nodes[(int)n[1]];int moved=child&&child->parent;
        int rc=browser_dom_append(node,child);if(!rc&&moved)js_frames_retire_subtree(child);
        if(!rc)js_frames_start_attached(child);
        js_dirty=js_styles_dirty=1;return rc;
    }
    if(ci_equal(op,"dom-insert")){
        if(!node||count!=3||n[1]<1||n[1]>js_count||n[2]<1||n[2]>js_count)return -1;
        struct BrowserDomNode* child=js_nodes[(int)n[1]];int moved=child&&child->parent&&child!=js_nodes[(int)n[2]];
        int rc=browser_dom_insert(node,child,js_nodes[(int)n[2]]);if(!rc&&moved)js_frames_retire_subtree(child);
        if(!rc)js_frames_start_attached(child);
        js_dirty=js_styles_dirty=1;return rc;
    }
    if(ci_equal(op,"dom-shadow")){if(!node||count!=2||n[1]<1||n[1]>js_count)return -1;js_dirty=1;struct BrowserDomNode* root=js_nodes[(int)n[1]];int rc=browser_dom_attach_shadow(node,root);if(!rc)js_frames_start_attached(root);return rc;}
    if(ci_equal(op,"dom-attr")||ci_equal(op,"dom-remove-attr")) {
        if(!node)return -1;char name[129];usize at=0;while(text[at]&&text[at]!='\n'&&at+1<sizeof(name)){name[at]=text[at];at++;}name[at]=0;
        const char* value=ci_equal(op,"dom-remove-attr")?0:text[at]=='\n'?text+at+1:"";
        const char* old=browser_dom_attr(node,name);
        int navigate=browser_dom_is(node,"iframe")&&(ci_equal(name,"src")||ci_equal(name,"srcdoc")||ci_equal(name,"sandbox"));
        if(!old&&!value)return 0;
        if(!navigate&&old&&value){const char* a=old;const char* b=value;while(*a&&*a==*b){a++;b++;}if(!*a&&!*b)return 0;}
        js_dirty=1;int rc=browser_dom_set_attribute(js_frame_document(owner),node,name,value);
        if(!rc&&navigate){struct JsFrame* f=js_frame_by_id(id);if(f)js_blob_frame_start(f);else js_frame_ensure(id);}
        return rc;
    }
    if(ci_equal(op,"dom-rect")) {
        /* Geometry reads observe earlier DOM mutations in this same JS task. */
        js_relayout();
        static char reply[256];struct JsBox box=id?js_view_box(id):(struct JsBox){0};
        if(owner&&owner->id){box.x-=owner->x;box.y-=owner->y-(int)g_scroll*9;}
        if(!box.w&&!box.h)box.x=box.y=0;
        str_copy(reply,"{\"x\":",sizeof(reply));js_append_int(reply,sizeof(reply),box.x);
        str_append(reply,sizeof(reply),",\"y\":");js_append_int(reply,sizeof(reply),box.y);
        str_append(reply,sizeof(reply),",\"left\":");js_append_int(reply,sizeof(reply),box.x);
        str_append(reply,sizeof(reply),",\"top\":");js_append_int(reply,sizeof(reply),box.y);
        str_append(reply,sizeof(reply),",\"right\":");js_append_int(reply,sizeof(reply),box.x+box.w);
        str_append(reply,sizeof(reply),",\"bottom\":");js_append_int(reply,sizeof(reply),box.y+box.h);
        str_append(reply,sizeof(reply),",\"width\":");append_usize_text(reply,sizeof(reply),box.w);
        str_append(reply,sizeof(reply),",\"height\":");append_usize_text(reply,sizeof(reply),box.h);str_append(reply,sizeof(reply),"}");
        out->kind=2;out->data=reply;out->length=str_len(reply);return 0;
    }
    if(ci_equal(op,"dom-style")) {
        if(!node)return -1;
        js_relayout();
        const struct BrowserDomNode* chain[BROWSER_DOM_MAX_DEPTH];unsigned depth=0;
        for(const struct BrowserDomNode* p=node;p&&depth<BROWSER_DOM_MAX_DEPTH;p=p->parent?p->parent:p->tree_host)chain[depth++]=p;
        struct BrowserStyle style;style_default(&style);
        while(depth){const struct BrowserDomNode* p=chain[--depth];if(p->type==BROWSER_DOM_ELEMENT){struct BrowserStyle inherited=style;dom_style(p,&inherited,&style);}}
        struct JsBox box=js_view_box(id);static char reply[768];
        str_copy(reply,"{\"display\":\"",sizeof(reply));str_append(reply,sizeof(reply),style.hidden?"none":style.block?"block":"inline");
        str_append(reply,sizeof(reply),"\",\"visibility\":\"");str_append(reply,sizeof(reply),style.invisible?"hidden":"visible");
        str_append(reply,sizeof(reply),"\",\"position\":\"");str_append(reply,sizeof(reply),style.position==3?"fixed":style.position==2?"absolute":style.position==1?"relative":"static");
        str_append(reply,sizeof(reply),"\",\"width\":\"");js_append_int(reply,sizeof(reply),box.w);
        str_append(reply,sizeof(reply),"px\",\"height\":\"");js_append_int(reply,sizeof(reply),box.h);
        str_append(reply,sizeof(reply),"px\",\"font-size\":\"");js_append_int(reply,sizeof(reply),style.font_scale*9);
        str_append(reply,sizeof(reply),"px\",\"pointer-events\":\"");str_append(reply,sizeof(reply),style.pointer_none?"none":"auto");
        str_append(reply,sizeof(reply),"\",\"overflow\":\"");str_append(reply,sizeof(reply),style.overflow_hidden?"hidden":"visible");
        str_append(reply,sizeof(reply),"\"}");out->kind=2;out->data=reply;out->length=str_len(reply);return 0;
    }
    if(ci_equal(op,"audio-open")) {
        if(!js_audio&&js_kernel->audio_open) {
            if(js_kernel->audio_open(22050,2,16)==0)js_audio=22050;
            else if(js_kernel->audio_open(48000,2,16)==0)js_audio=48000;
        }
        out->kind=1;out->number=js_audio;return 0;
    }
    if(ci_equal(op,"audio-room")) {out->kind=1;if(js_audio&&js_kernel->audio_writable_frames&&js_kernel->audio_buffered_frames){js_kernel->audio_poll();usize queued=js_kernel->audio_buffered_frames();out->number=queued<3307?js_kernel->audio_writable_frames():0;}return 0;}
    if(ci_equal(op,"audio-write")) {if(!js_audio||!bytes||size%4||size>16384)return -1;return js_kernel->audio_write(bytes,size/4)<0?-1:0;}
    return -1;
}
static int js_host(void* opaque,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* out) {
    js_host_depth++;
    int rc=js_host_impl(opaque,op,text,n,count,bytes,size,out);
    js_host_depth--;
    return rc;
}
static int js_register_in(struct BrowserDomNode* node,unsigned parent,int realm) {
    unsigned id=js_node_slot();if(!id)return -1;
    js_nodes[id]=node;node->js_id=id;node->realm=realm;
    double n[]={id,parent,node->type==BROWSER_DOM_TEXT?3:node->type==BROWSER_DOM_DOCUMENT?9:1};
    if(js_call_in(realm,"__node",node->name?node->name:"#document",n,3,(const u8*)(node->text?node->text:""),str_len(node->text?node->text:"")))return -1;
    for(struct BrowserDomAttribute* a=node->first_attribute;a;a=a->next) {
        usize length=str_len(a->name)+str_len(a->value)+2;char* data=js_kernel->mem_alloc(length);if(!data)return -1;
        str_copy(data,a->name,length);str_append(data,length,"\n");str_append(data,length,a->value);
        int rc=js_call_in(realm,"__attribute",data,n,1,0,0);js_kernel->mem_free(data);if(rc)return -1;
    }
    for(struct BrowserDomNode* c=node->first_child;c;c=c->next_sibling)if(js_register_in(c,id,realm))return -1;
    return 0;
}
static int js_register(struct BrowserDomNode* node,unsigned parent){return js_register_in(node,parent,0);}
static int js_request(const char* target,struct HttpResponse* response,int cooperate,int classic);
static int js_request_in(int,const char*,struct HttpResponse*,int,int);
static int js_run_script_in(struct BrowserDomNode* node,int realm,const char* base) {
    if(browser_dom_is(node,"script")) {
        const char* type=browser_dom_attr(node,"type");
        if(type&&!ci_equal(type,"module")&&!ci_equal(type,"text/javascript")&&!ci_equal(type,"application/javascript"))return 0;
        const char* src=browser_dom_attr(node,"src");
        if(src&&src[0]) {
            char url[BROWSER_URL_MAX];absolute_url_from(base,src,url,sizeof(url));struct HttpResponse response;
            int classic=(!type||!ci_equal(type,"module"))&&!browser_dom_attr(node,"crossorigin");
            int request_rc=js_request_in(realm,url,&response,1,classic);
            if(request_rc){str_copy(g_status,"JS: external script request failed (code ",sizeof(g_status));
                js_append_int(g_status,sizeof(g_status),request_rc);str_append(g_status,sizeof(g_status),"): ");
                str_append(g_status,sizeof(g_status),url);browser_debug_log(2,g_status);return -1;}
            struct JsFrame* frame=realm?js_frame_by_realm(realm):0;
            if(realm&&(!frame||frame->pending||!js_frame_attached(frame))){local_response_free(js_kernel,&response);return -1;}
            double current[]={node->js_id},none[]={0};js_call_in(realm,"__currentScript","",current,1,0,0);
            int rc=js_eval_in(realm,response.body,response.body_length,url);if(rc)js_log_error();js_call_in(realm,"__currentScript","",none,1,0,0);
            local_response_free(js_kernel,&response);if(rc)return -1;
        } else {
            usize length=0;for(struct BrowserDomNode* c=node->first_child;c;c=c->next_sibling)length+=str_len(c->text?c->text:"");
            if(length>4U*1024U*1024U)return -1;char* source=js_kernel->mem_alloc(length+1);if(!source)return -1;source[0]=0;
            for(struct BrowserDomNode* c=node->first_child;c;c=c->next_sibling)str_append(source,length+1,c->text?c->text:"");
            double current[]={node->js_id},none[]={0};js_call_in(realm,"__currentScript","",current,1,0,0);
            int rc=js_eval_in(realm,source,length,base);if(rc)js_log_error();js_call_in(realm,"__currentScript","",none,1,0,0);
            js_kernel->mem_free(source);if(rc)return -1;
        }
    }
    return 0;
}
static void js_collect_scripts(struct BrowserDomNode* node,struct BrowserDomNode** out,unsigned* count) {
    if(browser_dom_is(node,"script")){if(*count<BROWSER_DOM_MAX_NODES)out[(*count)++]=node;return;}
    for(struct BrowserDomNode* c=node->first_child;c;c=c->next_sibling)js_collect_scripts(c,out,count);
}
static int js_scripts_in(struct BrowserDomNode* node,int realm,const char* base) {
    /* DOM nodes live in the page arena, but callbacks may detach siblings. */
    struct BrowserDomNode** scripts=js_kernel->mem_alloc(BROWSER_DOM_MAX_NODES*sizeof(*scripts));
    if(!scripts)return -1;
    unsigned count=0;js_collect_scripts(node,scripts,&count);int result=0;
    for(unsigned i=0;i<count;i++) {
        if(js_exit_requested){result=-1;break;}
        struct JsFrame* frame=realm?js_frame_by_realm(realm):0;
        if(realm&&(!frame||frame->pending||!js_frame_attached(frame))){result=-1;break;}
        /* A failed optional script must not suppress later tags or load events.
           js_run_script already records the request/JavaScript diagnostic. */
        if(js_run_script_in(scripts[i],realm,base))browser_debug_log(2,"Script tag failed; continuing with remaining tags.");
    }
    if(js_exit_requested)result=-1;
    js_kernel->mem_free(scripts);return result;
}
static int js_scripts(struct BrowserDomNode* node){return js_scripts_in(node,0,g_url);}
static int js_run_script(struct BrowserDomNode* node){return js_run_script_in(node,0,g_url);}
#include "browser_frame_runtime.h"
static void browser_js_stop(void) {
    js_workers_free();
    browser_random_clear();
    browser_form_cancel();
    js_host_depth=0;
    js_release_keys();browser_hotkey_reset(&js_hotkeys);
    js_network_cancel();
    js_serial_reset();
    js_lazy_clear();
    if(js){js->close();js=0;}
    js_frames_free();
    if(js_kernel&&js_library>=0)js_kernel->lib_close(js_library);js_library=-1;
    if(js_kernel)browser_module_close(js_kernel,&js_module);
    if(js_kernel&&js_http_library>=0)js_kernel->lib_close(js_http_library);
    js_http_library=-1;js_http_stream=0;js_http_post=0;
    js_async_open=0;js_async_poll=0;js_async_close=0;
    if(js_kernel)for(int i=0;i<2;i++){if(js_image_pins[i]>=0)js_kernel->lib_close(js_image_pins[i]);js_image_pins[i]=-1;}
    js_image_pins_tried=0;
    if(js_audio&&js_kernel->audio_stop)js_kernel->audio_stop();js_audio=0;
    if(js_keys&&js_kernel->keyboard_capture)js_kernel->keyboard_capture(0);js_keys=0;
    if(js_kernel){
        js_requests_clear();
        js_kernel->mem_free(js_cookie_reply);js_cookie_reply=0;
        js_kernel->mem_free(js_nodes);js_kernel->mem_free(js_boxes);js_kernel->mem_free(js_requests);js_kernel->mem_free(js_overlays);
    }
    js_nodes=0;js_boxes=0;js_requests=0;
    js_overlays=0;js_overlay_count=0;js_layout_root=0;g_normal_lines=g_js_scroll_lines=0;g_paint_start=0;g_paint_end=BROWSER_LINE_COUNT;
    js_count=js_read=js_write=0;js_queued_body_bytes=0;js_dirty=js_styles_dirty=js_busy=js_exit_requested=0;
    for(unsigned i=0;i<256;i++)js_held_keys[i]=0;
}
/* Called from the main loop (never inside a script) after the watchdog
   stopped the page: like a crashed Chrome tab, only this tab is replaced. */
static void browser_js_crash(const struct KernelApi* api) {
    char url[sizeof(g_url)];str_copy(url,g_url,sizeof(url));
    char reason[sizeof(js_crash_reason)];str_copy(reason,js_crash_reason,sizeof(reason));
    js_crash_pending=0;
    int closing=js_exit_requested;
    browser_debug_log(2,"Tab crashed: page script stopped responding and was stopped.");
    g_page=g_error_page;g_page_capacity=BROWSER_ERROR_PAGE_MAX;g_page[0]=0;
    str_append(g_page,g_page_capacity,
        "<html><body style=\"color:#202020;background:#E8EEF4\">"
        "<h1 style=\"color:#B02020\">This tab crashed</h1>"
        "<p>A script on this page stopped responding, so the browser stopped the page "
        "instead of freezing. Your other tabs are not affected.</p><p>Reason: ");
    page_append_escaped(reason);
    str_append(g_page,g_page_capacity,"</p><p>Page: ");
    page_append_escaped(url[0]?url:"(unknown)");
    str_append(g_page,g_page_capacity,"</p><p>Press Reload to try the page again.</p></body></html>");
    g_page_length=str_len(g_page);
    parse_page(api);
    str_copy(g_url,url,sizeof(g_url));str_copy(g_address,url,sizeof(g_address));g_address_cursor=str_len(g_address);
    str_copy(g_status,"Tab crashed: a page script stopped responding",sizeof(g_status));g_status_color=196;
    js_exit_requested=closing;js_paint_pending|=JS_PAINT_FULL;
}
static void browser_js_start(const struct KernelApi* api) {
    if(!g_dom_ready||(!js_force_start&&!find_dom_element(g_document.root,"script")&&!find_dom_element(g_document.root,"iframe")))return;
    js_kernel=api;js_crash_pending=0;browser_js_alive();
    js_nodes=api->mem_alloc((BROWSER_DOM_MAX_NODES+1)*sizeof(*js_nodes));
    js_boxes=api->mem_alloc((BROWSER_DOM_MAX_NODES+1)*sizeof(*js_boxes));
    js_requests=api->mem_alloc(BROWSER_SCRIPT_REQUEST_COUNT*sizeof(*js_requests));
    js_overlays=api->mem_alloc(64*sizeof(*js_overlays));
    if(!js_nodes||!js_boxes||!js_requests||!js_overlays){browser_js_stop();set_status("JavaScript: page host allocation failed");return;}
    for(unsigned i=0;i<=BROWSER_DOM_MAX_NODES;i++){js_nodes[i]=0;js_boxes[i]=(struct JsBox){0};}
    if(browser_tab_row_height) {
        if(browser_module_open(api,&js_module)){browser_js_stop();set_status(BROWSER_MODULE_ERROR);return;}
    } else {
        js_library=api->lib_open("/SDOS/LIBS/LANG/QUICKJS.LIB");
        if(js_library<0){browser_js_stop();set_status("JavaScript: QUICKJS.LIB unavailable");return;}
    }
    web_api_t get=(web_api_t)browser_js_export("sdweb_api");
    if(!get){browser_js_stop();set_status("JavaScript: sdweb_api export missing; rebuild QUICKJS.LIB");return;}
    js=get();
    if(!js||js->version<1||js->version>3){js=0;browser_js_stop();set_status("JavaScript: incompatible runtime API");return;}
    if(js->version>=3&&js_frames_init()){browser_js_stop();set_status("JavaScript: frame support files unavailable");return;}
    if(js->open(api,js_host,js_frame_by_id(0))){browser_js_stop();set_status("JavaScript: runtime allocation/init failed");return;}
    if(js->version>=3)js_workers_init();
    usize length=0,got=0;char* bootstrap=0;
    if(!api->fs_get_file_size("/SDOS/PROGRAMS/BROWSER/WEB.JS",&length)&&length<1024U*1024U)bootstrap=api->mem_alloc(length+1);
    if(!bootstrap||api->fs_read_file("/SDOS/PROGRAMS/BROWSER/WEB.JS",bootstrap,length,&got)||got!=length){if(bootstrap)api->mem_free(bootstrap);browser_js_stop();set_status("JavaScript: WEB.JS unavailable");return;}
    bootstrap[length]=0;int rc=js_frame_state?js_frame_bootstrap(js_frame_by_id(0)):js->eval(bootstrap,length,"WEB.JS");api->mem_free(bootstrap);
    double dimensions[]={browser_viewport_width(),g_css_view_height};
    if(rc||js_register(g_document.root,0)||js->call("__init",g_url,dimensions,2,0,0)){js_log_error();browser_js_stop();return;}
    if(js_frame_state){double root[]={0,0};js->call("__frameInit",g_url,root,2,0,0);}
    {   /* Extensions (e.g. Chromulator) align navigator.* with the HTTP identity. */
        const char* identity=browser_extensions_navigator_script();
        if(identity&&js->eval(identity,str_len(identity),"extensions"))js_log_error();
    }
    js_dirty=1;js_relayout();
    if(js_scripts(g_document.root)||js->call("__loaded","",0,0,0,0)||js->jobs())js_log_error();
    js_dirty=1;
}
static void browser_js_box(const struct BrowserDomNode* node,int x,int y,int w,int h,int canvas,int hit) {
    if(node->js_id&&node->js_id<=js_count&&(!js_boxes[node->js_id].canvas||canvas))js_boxes[node->js_id]=(struct JsBox){x,y,w,h,canvas,js_layout_z,hit,js_layout_layer};
}
static int browser_js_canvas_layout(const struct BrowserDomNode* node) {
    if(!js||!node->js_id)return 0;
    const char* a=browser_dom_attr(node,"width"),*b=browser_dom_attr(node,"height");
    int w=0,h=0;while(a&&*a>='0'&&*a<='9'&&w<4096)w=w*10+*a++-'0';while(b&&*b>='0'&&*b<='9'&&h<4096)h=h*10+*b++-'0';
    if(w<1)w=300;if(h<1)h=150;if(w>2048)w=2048;if(h>2048)h=2048;
    struct BrowserStyle base,style;style_default(&base);dom_style(node,&base,&style);
    int dw=style.has_width?style.width:w;
    int available=(int)g_layout_columns*8-g_layout_indent_px;if(dw>available)dw=available;if(dw<1)dw=1;
    int dh=style.has_height?style.height:h*dw/w;
    browser_js_box(node,g_layout_indent_px,(int)(g_line_count-1)*9,dw,dh,1,!style.pointer_none);add_vertical_space(dh);return 1;
}
struct JsCanvasFit {int x,y,w,h;};
static struct JsCanvasFit js_canvas_fit(int w,int h,int sw,int sh,int fit) {
    /* CSS lengths and native canvas surfaces are bounded to 2048. A cover
       rectangle can expand to 2048*2048, but these products stay in int32. */
    if(w<1||h<1||sw<1||sh<1||w>2048||h>2048||sw>2048||sh>2048)
        return (struct JsCanvasFit){0};
    int dw=w,dh=h;
    if(fit==3||(fit==4&&sw<=w&&sh<=h)){dw=sw;dh=sh;}
    else if(fit==1||fit==2||fit==4) {
        int by_width=w*sh<=h*sw;
        if(fit==2)by_width=!by_width;
        if(by_width)dh=sh*w/sw;
        else dw=sw*h/sh;
        if(dw<1)dw=1;
        if(dh<1)dh=1;
    }
    return (struct JsCanvasFit){(w-dw)/2,(h-dh)/2,dw,dh};
}
static unsigned js_canvas_sample(unsigned at,unsigned output,unsigned source) {
    /* Called only inside a validated fit rectangle: output <= 4194304 and
       at < output. Normal canvases use one 32-bit divide, not a 64-bit loop. */
    u32 center=2U*at+1U,denominator=2U*output;
    PlaybackCycles numerator=(PlaybackCycles)center*source;
    if(numerator<=0xffffffffU)return (u32)numerator/denominator;
    return playback_divide(numerator,denominator);
}
static int js_canvas_covered(struct JsBox box,int w,int h) {
    int left=gui_max_int(0,box.x),top=gui_max_int(0,box.y);
    int right=gui_min_int(w,box.x+box.w),bottom=gui_min_int(h,box.y+box.h);
    if(left>=right||top>=bottom)return 1;
    for(unsigned i=0;i<js_overlay_count;i++) {
        const struct JsOverlay* o=&js_overlays[i];const struct BrowserStyle* s=&o->style;
        /* Match the opaque backdrop actually drawn by draw_overlays. */
        if(!s->has_background)continue;
        int y=o->y-(s->position==3?0:(int)g_scroll*9);
        int t=(s->edges&10)==10?s->top:y;
        int b=(s->edges&10)==10?h-s->bottom:y+o->h;
        if(o->x<=left&&o->x+o->w>=right&&t<=top&&b>=bottom)return 1;
    }
    return 0;
}
static void js_draw_canvas_layer(struct GuiCanvas* canvas,int x,int y,int w,int h,int layer) {
    if(!js)return;
    int direct=canvas->fb&&canvas->use_backbuffer&&canvas->view_w==canvas->screen_w&&canvas->view_h==canvas->screen_h;
    for(unsigned id=1;id<=js_count;id++)if(js_boxes[id].canvas&&js_boxes[id].layer==layer) {
        struct JsBox b=js_view_box(id);if(layer==0&&js_canvas_covered(b,w,h))continue;
        int sw,sh;const u32* pixels=js->canvas(id,&sw,&sh);
        if(!pixels||sw<1||sh<1||b.w<1||b.h<1)continue;
        struct BrowserStyle base,style;style_default(&base);dom_style(js_nodes[id],&base,&style);
        struct JsCanvasFit fit=js_canvas_fit(b.w,b.h,sw,sh,style.object_fit);
        if(!fit.w||!fit.h)continue;
        int dx0=b.x<0?-b.x:0,dy0=b.y<0?-b.y:0;
        int dx1=b.w<w-b.x?b.w:w-b.x,dy1=b.h<h-b.y?b.h:h-b.y;
        int cx0=x+b.x+dx0,cy0=y+b.y+dy0,cx1=x+b.x+dx1,cy1=y+b.y+dy1;
        gui_clip_bounds_view(canvas,&cx0,&cy0,&cx1,&cy1);
        dx0=cx0-x-b.x;dy0=cy0-y-b.y;dx1=cx1-x-b.x;dy1=cy1-y-b.y;
        int source_x[2048];
        for(int dx=dx0;dx<dx1;dx++)source_x[dx]=dx>=fit.x&&dx<fit.x+fit.w?
            (int)js_canvas_sample((unsigned)(dx-fit.x),(unsigned)fit.w,(unsigned)sw):-1;
        for(int dy=dy0;dy<dy1;dy++) {
          const u32* source=dy>=fit.y&&dy<fit.y+fit.h?
            pixels+(usize)js_canvas_sample((unsigned)(dy-fit.y),(unsigned)fit.h,(unsigned)sh)*sw:0;
          for(int dx=dx0;dx<dx1;dx++) {
            u32 p=0;
            if(source&&source_x[dx]>=0)p=source[source_x[dx]];
            if(!(p>>24)&&!style.has_background)continue;
            u8 color=(p>>24)?rgb_palette((p>>16)&255,(p>>8)&255,p&255):style.background;
            int px=x+b.x+dx,py=y+b.y+dy;
            if(direct){if(px>=0&&py>=0&&px<canvas->screen_w&&py<canvas->screen_h)canvas->fb[(usize)py*canvas->screen_w+px]=color;}
            else gui_fill_rect(canvas,px,py,1,1,color);
          }
        }
    }
}
static int browser_canvas_visible(void) {
    int w=g_ui_ww?*g_ui_ww-29:(int)g_layout_columns*8,h=g_ui_wh?*g_ui_wh-58-browser_tab_row_height:g_css_view_height;
    for(unsigned id=1;id<=js_count;id++)if(js_boxes[id].canvas){
        struct JsBox b=js_view_box(id);
        if(b.w>0&&b.h>0&&b.x<w&&b.y<h&&b.x+b.w>0&&b.y+b.h>0&&
           (b.layer||!js_canvas_covered(b,w,h)))return 1;
    }
    return 0;
}
static void browser_js_draw(struct GuiCanvas* canvas,int x,int y,int w,int h) {
    js_draw_canvas_layer(canvas,x,y,w,h,0);
}
static void browser_js_draw_overlays(struct GuiCanvas* canvas,int x,int y,int w,int h) {
    if(!js)return;
    unsigned order[64];for(unsigned i=0;i<js_overlay_count;i++){unsigned j=i;while(j&&js_overlays[order[j-1]].z>js_overlays[i].z){order[j]=order[j-1];j--;}order[j]=i;}
    usize scroll=g_scroll;
    struct GuiCanvas* destination=canvas;
    for(unsigned i=0;i<js_overlay_count;i++) {
        struct JsOverlay* o=&js_overlays[order[i]];struct BrowserStyle* s=&o->style;
        struct GuiCanvas clipped_layer;
        if(!browser_frame_paint_clip(o->node,destination,x,y,w,h,&clipped_layer))continue;
        canvas=&clipped_layer;
        int oy=o->y-(css_overlay_fixed[order[i]]?0:(int)scroll*9);
        int text_x=x+o->x+css_overlay_text_x[order[i]],text_y=oy+css_overlay_text_y[order[i]];
        int top=oy;
        int bottom=oy+o->h;
        if(top<0)top=0;if(bottom>h)bottom=h;
        if(s->has_background&&!s->box_background&&bottom>top)gui_fill_rect(canvas,x+o->x,y+top,o->w,bottom-top,s->background);
        g_scroll=scroll;
        browser_css_paint_layer(canvas,x,y,w,h,(int)order[i]+1);
        draw_images(canvas,x,y,w,h,(int)order[i]+1);
        js_draw_canvas_layer(canvas,x,y,w,h,(int)order[i]+1);
        for(int line=o->first;line<o->end;line++) {
            int py=text_y+(line-o->first)*9+css_line_y[line]-browser_css_line_scroll(line);if(py>=h)continue;
            struct BrowserLine* l=&g_lines[line];int px=browser_line_x(text_x,o->w,line);
            int x0=x,y0=y,x1=x+w,y1=y+h,owner=css_line_owner[line];
            if(owner>=0&&!browser_css_clip_node(css_boxes[owner].node->js_id,x,y-(css_overlay_fixed[order[i]]?0:(int)scroll*9),&x0,&y0,&x1,&y1,1))continue;
            if(!gui_clip_bounds_view(canvas,&x0,&y0,&x1,&y1))continue;
            struct GuiCanvas clipped=*canvas;gui_clip_rect(&clipped,x0,y0,x1-x0,y1-y0);
            if(browser_css_draw_scaled_line(&clipped,l,px,y+py,x0,y0,x1-x0,y1-y0))continue;
            for(usize col=0;col<l->length;col++) {
                int xx=px+(int)col*8;if(xx<x||xx+8>x+w)continue;
                if(!l->transparent[col])gui_fill_rect(&clipped,xx,y+py,8,8,l->background[col]);
                gui_draw_char(&clipped,xx,y+py,l->foreground[col],l->text[col]);
                if(l->bold[col])gui_draw_char(&clipped,xx+1,y+py,l->foreground[col],l->text[col]);
            }
        }
        g_scroll=(usize)o->first;
        for(int line=o->first;line<o->end;){
            int end=line+1;while(end<o->end&&css_line_y[end]==css_line_y[line])end++;
            g_paint_start=line;g_paint_end=end;
            draw_fields(canvas,text_x,y+text_y+css_line_y[line],o->w,(h-text_y)/9);line=end;
        }
        g_scroll=scroll;browser_css_scrollbars(canvas,x,y,w,h,(int)order[i]+1);
    }
    g_scroll=scroll;g_paint_start=0;g_paint_end=(int)g_normal_lines;
}
/* Mirror the status bar into the DevTools console as "browser" entries, so
   browser-internal messages (load/TLS/HTTP/media errors) are kept in order with
   page logs. Progress updates that only change numbers log once per run. */
static char js_status_skeleton[96];
static unsigned browser_status_skeleton(char skeleton[96]) {
    unsigned n=0;
    for(const char* p=g_status;*p&&n+1<96;p++)if(*p<'0'||*p>'9')skeleton[n++]=*p;
    skeleton[n]=0;return n;
}
/* Page console output already reaches DevTools as a page log entry. */
static void browser_status_mirror_skip(void) {browser_status_skeleton(js_status_skeleton);}
static void browser_status_mirror(void) {
    char skeleton[96];unsigned n=browser_status_skeleton(skeleton);
    unsigned same=0;while(skeleton[same]&&skeleton[same]==js_status_skeleton[same])same++;
    if(!n||skeleton[same]==js_status_skeleton[same])return;
    str_copy(js_status_skeleton,skeleton,sizeof(js_status_skeleton));
    bd_log(g_status_color==196?"error":"browser",g_status);
}
static void browser_js_tick(void) {
    browser_js_alive();
    browser_status_mirror();
    u32 now=js_kernel&&js_kernel->uptime_ms?js_kernel->uptime_ms():js_last_frame+16;
    if(browser_css_tick(now))js_paint_pending|=JS_PAINT_CSS;
    if(!js)return;
    js_frames_service();
    if((u32)(now-js_last_frame)<16)return;js_last_frame=now;
    double n[]={now};if(js->call("__tick","",n,1,0,0)||js->jobs())js_log_error();
    if(js_frame_state)for(unsigned i=1;i<JS_FRAME_LIMIT;i++){struct JsFrame* f=&js_frame_state->frames[i];if(f->loaded&&!f->disabled&&js_call_in(f->realm,"__tick","",n,1,0,0))js_log_error();}
    js_workers_service(now);
#ifdef SDOS_WEB_DIAGNOSTICS
    u32 layout_started=js_kernel&&js_kernel->uptime_ms?js_kernel->uptime_ms():0;int layout_dirty=js_dirty;
#endif
    js_relayout();
#ifdef SDOS_WEB_DIAGNOSTICS
    if(layout_dirty&&js_kernel&&js_kernel->uptime_ms){u32 ms=js_kernel->uptime_ms()-layout_started;
        if(ms>=20)fprintf(stderr,"LAYOUT SLOW ms=%u rules=%u nodes=%u js_ms=%u\n",ms,(unsigned)g_css_count,js_count,layout_started-now);}
#endif
}
static void js_io_service(const struct KernelApi* api) {
    static u32 last_present;
    js_network_poll_io();
    if(js_host_depth){browser_cursor_service();if(api->yield)api->yield();return;}
    browser_js_keyboard(!g_address_focus&&g_active_field<0);
    if(g_ui_canvas) {
        struct GuiMouseInput mouse;
        if(!gui_mouse_sample(g_ui_canvas,api,js_io_buttons,&mouse)) {
            *g_ui_mouse_x=mouse.screen_x;*g_ui_mouse_y=mouse.screen_y;
            int left=(mouse.buttons&MOUSE_BTN_LEFT)!=0,previous=(js_io_buttons&MOUSE_BTN_LEFT)!=0;
            if(left&&!previous&&gui_window_hit_close(mouse.view_x,mouse.view_y,*g_ui_wx,*g_ui_wy,*g_ui_ww))js_exit_requested=1;
            int consumed=browser_debug_pointer(mouse.view_x,mouse.view_y,left,previous);
            int x=mouse.view_x-*g_ui_wx-8,y=mouse.view_y-*g_ui_wy-47-browser_tab_row_height;
            if(!consumed&&x>=0&&y>=0&&x<*g_ui_ww-29&&y<*g_ui_wh-58-browser_tab_row_height)
                browser_js_pointer(x,y,left,previous);
            js_io_buttons=mouse.buttons;
        }
    }
    if(browser_active_io&&js_exit_requested)browser_active_io->cancelled=1;
    browser_js_tick();
    u32 now=api->uptime_ms?api->uptime_ms():last_present+50;
    /* Receiving a packet must not require repainting the entire window. */
    if(g_ui_canvas&&(u32)(now-last_present)>=16){
        browser_io_paint();
        /* Budget from completion, not start: a slow paint must leave CPU time
           for the transfer/decoder before another frame is attempted. */
        last_present=api->uptime_ms?api->uptime_ms():now;
    }
    if(api->yield)api->yield();
}
static void browser_retry_notice(unsigned retries,int error) {
    char message[96]="Retrying download (attempt ";
    append_usize_text(message,sizeof(message),retries+1U);
    str_append(message,sizeof(message),"/3) after transport error ");
    js_append_int(message,sizeof(message),error);browser_debug_log(1,message);
}
static int browser_retry_wait(const struct KernelApi* api,struct BrowserCooperativeIo* io,u32 delay) {
    u32 start=api->uptime_ms?api->uptime_ms():0;
    /* The cap also handles a missing/stopped clock in legacy kernels. No
       sleeping inside a kernel call: input and other tasks keep being served. */
    for(unsigned turns=0;turns<65536U;turns++) {
        if(io&&io->cancelled)return 0;
        if(!api->uptime_ms||!api->yield||(u32)(api->uptime_ms()-start)>=delay)break;
        browser_cooperative_service(io);api->yield();
    }
    return !io||!io->cancelled;
}
static int browser_http_policy(const struct KernelApi* api,http_request_ex_alloc_t request,
                          const char* method,const char* url,const char* content_type,
                          const void* body,usize size,const char* headers,int redirects,
                          struct HttpResponse* response,
                          const struct HttpTlsPolicy* policy) {
    struct BrowserCooperativeIo io={0};
    struct BrowserCooperativeIo* saved=browser_active_io;
    const struct KernelApi* active=api;
    if(!saved) {
        io.api=*api;io.real=api;io.service=js_io_service;
        io.api.net_tcp_recv=browser_cooperative_recv;
        browser_active_io=&io;active=&io.api;
    }
    /* Native stylesheet/iframe callers may have modified layout since the
       previous paint. Script asset fetches use the separate stable-DOM path. */
    browser_paint_invalidate(1);
    /* Native image/media callers borrow layout slots across this request. */
    js_layout_locked++;
    int rc;
    for(unsigned retries=0;;retries++) {
        unsigned log=browser_net_begin(url);
        rc=browser_tls_allocated(active,request,method,url,content_type,body,size,headers,redirects,response,policy);
        struct BrowserCooperativeIo* current=browser_active_io;
        if(current&&current->cancelled)rc=-10003;
        browser_net_end(log,response->status,rc,response->body_length);
        if(!browser_retryable(!ci_equal(method,"GET"),rc,retries))break;
        browser_retry_notice(retries+1U,rc);
        local_response_free(api,response);response_init(response);
        if(!browser_retry_wait(api,current,browser_retry_delay(retries))){rc=-10003;break;}
    }
    js_layout_locked--;
    response->error=rc;
    browser_active_io=saved;return rc;
}
static int browser_http_ex(const struct KernelApi* api,http_request_ex_alloc_t request,
    const char* method,const char* url,const char* type,const void* body,usize size,const char* headers,
    int redirects,struct HttpResponse* response) {
    return browser_http_policy(api,request,method,url,type,body,size,headers,redirects,response,
        browser_tls_resource(&browser_tls,g_url,url));
}
struct JsReceive {struct BrowserResourceBuffer buffer;unsigned log;int error;};
static void js_receive_service(void) {
    browser_cursor_service();if(js_kernel->yield)js_kernel->yield();
}
static int js_receive_headers(void* context,const struct HttpResponse* response) {
    struct JsReceive* receive=context;
    int rc=resource_reserve(&receive->buffer,response);
    if(rc){receive->error=rc==-2?-10002:-10001;return -1;}
    return 0;
}
static int js_receive_data(void* context,const u8* bytes,usize size) {
    struct JsReceive* receive=context;
    receive->buffer.service=js_receive_service;
    int rc=resource_append(&receive->buffer,bytes,size);
    if(rc)receive->error=size>receive->buffer.limit-receive->buffer.size?-10001:-10002;
    browser_net_update(receive->log,receive->buffer.size);return rc;
}
/* Older HTTP clients allocate the POST response rather than streaming it. Bound
   each allocation (including geometric buffer growth) before handing it memory. */
static const struct KernelApi* js_post_allocator;
static int js_post_limit_hit;
static void* js_post_alloc(usize size) {
    if(size>2U*BROWSER_SCRIPT_RESOURCE_LIMIT){js_post_limit_hit=1;return 0;}
    return js_post_allocator->mem_alloc(size);
}
static void* js_post_realloc(void* ptr,usize size) {
    if(size>2U*BROWSER_SCRIPT_RESOURCE_LIMIT){js_post_limit_hit=1;return 0;}
    return js_post_allocator->mem_realloc(ptr,size);
}
static int js_http_open(void) {
    if(js_http_library>=0)return js_http_stream?0:-1;
    const char* paths[]={"/SDOS/LIBS/NET/HTTP/CLIENT.LIB","/SDOS/LIBS/NET/HTTP.LIB"};
    for(unsigned i=0;i<2;i++) {
        int library=js_kernel->lib_open(paths[i]);if(library<0)continue;
        http_request_stream_t stream=(http_request_stream_t)js_kernel->lib_get_export(library,"http_request_stream");
        if(!stream){js_kernel->lib_close(library);continue;}
        js_http_library=library;js_http_stream=stream;js_http_modern=i==0;
        js_http_post=(http_request_ex_alloc_t)js_kernel->lib_get_export(library,"http_request_ex_alloc");
        js_async_open=(__typeof__(js_async_open))js_kernel->lib_get_export(library,"http_async_open");
        js_async_poll=(__typeof__(js_async_poll))js_kernel->lib_get_export(library,"http_async_poll");
        js_async_close=(__typeof__(js_async_close))js_kernel->lib_get_export(library,"http_async_close");
        if(!js_async_open||!js_async_poll||!js_async_close){js_async_open=0;js_async_poll=0;js_async_close=0;}
        return 0;
    }
    return -1;
}
static int js_fetch_destination=-1;
struct JsSyncRequest {
    struct HttpTlsPolicy tls;
    struct BrowserCooperativeIo io;
    struct KernelApi bounded;
    char safe_headers[BROWSER_SCRIPT_HEADERS_MAX],content_type[BROWSER_SCRIPT_HEADERS_MAX];
    char url[BROWSER_URL_MAX],headers[8192],origin[BROWSER_URL_MAX];
    char next[BROWSER_URL_MAX+HTTP_RESPONSE_LOCATION_MAX];
};
static int js_request_method_policy_in(int realm,const char* target,const char* extra,int method,const u8* body,usize body_size,
                             int redirect_error,int omit_credentials,struct HttpResponse* response,int cooperate,int classic) {
    /* Fetch destination for extension headers: set by the caller for one call. */
    int destination=js_fetch_destination>=0?js_fetch_destination:classic?BROWSER_DEST_SCRIPT:BROWSER_DEST_EMPTY;
    js_fetch_destination=-1;
    response_init(response);if(!js_script_origin_in(realm,target,classic))return -10004;
    struct JsFrame* frame=js_frame_by_realm(realm);const char* base=frame?frame->url:g_url;
    if(method<0||method>2||(classic&&method))return -10007;
    if(ci_starts(target,"file://"))return method?-10007:read_local_response(js_kernel,target,BROWSER_SCRIPT_RESOURCE_LIMIT,response);
    if(js_http_open()||(method&&(!js_http_post||!js_kernel->mem_realloc))||(method==2&&!js_http_modern))return -10007;
    if(!resource_request_headers((const u8*)extra,extra?str_len(extra):0))return -10007;
    struct JsSyncRequest* scratch=js_kernel->mem_alloc(sizeof(*scratch));if(!scratch)return -10002;
    const struct HttpTlsPolicy* approved=browser_tls_resource(&browser_tls,base,target);
    scratch->tls=approved?*approved:(struct HttpTlsPolicy){0};
    int restricted_redirects=approved!=0;
    char* safe_headers=scratch->safe_headers;char* content_type=scratch->content_type;
    char* url=scratch->url;char* headers=scratch->headers;
    if(!resource_split_headers(extra,safe_headers,content_type)){js_kernel->mem_free(scratch);return -10007;}
    struct BrowserCooperativeIo* io=&scratch->io;
    for(usize i=0;i<sizeof(*io);i++)((u8*)io)[i]=0;
    io->api=*js_kernel;io->real=js_kernel;io->service=js_io_service;io->api.net_tcp_recv=browser_cooperative_recv;
    struct BrowserCooperativeIo* saved=browser_active_io;browser_active_io=io;
    str_copy(url,target,sizeof(scratch->url));int rc=-1;unsigned retries=0;
    for(int hop=0;hop<8;) {
        if(!js_script_origin_in(realm,url,classic)){rc=-10004;break;}
        int credentials=!omit_credentials&&(!classic||js_request_origin(realm,url));
        browser_request_headers_for(url,base,destination,method?BROWSER_FETCH_UPLOAD:0,safe_headers,
                                    credentials,headers,sizeof(scratch->headers)-BROWSER_SCRIPT_HEADERS_MAX);
        str_append(headers,sizeof(scratch->headers),safe_headers);
        /* Both current HTTP library paths own upload framing and Content-Type. */
        if(content_type[0]&&!method) {
            str_append(headers,sizeof(scratch->headers),"Content-Type: ");str_append(headers,sizeof(scratch->headers),content_type);
            str_append(headers,sizeof(scratch->headers),"\r\n");
        }
        if(method) {
            char* origin=scratch->origin;usize i=0;
            while(base[i]&&!(i>7&&(base[i]=='/'||base[i]=='?'||base[i]=='#'))){origin[i]=base[i];i++;}
            origin[i]=0;str_append(headers,sizeof(scratch->headers),"Origin: ");str_append(headers,sizeof(scratch->headers),origin);str_append(headers,sizeof(scratch->headers),"\r\n");
        }
        unsigned log=browser_net_begin(url);
        if(method) {
            const char* verb=method==2?"PUT":"POST";
            char message[80]="Fetch ";str_append(message,sizeof(message),verb);str_append(message,sizeof(message),": ");
            append_usize_text(message,sizeof(message),body_size);
            str_append(message,sizeof(message)," body bytes (contents not logged)");browser_debug_log(0,message);
            struct KernelApi* bounded=&scratch->bounded;*bounded=cooperate?io->api:*js_kernel;
            const struct KernelApi* allocator_saved=js_post_allocator;int limit_saved=js_post_limit_hit;
            js_post_allocator=js_kernel;js_post_limit_hit=0;
            bounded->mem_alloc=js_post_alloc;bounded->mem_realloc=js_post_realloc;
            rc=browser_tls_allocated(bounded,js_http_post,verb,url,content_type,body,body_size,headers,0,response,
                scratch->tls.flags?&scratch->tls:0);
            if(js_post_limit_hit||response->body_length>BROWSER_SCRIPT_RESOURCE_LIMIT||
               (!rc&&resource_check_length(response,BROWSER_SCRIPT_RESOURCE_LIMIT)))rc=-10001;
            js_post_allocator=allocator_saved;js_post_limit_hit=limit_saved;
        } else {
            struct JsReceive receive={{js_kernel,0,0,0,BROWSER_SCRIPT_RESOURCE_LIMIT},log,0};
            struct HttpStreamSink sink={&receive,js_receive_headers,js_receive_data};
            rc=browser_tls_stream(cooperate?&io->api:js_kernel,js_http_stream,url,headers,0,&sink,response,
                scratch->tls.flags?&scratch->tls:0);
            if(receive.error)rc=receive.error;
            if(!rc&&!receive.buffer.data)rc=resource_append(&receive.buffer,0,0);
            response->body=receive.buffer.data;response->body_length=receive.buffer.size;
            response->body_capacity=receive.buffer.capacity;response->body_owned=receive.buffer.data!=0;
        }
        if(io->cancelled)rc=-10003;
        browser_net_end(log,response->status,rc,response->body_length);
        if(rc) {
            if(!browser_retryable(method,rc,retries))break;
            browser_retry_notice(retries+1U,rc);
            local_response_free(js_kernel,response);response_init(response);
            if(!browser_retry_wait(js_kernel,io,browser_retry_delay(retries++))){rc=-10003;break;}
            continue;
        }
        if(credentials)browser_cookies_store_response(js_kernel,url,response->headers,response->headers_length);
        if(resource_redirect(response->status)&&response->location[0]) {
            if(redirect_error){rc=-10005;break;}
            if(hop==7){rc=-10006;break;}
            char* next=scratch->next;absolute_url_from(url,response->location,next,sizeof(scratch->next));
            for(usize i=0;next[i];i++)if(next[i]=='#'){next[i]=0;break;}
            if(str_len(next)>=sizeof(scratch->url)||!js_script_origin_in(realm,next,classic)){rc=-10004;break;}
            if(!browser_tls_same_origin(url,next)) {
                if(restricted_redirects&&(!ci_starts(next,"https://")||
                    (method&&!resource_redirect_drops_body(response->status,method)))){rc=-10004;break;}
                scratch->tls.flags=0;
            }
            if(resource_redirect_drops_body(response->status,method)){
                method=0;body=0;body_size=0;content_type[0]=0;resource_drop_content_range(safe_headers);
            }
            local_response_free(js_kernel,response);str_copy(url,next,sizeof(scratch->url));rc=-1;hop++;continue;
        }
        response->redirects=(usize)hop;break;
    }
    browser_active_io=saved;
    js_kernel->mem_free(scratch);
    if(rc){local_response_free(js_kernel,response);response->error=rc;return rc;}return 0;
}
static int js_request_method_policy(const char* target,const char* extra,int method,const u8* body,usize size,int redirect,int omit,struct HttpResponse* response,int cooperate,int classic){return js_request_method_policy_in(0,target,extra,method,body,size,redirect,omit,response,cooperate,classic);}
static int js_request_in(int realm,const char* target,struct HttpResponse* response,int cooperate,int classic){return js_request_method_policy_in(realm,target,0,0,0,0,0,0,response,cooperate,classic);}
static int js_request_method(const char* target,const char* extra,int method,const u8* body,usize body_size,
                             int redirect_error,int omit_credentials,struct HttpResponse* response,int cooperate) {
    return js_request_method_policy(target,extra,method,body,body_size,redirect_error,omit_credentials,response,cooperate,0);
}
static int js_request_headers(const char* target,const char* extra,struct HttpResponse* response,int cooperate) {
    return js_request_method(target,extra,0,0,0,0,0,response,cooperate);
}
static int js_request(const char* target,struct HttpResponse* response,int cooperate,int classic) {
    return js_request_method_policy(target,0,0,0,0,0,0,response,cooperate,classic);
}
#include "browser_lazy.h"
static void js_request_finish(struct JsRequest* r,struct HttpResponse* response,int rc) {
    js_request_release(r);double n[]={r->id,rc?-1:response->status,response->redirects};
    if(r->realm&&!js_frame_by_realm(r->realm)){local_response_free(js_kernel,response);return;}
    int deferred=0;
    if(r->image&&!rc){double dimensions[4]={r->id,0,0,1};
        if(js_lazy_store(r->id,response,dimensions)){
            deferred=1;rc=js_call_in(r->realm,"__imageDone",r->url,dimensions,4,0,0);if(rc)js_log_error();
        }
    }
    if(r->image&&!rc&&!deferred) {
        if(!js_image_pins_tried) {
            js_image_pins_tried=1;
            js_image_pins[0]=js_kernel->lib_open("/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB");
            js_image_pins[1]=js_kernel->lib_open("/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB");
        }
        struct BrowserCooperativeIo decode_io={0};decode_io.real=js_kernel;decode_io.api=*js_kernel;
        decode_io.service=js_io_service;decode_io.api.yield=browser_cooperative_yield;
        struct BrowserCooperativeIo* saved=browser_active_io;browser_active_io=&decode_io;
        u32 decode_started=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
        struct BrowserBitmap bitmap={0};rc=decode_image_with_library(&decode_io.api,(u8*)response->body,response->body_length,512,512,&bitmap);
        browser_active_io=saved;
        if(js_kernel->uptime_ms&&(u32)(js_kernel->uptime_ms()-decode_started)>=250U) {
            char timing[640]="Image decode: ";append_usize_text(timing,sizeof(timing),(u32)(js_kernel->uptime_ms()-decode_started));
            str_append(timing,sizeof(timing)," ms ");str_append(timing,sizeof(timing),r->url);browser_debug_log(rc?2:0,timing);
        }
        if(!rc) {
            u32* data=js_kernel->mem_alloc((usize)bitmap.width*bitmap.height*4);
            if(data){for(usize i=0;i<(usize)bitmap.width*bitmap.height;i++){u8 p=bitmap.pixels[i];u32 rgb;if(p>=232){unsigned v=8+(p-232)*10;rgb=v*0x10101;}else if(p>=16){unsigned v=p-16;rgb=((v/36)*51<<16)|(((v/6)%6)*51<<8)|((v%6)*51);}else rgb=p?0xffffff:0;data[i]=rgb|((u32)(bitmap.alpha?bitmap.alpha[i]:255)<<24);}n[1]=bitmap.width;n[2]=bitmap.height;rc=js_call_in(r->realm,"__imageDone",r->url,n,3,(u8*)data,(usize)bitmap.width*bitmap.height*4);if(rc)js_log_error();js_kernel->mem_free(data);}else rc=-1;
            browser_bitmap_destroy(js_kernel,&bitmap);
        }
    } else if(!r->image) {
        if(!rc&&js_call_in(r->realm,"__fetchHeaders",response->headers?response->headers:"",n,1,0,0))js_log_error();
        const char* reason=rc==-10001?"resource size limit":rc==-10002?"allocation failed":rc==-10003?"cancelled":
            rc==-10004?"same-origin policy blocked destination":rc==-10005?"redirect forbidden by request":
            rc==-10006?"redirect limit":rc==-10007?"HTTP client unavailable or request unsupported":"transport failure";
        char error[160]="Fetch failed (code ";js_append_int(error,sizeof(error),rc);str_append(error,sizeof(error),"): ");
        str_append(error,sizeof(error),reason);str_append(error,sizeof(error),". See DevTools Network.");
        if(js_call_in(r->realm,"__fetchDone",rc?error:response->final_url[0]?response->final_url:r->url,n,3,(u8*)response->body,response->body_length))js_log_error();
    }
    if(r->image&&rc){n[1]=-1;js_call_in(r->realm,"__imageDone","Image load failed",n,3,0,0);}
    local_response_free(js_kernel,response);if(js->jobs())js_log_error();
}
#include "browser_network.h"
static void browser_js_pointer(int x,int y,int buttons,int previous) {
    if(!js)return;
    js_relayout();
    if(browser_css_scroll_pointer(x,y,buttons,previous))return;
    unsigned target=1;int area=0x7fffffff,z=-1;
    for(unsigned i=1;i<=js_count;i++){struct JsBox b=js_view_box(i);if(b.hit&&b.w>0&&b.h>0&&x>=b.x&&y>=b.y&&x<b.x+b.w&&y<b.y+b.h&&browser_css_hit_visible(i,x,y)&&(b.z>z||(b.z==z&&b.w*b.h<=area))){target=i;area=b.w*b.h;z=b.z;}}
    struct JsBox b=js_view_box(target);double n[]={target,x,y,x-b.x,y-b.y,buttons};
    int realm=js_nodes[target]?js_nodes[target]->realm:0;
    struct JsFrame* target_frame=js_frame_by_realm(realm);
    if(target_frame&&target_frame->id){n[1]-=target_frame->x;n[2]-=target_frame->y-(int)g_scroll*9;}
    if((buttons&1)&&!(previous&1)&&js_frame_state){struct JsFrame* f=js_frame_by_realm(realm);js_frame_state->focus=f?f->id:0;}
    if((x!=js_pointer_x||y!=js_pointer_y)&&js_call_in(realm,"__input","pointermove",n,6,0,0))js_log_error();
    if((buttons&1)&&!(previous&1)&&js_call_in(realm,"__input","pointerdown",n,6,0,0))js_log_error();
    if(!(buttons&1)&&(previous&1)&&js_call_in(realm,"__input","pointerup",n,6,0,0))js_log_error();
    js_pointer_x=x;js_pointer_y=y;
}
static void js_key_name(unsigned scancode,char code[32]) {
    if(scancode>=4&&scancode<=29){str_copy(code,"KeyA",32);code[3]=(char)('A'+scancode-4);}
    else if(scancode>=30&&scancode<=38){str_copy(code,"Digit1",32);code[5]=(char)('1'+scancode-30);}
    else if(scancode==39)str_copy(code,"Digit0",32);
    else {
        const char* s=scancode==79?"ArrowRight":scancode==80?"ArrowLeft":scancode==81?"ArrowDown":
            scancode==82?"ArrowUp":scancode==44?"Space":scancode==40?"Enter":scancode==41?"Escape":"Unidentified";
        str_copy(code,s,32);
    }
}
static void js_release_keys(void) {
    for(unsigned i=0;i<256;i++)if(js_held_keys[i]) {
        js_held_keys[i]=0;char code[32];js_key_name(i,code);double n[]={0,0};
        if(js&&js_call_in(js_focus_realm(),"__key",code,n,2,0,0))js_log_error();
    }
}
static void browser_js_keyboard(int focused) {
    if(!js_kernel||!js_kernel->keyboard_capture||!js_kernel->keyboard_read_event) {
        js_release_keys();browser_hotkey_reset(&js_hotkeys);
        if(js_keys&&js_kernel&&js_kernel->keyboard_capture)js_kernel->keyboard_capture(0);
        js_keys=0;browser_tabs_key_reset();return;
    }
    int window_focused=1;
    if(js_kernel->desktop_start&&js_kernel->proc_getpid) {
        int task=js_kernel->desktop_start(DESKTOP_FOCUSED_TASK);
        if(task>=0) {
            struct DeskWindow window={.task=task};
            window_focused=js_kernel->desktop_control&&
                !js_kernel->desktop_control(DESK_WINDOW,&window,sizeof(window))&&
                window.pid==js_kernel->proc_getpid();
        }
    }
    focused=focused&&window_focused;
    if(!focused||bd_is_open())js_release_keys();
    if(!window_focused){browser_hotkey_reset(&js_hotkeys);browser_tabs_key_reset();}
    double visibility[]={!window_focused};if(js)js->call("__visibility","",visibility,1,0,0);
    if(js_frame_state)for(unsigned i=1;i<JS_FRAME_LIMIT;i++){struct JsFrame* f=&js_frame_state->frames[i];if(f->loaded&&!f->disabled)js_call_in(f->realm,"__visibility","",visibility,1,0,0);}
    if(window_focused&&!js_keys) {
        browser_hotkey_reset(&js_hotkeys);js_keys=js_kernel->keyboard_capture(1)==0;
    }
    if(!window_focused&&js_keys){js_kernel->keyboard_capture(0);js_keys=0;}
    if(!js_keys){browser_hotkey_reset(&js_hotkeys);browser_tabs_key_reset();return;}
    struct KeyboardEvent e;
    for(int i=0;i<32;i++) {
        int read=js_kernel->keyboard_read_event(&e);
        if(read<=0) {
            if(read<0){js_release_keys();browser_hotkey_reset(&js_hotkeys);browser_tabs_key_reset();js_keys=0;}
            break;
        }
        if(browser_tabs_key(&e))continue;
        /* Without a clock, retain F12/the overlapping chord but not a timed sequence. */
        if(!js_kernel->uptime_ms)js_hotkeys.stage=0;
        unsigned hotkey=browser_hotkey_event(&js_hotkeys,&e,js_kernel->uptime_ms?js_kernel->uptime_ms():0);
        if(hotkey&BROWSER_HOTKEY_TOGGLE) {
            bd_toggle();if(bd_is_open())js_release_keys();js_paint_pending=1;
        }
        if(hotkey&BROWSER_HOTKEY_CONSUMED)continue;
        if(bd_is_open()){bd_key(&e);js_paint_pending=1;continue;}
        if(!js||!focused) {
            if(e.type!=SD_KEY_DOWN)continue;
            char key=e.scancode==40?'\n':e.scancode==79?KEY_RIGHT:e.scancode==80?KEY_LEFT:
                e.scancode==81?KEY_DOWN:e.scancode==82?KEY_UP:(e.text<128?(char)e.text:0);
            if(key&&browser_key_write-browser_key_read<sizeof(browser_key_queue))
                browser_key_queue[browser_key_write++%sizeof(browser_key_queue)]=key;
            continue;
        }
        if(browser_css_scroll_key(e.scancode,e.type==SD_KEY_DOWN)){if(e.scancode<256)js_held_keys[e.scancode]=0;continue;}
        char code[32];js_key_name(e.scancode,code);
        if(e.scancode<256)js_held_keys[e.scancode]=e.type==SD_KEY_DOWN;
        double n[]={e.type==SD_KEY_DOWN,e.repeat};if(js_call_in(js_focus_realm(),"__key",code,n,2,0,0))js_log_error();
    }
}
static char browser_input_read(const struct KernelApi* api) {
    js_kernel=api;browser_js_keyboard(!g_address_focus&&g_active_field<0);
    if(browser_key_read!=browser_key_write)return browser_key_queue[browser_key_read++%sizeof(browser_key_queue)];
    return js_keys?0:api->read_char_nonblock();
}
static void browser_debug_eval(const char* source) {
    if(!js&&g_dom_ready) {js_force_start=1;browser_js_start(js_kernel);js_force_start=0;}
    if(!js){bd_log("error","No page JavaScript context is available.");return;}
    if(js->call("__devtoolsEval",source,0,0,0,0)||js->jobs())js_log_error();
    js_paint_pending=1;
}
static void browser_tools_start(const struct KernelApi* api) {
    js_kernel=api;browser_key_read=browser_key_write=0;js_io_buttons=0;
    browser_hotkey_reset(&js_hotkeys);
    if(bd_init(api,browser_debug_eval))set_status("DevTools unavailable: out of memory");
}
static void browser_tools_stop(void) {
    js_release_keys();browser_hotkey_reset(&js_hotkeys);
    bd_shutdown();browser_key_read=browser_key_write=0;
}
static void browser_debug_log(int level,const char* text) {
    bd_log(level==2?"error":level==1?"warn":"log",text);if(bd_is_open())js_paint_pending|=JS_PAINT_TOOLS;
}
static unsigned browser_net_begin(const char* url) {if(bd_is_open())js_paint_pending|=JS_PAINT_TOOLS;return bd_net_begin(url);}
static void browser_net_update(unsigned id,usize size) {bd_net_update(id,size);if(bd_is_open())js_paint_pending|=JS_PAINT_TOOLS;}
static void browser_net_end(unsigned id,int status,int error,usize size) {
    char message[80]="";
    if(error) {
        const char* meaning=error==-10001?"Resource exceeds 16 MiB limit":error==-10002?"Out of memory":
            error==-10003?"Cancelled":error==-10004?"Cross-origin script request blocked":
            error==-3?"TCP connection failed":error==-4?"Connection closed or timed out":
            error==-8?"Invalid or truncated HTTP response":"Transport error";
        str_copy(message,meaning,sizeof(message));str_append(message,sizeof(message)," (");
        js_append_int(message,sizeof(message),error);str_append(message,sizeof(message),")");
    }
    bd_net_end(id,status,message,size);if(bd_is_open())js_paint_pending|=JS_PAINT_TOOLS;
}
static int browser_debug_pointer(int x,int y,int buttons,int previous) {
    int was_open=bd_is_open();
    int consumed=bd_pointer(x,y,(unsigned)buttons,(unsigned)previous);
    if(was_open!=bd_is_open())js_paint_pending|=JS_PAINT_FULL;
    else if(consumed&&buttons!=previous)js_paint_pending|=JS_PAINT_TOOLS;
    return consumed;
}
static void browser_devtools_draw(struct GuiCanvas* canvas,int x,int y,int w,int h) {
    int height=h*2/3;if(height<120)height=h;
    bd_draw(canvas,x,y+h-height,w,height);
}
