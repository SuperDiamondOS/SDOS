/* Active globals are a borrowed view of one heap-owned tab. Only the outer
   event loop may transfer that view: never from JS, fetch, layout or I/O. */
#define BROWSER_TAB_LIMIT 8
#define BROWSER_HISTORY_LIMIT 24
#define BROWSER_TAB_STATE(X) \
 X(browser_tls) \
 X(g_error_page) X(g_page) X(g_page_capacity) X(g_page_length) X(g_url) X(g_address) \
 X(g_status) X(g_status_color) X(g_lines) X(g_line_count) X(g_links) X(g_link_count) \
 X(g_forms) X(g_form_count) X(g_fields) X(g_field_count) X(g_options) X(g_option_count) \
 X(g_open_select) X(g_css) X(g_css_count) X(g_style_scope) X(g_style_source) \
 X(g_css_variables) X(g_css_variable_count) X(g_css_view_height) X(g_normal_lines) \
 X(g_js_scroll_lines) X(g_paint_start) X(g_paint_end) X(g_field_clip_top) X(g_field_clip_bottom) \
 X(g_images) X(g_image_count) X(g_response) X(g_http_loader_error) X(g_document) X(g_dom_ready) \
 X(g_page_title) X(g_active_form) X(g_active_link) X(g_active_field) X(g_address_focus) \
 X(g_address_cursor) X(g_scroll) X(g_page_background) X(g_layout_indent_px) X(g_form_body) \
 X(g_stylesheet_fetch_count) X(g_iframe_count) X(g_iframe_depth) X(g_iframe_boxes) \
 X(g_layout_columns) X(g_media_idle_frames) X(g_media_progress_dirty) \
 X(css_values) X(css_scratch) X(css_value_buckets) X(css_allocator) X(css_boxes) \
 X(css_value_count) X(css_box_count) X(css_cache_bytes) X(css_keyframes) X(css_keyframe_count) \
 X(css_parent) X(css_containing_w) X(css_containing_h) X(css_content_width) X(css_view_width) \
 X(css_y_adjust) X(css_animation_time) X(css_animation_epoch) X(css_animation_started) X(css_has_animation) \
 X(css_extras) X(css_extra_buckets) X(css_extra_count) X(css_forced_width) X(css_forced_height) \
 X(css_force_pending) X(css_scrolls) X(css_scroll_count) X(css_scroll_focus) X(css_scroll_drag) \
 X(css_scroll_drag_y) X(css_scroll_drag_start) X(browser_resize_width) \
 X(js) X(js_library) X(js_module) X(js_dirty) X(js_busy) X(js_audio) X(js_exit_requested) \
 X(js_paint_pending) X(js_last_frame) X(js_http_library) X(js_image_pins) X(js_image_pins_tried) \
 X(js_http_stream) X(js_http_post) X(js_http_modern) X(js_async_open) X(js_async_poll) X(js_async_close) \
 X(js_force_start) X(js_layout_locked) X(js_styles_dirty) X(js_nodes) X(js_count) X(js_boxes) \
 X(js_overlays) X(js_overlay_count) X(js_layout_root) X(js_layout_z) X(js_layout_layer) \
 X(js_requests) X(js_read) X(js_write) X(js_queued_body_bytes) X(js_cookie_reply) \
 X(js_frame_state) X(browser_form_navigation) X(browser_random_buffer) \
 X(js_worker_state) X(js_worker_api) X(js_next_worker_id) X(js_pending) X(js_polling) \
 X(js_poll_cursor) X(js_lazy) X(js_lazy_bytes) X(bd_state) X(js_pointer_x) X(js_pointer_y)

struct BrowserTabState {
#define BT_FIELD(name) __typeof__(name) name;
    BROWSER_TAB_STATE(BT_FIELD)
#undef BT_FIELD
};
/* A compact immutable copy manifest avoids emitting hundreds of separate
   copy/clear calls in the fixed-size i686 application image. */
typedef char BrowserTabStateFits[(sizeof(struct BrowserTabState)<=65535)?1:-1];
static const struct BrowserTabField {void* active;unsigned short offset,size;} browser_tab_fields[]={
#define BT_DESCRIPTOR(name) {&name,__builtin_offsetof(struct BrowserTabState,name),sizeof(name)},
    BROWSER_TAB_STATE(BT_DESCRIPTOR)
#undef BT_DESCRIPTOR
};
struct BrowserTab {
    struct BrowserTabState state;
    unsigned id;
    int history_count,history_at,history_moving;
    char history[BROWSER_HISTORY_LIMIT][BROWSER_URL_MAX];
};
static struct BrowserTab* browser_tabs[BROWSER_TAB_LIMIT];
static unsigned browser_tab_next_id=1;
static int browser_tab_count,browser_tab_active,browser_tab_action;
static unsigned browser_tab_owned,browser_tab_held;
enum { BT_NEW=1,BT_CLOSE,BT_NEXT,BT_PREVIOUS,BT_BACK,BT_FORWARD,BT_EXTENSIONS };

static void browser_tab_save(struct BrowserTab* tab) {
    for(usize i=0;i<sizeof(browser_tab_fields)/sizeof(*browser_tab_fields);i++){
        const struct BrowserTabField* f=&browser_tab_fields[i];byte_copy((u8*)&tab->state+f->offset,f->active,f->size);
    }
}
static void browser_tab_restore(struct BrowserTab* tab) {
    for(usize i=0;i<sizeof(browser_tab_fields)/sizeof(*browser_tab_fields);i++){
        const struct BrowserTabField* f=&browser_tab_fields[i];byte_copy(f->active,(u8*)&tab->state+f->offset,f->size);
    }
    browser_storage_tab=tab->id;
}
static int browser_tabs_safe(void) {
    return !js_busy&&!js_host_depth&&!js_polling&&!browser_active_io&&!g_media_receiving&&
           !(js_worker_state&&js_worker_state->servicing);
}
static void browser_tab_suspend(const struct KernelApi* api) {
    js_release_keys();browser_key_read=browser_key_write=0;
    double hidden[]={1};
    if(js)js->call("__visibility","",hidden,1,0,0);
    if(js_frame_state)for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* f=&js_frame_state->frames[i];
        if(f->loaded&&!f->disabled)js_call_in(f->realm,"__visibility","",hidden,1,0,0);
    }
    int audio=js_audio;
    for(usize i=0;i<g_image_count;i++)if(g_images[i].video_playing){
        struct BrowserImage* image=&g_images[i];
        if(image->video_loaded&&!image->audio)update_video_clock(api,image);
        audio|=image->audio||image->video_has_audio;image->video_playing=0;
    }
    if(audio&&api->audio_stop)api->audio_stop();
}
static void browser_tab_present(void) {
    browser_painted.valid=0;browser_key_read=browser_key_write=0;
    /* AudioContext keeps its negotiated rate in the retained JS heap. */
    if(js_audio&&js_kernel&&js_kernel->audio_open&&js_kernel->audio_open((u32)js_audio,2,16))js_audio=0;
    if(g_ui_ww&&g_ui_wh)browser_resize_viewport(*g_ui_ww-29,*g_ui_wh-58-browser_tab_row_height);
    browser_paint_invalidate(1);
}
static int browser_tabs_switch(const struct KernelApi* api,int index) {
    if(!browser_tabs_safe()||index<0||index>=browser_tab_count)return -1;
    if(index==browser_tab_active)return 0;
    browser_tab_suspend(api);browser_tab_save(browser_tabs[browser_tab_active]);
    browser_tab_active=index;browser_tab_restore(browser_tabs[index]);browser_tab_present();return 0;
}
static void browser_tab_free_buffers(const struct KernelApi* api,struct BrowserTabState* s) {
    browser_tls_discard(api,&s->browser_tls);
    api->mem_free(s->g_css_variables);
    api->mem_free(s->g_lines);api->mem_free(s->g_links);api->mem_free(s->g_forms);
    api->mem_free(s->g_fields);api->mem_free(s->g_options);api->mem_free(s->g_css);
    api->mem_free(s->g_images);api->mem_free(s->g_error_page);api->mem_free(s->g_form_body);
}
static int browser_tabs_adopt(const struct KernelApi* api) {
    struct BrowserTab* tab=api->mem_alloc(sizeof(*tab));if(!tab)return -1;
    for(usize i=0;i<sizeof(*tab);i++)((u8*)tab)[i]=0;
    tab->id=browser_tab_next_id++;browser_tab_save(tab);
    browser_tabs[0]=tab;browser_tab_count=1;browser_tab_active=0;
    browser_tab_row_height=22;browser_storage_tab=tab->id;return 0;
}
static int browser_tabs_new(const struct KernelApi* api) {
    if(!browser_tabs_safe()||browser_tab_count>=BROWSER_TAB_LIMIT){set_status("Tab limit: 8. Close a tab first.");browser_paint_invalidate(0);return -1;}
    struct BrowserTab* tab=api->mem_alloc(sizeof(*tab));if(!tab)goto failed;
    for(usize i=0;i<sizeof(*tab);i++)((u8*)tab)[i]=0;
    struct BrowserTabState* s=&tab->state;
    s->g_css_variables=api->mem_alloc(sizeof(*g_css_variables)*32);
    s->g_lines=api->mem_alloc(sizeof(*g_lines)*BROWSER_LINE_COUNT);
    s->g_links=api->mem_alloc(sizeof(*g_links)*BROWSER_LINK_COUNT);
    s->g_forms=api->mem_alloc(sizeof(*g_forms)*BROWSER_FORM_COUNT);
    s->g_fields=api->mem_alloc(sizeof(*g_fields)*BROWSER_FIELD_COUNT);
    s->g_options=api->mem_alloc(sizeof(*g_options)*BROWSER_OPTION_COUNT);
    s->g_css=api->mem_alloc(sizeof(*g_css)*BROWSER_CSS_COUNT);
    s->g_images=api->mem_alloc(sizeof(*g_images)*BROWSER_IMAGE_COUNT);
    s->g_error_page=api->mem_alloc(BROWSER_ERROR_PAGE_MAX);
    s->g_form_body=api->mem_alloc(BROWSER_FORM_BODY_MAX);
    if(!s->g_css_variables||!s->g_lines||!s->g_links||!s->g_forms||!s->g_fields||!s->g_options||!s->g_css||!s->g_images||!s->g_error_page||!s->g_form_body){
        browser_tab_free_buffers(api,s);api->mem_free(tab);goto failed;
    }
    s->g_error_page[0]=s->g_form_body[0]=0;s->g_page=s->g_error_page;s->g_page_capacity=BROWSER_ERROR_PAGE_MAX;
    s->g_status_color=151;s->g_page_background=231;s->g_paint_end=BROWSER_LINE_COUNT;
    s->g_open_select=s->g_active_form=s->g_active_link=s->g_active_field=-1;
    s->g_layout_columns=72;s->g_css_view_height=400;s->g_address_focus=1;
    s->css_parent=s->css_forced_width=s->css_forced_height=s->css_scroll_focus=s->css_scroll_drag=-1;
    s->js_library=s->js_http_library=s->js_image_pins[0]=s->js_image_pins[1]=-1;s->js_next_worker_id=1;
    s->js_pointer_x=s->js_pointer_y=-9999;
    str_copy(s->g_page_title,"New tab",sizeof(s->g_page_title));tab->id=browser_tab_next_id++;
    if(browser_tab_count){browser_tab_suspend(api);browser_tab_save(browser_tabs[browser_tab_active]);}
    browser_tab_active=browser_tab_count;browser_tabs[browser_tab_count++]=tab;
    browser_tab_row_height=22;browser_tab_restore(tab);js_kernel=api;
    browser_tools_start(api);reset_page_layout();set_status("Type a URL and press Enter. Ctrl+T: new tab; Ctrl+W: close.");
    struct BrowserStyle style;style_default(&style);put_text("New tab",&style);
    browser_tab_present();return 0;
failed:
    set_status("Cannot open tab: out of memory.");browser_paint_invalidate(0);return -1;
}
static void browser_tab_destroy_active(const struct KernelApi* api) {
    struct BrowserTab* tab=browser_tabs[browser_tab_active];
    browser_js_stop();browser_tools_stop();browser_css_clear();clear_images(api);
    if(g_dom_ready)browser_dom_destroy(&g_document);
    browser_storage_close_tab(api,tab->id);
    browser_tab_save(tab);browser_tab_free_buffers(api,&tab->state);api->mem_free(tab);
}
static int browser_tabs_close(const struct KernelApi* api,int index) {
    if(!browser_tabs_safe()||index<0||index>=browser_tab_count)return -1;
    int previous=browser_tab_active;
    if(index!=previous&&browser_tabs_switch(api,index))return -1;
    browser_tab_destroy_active(api);
    for(int i=index+1;i<browser_tab_count;i++)browser_tabs[i-1]=browser_tabs[i];
    browser_tabs[--browser_tab_count]=0;
    if(!browser_tab_count){browser_tab_active=0;return 1;}
    browser_tab_active=previous==index?(index<browser_tab_count?index:browser_tab_count-1):previous-(index<previous);
    browser_tab_restore(browser_tabs[browser_tab_active]);browser_tab_present();return 0;
}
static void browser_tabs_shutdown(const struct KernelApi* api) {
    while(browser_tab_count)browser_tabs_close(api,browser_tab_active);
    for(usize i=0;i<sizeof(browser_tab_fields)/sizeof(*browser_tab_fields);i++){
        const struct BrowserTabField* f=&browser_tab_fields[i];for(unsigned n=0;n<f->size;n++)((u8*)f->active)[n]=0;
    }
    browser_tab_row_height=0;browser_storage_tab=0;browser_tab_action=0;
}
static void browser_tabs_record(const char* url,int replace) {
    if(!browser_tab_count)return;
    struct BrowserTab* tab=browser_tabs[browser_tab_active];
    if(tab->history_moving)return;
    if(tab->history_count&&(replace||css_same(tab->history[tab->history_at],url))){
        str_copy(tab->history[tab->history_at],url,BROWSER_URL_MAX);return;
    }
    if(tab->history_count)tab->history_count=tab->history_at+1;
    if(tab->history_count==BROWSER_HISTORY_LIMIT){
        for(int i=1;i<BROWSER_HISTORY_LIMIT;i++)byte_copy(tab->history[i-1],tab->history[i],BROWSER_URL_MAX);
        tab->history_count--;
    }
    tab->history_at=tab->history_count++;str_copy(tab->history[tab->history_at],url,BROWSER_URL_MAX);
}
static void browser_tabs_history(const struct KernelApi* api,int direction) {
    struct BrowserTab* tab=browser_tabs[browser_tab_active];int to=tab->history_at+direction;
    if(to<0||to>=tab->history_count)return;
    tab->history_at=to;tab->history_moving=1;
    /* History reloads GET URLs, never replays a POST body. */
    load_page(api,tab->history[to]);tab->history_moving=0;g_address_focus=0;
}
static void browser_tabs_key_reset(void) {browser_tab_owned=browser_tab_held=0;}
static int browser_tabs_key(const struct KeyboardEvent* e) {
    if(!browser_tab_count)return 0;
    /* Scancodes are USB HID usages (T=23, W=26, Tab=43); 'E' is 8.
       Ctrl+Shift+E opens about:extensions. */
    unsigned bit=e->scancode==23?1:e->scancode==26?2:e->scancode==43?4:e->scancode==80?8:e->scancode==79?16:
                 e->scancode==8&&((e->modifiers&3)||e->type==SD_KEY_UP)?32:0;
    if(!bit)return 0;
    int owned=(browser_tab_owned&bit)!=0;
    if(e->type==SD_KEY_UP){browser_tab_owned&=~bit;browser_tab_held&=~bit;return owned;}
    if(e->type!=SD_KEY_DOWN)return 0;
    int fresh=!e->repeat&&!(browser_tab_held&bit);browser_tab_held|=bit;
    int ctrl=(e->modifiers&192)&&!(e->modifiers&(768|3072));
    int alt=(e->modifiers&768)&&!(e->modifiers&(192|3072));
    if(!(((bit<8||bit==32)&&ctrl)||((bit==8||bit==16)&&alt)))return owned;
    if(!fresh&&!owned)return 0;
    browser_tab_owned|=bit;
    if(fresh&&!browser_tab_action)browser_tab_action=bit==1?BT_NEW:bit==2?BT_CLOSE:bit==4?((e->modifiers&3)?BT_PREVIOUS:BT_NEXT):bit==8?BT_BACK:bit==32?BT_EXTENSIONS:BT_FORWARD;
    return 1;
}
static int browser_tabs_dispatch(const struct KernelApi* api) {
    if(!browser_tab_action||!browser_tabs_safe())return 0;
    int action=browser_tab_action;browser_tab_action=0;
    if(action==BT_NEW)browser_tabs_new(api);
    else if(action==BT_CLOSE){if(browser_tabs_close(api,browser_tab_active)==1)return -1;}
    else if(action==BT_NEXT||action==BT_PREVIOUS)browser_tabs_switch(api,(browser_tab_active+browser_tab_count+(action==BT_NEXT?1:-1))%browser_tab_count);
    else if(action==BT_BACK||action==BT_FORWARD)browser_tabs_history(api,action==BT_BACK?-1:1);
    else if(action==BT_EXTENSIONS){load_page(api,"about:extensions");g_address_focus=0;}
    return 1;
}
static int browser_tab_width(int ww) {return gui_max_int(1,(ww-80)/gui_max_int(1,browser_tab_count));}
static void browser_tabs_draw(struct GuiCanvas* canvas,int wx,int wy,int ww) {
    if(!browser_tab_row_height)return;
    int width=browser_tab_width(ww),y=wy+16;
    gui_fill_rect(canvas,wx+6,y,ww-12,21,24);
    for(int i=0;i<browser_tab_count;i++){
        int x=wx+8+i*width;char title[64];
        const char* name=i==browser_tab_active?g_page_title:browser_tabs[i]->state.g_page_title;
        usize cap=width>24?(usize)(width-24)/8+1:1;if(cap>sizeof(title))cap=sizeof(title);
        str_copy(title,name[0]?name:"New tab",cap);
        gui_fill_rect(canvas,x,y+1,width-1,19,i==browser_tab_active?60:25);
        gui_draw_text(canvas,x+3,y+6,231,title);
        if(width>=20)gui_draw_text(canvas,x+width-13,y+6,231,"x");
    }
    gui_draw_text(canvas,wx+ww-68,y+6,231,"<");
    gui_draw_text(canvas,wx+ww-46,y+6,231,">");
    gui_draw_text(canvas,wx+ww-24,y+6,231,"+");
}
static int browser_tabs_pointer(const struct KernelApi* api,int mx,int my,int wx,int wy,int ww) {
    if(!browser_tab_row_height||!gui_in_rect(mx,my,wx+8,wy+16,ww-16,21))return 0;
    int width=browser_tab_width(ww);
    if(mx>=wx+ww-28)browser_tab_action=BT_NEW;
    else if(mx>=wx+ww-50)browser_tab_action=BT_FORWARD;
    else if(mx>=wx+ww-72)browser_tab_action=BT_BACK;
    else {int index=(mx-wx-8)/width;if(index<browser_tab_count){
        if(width>=20&&(mx-wx-8)%width>=width-17){if(browser_tabs_close(api,index)==1)return -1;}
        else browser_tabs_switch(api,index);
    }}
    browser_paint_invalidate(1);return 1;
}
#undef BROWSER_TAB_STATE
