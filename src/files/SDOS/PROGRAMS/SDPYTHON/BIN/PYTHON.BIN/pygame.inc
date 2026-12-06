enum {
    P_INIT=B_PG_FIRST, P_QUIT, P_GET_INIT, P_SET_MODE, P_FLIP, P_UPDATE, P_CAPTION, P_GET_SURFACE,
    P_SURFACE, P_RECT, P_CLOCK, P_FONT, P_SYSFONT, P_EVENTS, P_PUMP, P_POLL, P_POST, P_EVENT,
    P_TICKS, P_WAIT, P_MOUSE_POS, P_MOUSE_BUTTONS, P_MOUSE_VISIBLE, P_UNSUPPORTED,
    P_DRAW_RECT, P_DRAW_LINE, P_DRAW_CIRCLE, P_FONT_INIT,
    P_FILL, P_BLIT, P_SIZE, P_WIDTH, P_HEIGHT, P_GET_RECT, P_SET_AT, P_GET_AT, P_COLORKEY,
    P_COPY, P_CONVERT, P_RECT_MOVE, P_RECT_MOVE_IP, P_COLLIDERECT, P_COLLIDEPOINT, P_CLAMP_IP,
    P_TICK, P_GET_TIME, P_GET_FPS, P_RENDER, P_RECT_COPY, P_KEYS, P_MODS
};
enum { PG_QUIT=256, PG_KEYDOWN=768, PG_KEYUP=769, PG_MOTION=1024, PG_BUTTONDOWN=1025, PG_BUTTONUP=1026 };
#define PG_PIXEL_LIMIT (32U*1024U*1024U)
struct PgSurface {
    struct PgRaster raster;
    unsigned char* front;
    unsigned bytes;
    struct PgSurface* next;
};
struct PgEvent { int type,key,x,y,dx,dy,button; unsigned buttons,scancode,mod,repeat,text; };
struct PgState {
    void* session;
    Value screen;
    Value keys_snapshot;
    struct PgSurface* surfaces;
    unsigned pixel_bytes, started, initial_ms, head, count;
    int sw,sh,mouse_x,mouse_y,raw_x,raw_y,fullscreen,dragging,drag_x,drag_y,visible,quit_sent;
    unsigned buttons;
    int raw_keys;
    unsigned modifiers;
    unsigned char held[SD_KEY_COUNT];
    struct PgEvent events[64];
    struct PyTkRect window;
    char caption[256];
};
static int pg_match(const char* name,unsigned length,const char* expected) {return py_equal_text(name,length,expected,py_length(expected));}
static const struct PyGuiHost* pg_host(Runtime* r) {return services(r)?services(r)->gui:0;}
static struct PgState* pg_state(Runtime* r) {
    if(!r->pg) {
        r->pg=py_alloc(r,sizeof(struct PgState));
        if(r->pg) {r->pg->visible=1;r->pg->raw_x=r->pg->raw_y=-1;}
    }
    return r->pg;
}
static int pg_int(Runtime* r,Value value,int low,int high) {
    int n=0;
    if(integral(value))n=value.number;
    else if(value.type!=V_FLOAT || !pf_to_int(value.real,&n)) {fail(r,"TypeError","pygame expects a finite integer coordinate");return 0;}
    if(n<low || n>high) {fail(r,"ValueError","pygame coordinate/size is out of range");return 0;}
    return n;
}
static Value pg_tuple(Runtime* r,const int* values,unsigned count) {
    Value tuple=object(r,V_TUPLE);
    for(unsigned i=0;i<count && !r->failed;i++)append(r,tuple.object,integer(values[i]));
    return tuple;
}
static int pg_pair(Runtime* r,Value value,int pair[2]) {
    if(value.type==V_PG_RECT) {struct PgRect* b=(struct PgRect*)value.object->native;pair[0]=b->x;pair[1]=b->y;return 1;}
    if(!sequence_value(value) || value.object->length!=2) {fail(r,"TypeError","expected a pair of coordinates");return 0;}
    for(int i=0;i<2;i++)pair[i]=pg_int(r,value.object->items[i],-1000000,1000000);
    return !r->failed;
}
static int pg_bounds(Runtime* r,Value value,struct PgRect* rect) {
    if(value.type==V_PG_RECT) {*rect=*(const struct PgRect*)value.object->native;return 1;}
    if(!sequence_value(value) || value.object->length!=4) {fail(r,"TypeError","expected Rect or (x,y,w,h)");return 0;}
    int numbers[4];for(int i=0;i<4;i++)numbers[i]=pg_int(r,value.object->items[i],i<2?-1000000:0,1000000);
    *rect=(struct PgRect){numbers[0],numbers[1],numbers[2],numbers[3]};return !r->failed;
}
static Value pg_rect_value(Runtime* r,struct PgRect rect) {
    Value result=object(r,V_PG_RECT);if(r->failed)return none;
    struct PgRect* storage=py_alloc(r,sizeof(*storage));if(!storage)return none;
    *storage=rect;result.object->native=storage;return result;
}
static unsigned char pg_color(Runtime* r,Value value) {
    if(integral(value)) {
        unsigned rgb=(unsigned)pg_int(r,value,0,0xFFFFFF);
        return pg_rgb(rgb>>16,(rgb>>8)&255,rgb&255);
    }
    if(!sequence_value(value) || (value.object->length!=3 && value.object->length!=4)) {fail(r,"TypeError","color must be (R,G,B), opaque (R,G,B,A) or 0xRRGGBB integer");return 0;}
    unsigned rgb[3];for(int i=0;i<3;i++)rgb[i]=(unsigned)pg_int(r,value.object->items[i],0,255);
    if(value.object->length==4 && pg_int(r,value.object->items[3],0,255)!=255) fail(r,"NotImplementedError","alpha blending is not implemented; use set_colorkey");
    return pg_rgb(rgb[0],rgb[1],rgb[2]);
}
static Value pg_new_surface(Runtime* r,int width,int height,int display) {
    struct PgState* state=pg_state(r);if(!state)return none;
    unsigned size=(unsigned)width*(unsigned)height,bytes=size*(display?2U:1U);
    if(width<1 || height<1 || width>2048 || height>2048 || bytes>PG_PIXEL_LIMIT-state->pixel_bytes) {fail(r,"MemoryError","pygame surface exceeds pixel-memory limits");return none;}
    Value value=object(r,V_PG_SURFACE);if(r->failed)return none;
    struct PgSurface* s=py_alloc(r,sizeof(*s));if(!s)return none;
    s->raster=(struct PgRaster){0,width,height,-1};value.object->native=s;
    s->next=state->surfaces;state->surfaces=s;
    s->raster.pixels=r->host->allocate(r->host->context,bytes);
    if(!s->raster.pixels) {fail(r,"MemoryError","cannot allocate pygame pixel buffer");return none;}
    s->bytes=bytes;state->pixel_bytes+=bytes;
    if(display)s->front=s->raster.pixels+size;
    for(unsigned i=0;i<bytes;i++)s->raster.pixels[i]=16;
    return value;
}
static struct PgSurface* pg_surface(Runtime* r,Value value) {
    if(value.type!=V_PG_SURFACE || !value.object || !value.object->native) {fail(r,"TypeError","expected a Surface");return 0;}
    struct PgSurface* s=(struct PgSurface*)value.object->native;
    if(!s->raster.pixels) {fail(r,"RuntimeError","display surface is no longer available");return 0;}
    return s;
}
static void pg_release_surface(Runtime* r,struct PgSurface* s) {
    if(s && s->raster.pixels) {r->host->release(r->host->context,s->raster.pixels);r->pg->pixel_bytes-=s->bytes;s->raster.pixels=s->front=0;s->bytes=0;}
}
void py_pg_close(Runtime* r) {
    if(r->pg && r->pg->session) {
        if(r->pg->raw_keys){pg_host(r)->key_capture(r->host->context,0);r->pg->raw_keys=0;}
        pg_host(r)->close(r->host->context,r->pg->session);r->pg->session=0;
        if(r->pg->screen.type==V_PG_SURFACE)pg_release_surface(r,(struct PgSurface*)r->pg->screen.object->native);
        r->pg->screen=none;r->pg->count=r->pg->head=0;
    }
}
void py_pg_cleanup(Runtime* r) {
    py_pg_close(r);
    if(r->pg)for(struct PgSurface* s=r->pg->surfaces;s;s=s->next)pg_release_surface(r,s);
}
static int pg_ready(Runtime* r) {
    if(!r->pg || !r->pg->session) {fail(r,"RuntimeError","call pygame.display.set_mode first");return 0;}
    return 1;
}
static unsigned pg_now(Runtime* r) {
    const struct PyGuiHost* host=pg_host(r);struct PgState* s=pg_state(r);
    if(!s || !host || !host->milliseconds) {fail(r,"RuntimeError","pygame clock backend unavailable");return 0;}
    unsigned now=host->milliseconds(r->host->context,0);
    if(now==0xffffffffU){fail(r,"RuntimeError","pygame clock unavailable: RTC calibration failed");return 0;}
    if(!s->started){s->started=1;s->initial_ms=now;}
    return now-s->initial_ms;
}
static struct PyTkRect pg_client(struct PgState* s) {
    struct PyTkRect b=s->window;
    if(!s->fullscreen){b.x+=2;b.y+=16;b.w-=4;b.h-=18;}
    return b;
}
static void pg_enqueue(struct PgState* s,struct PgEvent event) {
    if(event.type==PG_MOTION && s->count) {
        struct PgEvent* last=&s->events[(s->head+s->count-1)%64];
        if(last->type==PG_MOTION){event.dx+=last->dx;event.dy+=last->dy;*last=event;return;}
    }
    if(s->count==64){s->head=(s->head+1)%64;s->count--;}
    s->events[(s->head+s->count++)%64]=event;
}
static void pg_pump(Runtime* r) {
    if(!pg_ready(r))return;
    struct PgState* s=r->pg;struct PyTkEvent input={0};
    if(pg_host(r)->poll(r->host->context,s->session,&input)) {fail(r,"RuntimeError","pygame input failed");return;}
    struct PyTkRect window=s->window;
    unsigned buttons=input.buttons | (input.left?1U:0U),changed=buttons^s->buttons;
    int left_pressed=(changed&buttons&1U)!=0;
    if(!s->fullscreen && left_pressed && tk_inside((struct PyTkRect){window.x+window.w-12,window.y+4,8,8},input.x,input.y)) {
        if(!s->quit_sent){pg_enqueue(s,(struct PgEvent){.type=PG_QUIT});s->quit_sent=1;}
    } else if(!s->fullscreen && left_pressed && tk_inside((struct PyTkRect){window.x+2,window.y+2,window.w-4,12},input.x,input.y)) {
        s->dragging=1;s->drag_x=input.x-window.x;s->drag_y=input.y-window.y;
    }
    if(s->dragging && (buttons&1U)) {
        s->window.x=tk_max(0,tk_min(s->sw-window.w,input.x-s->drag_x));
        s->window.y=tk_max(0,tk_min(s->sh-window.h,input.y-s->drag_y));
    }
    struct PyTkRect client=pg_client(s);struct PgSurface* display=(struct PgSurface*)s->screen.object->native;
    int x=(input.x-client.x)*display->raster.w/client.w,y=(input.y-client.y)*display->raster.h/client.h;
    int inside=tk_inside(client,input.x,input.y);
    if(inside && !s->dragging && (input.x!=s->raw_x || input.y!=s->raw_y))
        pg_enqueue(s,(struct PgEvent){.type=PG_MOTION,.x=x,.y=y,.dx=x-s->mouse_x,.dy=y-s->mouse_y,.buttons=buttons});
    if(!s->dragging)for(int i=0;i<3;i++)if((changed&(1U<<i)) && (inside || !(buttons&(1U<<i))))
        pg_enqueue(s,(struct PgEvent){.type=(buttons&(1U<<i))?PG_BUTTONDOWN:PG_BUTTONUP,.x=x,.y=y,.button=i==1?3:i==2?2:1,.buttons=buttons});
    if(!(buttons&1U))s->dragging=0;
    s->mouse_x=x;s->mouse_y=y;s->raw_x=input.x;s->raw_y=input.y;s->buttons=buttons;
    if(s->raw_keys) {
        struct KeyboardEvent e;int rc=0;
        for(unsigned i=0;i<128;i++) {
            rc=pg_host(r)->key_event(r->host->context,&e);
            if(rc<=0)break;
            /* Pygame disables key-repeat events by default. */
            if(!e.repeat)pg_enqueue(s,(struct PgEvent){.type=e.type==SD_KEY_DOWN?PG_KEYDOWN:PG_KEYUP,
                .key=(int)e.key,.scancode=e.scancode,.mod=e.modifiers,.repeat=e.repeat,.text=e.text});
        }
        if(rc<0 || pg_host(r)->key_state(r->host->context,s->held,&s->modifiers)<0)
            fail(r,"RuntimeError","pygame raw keyboard capture lost");
    } else if(input.key) {
        int key=input.key==1?1073741906:input.key==2?1073741905:input.key==3?1073741904:input.key==4?1073741903:input.key==10?13:input.key;
        pg_enqueue(s,(struct PgEvent){.type=PG_KEYDOWN,.key=key});
    }
}
static Value pg_event_value(Runtime* r,struct PgEvent e) {
    Value v=object(r,V_PG_EVENT);if(r->failed)return none;
    struct PgEvent* data=py_alloc(r,sizeof(*data));if(!data)return none;
    *data=e;v.object->native=data;return v;
}
static Value pg_attr(Runtime* r,Value v,const char* name,unsigned length) {
    if(v.type==V_PG_EVENT) {
        const struct PgEvent* e=v.object->native;
        if(pg_match(name,length,"type"))return integer(e->type);
        if(pg_match(name,length,"key") && (e->type==PG_KEYDOWN || e->type==PG_KEYUP))return integer(e->key);
        if(e->type==PG_KEYDOWN || e->type==PG_KEYUP) {
            if(pg_match(name,length,"scancode"))return integer((int)e->scancode);
            if(pg_match(name,length,"mod"))return integer((int)e->mod);
            if(pg_match(name,length,"repeat"))return boolean(e->repeat!=0);
            if(pg_match(name,length,"unicode")){char c=(char)e->text;return string(r,&c,e->text?1:0);}
        }
        if(pg_match(name,length,"button") && (e->type==PG_BUTTONDOWN||e->type==PG_BUTTONUP))return integer(e->button);
        if(pg_match(name,length,"pos") && e->type>=PG_MOTION){int pair[]={e->x,e->y};return pg_tuple(r,pair,2);}
        if(pg_match(name,length,"rel") && e->type==PG_MOTION){int pair[]={e->dx,e->dy};return pg_tuple(r,pair,2);}
        if(pg_match(name,length,"buttons") && e->type==PG_MOTION){int b[]={!!(e->buttons&1),!!(e->buttons&4),!!(e->buttons&2)};return pg_tuple(r,b,3);}
    }
    if(v.type==V_PG_RECT) {
        const struct PgRect* b=v.object->native;
        if(pg_match(name,length,"x")||pg_match(name,length,"left"))return integer(b->x);
        if(pg_match(name,length,"y")||pg_match(name,length,"top"))return integer(b->y);
        if(pg_match(name,length,"w")||pg_match(name,length,"width"))return integer(b->w);
        if(pg_match(name,length,"h")||pg_match(name,length,"height"))return integer(b->h);
        if(pg_match(name,length,"right"))return integer(b->x+b->w);
        if(pg_match(name,length,"bottom"))return integer(b->y+b->h);
        if(pg_match(name,length,"centerx"))return integer(b->x+b->w/2);
        if(pg_match(name,length,"centery"))return integer(b->y+b->h/2);
        if(pg_match(name,length,"center")){int p[]={b->x+b->w/2,b->y+b->h/2};return pg_tuple(r,p,2);}
        if(pg_match(name,length,"topleft")){int p[]={b->x,b->y};return pg_tuple(r,p,2);}
        if(pg_match(name,length,"size")){int p[]={b->w,b->h};return pg_tuple(r,p,2);}
    }
    static const struct {int kind;const char* name;int id;} methods[]={
        {V_PG_SURFACE,"fill",P_FILL},{V_PG_SURFACE,"blit",P_BLIT},{V_PG_SURFACE,"get_size",P_SIZE},
        {V_PG_SURFACE,"get_width",P_WIDTH},{V_PG_SURFACE,"get_height",P_HEIGHT},{V_PG_SURFACE,"get_rect",P_GET_RECT},
        {V_PG_SURFACE,"set_at",P_SET_AT},{V_PG_SURFACE,"get_at",P_GET_AT},{V_PG_SURFACE,"set_colorkey",P_COLORKEY},
        {V_PG_SURFACE,"copy",P_COPY},{V_PG_SURFACE,"convert",P_CONVERT},
        {V_PG_RECT,"copy",P_RECT_COPY},{V_PG_RECT,"move",P_RECT_MOVE},{V_PG_RECT,"move_ip",P_RECT_MOVE_IP},
        {V_PG_RECT,"colliderect",P_COLLIDERECT},{V_PG_RECT,"collidepoint",P_COLLIDEPOINT},{V_PG_RECT,"clamp_ip",P_CLAMP_IP},
        {V_PG_CLOCK,"tick",P_TICK},{V_PG_CLOCK,"get_time",P_GET_TIME},{V_PG_CLOCK,"get_fps",P_GET_FPS},
        {V_PG_FONT,"render",P_RENDER}
    };
    for(unsigned i=0;i<sizeof(methods)/sizeof(methods[0]);i++)if(v.type==methods[i].kind && pg_match(name,length,methods[i].name))return (Value){V_BUILTIN,methods[i].id,v.object,0};
    fail(r,"AttributeError","unsupported pygame attribute");return none;
}
static void pg_setattr(Runtime* r,Value value,const char* name,unsigned length,Value arg) {
    struct PgRect b=*(struct PgRect*)value.object->native;
    if(pg_match(name,length,"center")||pg_match(name,length,"topleft")||pg_match(name,length,"size")) {
        int pair[2];if(!pg_pair(r,arg,pair))return;
        if(pg_match(name,length,"size")){if(pair[0]<0||pair[1]<0){fail(r,"ValueError","negative Rect size unsupported");return;}b.w=pair[0];b.h=pair[1];}
        else {b.x=pair[0];b.y=pair[1];if(pg_match(name,length,"center")){b.x-=b.w/2;b.y-=b.h/2;}}
    } else {
        int n=pg_int(r,arg,-1000000,1000000);
        if(pg_match(name,length,"x")||pg_match(name,length,"left"))b.x=n;
        else if(pg_match(name,length,"y")||pg_match(name,length,"top"))b.y=n;
        else if(pg_match(name,length,"w")||pg_match(name,length,"width"))b.w=n;
        else if(pg_match(name,length,"h")||pg_match(name,length,"height"))b.h=n;
        else if(pg_match(name,length,"right"))b.x=n-b.w;
        else if(pg_match(name,length,"bottom"))b.y=n-b.h;
        else if(pg_match(name,length,"centerx"))b.x=n-b.w/2;
        else if(pg_match(name,length,"centery"))b.y=n-b.h/2;
        else {fail(r,"AttributeError","unsupported Rect attribute");return;}
    }
    if(b.w<0||b.h<0||b.x<-1000000||b.y<-1000000||b.x>1000000||b.y>1000000){fail(r,"ValueError","Rect is out of range");return;}
    if(!r->failed)*(struct PgRect*)value.object->native=b;
}
static int pg_isinstance(Value v,Value type) {
    int kind=type.number==P_SURFACE?V_PG_SURFACE:type.number==P_RECT?V_PG_RECT:type.number==P_CLOCK?V_PG_CLOCK:type.number==P_FONT?V_PG_FONT:type.number==P_EVENT?V_PG_EVENT:0;
    return kind?v.type==kind:-1;
}
static Value pg_type(Value v) {
    int id=v.type==V_PG_SURFACE?P_SURFACE:v.type==V_PG_RECT?P_RECT:v.type==V_PG_CLOCK?P_CLOCK:v.type==V_PG_FONT?P_FONT:v.type==V_PG_KEYS?P_KEYS:P_EVENT;
    return (Value){V_BUILTIN,id,0,0};
}
/* Most hot-path calls are native: no Python method scope allocation per frame. */
#include "pygame_calls.inc"
static void init_pygame(Runtime* r) {
    Value pg=module_new(r,"pygame",0);
    static const struct {const char* name;int id;} root[]={
        {"init",P_INIT},{"quit",P_QUIT},{"get_init",P_GET_INIT},{"Surface",P_SURFACE},{"Rect",P_RECT}
    };
    for(unsigned i=0;i<sizeof(root)/sizeof(root[0]);i++)module_function(r,pg,root[i].name,root[i].id);
    static const struct {const char* module;const char* name;int id;} funcs[]={
        {"display","set_mode",P_SET_MODE},{"display","flip",P_FLIP},{"display","update",P_UPDATE},
        {"display","set_caption",P_CAPTION},{"display","get_surface",P_GET_SURFACE},{"display","quit",P_QUIT},
        {"event","get",P_EVENTS},{"event","pump",P_PUMP},{"event","poll",P_POLL},{"event","post",P_POST},{"event","Event",P_EVENT},
        {"draw","rect",P_DRAW_RECT},{"draw","line",P_DRAW_LINE},{"draw","circle",P_DRAW_CIRCLE},
        {"time","Clock",P_CLOCK},{"time","get_ticks",P_TICKS},{"time","wait",P_WAIT},{"time","delay",P_WAIT},
        {"mouse","get_pos",P_MOUSE_POS},{"mouse","get_pressed",P_MOUSE_BUTTONS},{"mouse","set_visible",P_MOUSE_VISIBLE},
        {"key","get_pressed",P_KEYS},{"key","get_mods",P_MODS},{"font","Font",P_FONT},{"font","SysFont",P_SYSFONT},{"font","init",P_FONT_INIT},
        {"image","load",P_UNSUPPORTED},{"mixer","init",P_UNSUPPORTED}
    };
    const char* previous="";Value sub=none;
    for(unsigned i=0;i<sizeof(funcs)/sizeof(funcs[0]);i++) {
        if(!tk_eq(previous,funcs[i].module)) {
            char name[64]="pygame.";unsigned n=7;
            for(const char* s=funcs[i].module;*s;s++)name[n++]=*s;
            name[n]=0;
            sub=module_new(r,name,0);module_value(r,pg,funcs[i].module,sub);previous=funcs[i].module;
        }
        module_function(r,sub,funcs[i].name,funcs[i].id);
    }
    static const struct {const char* name;int value;} constants[]={
        {"QUIT",PG_QUIT},{"NOEVENT",0},{"KEYDOWN",PG_KEYDOWN},{"KEYUP",PG_KEYUP},
        {"MOUSEMOTION",PG_MOTION},{"MOUSEBUTTONDOWN",PG_BUTTONDOWN},{"MOUSEBUTTONUP",PG_BUTTONUP},
        {"K_LEFT",1073741904},{"K_RIGHT",1073741903},{"K_UP",1073741906},{"K_DOWN",1073741905},
        {"K_ESCAPE",27},{"K_SPACE",32},{"K_RETURN",13},{"K_BACKSPACE",8},{"K_TAB",9},
        {"K_LSHIFT",SD_KEY_SPECIAL|225},{"K_RSHIFT",SD_KEY_SPECIAL|229},
        {"K_LCTRL",SD_KEY_SPECIAL|224},{"K_RCTRL",SD_KEY_SPECIAL|228},
        {"K_LALT",SD_KEY_SPECIAL|226},{"K_RALT",SD_KEY_SPECIAL|230},
        {"K_HOME",SD_KEY_SPECIAL|74},{"K_END",SD_KEY_SPECIAL|77},{"K_DELETE",127},
        {"K_PAGEUP",SD_KEY_SPECIAL|75},{"K_PAGEDOWN",SD_KEY_SPECIAL|78},
        {"KMOD_SHIFT",3},{"KMOD_CTRL",192},{"KMOD_ALT",768},{"KMOD_CAPS",8192},{"KMOD_NONE",0},
        {"FULLSCREEN",PY_INT_MIN},{"SRCALPHA",65536},{"OPENGL",2},{"RESIZABLE",16}
    };
    for(unsigned i=0;i<sizeof(constants)/sizeof(constants[0]);i++)module_value(r,pg,constants[i].name,integer(constants[i].value));
    for(char c='a';c<='z' && !r->failed;c++){
        char name[4]={'K','_',c,0};Value key=string(r,name,3);
        if(!r->failed)module_value(r,pg,key.object->text,integer(c));
    }
    for(char c='0';c<='9' && !r->failed;c++){
        char name[4]={'K','_',c,0};Value key=string(r,name,3);
        if(!r->failed)module_value(r,pg,key.object->text,integer(c));
    }
    module_value(r,pg,"__version__",string(r,"SDOS pygame subset 0.2",sizeof("SDOS pygame subset 0.2")-1));
}
