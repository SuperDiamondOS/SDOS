/* Vertical scrollports share unscrolled geometry with painting and hit tests.
   Scroll state survives DOM reflow by node identity and is bounded to 64 nodes. */
static int css_scroll_slot(const struct BrowserDomNode* node) {
    for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].node==node)return (int)i;
    if(css_scroll_count==CSS_SCROLL_LIMIT)return -1;
    unsigned i=css_scroll_count++;css_scrolls[i]=(struct CssScrollState){.node=node};return (int)i;
}
static int css_scrollable(const struct BrowserStyle* s) {
    const char* p=css_property(s,CP_OVERFLOW_Y);return p&&(ci_equal(p,"auto")||ci_equal(p,"scroll"));
}
static void browser_css_prepare_scroll(void) {
    for(unsigned i=0;i<css_scroll_count;i++)css_scrolls[i].active=0;
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* box=&css_boxes[i];if(!box->node->js_id||!css_scrollable(&box->style))continue;
        int slot=css_scroll_slot(box->node);if(slot<0)continue;struct CssScrollState* state=&css_scrolls[slot];
        struct JsBox b=js_boxes[box->node->js_id];int bottom=b.y+b.h-box->style.border_width;
        for(unsigned j=i+1;j<css_box_count;j++)if(css_descendant(j,i)){
            int clipped=0;for(int p=css_boxes[j].parent,depth=0;p>=0&&p!=(int)i&&depth<64;depth++){
                if(css_boxes[p].style.overflow_hidden){clipped=1;break;}p=css_boxes[p].parent;
            }
            if(clipped||css_boxes[j].style.position==3)continue;
            struct JsBox child=js_boxes[css_boxes[j].node->js_id];bottom=gui_max_int(bottom,child.y+child.h+box->style.padding_bottom);
        }
        state->record=(int)i;state->max_y=gui_min_int(32768,gui_max_int(0,bottom-(b.y+b.h-box->style.border_width)));
        state->y=gui_min_int(state->y,state->max_y);state->active=state->max_y>0&&b.w>0&&b.h>0;
    }
    if(css_scroll_focus>=0&&!css_scrolls[css_scroll_focus].active)css_scroll_focus=-1;
    if(css_scroll_drag>=0&&!css_scrolls[css_scroll_drag].active)css_scroll_drag=-1;
}
static int browser_css_scroll_offset(unsigned id) {
    if(!css_scratch||!id||id>BROWSER_DOM_MAX_NODES||!css_node_record[id])return 0;
    int index=(int)css_node_record[id]-1,offset=0;
    if(css_boxes[index].style.position==3)return 0;
    for(int p=css_boxes[index].parent,depth=0;p>=0&&depth<64;depth++){
        for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].active&&css_scrolls[i].record==p)offset+=css_scrolls[i].y;
        if(css_boxes[p].style.position==3)break;p=css_boxes[p].parent;
    }return offset;
}
static int browser_css_line_scroll(int line) {
    if(!css_scratch||line<0||line>=(int)g_line_count||css_line_owner[line]<0)return 0;
    int owner=css_line_owner[line],offset=browser_css_scroll_offset(css_boxes[owner].node->js_id);
    for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].active&&css_scrolls[i].record==owner)offset+=css_scrolls[i].y;
    return offset;
}
static int browser_css_clip_node(unsigned id,int origin_x,int origin_y,int* x0,int* y0,int* x1,int* y1,int self) {
    if(!css_scratch||!id||id>BROWSER_DOM_MAX_NODES||!css_node_record[id])return 1;
    int index=(int)css_node_record[id]-1;
    for(int p=self?index:css_boxes[index].parent,depth=0;p>=0&&depth<64;depth++){
        struct CssBox* box=&css_boxes[p];if(box->style.overflow_hidden){
            struct JsBox b=js_boxes[box->node->js_id];int border=box->style.border_width;
            b.x+=origin_x;b.y+=origin_y-browser_css_scroll_offset(box->node->js_id);
            *x0=gui_max_int(*x0,b.x+border);*y0=gui_max_int(*y0,b.y+border);
            *x1=gui_min_int(*x1,b.x+b.w-border);*y1=gui_min_int(*y1,b.y+b.h-border);
        }if(box->style.position==3&&!box->node->realm)break;p=box->parent;
    }return *x0<*x1&&*y0<*y1;
}
static int browser_css_clip_field(const struct BrowserField* field,int x,int y,int* x0,int* y0,int* x1,int* y1) {
    if(!field->js_id||field->js_id>js_count)return 1;struct JsBox b=js_boxes[field->js_id];
    return browser_css_clip_node(field->js_id,x-b.x,y-b.y+browser_css_scroll_offset(field->js_id),x0,y0,x1,y1,0);
}
static int browser_css_hit_visible(unsigned id,int x,int y) {
    if(!css_scratch||!id||id>BROWSER_DOM_MAX_NODES||!css_node_record[id])return 1;
    int index=(int)css_node_record[id]-1;
    for(int p=css_boxes[index].parent,depth=0;p>=0&&depth<64;depth++){
        struct CssBox* box=&css_boxes[p];if(box->style.overflow_hidden){struct JsBox b=js_view_box(box->node->js_id);int border=box->style.border_width;
            if(x<b.x+border||y<b.y+border||x>=b.x+b.w-border||y>=b.y+b.h-border)return 0;
        }if(box->style.position==3&&!box->node->realm)break;p=box->parent;
    }return 1;
}
static int css_scroll_target(int x,int y) {
    int target=-1,z=-1,area=0x7fffffff;
    for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].active){unsigned id=css_scrolls[i].node->js_id;struct JsBox b=js_view_box(id);
        if(x>=b.x&&y>=b.y&&x<b.x+b.w&&y<b.y+b.h&&browser_css_hit_visible(id,x,y)&&(b.z>z||(b.z==z&&b.w*b.h<area))){target=(int)i;z=b.z;area=b.w*b.h;}}
    return target;
}
static int css_scroll_set(int slot,int y) {
    if(slot<0||(unsigned)slot>=css_scroll_count||!css_scrolls[slot].active)return 0;
    struct CssScrollState* s=&css_scrolls[slot];y=gui_max_int(0,gui_min_int(s->max_y,y));
    css_scroll_focus=slot;if(s->y!=y){s->y=y;js_paint_pending|=JS_PAINT_CSS;}return 1;
}
static int browser_css_scroll_at(int x,int y,int delta) {
    int slot=css_scroll_target(x,y);return slot<0?0:css_scroll_set(slot,css_scrolls[slot].y+gui_max_int(-2048,gui_min_int(2048,delta)));
}
static void css_scroll_thumb(int slot,struct JsBox* box,int* top,int* size) {
    struct CssScrollState* s=&css_scrolls[slot];*box=js_view_box(s->node->js_id);
    int track=gui_max_int(1,box->h-8);*size=gui_max_int(16,track*track/gui_max_int(1,track+s->max_y));*size=gui_min_int(*size,track);
    *top=box->y+4+(track-*size)*s->y/gui_max_int(1,s->max_y);
}
static int browser_css_scroll_pointer(int x,int y,int buttons,int previous) {
    if(css_scroll_drag>=0){int slot=css_scroll_drag;struct JsBox b;int top,size;css_scroll_thumb(slot,&b,&top,&size);
        if(buttons&1)css_scroll_set(slot,css_scroll_drag_start+(y-css_scroll_drag_y)*css_scrolls[slot].max_y/gui_max_int(1,b.h-8-size));
        else css_scroll_drag=-1;return 1;
    }
    int slot=css_scroll_target(x,y);if(slot<0)return 0;
    if((buttons&1)&&!(previous&1))css_scroll_focus=slot;
    struct JsBox b;int top,size;css_scroll_thumb(slot,&b,&top,&size);
    if(x<b.x+b.w-12)return 0;
    if((buttons&1)&&!(previous&1)){
        if(y<top||y>=top+size)css_scroll_set(slot,css_scrolls[slot].y+(y<top?-1:1)*gui_max_int(24,b.h-24));
        css_scroll_drag=slot;css_scroll_drag_y=y;css_scroll_drag_start=css_scrolls[slot].y;
    }return 1;
}
static int browser_css_scroll_key(unsigned scan,int down) {
    if(scan!=75&&scan!=78&&scan!=74&&scan!=77&&scan!=81&&scan!=82)return 0;
    int slot=css_scroll_focus;if(slot<0)for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].active){slot=(int)i;break;}
    if(slot<0)return 0;if(!down)return 1;
    struct JsBox b=js_view_box(css_scrolls[slot].node->js_id);int delta=scan==81?36:scan==82?-36:scan==75?-gui_max_int(36,b.h-24):gui_max_int(36,b.h-24);
    return css_scroll_set(slot,scan==74?0:scan==77?css_scrolls[slot].max_y:css_scrolls[slot].y+delta);
}
static void browser_css_scrollbars(struct GuiCanvas* canvas,int x,int y,int w,int h,int layer) {
    (void)w;(void)h;
    for(unsigned i=0;i<css_scroll_count;i++)if(css_scrolls[i].active){struct JsBox b;int top,size;css_scroll_thumb((int)i,&b,&top,&size);if(b.layer!=layer)continue;
        int x0=x+b.x+b.w-10,y0=y+b.y+4,x1=x0+6,y1=y0+b.h-8;
        if(!browser_css_clip_node(css_scrolls[i].node->js_id,x,y-(b.layer&&css_overlay_fixed[b.layer-1]?0:(int)g_scroll*9),&x0,&y0,&x1,&y1,1))continue;
        struct GuiCanvas clipped=*canvas;gui_clip_rect(&clipped,x0,y0,x1-x0,y1-y0);
        gui_fill_rect(&clipped,x0,y0,6,y1-y0,240);gui_fill_rect(&clipped,x0,y+top,6,size,27);
    }
}
