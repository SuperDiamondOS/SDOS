/* Included after the JS adapter, whose finalized boxes provide layer/scroll
   coordinates. CSS painting itself never invokes JS or performs layout. */
struct CssRect {int x,y,w,h,layer;};
static int browser_css_image_geometry(const struct BrowserImage* image,int layer,
    int cx,int cy,int cw,int ch,struct GuiCanvas* canvas,int* x,int* y,int* w,int* h) {
    unsigned id=image->layout_node?image->layout_node->js_id:0;
    int x0=cx,y0=cy,x1=cx+cw,y1=cy+ch;
    if(js&&id&&id<=js_count){
        struct JsBox b=js_view_box(id);if(b.layer!=layer||b.w<=0||b.h<=0)return 0;
        *x=cx+b.x;*y=cy+b.y;*w=b.w;*h=b.h;
        if(css_scratch&&css_node_record[id]){
            const struct BrowserStyle* s=&css_boxes[css_node_record[id]-1].style;
            *x+=s->border_width+s->padding_left;*y+=s->border_width+s->padding_top;
            *w-=2*s->border_width+s->padding_left+s->padding_right;
            *h-=2*s->border_width+s->padding_top+s->padding_bottom;
        }
        int origin_y=cy-(layer&&css_overlay_fixed[layer-1]?0:(int)g_scroll*9);
        if(!browser_css_clip_node(id,cx,origin_y,&x0,&y0,&x1,&y1,0))return 0;
    }else if(layer||(image->layout_node&&image->layout_node->realm))return 0;
    if(*w<=0||*h<=0)return 0;
    x0=gui_max_int(x0,*x);y0=gui_max_int(y0,*y);
    x1=gui_min_int(x1,*x+*w);y1=gui_min_int(y1,*y+*h);
    if(!gui_clip_bounds_view(canvas,&x0,&y0,&x1,&y1))return 0;
    gui_clip_rect(canvas,x0,y0,x1-x0,y1-y0);return 1;
}
static struct CssRect css_final_rect(const struct CssBox* box,int viewport_h) {
    (void)viewport_h;
    struct CssRect r={box->x,box->y-(int)g_scroll*9,box->w,box->h,0};
    if(js&&box->node->js_id&&box->node->js_id<=js_count){
        struct JsBox b=js_view_box(box->node->js_id);r=(struct CssRect){b.x,b.y,b.w,b.h,b.layer};
    }
    return r;
}
/* Resolve direct flow controls before their container advances, not during
   painting. Native row metrics are bounded; JS hit tests retain exact pixels. */
static int browser_css_size_field(const struct BrowserDomNode* node,usize field_index,int cbw,int cbh) {
    if(!node||field_index>=g_field_count||!(browser_dom_is(node,"button")||browser_dom_is(node,"input")))return -1;
    struct BrowserField* field=&g_fields[field_index];if(field->hidden||field->line<0)return -1;
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* box=&css_boxes[i];if(box->node!=node)continue;
        const struct BrowserStyle* s=&box->style;if(s->position>=2)return -1;
        int explicit_size=s->has_width||s->has_height||css_property(s,CP_MIN_W)||css_property(s,CP_MAX_W)||css_property(s,CP_MIN_H)||css_property(s,CP_MAX_H)||s->border_width||s->padding_top||s->padding_right||s->padding_bottom||s->padding_left;
        if(!explicit_size)return -1;
        int edge_w=2*s->border_width+s->padding_left+s->padding_right,edge_h=2*s->border_width+s->padding_top+s->padding_bottom;
        int w=s->has_width?s->width:(int)field->width*8+(s->border_box?edge_w:0);
        int h=s->has_height?s->height:15+(s->border_box?edge_h:0);
        w=css_outer_size(s,1,css_constraint(s,w,1,cbw));h=css_outer_size(s,0,css_constraint(s,h,0,cbh));
        box->x=g_lines[field->line].indent_px+(int)field->start*8;box->y=field->line*9;box->w=w;box->h=h;
        field->width=(usize)(w+7)/8;field->height=(usize)(h+8)/9;
        browser_js_box(node,box->x,box->y,w,h,0,!s->pointer_none);
        return box->y+h+s->margin_bottom;
    }return -1;
}
static const struct BrowserStyle* browser_css_field_geometry(const struct BrowserField* field,int cx,int cy,int* x,int* y,int* w,int* h) {
    if(!js&&css_boxes){
        /* Without a script host, author-skinned controls (background or
           border) use their fixed-up CSS box; plain ones keep native chrome. */
        int index=(int)(field-g_fields);
        for(unsigned i=0;i<css_box_count;i++){const struct CssBox* box=&css_boxes[i];
            if(box->inline_kind!=2||box->field!=index||box->w<=0||box->h<=0)continue;
            if(!box->style.box_background&&!box->style.border_width)return 0;
            *x=cx+box->x;*y=cy+box->y-(int)g_scroll*9;*w=box->w;*h=box->h;return &box->style;
        }
        return 0;
    }
    if(!js||!field->js_id||field->js_id>js_count)return 0;
    for(unsigned i=0;i<css_box_count;i++)if(css_boxes[i].node->js_id==field->js_id){
        struct JsBox b=js_boxes[field->js_id];*w=b.w;*h=b.h;
        if(b.layer){struct JsOverlay* o=&js_overlays[b.layer-1];
            *x=cx+b.x-o->x-css_overlay_text_x[b.layer-1];
            *y=cy+b.y-o->y-css_overlay_text_y[b.layer-1]-css_line_offset(field->line);
        }else {*x=cx+b.x;*y=cy+b.y-(int)g_scroll*9;}
        *y-=browser_css_scroll_offset(field->js_id);
        return &css_boxes[i].style;
    }return 0;
}
static void browser_css_clear_field_placeholders(void) {
    for(usize i=0;i<g_field_count;i++){
        const struct BrowserField* f=&g_fields[i];if(!f->js_id||f->hidden||f->line<0||(usize)f->line>=g_line_count)continue;
        struct BrowserLine* line=&g_lines[f->line];usize end=f->start;
        if(end>=line->length||line->text[end]!='[')continue;
        while(end<line->length&&line->text[end]!=']')end++;
        if(end==line->length)continue;
        for(usize col=f->start;col<=end;col++){line->text[col]=' ';line->transparent[col]=1;}
    }
}
static int css_preferred_width_walk(const struct BrowserDomNode* node,const struct BrowserStyle* parent,int available,int* budget,int depth) {
    if(!node||!*budget||depth>=64)return 0;(*budget)--;
    if(node->type==BROWSER_DOM_TEXT){int length=0,space=1;for(const char* p=node->text;p&&*p;p++){
        if(html_space(*p)){if(!space)length++;space=1;}else {if(((unsigned char)*p&0xc0)!=0x80)length++;space=0;}
        if(length>=256)break;
    }return gui_min_int(2048,length*8*gui_max_int(1,parent->font_scale));}
    struct BrowserStyle s;dom_style(node,parent,&s);if(s.hidden||s.invisible)return 0;
    if(s.has_width)return css_outer_size(&s,1,s.width);
    int width=0,row=0,flex=0;const char* display=css_property(&s,CP_DISPLAY),*direction=css_property(&s,CP_DIRECTION);
    if(display&&(ci_equal(display,"flex")||ci_equal(display,"inline-flex"))&&(!direction||!ci_equal(direction,"column")))flex=1;
    int children=0;
    for(const struct BrowserDomNode* c=browser_dom_render_first(node);c&&*budget;c=browser_dom_render_next(c)){
        struct BrowserStyle child;dom_style(c,&s,&child);if(child.position>=2||child.hidden||child.invisible)continue;
        int w=css_preferred_width_walk(c,&s,available,budget,depth+1);
        if(!flex&&child.block){width=gui_max_int(width,row);row=0;width=gui_max_int(width,w);}else row=gui_min_int(2048,row+w);
        children++;
    }
    if(flex&&children>1)row+=css_dimension(css_property(&s,CP_COL_GAP),0,available)*(children-1);
    width=gui_max_int(width,row);
    if(browser_dom_is(node,"button")||browser_dom_is(node,"input"))width=gui_max_int(width,24);
    int edges=s.padding_left+s.padding_right+2*s.border_width;
    width=css_constraint(&s,width+(s.border_box?edges:0),1,available);
    return gui_min_int(2048,gui_max_int(edges,width+(s.border_box?0:edges)));
}
static int css_preferred_width(const struct BrowserDomNode* node,const struct BrowserStyle* parent,int available,int* budget) {
    return css_preferred_width_walk(node,parent,available,budget,0);
}
static int css_descendant(unsigned child,unsigned parent) {
    for(int p=(int)child,depth=0;p>=0&&depth<64;depth++){if(p==(int)parent)return 1;p=css_boxes[p].parent;}return 0;
}
static int css_flex_share(int remaining,int weight,int total) {
    /* 64 items * 2048px * (10 * 2048 shrink weight) fits unsigned 32-bit. */
    unsigned n=(unsigned)(remaining<0?-remaining:remaining);
    int share=(int)(n*(unsigned)weight/(unsigned)total);return remaining<0?-share:share;
}
static void css_move_subtree(unsigned index,int dx,int dy) {
    struct CssBox* root=&css_boxes[index];
    for(unsigned j=index;j<css_box_count;j++)if(css_descendant(j,index)){
        unsigned id=css_boxes[j].node->js_id;if(id&&id<=js_count){js_boxes[id].x+=dx;js_boxes[id].y+=dy;
            int layer=js_boxes[id].layer;if(layer&&js_overlays[layer-1].node==css_boxes[j].node){js_overlays[layer-1].x+=dx;js_overlays[layer-1].y+=dy;}
        }
    }
    for(int line=root->first_line;line<root->end_line&&line<(int)g_line_count;line++)if(line>=0){g_lines[line].indent_px+=dx;css_line_y[line]+=dy;}
}
#include "browser_css_grid.h"
#include "browser_css_scroll.h"
static void css_update_auto_height(unsigned index,int height) {
    struct CssBox* box=&css_boxes[index];struct JsBox* b=&js_boxes[box->node->js_id];
    int old=b->h,delta=height-old,old_bottom=b->y+old;b->h=height;
    if(!delta)return;
    if(b->layer&&js_overlays[b->layer-1].node==box->node){
        js_overlays[b->layer-1].h=height;
        if(!(box->style.edges&2)&&(box->style.edges&8))css_move_subtree(index,0,-delta);
    }
    if(box->style.position>=2||box->parent<0)return;
    const char* display=css_property(&css_boxes[box->parent].style,CP_DISPLAY);
    if(display&&(ci_equal(display,"grid")||ci_equal(display,"inline-grid")||ci_equal(display,"flex")||ci_equal(display,"inline-flex")))return;
    /* Only later flow siblings move. Positioned siblings retain their anchors. */
    int correction=-1;
    for(unsigned j=index+1;j<css_box_count;j++)if(css_boxes[j].parent==box->parent&&css_boxes[j].style.position<2){
        struct JsBox* next=&js_boxes[css_boxes[j].node->js_id];
        if(next->y+8>=old_bottom){
            /* Native fields start on 9px rows; preserve one common flow delta. */
            if(correction<0)correction=gui_max_int(0,old_bottom-next->y);
            css_move_subtree(j,0,delta+correction);
        }
    }
}
static void css_measure_auto_heights(void) {
    /* Use intrinsic children before any flex/grid stretch writes used heights. */
    for(unsigned n=css_box_count;n>0;n--){unsigned i=n-1;struct CssBox* box=&css_boxes[i];
        struct BrowserStyle* s=&box->style;struct JsBox* b=&js_boxes[box->node->js_id];
        if(!b->layer||s->has_height)continue;
        int old=b->h;const char* display=css_property(s,CP_DISPLAY),*direction=css_property(s,CP_DIRECTION);
        int flex=display&&(ci_equal(display,"flex")||ci_equal(display,"inline-flex"));
        int row=flex&&(!direction||ci_equal(direction,"row"));
        int height=0,count=0,bottom=b->y+s->border_width+s->padding_top;
        for(unsigned j=i+1;j<css_box_count;j++)if(css_boxes[j].parent==(int)i&&css_boxes[j].style.position<2){
            struct CssBox* child=&css_boxes[j];struct JsBox* cb=&js_boxes[child->node->js_id];count++;
            height=gui_max_int(height,css_natural_height[j]+child->style.margin_top+child->style.margin_bottom);
            bottom=gui_max_int(bottom,cb->y+cb->h+child->style.margin_bottom);
        }
        if(!count)continue;
        if(row){int vertical=s->padding_top+s->padding_bottom+2*s->border_width;
            height=css_outer_size(s,0,css_constraint(s,height+(s->border_box?vertical:0),0,-1));
        }else if(css_grid_layout(i)){height=b->h;b->h=old;}
        else if(css_container_node(box->node,s)){
            int own_text=0;
            for(int line=box->first_line;line<box->end_line&&line<(int)g_line_count&&!own_text;line++)if(line>=0&&css_line_owner[line]==(int)i)
                for(usize col=0;col<g_lines[line].length;col++)if(!html_space(g_lines[line].text[col])){own_text=1;break;}
            if(own_text)continue;
            int outer=bottom-b->y+s->padding_bottom+s->border_width;
            int vertical=s->padding_top+s->padding_bottom+2*s->border_width;
            height=css_outer_size(s,0,css_constraint(s,gui_max_int(0,outer-(s->border_box?0:vertical)),0,-1));
        }else continue;
        css_natural_height[i]=height;css_update_auto_height(i,height);
    }
}
/* Bounded overlay layout; normal-flow text still uses main.c's row renderer. */
static void browser_css_finish_layout(void) {
    if(!css_scratch)return;
    browser_css_inline_fixup();
    for(usize line=0;line<g_line_count;line++){css_line_y[line]=0;css_line_owner[line]=-1;}
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* b=&css_boxes[i];unsigned id=b->node->js_id;int layer=id?js_boxes[id].layer:0;
        b->end_line=layer?js_overlays[layer-1].end:(int)g_normal_lines;
        for(unsigned j=i+1;j<css_box_count;j++)if(!css_descendant(j,i)){b->end_line=gui_min_int(b->end_line,css_boxes[j].first_line);break;}
        for(int line=b->first_line;line<b->end_line&&line<(int)g_line_count;line++)if(line>=0)css_line_owner[line]=(int)i;
        if(id&&!css_container_node(b->node,&b->style)){
            if(b->style.has_width)js_boxes[id].w=css_outer_size(&b->style,1,b->style.width);
            if(b->style.has_height)js_boxes[id].h=css_outer_size(&b->style,0,b->style.height);
        }
        css_natural_height[i]=id?js_boxes[id].h:0;
    }
    css_measure_auto_heights();
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* box=&css_boxes[i];struct BrowserStyle* s=&box->style;unsigned id=box->node->js_id;if(!id)continue;
        if(css_grid_layout(i))continue;
        const char* display=css_property(s,CP_DISPLAY);int flex=display&&(ci_equal(display,"flex")||ci_equal(display,"inline-flex"));
        int centered_grid=display&&ci_equal(display,"grid")&&s->center;
        if(!flex&&!centered_grid)continue;
        struct JsBox* outer=&js_boxes[id];if(!outer->layer)continue;
        int children[64],sizes[64],mins[64],maxs[64],weights[64],frozen[64]={0},count=0;
        for(unsigned j=i+1;j<css_box_count&&count<64;j++)if(css_boxes[j].parent==(int)i&&css_boxes[j].style.position<2)children[count++]=(int)j;
        if(!count)continue;
        int x=outer->x+s->border_width+s->padding_left,y=outer->y+s->border_width+s->padding_top;
        int w=gui_max_int(0,outer->w-2*s->border_width-s->padding_left-s->padding_right),h=gui_max_int(0,outer->h-2*s->border_width-s->padding_top-s->padding_bottom);
        if(centered_grid){
            int top=2048,bottom=-2048;
            for(int c=0;c<count;c++){struct JsBox* b=&js_boxes[css_boxes[children[c]].node->js_id];top=gui_min_int(top,b->y);bottom=gui_max_int(bottom,b->y+b->h);}
            int dy=y+gui_max_int(0,(h-(bottom-top))/2)-top;
            for(int c=0;c<count;c++){struct JsBox* b=&js_boxes[css_boxes[children[c]].node->js_id];css_move_subtree(children[c],x+gui_max_int(0,(w-b->w)/2)-b->x,dy);}continue;
        }
        const char* dir=css_property(s,CP_DIRECTION);int column=dir&&ci_equal(dir,"column");
        int main=column?h:w,cross=column?w:h,gap=css_dimension(css_property(s,column?CP_ROW_GAP:CP_COL_GAP),0,w),used=gap*(count-1);
        for(int c=0;c<count;c++){
            struct CssBox* child=&css_boxes[children[c]];struct BrowserStyle* cs=&child->style;struct JsBox* b=&js_boxes[child->node->js_id];
            int budget=128,natural=column?b->h:css_preferred_width(child->node,s,w,&budget);
            const char* basis=css_property(cs,CP_BASIS);int value=browser_css_length(basis,-1,main,0);
            sizes[c]=value>=0?css_outer_size(cs,!column,value):natural;
            mins[c]=css_outer_size(cs,!column,css_dimension(css_property(cs,column?CP_MIN_H:CP_MIN_W),0,main));
            maxs[c]=css_outer_size(cs,!column,css_dimension(css_property(cs,column?CP_MAX_H:CP_MAX_W),2048,main));
            used+=sizes[c];
        }
        int grow=used<main;
        for(int c=0;c<count;c++){
            const char* factor=css_property(&css_boxes[children[c]].style,grow?CP_GROW:CP_SHRINK);int v=factor?css_number(&factor):grow?0:1000;
            v=gui_max_int(0,gui_min_int(10000,v));weights[c]=grow?v:css_muldiv(v,sizes[c],1000);
        }
        for(int pass=0;pass<=count;pass++){
            int remaining=main-gap*(count-1),weight=0;for(int c=0;c<count;c++){remaining-=sizes[c];if(!frozen[c])weight+=weights[c];}
            if(!weight)break;int clamped=0,allocated=0,last=-1;
            for(int c=0;c<count;c++)if(!frozen[c]&&weights[c])last=c;
            for(int c=0;c<count;c++)if(!frozen[c]){
                int delta=c==last?remaining-allocated:css_flex_share(remaining,weights[c],weight);allocated+=delta;
                int proposed=sizes[c]+delta,bounded=gui_max_int(mins[c],gui_min_int(proposed,maxs[c]));
                if(bounded!=proposed){sizes[c]=bounded;frozen[c]=1;clamped=1;}
            }
            if(!clamped){allocated=0;for(int c=0;c<count;c++)if(!frozen[c]){int delta=c==last?remaining-allocated:css_flex_share(remaining,weights[c],weight);allocated+=delta;sizes[c]+=delta;}break;}
        }
        used=gap*(count-1);for(int c=0;c<count;c++){sizes[c]=gui_max_int(mins[c],gui_min_int(sizes[c],maxs[c]));used+=sizes[c];}
        int free=gui_max_int(0,main-used),offset=0,extra=0;const char* justify=css_property(s,CP_JUSTIFY),*align=css_property(s,CP_ALIGN);
        if(justify&&ci_equal(justify,"center"))offset=free/2;else if(justify&&(ci_equal(justify,"flex-end")||ci_equal(justify,"end")))offset=free;
        else if(justify&&ci_equal(justify,"space-between")&&count>1)extra=free/(count-1);
        for(int c=0;c<count;c++){
            struct CssBox* child=&css_boxes[children[c]];struct JsBox* b=&js_boxes[child->node->js_id];
            int cross_size=column?b->w:b->h,at=0;
            if(align&&ci_equal(align,"center"))at=(cross-cross_size)/2;
            else if(align&&(ci_equal(align,"flex-end")||ci_equal(align,"end")))at=cross-cross_size;
            else if((!align||ci_equal(align,"stretch"))&&!(column?child->style.has_width:child->style.has_height))cross_size=cross;
            if(column){b->w=cross_size;b->h=sizes[c];}else {b->w=sizes[c];b->h=cross_size;}
            css_resize_descendants(children[c],b->w);
            css_move_subtree(children[c],x+(column?at:offset)-b->x,y+(column?offset:at)-b->y);
            offset+=sizes[c]+gap+extra;
        }
    }
    browser_css_clear_field_placeholders();
    browser_css_prepare_scroll();
    if(js_frame_state)for(unsigned i=1;i<JS_FRAME_LIMIT;i++)browser_frame_layout_geometry(&js_frame_state->frames[i]);
}
static unsigned css_palette_rgba(u8 index) {
    if(index>=16&&index<232){unsigned n=index-16;return 0xff000000U|((n/36)*51)<<16|((n/6%6)*51)<<8|(n%6)*51;}
    if(index>=232){unsigned v=8+(index-232)*10;return 0xff000000U|v<<16|v<<8|v;}
    static const unsigned ega[16]={0x000000,0x0000aa,0x00aa00,0x00aaaa,0xaa0000,0xaa00aa,0xaa5500,0xaaaaaa,0x555555,0x5555ff,0x55ff55,0x55ffff,0xff5555,0xff55ff,0xffff55,0xffffff};
    return 0xff000000U|ega[index];
}
/* Normal-flow side-by-side columns are laid out below their row and then
   moved up into it; the JS geometry of the moved subtree follows. */
static void css_flow_shift_js_walk(const struct BrowserDomNode* node,int dx,int dy,int depth) {
    for(;node;node=browser_dom_render_next(node)){
        unsigned id=node->js_id;
        if(id&&id<=js_count&&!js_boxes[id].layer){js_boxes[id].x+=dx;js_boxes[id].y+=dy;}
        if(depth<48)css_flow_shift_js_walk(browser_dom_render_first(node),dx,dy,depth+1);
    }
}
/* JS overlays have their own flex/grid engine (browser_css_finish_layout). */
static int browser_css_flow_overlay(void) {return js_layout_layer!=0;}
static void browser_css_flow_shift_js(const struct BrowserDomNode* node,int dx,int dy) {
    if(!node||!js_boxes||!js_count||(!dx&&!dy))return;
    unsigned id=node->js_id;
    if(id&&id<=js_count&&!js_boxes[id].layer){js_boxes[id].x+=dx;js_boxes[id].y+=dy;}
    css_flow_shift_js_walk(browser_dom_render_first(node),dx,dy,1);
}
/* Runs once lines are final (alignment is only known then). Normal-flow
   inline boxes hug their text run; wrapped runs fall back to coloured text
   cells; skinned native fields take their field rectangle. Idempotent. */
static void browser_css_inline_fixup(void) {
    if(!css_boxes)return;
    int view=css_view_width>0?css_view_width:(int)g_layout_columns*8;
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* box=&css_boxes[i];if(!box->inline_kind)continue;
        unsigned id=box->node->js_id;int scripted=js&&id&&id<=js_count;
        if(box->node->realm||(scripted&&js_boxes[id].layer))continue;
        const struct BrowserStyle* s=&box->style;
        if(box->inline_kind==2){
            if(scripted||box->field<0||(usize)box->field>=g_field_count)continue;
            const struct BrowserField* f=&g_fields[box->field];if(f->line<0||f->hidden)continue;
            int w=(int)f->width*8,h=f->multiline?(int)f->height*9+6:gui_max_int(15,8+s->padding_top+s->padding_bottom+2*s->border_width);
            h=gui_min_int(h,f->multiline?h:24);
            box->x=browser_line_x(0,view,(usize)f->line)+(int)f->start*8;
            box->y=f->multiline?f->line*9-2:f->line*9+4-h/2;box->w=w;box->h=h;
            continue;
        }
        int sl=box->inline_line,sc=box->inline_col,el=box->inline_end_line,ec=box->inline_end_col;
        if(sl<0||el<sl||el>=(int)g_line_count)continue;
        if(sc>=(int)g_lines[sl].length&&sl<el){sl++;sc=0;}
        if(el>sl&&ec==0){el--;ec=(int)g_lines[el].length;}
        if(sl==el){
            int scale=gui_max_int(1,g_lines[sl].font_scale);
            int pt=gui_min_int(4,s->padding_top)+s->border_width,pb=gui_min_int(4,s->padding_bottom)+s->border_width;
            box->x=browser_line_x(0,view,(usize)sl)+sc*8*scale;box->w=gui_max_int(0,(ec-sc)*8*scale);
            box->y=sl*9-pt;box->h=box->w?8*scale+1+pt+pb:0;
        }else{
            /* Wrapped inline background: paint the cells, not a row-wide box. */
            struct CssBackground bg;css_parse_background(&bg,s->box_background);
            unsigned color=bg.count?bg.layers[0].stops[0].color:bg.color;
            if(color>>24){
                if((color>>24)<255)color=css_blend(css_palette_rgba(g_page_background),color);
                u8 cell=css_palette_nearest((int)(color>>16)&255,(int)(color>>8)&255,(int)color&255);
                for(int line=sl;line<=el;line++){struct BrowserLine* l=&g_lines[line];
                    int from=line==sl?sc:0,to=line==el?ec:(int)l->length;
                    for(int col=gui_max_int(0,from);col<to&&col<(int)l->length;col++){l->background[col]=cell;l->transparent[col]=0;}
                }
            }
            box->w=box->h=0;
        }
        if(scripted){struct JsBox* b=&js_boxes[id];
            if(box->w>0){b->x=box->x;b->y=box->y;b->w=box->w;b->h=box->h;}
            else {box->style.box_background=0;box->style.border_width=0;}
        }
    }
}
static void css_damage_bounds(struct GuiCanvas* canvas,int x,int y,int* x0,int* y0,int* x1,int* y1) {
    *x0+=x;*y0+=y;*x1+=x;*y1+=y;
    gui_clip_bounds_view(canvas,x0,y0,x1,y1);
    *x0-=x;*y0-=y;*x1-=x;*y1-=y;
}
static void css_put_pixel(struct GuiCanvas* canvas,int x,int y,u8 color,unsigned alpha) {
    if(!alpha)return;
    int px=gui_map_x(canvas,x),py=gui_map_y(canvas,y);
    if(alpha<255){
        if(!canvas->use_backbuffer||!canvas->fb||px<0||py<0||px>=canvas->screen_w||py>=canvas->screen_h)return;
        unsigned rgba=css_blend(css_palette_rgba(canvas->fb[py*canvas->screen_w+px]),(css_palette_rgba(color)&0xffffff)|(alpha<<24));
        color=css_gradient_palette(rgba,x,y);
    }
    if(canvas->view_w==canvas->screen_w&&canvas->view_h==canvas->screen_h)gui_put_pixel_abs(canvas,x,y,color);
    else gui_fill_rect(canvas,x,y,1,1,color);
}
static int css_clip_point(int parent,int px,int py,int viewport_h) {
    for(int depth=0;parent>=0&&depth<64;depth++){
        const struct CssBox* box=&css_boxes[parent];
        if(box->style.overflow_hidden){struct CssRect r=css_final_rect(box,viewport_h);
            if(!css_inside_round(px-r.x,py-r.y,r.w,r.h,css_radius(&box->style,r.w,r.h)))return 0;
        }
        parent=box->parent;
    }
    return 1;
}
struct CssPaintClip {struct CssRect rect[64];int radius[64],count;};
static int css_clip_cached(const struct CssPaintClip* clip,int x,int y) {
    for(int i=0;i<clip->count;i++){
        const struct CssRect* r=&clip->rect[i];
        if(!css_inside_round(x-r->x,y-r->y,r->w,r->h,clip->radius[i]))return 0;
    }
    return 1;
}
static int css_clip_bounds(int parent,int* x0,int* y0,int* x1,int* y1,int viewport_h,struct CssPaintClip* clip) {
    clip->count=0;
    for(int depth=0;parent>=0&&depth<64;depth++){
        const struct CssBox* box=&css_boxes[parent];
        if(box->style.overflow_hidden){struct CssRect r=css_final_rect(box,viewport_h);
            *x0=gui_max_int(*x0,r.x);*y0=gui_max_int(*y0,r.y);*x1=gui_min_int(*x1,r.x+r.w);*y1=gui_min_int(*y1,r.y+r.h);
            int radius=css_radius(&box->style,r.w,r.h);
            if(radius){int i=clip->count++;clip->rect[i]=r;clip->radius[i]=radius;}
        }
        parent=box->parent;
    }
    return clip->count!=0;
}
static void css_draw_shadow(struct GuiCanvas* canvas,const struct CssBox* box,struct CssRect r,int x,int y,int w,int h) {
    if(!box->style.box_shadow)return;
    const char* p=box->style.box_shadow->text;int dx=css_number(&p)/1000;if(ci_starts(p,"px"))p+=2;
    int dy=css_number(&p)/1000;if(ci_starts(p,"px"))p+=2;
    int blur=css_number(&p)/1000;if(ci_starts(p,"px"))p+=2;
    int valid;unsigned rgba=css_rgba(&p,&valid);if(!valid||blur)return;
    dx=gui_max_int(-2048,gui_min_int(2048,dx));dy=gui_max_int(-2048,gui_min_int(2048,dy));
    int radius=css_radius(&box->style,r.w,r.h);u8 color=css_palette_nearest((rgba>>16)&255,(rgba>>8)&255,rgba&255);
    int x0=gui_max_int(0,r.x+dx),y0=gui_max_int(0,r.y+dy),x1=gui_min_int(w,r.x+dx+r.w),y1=gui_min_int(h,r.y+dy+r.h);
    css_damage_bounds(canvas,x,y,&x0,&y0,&x1,&y1);
    struct CssPaintClip clip;css_clip_bounds(box->parent,&x0,&y0,&x1,&y1,h,&clip);
    for(int py=y0;py<y1;py++)
        for(int px=x0;px<x1;px++)
            if(css_inside_round(px-r.x-dx,py-r.y-dy,r.w,r.h,radius)&&css_clip_cached(&clip,px,py))css_put_pixel(canvas,x+px,y+py,color,rgba>>24);
}
static void browser_css_paint_layer(struct GuiCanvas* canvas,int x,int y,int w,int h,int layer) {
    if(css_boxes)for(unsigned i=css_box_count;i<CSS_BOX_LIMIT;i++)css_free_cache(&css_boxes[i]);
    for(unsigned i=0;i<css_box_count;i++){
        struct CssBox* box=&css_boxes[i];
        if(!box->style.box_background&&!box->style.border_width&&!box->style.box_shadow)continue;
        struct CssRect r=css_final_rect(box,h);if(r.layer!=layer||r.w<1||r.h<1)continue;
        int ax,ay;css_animation_offset(box->style.box_animation,&ax,&ay);r.x+=ax;r.y+=ay;
        css_draw_shadow(canvas,box,r,x,y,w,h);
        int x0=gui_max_int(0,r.x),x1=gui_min_int(w,r.x+r.w),y0=gui_max_int(0,r.y),y1=gui_min_int(h,r.y+r.h);
        css_damage_bounds(canvas,x,y,&x0,&y0,&x1,&y1);
        struct CssPaintClip clip;
        int rounded_clip=css_clip_bounds(box->parent,&x0,&y0,&x1,&y1,h,&clip);
        if(x0>=x1||y0>=y1)continue;
        int simple=box->style.box_background&&!ci_find(box->style.box_background->text,"gradient(")&&!box->style.border_width&&!css_radius(&box->style,r.w,r.h);
        if(simple){
            const char* p=box->style.box_background->text;int valid;unsigned rgba=css_rgba(&p,&valid);if(!valid)continue;
            u8 color=css_palette_nearest((rgba>>16)&255,(rgba>>8)&255,rgba&255);
            if((rgba>>24)==255&&!rounded_clip){gui_fill_rect(canvas,x+x0,y+y0,x1-x0,y1-y0,color);continue;}
            for(int py=y0;py<y1;py++)for(int px=x0;px<x1;px++)if(css_clip_cached(&clip,px,py))css_put_pixel(canvas,x+px,y+py,color,rgba>>24);
            continue;
        }
        if(!css_raster_box(box,r.w,r.h))continue;
        if(box->cache_opaque&&!rounded_clip&&canvas->use_backbuffer&&canvas->fb&&
           canvas->view_w==canvas->screen_w&&canvas->view_h==canvas->screen_h){
            x0=gui_max_int(x0,-x);y0=gui_max_int(y0,-y);x1=gui_min_int(x1,canvas->screen_w-x);y1=gui_min_int(y1,canvas->screen_h-y);
            for(int py=y0;py<y1;py++){
                u8* out=canvas->fb+(y+py)*canvas->screen_w+x+x0;
                const unsigned short* in=box->cache+(py-r.y)*r.w+x0-r.x;
                for(int px=x0;px<x1;px++)*out++=(u8)*in++;
            }
            continue;
        }
        int direct=canvas->use_backbuffer&&canvas->fb&&canvas->view_w==canvas->screen_w&&canvas->view_h==canvas->screen_h;
        for(int py=y0;py<y1;py++)for(int px=x0;px<x1;px++){
            unsigned pixel=box->cache[(py-r.y)*r.w+px-r.x];
            if(!(pixel>>8)||!css_clip_cached(&clip,px,py))continue;
            if((pixel>>8)==255&&direct)canvas->fb[(y+py)*canvas->screen_w+x+px]=(u8)pixel;
            else css_put_pixel(canvas,x+px,y+py,(u8)pixel,pixel>>8);
        }
    }
}
