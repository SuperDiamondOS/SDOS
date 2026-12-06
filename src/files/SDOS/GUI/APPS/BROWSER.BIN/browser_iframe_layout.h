/* Deferred child documents share one native content-box rectangle for
   viewport units, positioned descendants, painting and pointer conversion. */
static void browser_frame_defer(const struct BrowserDomNode* node,
                               const struct BrowserDomDocument* document,int width,int height) {
    if(!js||!css_scratch||js_overlay_count>=64||!node->js_id)return;
    int parent=css_parent;
    css_parent=css_node_record[node->js_id]?(int)css_node_record[node->js_id]-1:parent;
    struct BrowserStyle style;style_default(&style);
    style.position=2;style.edges=3;style.has_width=style.has_height=1;
    style.width=width;style.height=height;style.border_box=1;
    unsigned index=js_overlay_count;
    browser_js_defer(document->root,&style,-1);
    if(index<js_overlay_count)style_default(&css_overlay_inherited[index]);
    css_parent=parent;
}
static int browser_frame_root_style(const struct BrowserDomNode* node,struct BrowserStyle* style) {
    if(!js||node!=js_layout_root||!node->realm)return 0;
    struct JsFrame* frame=js_frame_by_realm(node->realm);if(!frame)return 0;
    style_default(style);style->position=2;style->has_width=style->has_height=1;
    style->width=frame->width;style->height=frame->height;style->border_box=1;
    style->overflow_hidden=1;style->box_background=css_intern("#ffffff");style->painted=1;
    css_force_pending=0;
    return 1;
}
static void browser_frame_layout_geometry(struct JsFrame* frame) {
    if(!frame||!frame->id||!css_scratch||!css_node_record[frame->id])return;
    const struct BrowserStyle* style=&css_boxes[css_node_record[frame->id]-1].style;
    struct JsBox box=js_boxes[frame->id];
    frame->x=box.x+style->border_width+style->padding_left;
    frame->y=box.y+style->border_width+style->padding_top;
    frame->width=gui_max_int(0,box.w-2*style->border_width-style->padding_left-style->padding_right);
    frame->height=gui_max_int(0,box.h-2*style->border_width-style->padding_top-style->padding_bottom);
}
static int browser_frame_paint_clip(const struct BrowserDomNode* node,struct GuiCanvas* canvas,
                                    int x,int y,int w,int h,struct GuiCanvas* clipped) {
    *clipped=*canvas;
    if(!node||!node->realm)return 1;
    struct JsFrame* frame=js_frame_by_realm(node->realm);
    if(!frame)return 0;
    int x0=x,y0=y,x1=x+w,y1=y+h;
    /* Clip the complete paint pass, including ownerless text rows and media.
       A CSS record limit must not allow pixels to escape a frame viewport. */
    for(unsigned depth=0;frame&&frame->id&&depth<JS_FRAME_LIMIT;depth++){
        struct JsBox b=js_view_box(frame->id),raw=js_boxes[frame->id];
        int left=x+b.x+frame->x-raw.x,top=y+b.y+frame->y-raw.y;
        x0=gui_max_int(x0,left);y0=gui_max_int(y0,top);
        x1=gui_min_int(x1,left+frame->width);y1=gui_min_int(y1,top+frame->height);
        int origin_y=y-(b.layer&&css_overlay_fixed[b.layer-1]?0:(int)g_scroll*9);
        if(!browser_css_clip_node(frame->id,x,origin_y,&x0,&y0,&x1,&y1,0))return 0;
        frame=js_frame_by_id(frame->parent);
    }
    if(!gui_clip_bounds_view(canvas,&x0,&y0,&x1,&y1))return 0;
    gui_clip_rect(clipped,x0,y0,x1-x0,y1-y0);return 1;
}
