/* Damage is page-local. A full paint resets it; I/O paints reuse the existing
   framebuffer and reconstruct only changed rectangles in normal scene order. */
struct BrowserDamage { int x,y,w,h; };
static struct {
    struct GuiCanvas* canvas;
    int valid,wx,wy,ww,wh,mx,my;
    u32 css_time;
    usize scroll;
} browser_painted;
static void browser_paint_record(struct GuiCanvas* c,int wx,int wy,int ww,int wh,int mx,int my) {
    browser_painted.canvas=c;browser_painted.valid=1;
    browser_painted.wx=wx;browser_painted.wy=wy;browser_painted.ww=ww;browser_painted.wh=wh;
    browser_painted.mx=mx;browser_painted.my=my;browser_painted.css_time=css_animation_time;
    browser_painted.scroll=g_scroll;
}
static void browser_cursor_service(void) {
    struct GuiCanvas* c=g_ui_canvas;
    if(!c||c->managed||!browser_cursor.valid||browser_cursor.canvas!=c||
       !browser_painted.valid||c->force_full_redraw||!c->api->mouse_get_state)return;
    struct MouseState mouse;
    if(c->api->mouse_get_state(&mouse))return;
    int x=gui_max_int(0,gui_min_int(c->screen_w-1,mouse.x));
    int y=gui_max_int(0,gui_min_int(c->screen_h-1,mouse.y));
    if(x==browser_cursor.x&&y==browser_cursor.y)return;
    browser_cursor_move(c,x,y);
    *g_ui_mouse_x=x;*g_ui_mouse_y=y;browser_painted.mx=x;browser_painted.my=y;
}
static void browser_damage_add(struct BrowserDamage* rects,int* count,int x,int y,int w,int h) {
    if(w<1||h<1)return;
    /* Eight independent regions avoid turning a distant cursor and animation
       into one screen-sized rectangle. Overflow safely requests a full paint. */
    if(*count>=8){*count=9;return;}
    rects[(*count)++]=(struct BrowserDamage){x,y,w,h};
}
static void browser_cursor_damage(struct GuiCanvas* c,struct BrowserDamage* r,int* count,int x,int y) {
    if(c->managed)return;
    x=gui_max_int(0,gui_min_int(c->screen_w-1,x));y=gui_max_int(0,gui_min_int(c->screen_h-1,y));
    int x0=gui_unmap_x(c,x)-1,y0=gui_unmap_y(c,y)-1;
    int x1=gui_unmap_x(c,x+24)+2,y1=gui_unmap_y(c,y+28)+2;
    browser_damage_add(r,count,x0,y0,x1-x0,y1-y0);
}
static void browser_animation_damage(struct BrowserDamage* damage,int* count,int x,int y,int h,u32 old_time) {
    u32 now=css_animation_time;
    for(unsigned i=0;i<css_box_count;i++) {
        const struct CssBox* box=&css_boxes[i];if(!box->style.box_animation)continue;
        struct CssRect r=css_final_rect(box,h);int ax,ay,bx,by;
        css_animation_offset(box->style.box_animation,&ax,&ay);
        css_animation_time=old_time;css_animation_offset(box->style.box_animation,&bx,&by);css_animation_time=now;
        if(ax==bx&&ay==by)continue;
        int dx=0,dy=0;
        if(box->style.box_shadow){const char* p=box->style.box_shadow->text;
            dx=css_number(&p)/1000;if(ci_starts(p,"px"))p+=2;dy=css_number(&p)/1000;
            dx=gui_max_int(-2048,gui_min_int(2048,dx));dy=gui_max_int(-2048,gui_min_int(2048,dy));}
        int left=gui_min_int(ax,bx)+gui_min_int(0,dx),top=gui_min_int(ay,by)+gui_min_int(0,dy);
        int right=gui_max_int(ax,bx)+gui_max_int(0,dx)+r.w,bottom=gui_max_int(ay,by)+gui_max_int(0,dy)+r.h;
        browser_damage_add(damage,count,x+r.x+left,y+r.y+top,right-left,bottom-top);
    }
}
static void browser_io_paint(void) {
    static u32 last_tools;
    struct GuiCanvas* c=g_ui_canvas;if(!c)return;
    int wx=*g_ui_wx,wy=*g_ui_wy,ww=*g_ui_ww,wh=*g_ui_wh,mx=*g_ui_mouse_x,my=*g_ui_mouse_y;
    int flags=js_paint_pending;js_paint_pending=0;
    u32 now=js_kernel&&js_kernel->uptime_ms?js_kernel->uptime_ms():last_tools+100;
    if((flags&JS_PAINT_TOOLS)&&!(flags&JS_PAINT_FULL)){
        if((u32)(now-last_tools)<100){flags&=~JS_PAINT_TOOLS;js_paint_pending|=JS_PAINT_TOOLS;}
        else last_tools=now;
    }
    int full=(flags&JS_PAINT_FULL)||!browser_painted.valid||browser_painted.canvas!=c||
        wx!=browser_painted.wx||wy!=browser_painted.wy||ww!=browser_painted.ww||wh!=browser_painted.wh||g_scroll!=browser_painted.scroll;
    struct BrowserDamage damage[8];int count=0;
    if(!full){
        if(mx!=browser_painted.mx||my!=browser_painted.my){
            browser_cursor_damage(c,damage,&count,browser_painted.mx,browser_painted.my);
            browser_cursor_damage(c,damage,&count,mx,my);
        }
        if(flags&JS_PAINT_CSS)browser_animation_damage(damage,&count,wx+8,wy+47+browser_tab_row_height,wh-58-browser_tab_row_height,browser_painted.css_time);
        if(flags&JS_PAINT_STATUS)browser_damage_add(damage,&count,wx+8,wy+wh-10,ww-16,8);
        if((flags&JS_PAINT_TOOLS)&&bd_is_open()){
            int h=wh-58-browser_tab_row_height,height=h*2/3;if(height<120)height=h;
            browser_damage_add(damage,&count,wx+8,wy+47+browser_tab_row_height+h-height,ww-29,height);
        }
        full=count>8;
    }
    if(full){
        gui_clip_reset(c);draw_browser(c,wx,wy,ww,wh,mx,my);gui_present(c);
    }else for(int i=0;i<count;i++){
        /* Glyph point sampling and rectangle edge rounding differ when the
           view is downscaled. Include one physical pixel around each region. */
        int px=(c->view_w+c->screen_w-1)/c->screen_w;
        int py=(c->view_h+c->screen_h-1)/c->screen_h;
        gui_clip_rect(c,damage[i].x-px,damage[i].y-py,damage[i].w+2*px,damage[i].h+2*py);
        draw_browser(c,wx,wy,ww,wh,mx,my);gui_present(c);
    }
    gui_clip_reset(c);browser_paint_record(c,wx,wy,ww,wh,mx,my);
    browser_js_alive();
}
