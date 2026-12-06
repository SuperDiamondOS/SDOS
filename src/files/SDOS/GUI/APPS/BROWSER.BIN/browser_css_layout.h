/* Geometry values remain unresolved until the containing block is known.
   The high bits of box_flags hold an immutable, interned extension handle;
   this keeps BrowserStyle copies/cascade safe without a main.c ABI change. */
#define CSS_EXTRA_LIMIT 2048
#define CSS_EXTRA_SHIFT 8
#define CSS_EXTRA_MASK 255U
enum CssProperty {
    CP_MIN_W,CP_MAX_W,CP_MIN_H,CP_MAX_H,CP_LEFT,CP_TOP,CP_RIGHT,CP_BOTTOM,
    CP_PAD_T,CP_PAD_R,CP_PAD_B,CP_PAD_L,CP_MARGIN_T,CP_MARGIN_R,CP_MARGIN_B,CP_MARGIN_L,
    CP_DISPLAY,CP_DIRECTION,CP_GROW,CP_SHRINK,CP_BASIS,CP_JUSTIFY,CP_ALIGN,
    CP_ROW_GAP,CP_COL_GAP,CP_RATIO,CP_TRANSFORM,CP_COLOR,CP_FONT,
    CP_GRID_COLUMNS,CP_GRID_ROW,CP_JUSTIFY_ITEMS,CP_OVERFLOW_X,CP_OVERFLOW_Y,CP_COUNT
};
struct CssExtra {const struct BrowserCssValue* v[CP_COUNT];unsigned next;};
static struct CssExtra** css_extras;
static unsigned css_extra_buckets[256],css_extra_count;
static int css_forced_width=-1,css_forced_height=-1;
static int css_force_pending;
#define CSS_SCROLL_LIMIT 64
struct CssScrollState {const struct BrowserDomNode* node;int y,max_y,record,active;};
static struct CssScrollState css_scrolls[CSS_SCROLL_LIMIT];
static unsigned css_scroll_count;
static int css_scroll_focus=-1,css_scroll_drag=-1,css_scroll_drag_y,css_scroll_drag_start;
static int browser_css_scroll_offset(unsigned);
static int browser_css_hit_visible(unsigned,int,int);
static int browser_css_scroll_pointer(int,int,int,int);
static int browser_css_scroll_key(unsigned,int);
static int browser_css_scroll_at(int,int,int);
static void browser_css_scrollbars(struct GuiCanvas*,int,int,int,int,int);
static int browser_css_clip_node(unsigned,int,int,int*,int*,int*,int*,int);
static int browser_css_line_scroll(int);
static void browser_css_prepare_scroll(void);
static int css_preferred_width(const struct BrowserDomNode*,const struct BrowserStyle*,int,int*);

static const struct CssExtra* css_extra(const struct BrowserStyle* s) {
    unsigned id=s->box_flags>>CSS_EXTRA_SHIFT;
    return id&&id<=css_extra_count?css_extras[id-1]:0;
}
static const char* css_property(const struct BrowserStyle* s,int property) {
    const struct CssExtra* e=css_extra(s);return e&&e->v[property]?e->v[property]->text:0;
}
static void css_extra_save(struct BrowserStyle* s,const struct CssExtra* value) {
    unsigned hash=2166136261U;
    for(int i=0;i<CP_COUNT;i++)hash=(hash^(unsigned)(usize)value->v[i])*16777619U;
    hash&=255;
    for(unsigned id=css_extra_buckets[hash];id;id=css_extras[id-1]->next){
        int same=1;for(int i=0;i<CP_COUNT;i++)if(value->v[i]!=css_extras[id-1]->v[i]){same=0;break;}
        if(same){s->box_flags=(s->box_flags&CSS_EXTRA_MASK)|(id<<CSS_EXTRA_SHIFT);return;}
    }
    if(css_extra_count==CSS_EXTRA_LIMIT||!css_allocator)return;
    if(!css_extras){css_extras=css_allocator->mem_alloc(sizeof(*css_extras)*CSS_EXTRA_LIMIT);if(!css_extras)return;}
    struct CssExtra* e=css_allocator->mem_alloc(sizeof(*e));if(!e)return;
    *e=*value;e->next=css_extra_buckets[hash];css_extras[css_extra_count++]=e;
    css_extra_buckets[hash]=css_extra_count;
    s->box_flags=(s->box_flags&CSS_EXTRA_MASK)|(css_extra_count<<CSS_EXTRA_SHIFT);
}
static void css_extra_set(struct BrowserStyle* s,int property,const char* value) {
    const struct BrowserCssValue* v=css_intern(value);if(!v)return;
    const struct CssExtra* old=css_extra(s);struct CssExtra e={0};if(old)e=*old;
    if(e.v[property]==v)return;e.v[property]=v;css_extra_save(s,&e);
}
static void css_extra_merge(struct BrowserStyle* to,const struct BrowserStyle* from) {
    const struct CssExtra* source=css_extra(from);if(!source)return;
    const struct CssExtra* target=css_extra(to);struct CssExtra e={0};if(target)e=*target;
    for(int i=0;i<CP_COUNT;i++)if(source->v[i])e.v[i]=source->v[i];css_extra_save(to,&e);
}
static void css_extra_clear(void) {
    if(css_allocator)for(unsigned i=0;i<css_extra_count;i++)css_allocator->mem_free(css_extras[i]);
    if(css_extras&&css_allocator)css_allocator->mem_free(css_extras);
    css_extras=0;
    css_extra_count=0;for(int i=0;i<256;i++)css_extra_buckets[i]=0;
    css_force_pending=0;css_forced_width=css_forced_height=-1;
    css_scroll_count=0;css_scroll_focus=css_scroll_drag=-1;
}

/* Signed fixed-point math uses bounded 32-bit products, including on i686. */
static int css_muldiv(int value,int base,int divisor) {
    return (value/divisor)*base+(value%divisor)*base/divisor;
}
static int css_length_expr(const char** input,int base,int depth,int* valid);
static int css_length_atom(const char** input,int base,int depth,int* valid) {
    const char* p=*input;while(html_space(*p))p++;
    if(depth>8){*valid=0;return 0;}
    int kind=ci_starts(p,"min(")?1:ci_starts(p,"max(")?2:ci_starts(p,"clamp(")?3:ci_starts(p,"calc(")?4:0;
    if(kind){
        p+=kind==3?6:kind==4?5:4;int values[16],n=0;
        do{if(n==16){*valid=0;break;}values[n++]=css_length_expr(&p,base,depth+1,valid);
            while(html_space(*p))p++;if(*p!=',')break;p++;
        }while(*p&&*valid);
        if(*p!=')'||(kind==3&&n!=3)||(kind==4&&n!=1))*valid=0;else p++;
        *input=p;if(!*valid)return 0;
        if(kind==3)return gui_max_int(values[0],gui_min_int(values[1],values[2]));
        int result=values[0];for(int i=1;i<n;i++)result=kind==1?gui_min_int(result,values[i]):gui_max_int(result,values[i]);return result;
    }
    if(ci_starts(p,"env(")){
        p+=4;const char* start=p;while(*p&&*p!=')'&&*p!=',')p++;
        char name[64];trim_copy(name,sizeof(name),start,p);
        int known=ci_equal(name,"safe-area-inset-top")||ci_equal(name,"safe-area-inset-right")||ci_equal(name,"safe-area-inset-bottom")||ci_equal(name,"safe-area-inset-left");
        int fallback=0;if(*p==','){p++;fallback=css_length_expr(&p,base,depth+1,valid);}else if(!known)*valid=0;
        if(*p!=')')*valid=0;else p++;*input=p;return known?0:fallback;
    }
    if(*p=='('){p++;int n=css_length_expr(&p,base,depth+1,valid);if(*p!=')')*valid=0;else p++;*input=p;return n;}
    const char* start=p;int n=css_number(&p);
    if(p==start||(*start!='.'&&*start!='+'&&*start!='-'&&(*start<'0'||*start>'9'))){*valid=0;return 0;}
    int unit=1,divisor=1000,vw=css_view_width?css_view_width:(int)g_layout_columns*8;
    if(*p=='%'){if(base<0)*valid=0;unit=gui_max_int(0,base);divisor=100000;p++;}
    else if(ci_starts(p,"dvh")||ci_starts(p,"svh")||ci_starts(p,"lvh")){unit=g_css_view_height;divisor=100000;p+=3;}
    else if(ci_starts(p,"dvw")||ci_starts(p,"svw")||ci_starts(p,"lvw")){unit=vw;divisor=100000;p+=3;}
    else if(ci_starts(p,"vmin")){unit=gui_min_int(vw,g_css_view_height);divisor=100000;p+=4;}
    else if(ci_starts(p,"vmax")){unit=gui_max_int(vw,g_css_view_height);divisor=100000;p+=4;}
    else if(ci_starts(p,"vw")){unit=vw;divisor=100000;p+=2;}
    else if(ci_starts(p,"vh")){unit=g_css_view_height;divisor=100000;p+=2;}
    else if(ci_starts(p,"rem")){unit=16;p+=3;}
    else if(ci_starts(p,"em")){unit=16;p+=2;}
    else if(ci_starts(p,"pt")){unit=4;divisor=3000;p+=2;}
    else if(ci_starts(p,"px"))p+=2;
    else if((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z'))*valid=0;
    *input=p;unit=gui_max_int(0,gui_min_int(2048,unit));
    return gui_max_int(-32768,gui_min_int(32768,css_muldiv(n,unit,divisor)));
}
static int css_length_expr(const char** input,int base,int depth,int* valid) {
    int result=css_length_atom(input,base,depth,valid),count=0;
    while(*valid){const char* p=*input;while(html_space(*p))p++;if(*p!='+'&&*p!='-'){*input=p;break;}
        if(++count>16){*valid=0;break;}int sign=*p++=='+'?1:-1;*input=p;
        result+=sign*css_length_atom(input,base,depth+1,valid);result=gui_max_int(-32768,gui_min_int(32768,result));
    }return result;
}
static int browser_css_length(const char* text,int fallback,int base,int depth) {
    if(!text)return fallback;int valid=1;const char* p=text;
    int value=css_length_expr(&p,base,depth,&valid);
    while(html_space(*p))p++;
    if(*p&&!ci_starts(p,"!important"))valid=0;
    return valid?gui_max_int(-2048,gui_min_int(2048,value)):fallback;
}
static void css_extra_quad(struct BrowserStyle* s,int property,const char* value) {
    char part[4][128];int count=0;const char* p=value;
    while(*p&&count<4){p=css_next_value(p,part[count],sizeof(part[count]));if(!part[count][0])break;count++;}
    if(!count)return;
    css_extra_set(s,property,part[0]);css_extra_set(s,property+1,part[count>1?1:0]);
    css_extra_set(s,property+2,part[count>2?2:0]);css_extra_set(s,property+3,part[count>3?3:count>1?1:0]);
}
static void css_extra_declaration(struct BrowserStyle* s,const char* property,const char* value) {
    static const char* names[CP_COUNT]={"min-width","max-width","min-height","max-height","left","top","right","bottom",
        "padding-top","padding-right","padding-bottom","padding-left","margin-top","margin-right","margin-bottom","margin-left",
        "display","flex-direction","flex-grow","flex-shrink","flex-basis","justify-content","align-items","row-gap","column-gap","aspect-ratio","transform","color","font",
        "grid-template-columns","grid-row","justify-items","overflow-x","overflow-y"};
    for(int i=0;i<CP_COUNT;i++)if(ci_equal(property,names[i])){css_extra_set(s,i,value);return;}
    if(ci_equal(property,"padding"))css_extra_quad(s,CP_PAD_T,value);
    else if(ci_equal(property,"overflow")){css_extra_set(s,CP_OVERFLOW_X,value);css_extra_set(s,CP_OVERFLOW_Y,value);}
    else if(ci_equal(property,"margin"))css_extra_quad(s,CP_MARGIN_T,value);
    else if(ci_equal(property,"inset")){
        char part[4][128];int n=0;const char* p=value;while(*p&&n<4){p=css_next_value(p,part[n],sizeof(part[n]));if(!part[n][0])break;n++;}
        if(n){css_extra_set(s,CP_TOP,part[0]);css_extra_set(s,CP_RIGHT,part[n>1?1:0]);css_extra_set(s,CP_BOTTOM,part[n>2?2:0]);css_extra_set(s,CP_LEFT,part[n>3?3:n>1?1:0]);}
    }else if(ci_equal(property,"place-items"))css_extra_set(s,CP_ALIGN,value);
    else if(ci_equal(property,"gap")){
        char a[128],b[128];const char* p=css_next_value(value,a,sizeof(a));css_next_value(p,b,sizeof(b));
        css_extra_set(s,CP_ROW_GAP,a);css_extra_set(s,CP_COL_GAP,b[0]?b:a);
    }else if(ci_equal(property,"flex")){
        char a[128],b[128],c[128];const char* p=css_next_value(value,a,sizeof(a));p=css_next_value(p,b,sizeof(b));css_next_value(p,c,sizeof(c));
        if(ci_equal(a,"none")||ci_equal(a,"auto")){css_extra_set(s,CP_GROW,ci_equal(a,"auto")?"1":"0");css_extra_set(s,CP_SHRINK,ci_equal(a,"auto")?"1":"0");css_extra_set(s,CP_BASIS,"auto");}
        else {css_extra_set(s,CP_GROW,a);css_extra_set(s,CP_SHRINK,b[0]?b:"1");css_extra_set(s,CP_BASIS,c[0]?c:"0px");}
    }
}
static int css_dimension(const char* value,int fallback,int base) {
    return gui_max_int(0,browser_css_length(value,fallback,base,0));
}
static int css_constraint(const struct BrowserStyle* s,int value,int horizontal,int base) {
    int min=css_dimension(css_property(s,horizontal?CP_MIN_W:CP_MIN_H),0,base);
    int max=css_dimension(css_property(s,horizontal?CP_MAX_W:CP_MAX_H),2048,base);
    return gui_max_int(min,gui_min_int(value,max));
}
static void css_extra_resolve(struct BrowserStyle* s,const struct BrowserStyle* parent) {
    int w=css_containing_w>=0?css_containing_w:css_view_width,h=css_containing_h;
    int* pads[]={&s->padding_top,&s->padding_right,&s->padding_bottom,&s->padding_left};
    int* margins[]={&s->margin_top,&s->margin_right,&s->margin_bottom,&s->margin_left};
    for(int i=0;i<4;i++){
        const char* p=css_property(s,CP_PAD_T+i);if(p)*pads[i]=css_dimension(p,0,w);
        p=css_property(s,CP_MARGIN_T+i);if(p)*margins[i]=browser_css_length(p,0,w,0);
    }
    int* edges[]={&s->left,&s->top,&s->right,&s->bottom};
    for(int i=0;i<4;i++){const char* p=css_property(s,CP_LEFT+i);if(!p)continue;
        if(ci_equal(p,"auto")){s->edges&=~(1<<i);*edges[i]=0;}
        else {*edges[i]=browser_css_length(p,0,i&1?h:w,0);s->edges|=1<<i;}
    }
    if(css_property(s,CP_MIN_W)&&!s->box_width)s->has_width=0;
    if(css_property(s,CP_MIN_H)&&!s->box_height)s->has_height=0;
    if(s->has_width)s->width=css_constraint(s,s->width,1,w);
    if(s->has_height)s->height=css_constraint(s,s->height,0,h);
    const char* p=css_property(s,CP_COLOR);if(p&&ci_equal(p,"inherit"))s->foreground=parent->foreground;
    p=css_property(s,CP_FONT);if(p&&ci_equal(p,"inherit")){s->font_scale=parent->font_scale;s->bold=parent->bold;}
    p=css_property(s,CP_OVERFLOW_Y);if(p){s->overflow_hidden=!ci_equal(p,"visible");s->box_flags|=CSS_OVERFLOW;}
    p=css_property(parent,CP_DISPLAY);
    if(s->position<2&&p&&(ci_equal(p,"grid")||ci_equal(p,"flex")||ci_equal(p,"inline-flex")||ci_equal(p,"inline-grid"))){s->block=1;s->has_block=1;}
    if(css_force_pending){
        if(css_forced_width>=0){s->width=css_forced_width;s->has_width=1;}
        if(css_forced_height>=0){s->height=css_forced_height;s->has_height=1;}
        s->border_box=1;css_force_pending=0;
    }
}

struct CssGeometry {int x,y,w,h;};
static int css_outer_size(const struct BrowserStyle* s,int horizontal,int value) {
    int edge=2*s->border_width+(horizontal?s->padding_left+s->padding_right:s->padding_top+s->padding_bottom);
    return gui_min_int(2048,gui_max_int(edge,value+(s->border_box?0:edge)));
}
static void css_translate(const struct BrowserStyle* s,int w,int h,int* x,int* y) {
    const char* p=css_property(s,CP_TRANSFORM);if(!p)return;
    /* Translation is independent of layout size. Scale/rotate are not applied. */
    for(int count=0;*p&&count<8;count++){
        while(html_space(*p))p++;int axis=ci_starts(p,"translateX(")?1:ci_starts(p,"translateY(")?2:ci_starts(p,"translate(")?3:0;
        const char* open=p;while(*open&&*open!='(')open++;if(!*open)break;
        const char* end=open+1;int depth=1;while(*end&&depth){if(*end=='(')depth++;if(*end==')')depth--;if(depth)end++;}
        if(!*end)break;
        if(axis){char part[128];const char* at=css_component(open+1,part,sizeof(part));
            if(axis==2)*y+=browser_css_length(part,0,h,0);else *x+=browser_css_length(part,0,w,0);
            if(axis==3&&*at==','){css_component(at+1,part,sizeof(part));*y+=browser_css_length(part,0,h,0);}
        }p=end+1;
    }
}
static struct CssGeometry css_positioned_geometry(const struct BrowserStyle* s,struct CssGeometry cb,int intrinsic_w,int intrinsic_h) {
    int horizontal=2*s->border_width+s->padding_left+s->padding_right;
    int vertical=2*s->border_width+s->padding_top+s->padding_bottom;
    int fill_w=!s->has_width&&(s->edges&5)==5,fill_h=!s->has_height&&(s->edges&10)==10;
    int w=s->has_width?s->width:fill_w?cb.w-s->left-s->right-s->margin_left-s->margin_right-(s->border_box?0:horizontal):intrinsic_w-(s->border_box?0:horizontal);
    int h=s->has_height?s->height:fill_h?cb.h-s->top-s->bottom-s->margin_top-s->margin_bottom-(s->border_box?0:vertical):intrinsic_h-(s->border_box?0:vertical);
    const char* ratio=css_property(s,CP_RATIO);
    if(ratio){const char* p=ratio;int n=css_number(&p),d=1000;while(html_space(*p))p++;if(*p=='/'){p++;d=css_number(&p);}
        while(n>10000||d>10000){n/=10;d/=10;}
        if(n>0&&d>0){if(!s->has_height&&!fill_h)h=gui_min_int(2048,gui_max_int(0,w)*d/n);else if(!s->has_width&&!fill_w)w=gui_min_int(2048,gui_max_int(0,h)*n/d);}}
    w=css_outer_size(s,1,css_constraint(s,gui_max_int(0,w),1,cb.w));h=css_outer_size(s,0,css_constraint(s,gui_max_int(0,h),0,cb.h));
    int x=cb.x+((s->edges&1)?s->left+s->margin_left:(s->edges&4)?cb.w-s->right-s->margin_right-w:s->margin_left);
    int y=cb.y+((s->edges&2)?s->top+s->margin_top:(s->edges&8)?cb.h-s->bottom-s->margin_bottom-h:s->margin_top);
    css_translate(s,w,h,&x,&y);return (struct CssGeometry){x,y,w,h};
}
