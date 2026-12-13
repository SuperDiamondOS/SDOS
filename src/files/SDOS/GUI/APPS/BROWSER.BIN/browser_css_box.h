/* Bounded CSS box values and rasterization. Included by main.c after its
   lexical helpers; no JS, network, or game-specific selectors live here. */
#define CSS_BOX_LIMIT 256
#define CSS_VALUE_LIMIT 2048
#define CSS_CACHE_LIMIT (2U*1024U*1024U)
#define CSS_BORDER 1U
#define CSS_AUTO_MARGIN 2U
#define CSS_BORDER_BOX 4U
#define CSS_OVERFLOW 8U
#define CSS_LAYERS 3
#define CSS_STOPS 12
struct BrowserCssValue {struct BrowserCssValue* next;struct BrowserCssValue* hash_next;char text[1];};
struct CssStop {unsigned color; int position,percent;};
struct CssGradient {
    int kind,repeat,angle,cx,cy,count;
    struct CssStop stops[CSS_STOPS];
};
struct CssBackground {int count;unsigned color;struct CssGradient layers[CSS_LAYERS];};
struct CssKeyframe {char name[48];int x,y;};
struct CssBox {
    const struct BrowserDomNode* node;
    struct BrowserStyle style;
    int x,y,w,h,parent,first_line,end_line;
    /* Inline-level boxes are sized to their text run once lines are final:
       kind 1 = text run (with nbsp padding cells), 2 = native form field. */
    int inline_kind,inline_line,inline_col,inline_end_line,inline_end_col,field;
    unsigned short* cache;
    int cache_w,cache_h,cache_radius,cache_border,cache_opaque;
    unsigned cache_color;
    const struct BrowserCssValue* cache_background;
};
static struct BrowserCssValue* css_values;
struct CssLayoutScratch {
    unsigned short node_record[BROWSER_DOM_MAX_NODES+1];
    int line_y[BROWSER_LINE_COUNT],line_owner[BROWSER_LINE_COUNT];
    int natural_height[CSS_BOX_LIMIT];
    int overlay_parent[64],overlay_fixed[64],overlay_text_x[64],overlay_text_y[64];
    struct BrowserStyle overlay_inherited[64];
};
static struct CssLayoutScratch* css_scratch;
#define css_node_record (css_scratch->node_record)
#define css_line_y (css_scratch->line_y)
#define css_line_owner (css_scratch->line_owner)
#define css_natural_height (css_scratch->natural_height)
#define css_overlay_parent (css_scratch->overlay_parent)
#define css_overlay_fixed (css_scratch->overlay_fixed)
#define css_overlay_text_x (css_scratch->overlay_text_x)
#define css_overlay_text_y (css_scratch->overlay_text_y)
#define css_overlay_inherited (css_scratch->overlay_inherited)
static int css_line_offset(int line) {return css_scratch&&line>=0&&line<BROWSER_LINE_COUNT?css_line_y[line]:0;}
static struct BrowserCssValue* css_value_buckets[256];
static const struct KernelApi* css_allocator;
static struct CssBox* css_boxes;
static unsigned css_value_count,css_box_count,css_cache_bytes;
static struct CssKeyframe css_keyframes[16];
static unsigned css_keyframe_count;
static int css_parent=-1,css_containing_w,css_containing_h,css_content_width;
static int css_view_width,css_y_adjust;
static u32 css_animation_time,css_animation_epoch;
static int css_animation_started,css_has_animation;
static void browser_css_paint_layer(struct GuiCanvas*,int,int,int,int,int);
static void css_extra_clear(void);
static void browser_css_finish_layout(void);
static void browser_css_inline_fixup(void);
static void browser_css_flow_shift_js(const struct BrowserDomNode*,int,int);
static int browser_css_flow_overlay(void);
static int css_container_node(const struct BrowserDomNode*,const struct BrowserStyle*);
static int browser_css_size_field(const struct BrowserDomNode*,usize,int,int);
static const struct BrowserStyle* browser_css_field_geometry(const struct BrowserField*,int,int,int*,int*,int*,int*);
static int browser_css_clip_field(const struct BrowserField*,int,int,int*,int*,int*,int*);
static int browser_css_image_geometry(const struct BrowserImage*,int,int,int,int,int,struct GuiCanvas*,int*,int*,int*,int*);
static int css_same(const char* a,const char* b) {
    while(*a&&*a==*b){a++;b++;}return *a==*b;
}

static const struct BrowserCssValue* css_intern(const char* text) {
    unsigned hash=2166136261U;for(const char* p=text;*p;p++)hash=(hash^(unsigned char)*p)*16777619U;hash&=255;
    for(struct BrowserCssValue* v=css_value_buckets[hash];v;v=v->hash_next)if(css_same(v->text,text))return v;
    if(css_value_count>=CSS_VALUE_LIMIT)return 0;
    const struct KernelApi* api=g_document.api?g_document.api:g_media_api;
    if(!api||!api->mem_alloc||!api->mem_free)return 0;
    usize n=str_len(text);if(n>511)return 0;
    struct BrowserCssValue* v=api->mem_alloc(sizeof(*v)+n);
    if(!v)return 0;
    css_allocator=api;v->next=css_values;v->hash_next=css_value_buckets[hash];css_value_buckets[hash]=v;
    str_copy(v->text,text,n+1);css_values=v;css_value_count++;
    return v;
}
static void css_free_cache(struct CssBox* box) {
    if(box->cache){css_cache_bytes-=(unsigned)box->cache_w*(unsigned)box->cache_h*2U;css_allocator->mem_free(box->cache);box->cache=0;}
}
static void browser_css_clear(void) {
    css_extra_clear();
    if(css_allocator){
        if(css_scratch)css_allocator->mem_free(css_scratch);
        if(css_boxes){for(unsigned i=0;i<CSS_BOX_LIMIT;i++)css_free_cache(&css_boxes[i]);css_allocator->mem_free(css_boxes);}
        while(css_values){struct BrowserCssValue* next=css_values->next;css_allocator->mem_free(css_values);css_values=next;}
    }
    css_scratch=0;css_boxes=0;css_allocator=0;css_value_count=css_box_count=css_cache_bytes=css_keyframe_count=0;
    for(int i=0;i<256;i++)css_value_buckets[i]=0;
    css_animation_started=css_has_animation=0;css_parent=-1;
}
static void browser_css_reset_layout(void) {
    css_box_count=0;css_parent=-1;css_content_width=css_y_adjust=0;
    css_view_width=(int)g_layout_columns*8;css_containing_w=css_view_width;
    css_containing_h=g_css_view_height;css_has_animation=0;
    if(!css_scratch){const struct KernelApi* api=g_document.api?g_document.api:g_media_api;
        if(api&&api->mem_alloc&&api->mem_free){css_scratch=api->mem_alloc(sizeof(*css_scratch));if(css_scratch)css_allocator=api;}
    }
    if(css_scratch){
        for(unsigned i=0;i<=BROWSER_DOM_MAX_NODES;i++)css_node_record[i]=0;
        for(unsigned i=0;i<BROWSER_LINE_COUNT;i++){css_line_y[i]=0;css_line_owner[i]=-1;}
    }
}
static const char* css_component(const char* p,char* out,usize cap) {
    const char* start=p;int depth=0;
    while(*p){if(*p=='(')depth++;if(*p==')'){if(!depth)break;depth--;}if(*p==','&&!depth)break;p++;}
    trim_copy(out,cap,start,p);return p;
}
/* Fixed point avoids floats and compiler-provided 64-bit division on i686. */
static int css_number(const char** input) {
    const char* p=*input;while(html_space(*p))p++;
    int sign=1,n=0,f=0,div=1;if(*p=='-'){sign=-1;p++;}else if(*p=='+')p++;
    while(*p>='0'&&*p<='9'){if(n<10000)n=n*10+*p-'0';if(n>10000)n=10000;p++;}
    if(*p=='.'){p++;while(*p>='0'&&*p<='9'){if(div<1000){f=f*10+*p-'0';div*=10;}p++;}}
    *input=p;return sign*(n*1000+f*1000/div);
}
#include "browser_css_layout.h"
#ifdef SDOS_BROWSER_SVC
static int css_named_color(const char* name,unsigned* rgb); /* browser_svc_client.h */
#else
#include "browser_css_colors.h"
#define css_named_color css_named_color_lookup
#endif
/* Function arguments in either legacy comma or CSS4 space/slash syntax.
   Values are css_number fixed point (1/1000); angles become milli-degrees. */
static int css_color_args(const char** input,int values[4],int percent[4]) {
    const char* p=*input;int n=0;
    for(;;){
        while(html_space(*p)||*p==','||*p=='/')p++;
        if(*p==')'||!*p||n==4)break;
        const char* start=p;
        if(ci_starts(p,"none")){values[n]=0;percent[n++]=0;p+=4;continue;}
        int v=css_number(&p);if(p==start)return -1;
        int pc=0;
        if(*p=='%'){pc=1;p++;}
        else if(ci_starts(p,"deg"))p+=3;
        else if(ci_starts(p,"turn")){v=gui_max_int(-1000000,gui_min_int(1000000,v))*360;p+=4;}
        else if(ci_starts(p,"grad")){v=v/400*360;p+=4;}
        else if(ci_starts(p,"rad")){v=gui_max_int(-1000000,gui_min_int(1000000,v))*57;p+=3;}
        values[n]=v;percent[n++]=pc;
    }
    while(html_space(*p))p++;
    if(*p!=')')return -1;
    *input=p+1;return n;
}
static int css_color_byte(int value,int percent) {
    int v=percent?css_muldiv(value,255,100000):(value+500)/1000;
    return gui_max_int(0,gui_min_int(255,v));
}
static int css_alpha_byte(int value,int percent) {
    int v=percent?css_muldiv(value,255,100000):css_muldiv(value,255,1000);
    return gui_max_int(0,gui_min_int(255,v));
}
static unsigned css_hsl(int hue,int saturation,int lightness) {
    /* hue in milli-degrees; saturation/lightness in permille. */
    hue%=360000;if(hue<0)hue+=360000;
    saturation=gui_max_int(0,gui_min_int(1000,saturation));lightness=gui_max_int(0,gui_min_int(1000,lightness));
    int chroma=(1000-gui_abs_int(2*lightness-1000))*saturation/1000;
    int sector=hue/60;                      /* 0..5999, thousandths of a sector */
    int x=chroma*(1000-gui_abs_int(sector%2000-1000))/1000;
    int r=0,g=0,b=0;
    switch(sector/1000){
        case 0:r=chroma;g=x;break; case 1:r=x;g=chroma;break; case 2:g=chroma;b=x;break;
        case 3:g=x;b=chroma;break; case 4:r=x;b=chroma;break; default:r=chroma;b=x;break;
    }
    int m=lightness-chroma/2;
    r=((r+m)*255+500)/1000;g=((g+m)*255+500)/1000;b=((b+m)*255+500)/1000;
    r=gui_max_int(0,gui_min_int(255,r));g=gui_max_int(0,gui_min_int(255,g));b=gui_max_int(0,gui_min_int(255,b));
    return (unsigned)r<<16|(unsigned)g<<8|(unsigned)b;
}
static unsigned css_rgba(const char** input,int* valid) {
    const char* p=*input;while(html_space(*p))p++;
    int r=0,g=0,b=0,a=255;*valid=1;
    if(ci_starts(p,"light-dark(")){
        /* SDOS pages are light: use the first colour, skip the dark one. */
        p+=11;unsigned light=css_rgba(&p,valid);int depth=1;
        while(*p&&depth){if(*p=='(')depth++;else if(*p==')')depth--;p++;}
        *input=p;return light;
    }
    if(*p=='#'){
        p++;int n=0;while(n<8&&hex_digit(p[n])>=0)n++;
        if(n==3||n==4){r=hex_digit(p[0])*17;g=hex_digit(p[1])*17;b=hex_digit(p[2])*17;if(n==4)a=hex_digit(p[3])*17;}
        else if(n==6||n==8){r=hex_digit(p[0])*16+hex_digit(p[1]);g=hex_digit(p[2])*16+hex_digit(p[3]);b=hex_digit(p[4])*16+hex_digit(p[5]);if(n==8)a=hex_digit(p[6])*16+hex_digit(p[7]);}
        else *valid=0;p+=n;
    }else if(ci_starts(p,"rgb(")||ci_starts(p,"rgba(")||ci_starts(p,"hsl(")||ci_starts(p,"hsla(")){
        int hsl=ci_starts(p,"hsl");while(*p!='(')p++;p++;
        int values[4],percent[4],n=css_color_args(&p,values,percent);
        if(n<3){*valid=0;while(*p&&*p!=')')p++;if(*p)p++;}
        else if(hsl){
            unsigned rgb=css_hsl(values[0],values[1]/100,values[2]/100);
            r=(int)(rgb>>16);g=(int)(rgb>>8)&255;b=(int)rgb&255;
        }else{r=css_color_byte(values[0],percent[0]);g=css_color_byte(values[1],percent[1]);b=css_color_byte(values[2],percent[2]);}
        if(n==4)a=css_alpha_byte(values[3],percent[3]);
    }else{
        char name[24];int n=0;while((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')){if(n<23)name[n++]=*p;p++;}name[n]=0;
        *valid=0;
        if(ci_equal(name,"transparent")){a=0;*valid=1;}
        else{unsigned rgb;if(css_named_color(name,&rgb)){
            r=(int)(rgb>>16);g=(int)(rgb>>8)&255;b=(int)rgb&255;*valid=1;
        }}
    }
    *input=p;return (unsigned)a<<24|(unsigned)r<<16|(unsigned)g<<8|(unsigned)b;
}
static unsigned css_blend(unsigned bottom,unsigned top) {
    unsigned a=top>>24,ba=bottom>>24;
    if(a==255||!ba)return top;if(!a)return bottom;
    if(ba==255){
        unsigned channels=0;
        for(unsigned shift=0;shift<24;shift+=8)
            channels|=((((top>>shift)&255)*a+((bottom>>shift)&255)*(255-a)+127)/255)<<shift;
        return channels|0xff000000U;
    }
    unsigned oa=a+(ba*(255-a)+127)/255,channels=0;
    for(unsigned shift=0;shift<24;shift+=8){unsigned v=(((top>>shift)&255)*a+(((bottom>>shift)&255)*ba*(255-a)+127)/255+oa/2)/oa;if(v>255)v=255;channels|=v<<shift;}
    return channels|(oa<<24);
}
static int css_box_declaration(struct BrowserStyle* s,const char* property,const char* value) {
    css_extra_declaration(s,property,value);
    if(ci_equal(property,"background")||ci_equal(property,"background-color")||ci_equal(property,"background-image"))s->box_background=css_intern(value);
    else if(ci_equal(property,"width"))s->box_width=css_intern(value);
    else if(ci_equal(property,"height"))s->box_height=css_intern(value);
    else if(ci_equal(property,"border-radius"))s->box_radius=css_intern(value);
    else if(ci_equal(property,"animation"))s->box_animation=css_intern(value);
    else if(ci_equal(property,"box-shadow"))s->box_shadow=css_intern(value);
    else if(ci_equal(property,"box-sizing")){s->border_box=ci_starts(value,"border-box");s->box_flags|=CSS_BORDER_BOX;}
    else if(ci_equal(property,"overflow")){s->overflow_hidden=ci_starts(value,"hidden")||ci_starts(value,"clip");s->box_flags|=CSS_OVERFLOW;}
    else if(ci_equal(property,"border")||ci_equal(property,"border-width")||ci_equal(property,"border-color")){
        if(!ci_equal(property,"border-color"))s->border_width=gui_min_int(64,css_length(value,0));
        const char* p=value;int valid=0;unsigned color=0;
        while(*p){const char* end=p;color=css_rgba(&end,&valid);if(valid){s->border_color=color;break;}if(end==p)end++;p=end;}
        s->box_flags|=CSS_BORDER;
    }else if(ci_equal(property,"margin")){s->margin_auto=ci_find(value,"auto")!=0;s->box_flags|=CSS_AUTO_MARGIN;}
    else return 0;
    return 1;
}
static void css_merge_box(struct BrowserStyle* target,const struct BrowserStyle* source) {
    css_extra_merge(target,source);
    if(source->box_background)target->box_background=source->box_background;
    if(source->box_width)target->box_width=source->box_width;
    if(source->box_height)target->box_height=source->box_height;
    if(source->box_radius)target->box_radius=source->box_radius;
    if(source->box_animation)target->box_animation=source->box_animation;
    if(source->box_shadow)target->box_shadow=source->box_shadow;
    if(source->box_flags&CSS_BORDER){target->border_width=source->border_width;target->border_color=source->border_color;}
    if(source->box_flags&CSS_AUTO_MARGIN)target->margin_auto=source->margin_auto;
    if(source->box_flags&CSS_BORDER_BOX)target->border_box=source->border_box;
    if(source->box_flags&CSS_OVERFLOW)target->overflow_hidden=source->overflow_hidden;
    target->box_flags|=source->box_flags&CSS_EXTRA_MASK;
}
static void css_resolve_box(struct BrowserStyle* s,const struct BrowserStyle* parent) {
    if(s->box_width){s->width=browser_css_length(s->box_width->text,-1,css_containing_w,0);s->has_width=s->width>=0;}
    if(s->box_height){s->height=browser_css_length(s->box_height->text,-1,css_containing_h,0);s->has_height=s->height>=0;}
    css_extra_resolve(s,parent);
    if(s->box_radius&&ci_starts(s->box_radius->text,"inherit"))s->box_radius=parent->box_radius;
    s->painted=parent->painted||s->box_background||s->border_width;
}
static void css_parse_keyframe(const char* begin,const char* brace,const char* end) {
    if(css_keyframe_count>=16)return;
    struct CssKeyframe key={0};trim_copy(key.name,sizeof(key.name),begin+10,brace);
    const char* p=brace+1;
    /* The bounded animation subset interpolates the final to/100% transform
       from the identity. Unsupported keyframe properties remain static. */
    while(p<end){while(p<end&&html_space(*p))p++;const char* open=p;while(open<end&&*open!='{')open++;if(open==end)break;
        const char* close=open+1;while(close<end&&*close!='}')close++;
        if(ci_starts(p,"to")||ci_starts(p,"100%")){
            const char* t=ci_find(open,"translateY(");if(t&&t<close){t+=11;key.y=css_number(&t)/1000;}
            t=ci_find(open,"translateX(");if(t&&t<close){t+=11;key.x=css_number(&t)/1000;}
            key.x=gui_max_int(-2048,gui_min_int(2048,key.x));key.y=gui_max_int(-2048,gui_min_int(2048,key.y));
        }p=close+1;
    }
    css_keyframes[css_keyframe_count++]=key;
}
static void css_animation_offset(const struct BrowserCssValue* value,int* x,int* y) {
    *x=*y=0;if(!value)return;
    const char* p=value->text;char name[48];p=css_next_value(p,name,sizeof(name));
    const struct CssKeyframe* key=0;for(unsigned i=0;i<css_keyframe_count;i++)if(css_same(name,css_keyframes[i].name))key=&css_keyframes[i];
    if(!key)return;while(html_space(*p))p++;int duration=css_number(&p);if(ci_starts(p,"ms"))duration/=1000;
    if(duration<16||duration>60000)return;
    unsigned elapsed=css_animation_time-css_animation_epoch,cycle=elapsed/(unsigned)duration,t=elapsed%(unsigned)duration;
    if(!ci_find(value->text,"infinite")&&cycle){cycle=0;t=(unsigned)duration;}
    if(ci_find(value->text,"alternate")&&(cycle&1))t=(unsigned)duration-t;
    int fraction=(int)(t*1024U/(unsigned)duration);
    /* Smoothstep is the documented bounded timing approximation for ease and
       cubic-bezier; linear remains linear. No per-frame layout is required. */
    if(!ci_find(value->text,"linear"))fraction=fraction*fraction/1024*(3072-2*fraction)/1024;
    *x=key->x*fraction/1024;*y=key->y*fraction/1024;
}
static int browser_css_tick(u32 now) {
    if(!css_animation_started){css_animation_epoch=now;css_animation_started=1;}
    if(!css_has_animation||(u32)(now-css_animation_time)<33)return 0;
    css_animation_time=now;return 1;
}
static int css_record_box(const struct BrowserDomNode* node,const struct BrowserStyle* style) {
    if(css_box_count>=CSS_BOX_LIMIT)return -1;
    if(!css_boxes){
        const struct KernelApi* api=g_document.api;if(!api||!api->mem_alloc||!api->mem_free)return -1;
        css_allocator=api;css_boxes=api->mem_alloc(sizeof(*css_boxes)*CSS_BOX_LIMIT);if(!css_boxes)return -1;
        for(unsigned i=0;i<CSS_BOX_LIMIT;i++)css_boxes[i]=(struct CssBox){0};
    }
    int index=(int)css_box_count++;struct CssBox* box=&css_boxes[index];
    box->node=node;box->style=*style;box->parent=css_parent;box->x=box->y=box->w=box->h=0;
    box->inline_kind=0;box->inline_line=box->inline_col=box->inline_end_line=box->inline_end_col=0;box->field=-1;
    if(css_scratch)for(const struct BrowserDomNode* p=node->parent;p;p=p->parent){
        if(p->js_id&&p->js_id<=BROWSER_DOM_MAX_NODES&&css_node_record[p->js_id]){box->parent=(int)css_node_record[p->js_id]-1;break;}
    }
    if(css_scratch&&node->js_id&&node->js_id<=BROWSER_DOM_MAX_NODES)css_node_record[node->js_id]=(unsigned short)(index+1);
    box->first_line=(int)g_line_count-1;
    if(g_line_count&&g_lines[g_line_count-1].length&&css_container_node(node,style))box->first_line++;
    box->end_line=box->first_line;
    if(style->box_animation&&!ci_starts(style->box_animation->text,"none"))css_has_animation=1;
    return index;
}
static unsigned css_sqrt(unsigned n) {
    unsigned root=0,bit=1U<<30;while(bit>n)bit>>=2;
    while(bit){if(n>=root+bit){n-=root+bit;root=(root>>1)+bit;}else root>>=1;bit>>=2;}return root;
}
static int css_sin(int degrees) {
    degrees%=360;if(degrees<0)degrees+=360;int sign=1;if(degrees>180){sign=-1;degrees-=180;}
    int t=degrees*(180-degrees);return sign*(4*t*1024/(40500-t));
}
static void css_parse_gradient(struct CssGradient* g,const char* text) {
    *g=(struct CssGradient){0};g->cx=g->cy=50;g->angle=180;
    g->repeat=ci_starts(text,"repeating-");if(g->repeat)text+=10;
    g->kind=ci_starts(text,"radial-gradient(")?2:ci_starts(text,"linear-gradient(")?1:0;
    if(!g->kind)return;text+=g->kind==2?16:16;
    int first=1;char part[256];
    while(*text&&*text!=')'&&g->count<CSS_STOPS){
        text=css_component(text,part,sizeof(part));const char* p=part;int valid=0;unsigned color=css_rgba(&p,&valid);
        if(first&&!valid){
            if(g->kind==2){p=ci_find(part,"at ");if(p){p+=3;g->cx=css_number(&p)/1000;if(*p=='%')p++;g->cy=css_number(&p)/1000;g->cx=gui_max_int(0,gui_min_int(100,g->cx));g->cy=gui_max_int(0,gui_min_int(100,g->cy));}}
            else if(ci_starts(part,"to "))g->angle=ci_find(part,"right")?90:ci_find(part,"left")?270:ci_find(part,"top")?0:180;
            else {p=part;g->angle=css_number(&p)/1000;}
        }else if(valid){
            while(html_space(*p))p++;int positions=0;
            while((*p=='.'||*p=='-'||(*p>='0'&&*p<='9'))&&g->count<CSS_STOPS&&positions<2){
                int position=css_number(&p);int percent=*p=='%';if(percent)p++;else if(ci_starts(p,"px"))p+=2;
                g->stops[g->count++]=(struct CssStop){color,position,percent};positions++;while(html_space(*p))p++;
            }
            if(!positions)g->stops[g->count++]=(struct CssStop){color,-1,1};
        }
        first=0;if(*text!=',')break;text++;
    }
    if(!g->count){g->kind=0;return;}
    if(g->stops[0].position<0)g->stops[0].position=0;
    if(g->stops[g->count-1].position<0)g->stops[g->count-1].position=100000;
}
static void css_parse_background(struct CssBackground* bg,const struct BrowserCssValue* value) {
    *bg=(struct CssBackground){0};if(!value)return;const char* p=value->text;char part[512];
    while(*p&&bg->count<CSS_LAYERS){p=css_component(p,part,sizeof(part));
        struct CssGradient* g=&bg->layers[bg->count];css_parse_gradient(g,part);
        if(g->kind)bg->count++;else {const char* color=part;int valid;unsigned rgba=css_rgba(&color,&valid);if(valid)bg->color=rgba;}
        if(*p!=',')break;p++;
    }
}
static void css_prepare_gradient(struct CssGradient* g,int w,int h) {
    int length;
    if(g->kind==2){g->cx=g->cx*w/100;g->cy=g->cy*h/100;int dx=gui_max_int(g->cx,w-g->cx),dy=gui_max_int(g->cy,h-g->cy);length=(int)css_sqrt((unsigned)(dx*dx+dy*dy));}
    else {int sx=css_sin(g->angle),sy=-css_sin(g->angle+90);length=(gui_max_int(sx,-sx)*w+gui_max_int(sy,-sy)*h)/1024;}
    if(length<1)length=1;
    int previous=0;
    for(int i=0;i<g->count;i++){
        struct CssStop* s=&g->stops[i];if(s->position<0)continue;
        /* Positions are stored in 1/1000 px here. Percent multiplication is
           split to keep even hostile declarations within signed 32 bits. */
        int p=s->position;s->position=s->percent?(p/1000)*length*10+(p%1000)*length/100:p;
        s->position=gui_max_int(-4000000,gui_min_int(4000000,s->position));
        if(s->position<previous)s->position=previous;previous=s->position;
    }
    for(int i=1;i<g->count-1;i++)if(g->stops[i].position<0){int first=i-1,last=i;while(last<g->count&&g->stops[last].position<0)last++;for(int j=i;j<last;j++)g->stops[j].position=g->stops[first].position+(g->stops[last].position-g->stops[first].position)*(j-first)/(last-first);i=last;}
}
static unsigned css_gradient_pixel(const struct CssGradient* g,int x,int y,int w,int h) {
    int distance;
    if(g->kind==2){int dx=x-g->cx,dy=y-g->cy;distance=(int)css_sqrt((unsigned)(dx*dx+dy*dy))*1000;}
    else {int sx=css_sin(g->angle),sy=-css_sin(g->angle+90);distance=((2*x-w)*sx+(2*y-h)*sy+(gui_max_int(sx,-sx)*w+gui_max_int(sy,-sy)*h))/2048*1000;}
    int start=g->stops[0].position,end=g->stops[g->count-1].position;
    if(g->repeat&&end>start){distance=(distance-start)%(end-start);if(distance<0)distance+=end-start;distance+=start;}
    if(distance<=start)return g->stops[0].color;
    for(int i=1;i<g->count;i++)if(distance<=g->stops[i].position){
        int low=g->stops[i-1].position,high=g->stops[i].position;
        if(high<=low)return g->stops[i].color;
        unsigned t=(unsigned)((distance-low)*255/(high-low));unsigned c=0;
        /* Interpolate premultiplied channels so transparent black does not
           produce dark fringes around a white radial highlight. */
        unsigned a=g->stops[i-1].color,b=g->stops[i].color,aa=a>>24,ba=b>>24,alpha_sum=aa*(255-t)+ba*t;
        for(unsigned shift=0;shift<24;shift+=8){unsigned v=alpha_sum?(((a>>shift)&255)*aa*(255-t)+((b>>shift)&255)*ba*t)/alpha_sum:0;c|=v<<shift;}
        return c|((alpha_sum/255)<<24);
    }
    return g->stops[g->count-1].color;
}
static int css_inside_round(int x,int y,int w,int h,int radius) {
    if(x<0||y<0||x>=w||y>=h)return 0;
    radius=gui_min_int(radius,gui_min_int(w,h)/2);if(radius<=0)return 1;
    int dx=x<radius?radius-1-x:x>=w-radius?x-(w-radius):0;
    int dy=y<radius?radius-1-y:y>=h-radius?y-(h-radius):0;
    return dx*dx+dy*dy<=radius*radius;
}
static int css_radius(const struct BrowserStyle* s,int w,int h) {
    return s->box_radius?gui_min_int(css_length_base(s->box_radius->text,0,gui_min_int(w,h)),gui_min_int(w,h)/2):0;
}
static u8 css_gradient_palette(unsigned color,int x,int y) {
    /* Ordered dithering preserves pale gradient hues in the 6x6x6 desktop
       palette. Nearest-color quantization alone creates broad pink bands. */
    static const u8 bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    unsigned threshold=bayer[(y&3)*4+(x&3)]*16+8;
    unsigned r=(((color>>16)&255)*5+threshold)/255;
    unsigned g=(((color>>8)&255)*5+threshold)/255;
    unsigned b=((color&255)*5+threshold)/255;
    return (u8)(16+r*36+g*6+b);
}
static int css_raster_box(struct CssBox* box,int w,int h) {
    if(w<1||h<1||w>2048||h>2048)return 0;
    int radius=css_radius(&box->style,w,h),border=box->style.border_width;
    if(box->cache&&box->cache_w==w&&box->cache_h==h&&box->cache_radius==radius&&box->cache_border==border&&box->cache_color==box->style.border_color&&box->cache_background==box->style.box_background)return 1;
    css_free_cache(box);unsigned bytes=(unsigned)w*(unsigned)h*2U;
    if(bytes>CSS_CACHE_LIMIT-css_cache_bytes)return 0;
    box->cache=css_allocator->mem_alloc(bytes);if(!box->cache)return 0;
    css_cache_bytes+=bytes;box->cache_w=w;box->cache_h=h;box->cache_radius=radius;box->cache_border=border;box->cache_color=box->style.border_color;box->cache_background=box->style.box_background;
    box->cache_opaque=1;
    struct CssBackground bg;css_parse_background(&bg,box->style.box_background);
    for(int i=0;i<bg.count;i++)css_prepare_gradient(&bg.layers[i],w,h);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        unsigned color=0;
        if(css_inside_round(x,y,w,h,radius)){
            color=bg.color;for(int i=bg.count-1;i>=0;i--)color=css_blend(color,css_gradient_pixel(&bg.layers[i],x,y,w,h));
            if(border&&!css_inside_round(x-border,y-border,w-2*border,h-2*border,gui_max_int(0,radius-border)))color=box->style.border_color;
        }
        if((color>>24)!=255)box->cache_opaque=0;
        int is_border=border&&!css_inside_round(x-border,y-border,w-2*border,h-2*border,gui_max_int(0,radius-border));
        u8 palette=bg.count&&!is_border?css_gradient_palette(color,x,y):css_palette_nearest((color>>16)&255,(color>>8)&255,color&255);
        box->cache[y*w+x]=(unsigned short)((color>>24)<<8|palette);
    }
    return 1;
}
static int browser_css_draw_scaled_line(struct GuiCanvas* canvas,const struct BrowserLine* line,
                                       int x,int y,int cx,int cy,int cw,int ch) {
    int scale=line->font_scale;if(scale<1)scale=1;
    if(scale>16)scale=16;
    int clip_x0=cx,clip_y0=cy,clip_x1=cx+cw,clip_y1=cy+ch;
    if(!gui_clip_bounds_view(canvas,&clip_x0,&clip_y0,&clip_x1,&clip_y1)||y>=clip_y1||y+8*scale<=clip_y0)return 1;
    if(!canvas->api)return 1;
    usize size=0;const u8* font=canvas->api->font_get_data?canvas->api->font_get_data(FONT_KIND_GUI,&size):0;
    const struct SdosFontClient* client=canvas->font;
    int unifont=scale>=2&&client&&client->api&&client->context&&client->api->mask;
    for(usize col=0;col<line->length;col++){
        unsigned cp=(u8)line->text[col]==127?line->codepoints[col]:(u8)line->text[col];
        int left=x+(int)col*8*scale;
        if(left>=clip_x1||left+8*scale+1<=clip_x0)continue;
        int pixels=8*scale;
        if(!line->transparent[col]){
            /* Cell backgrounds cover the whole 9px row pitch, so runs of
               coloured text do not show stripes between rows. */
            int x0=gui_max_int(clip_x0,left),y0=gui_max_int(clip_y0,y);
            int x1=gui_min_int(clip_x1,left+pixels),y1=gui_min_int(clip_y1,y+9*scale);
            if(x1>x0&&y1>y0)gui_fill_rect(canvas,x0,y0,x1-x0,y1-y0,line->background[col]);
        }
        if(cp==0xA0)continue; /* inline-box padding cell */
        struct SdosFontMask scratch;
        const struct SdosFontMask* glyph;
        if(cp==0x2022||cp==0x25E6||cp==0x25AA){
            /* List markers: crisp built-in shapes independent of FONT.LIB. */
            static const u8 marks[3][8]={{0,0,0x18,0x3C,0x3C,0x18,0,0},{0,0,0x18,0x24,0x24,0x18,0,0},{0,0,0x3C,0x3C,0x3C,0x3C,0,0}};
            const u8* m=marks[cp==0x2022?0:cp==0x25E6?1:2];scratch.size=8;
            for(unsigned r=0;r<16;r++){unsigned bits=0;if(r<8)for(unsigned b=0;b<8;b++)if(m[r]&(128U>>b))bits|=1U<<b;scratch.rows[r]=bits;}
            glyph=&scratch;
        }else if(unifont&&!client->api->mask(client->context,cp,16,&scratch))glyph=&scratch;
        else glyph=sdos_font_mask(canvas->font,cp,font,(unsigned)size,(unsigned)pixels,&scratch);
        int resolution=(int)glyph->size;
        for(int gy=0;gy<resolution;gy++)for(int gx=0;gx<resolution;gx++){
            if(!(glyph->rows[gy]&(1U<<gx)))continue;
            int x0=gui_max_int(clip_x0,left+gx*pixels/resolution),y0=gui_max_int(clip_y0,y+gy*pixels/resolution);
            int x1=gui_min_int(clip_x1,left+(gx+1)*pixels/resolution+(line->bold[col]?1:0));
            int y1=gui_min_int(clip_y1,y+(gy+1)*pixels/resolution);
            if(x1>x0&&y1>y0)gui_fill_rect(canvas,x0,y0,x1-x0,y1-y0,line->foreground[col]);
        }
        if(line->underline[col]){
            int x0=gui_max_int(clip_x0,left),x1=gui_min_int(clip_x1,left+pixels);
            int yy=y+pixels-1;
            if(x1>x0&&yy>=clip_y0&&yy<clip_y1)gui_fill_rect(canvas,x0,yy,x1-x0,1,line->foreground[col]);
        }
    }
    return 1;
}
