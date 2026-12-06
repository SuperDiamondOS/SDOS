#include "console.h"
#include "../../../../GUI/CORE/GUI.BIN/gui_common.h"

struct Session {
    struct GuiCanvas canvas;
    int mouse_x, mouse_y;
    u8 buttons;
    unsigned start_ms, log_size;
    char log[8192];
};
static unsigned long long cycles(void) {
    return sdos_cycles();
}
static unsigned milliseconds(void* context, void* session) {
    struct Console* c=context;
#ifdef SDOS_ARM32
    if(c->api->uptime_ms) {
        unsigned now=c->api->uptime_ms();
        return session?now-((struct Session*)session)->start_ms:now;
    }
#endif
    unsigned long long cycle=cycles();
    unsigned second=PY_CLOCK_UNAVAILABLE;
    if(c->clock.phase<3 || cycle-c->clock.last_poll>=(unsigned long long)c->clock.cycles_per_ms*20U) {
        struct RtcDateTime rtc;
        if(c->api->rtc_get_time && !c->api->rtc_get_time(&rtc) && rtc.hour<24 && rtc.minute<60 && rtc.second<60)
            second=((unsigned)rtc.hour*60U+rtc.minute)*60U+rtc.second;
    }
    unsigned now=py_clock_sample(&c->clock,cycle,second);
    if(now==PY_CLOCK_UNAVAILABLE)return now;
    return session?now-((struct Session*)session)->start_ms:now;
}
static int open_gui(void* context,void** out,int* width,int* height) {
    struct Console* console=context;const struct KernelApi* api=console->api;
    *out=0;
    if(console->gui || !api->desktop_start || !api->window_surface || !api->window_present ||
        !api->yield || !api->read_char_nonblock || !api->font_get_data || !api->mem_alloc || !api->mem_free) return -1;
    unsigned now=milliseconds(context,0);if(now==PY_CLOCK_UNAVAILABLE)return -1;
    struct Session* s=api->mem_alloc(sizeof(*s));if(!s)return -1;
    for(unsigned i=0;i<sizeof(*s);i++)((u8*)s)[i]=0;
    int connected=-1;
    for(unsigned tries=0;tries<10000;tries++) {
        connected=api->desktop_start(DESKTOP_CONNECT);
        if(connected<=0)break;
        api->yield();
    }
    if(connected) {
        api->desktop_start(DESKTOP_DISCONNECT);api->mem_free(s);return -1;
    }
    int w,h;gui_load_resolution(api,&w,&h);
    gui_canvas_init(&s->canvas,api,w,h);
    struct GuiCanvas* c=&s->canvas;
    unsigned size=gui_frame_pixel_count(c);
    if(!c->managed || !c->use_backbuffer || !size || size>GUI_FRAMEBUFFER_SLOT_BYTES) {
        gui_canvas_close(c);
        api->desktop_start(DESKTOP_DISCONNECT);
        api->mem_free(s);return -1;
    }
    gui_sync_mouse_bounds(c);s->mouse_x=c->screen_w/2;s->mouse_y=c->screen_h/2;
    s->start_ms=now;console->gui=s;*out=s;*width=c->view_w;*height=c->view_h;return 0;
}
static void close_gui(void* context,void* session) {
    struct Console* console=context;struct Session* s=session;const struct KernelApi* api=console->api;
    console->gui=0;
    gui_canvas_close(&s->canvas);
    int manager=api->desktop_start(DESKTOP_DISCONNECT);
    /* Let a temporary manager finish restoring text mode before printing;
       yielding just once can resume us before its display-mode change. */
    if(manager>0)for(;;) {
        struct ProcessInfo info;int alive=0;
        for(usize i=0;api->proc_list(i,&info);i++)if(info.pid==manager){alive=1;break;}
        if(!alive)break;
        api->yield();
    }
    for(unsigned i=0;i<s->log_size;i++)api->put_char(s->log[i]);
    api->mem_free(s);
}
int py_gui_output(void* context,const char* data,unsigned size) {
    struct Session* s=((struct Console*)context)->gui;if(!s)return 0;
    for(unsigned i=0;i<size && s->log_size<sizeof(s->log);i++)s->log[s->log_size++]=data[i];
    return 1;
}
static int poll_gui(void* context,void* session,struct PyTkEvent* event) {
    struct Console* console=context;struct Session* s=session;
    struct GuiMouseInput mouse;
    if(gui_mouse_sample(&s->canvas,console->api,s->buttons,&mouse)==0) {
        s->mouse_x=mouse.screen_x;s->mouse_y=mouse.screen_y;s->buttons=mouse.buttons;
    }
    event->x=gui_unmap_x(&s->canvas,s->mouse_x);event->y=gui_unmap_y(&s->canvas,s->mouse_y);
    event->left=(s->buttons&MOUSE_BTN_LEFT)!=0;
    event->buttons=s->buttons;
    if(console->key_capture) event->key=0;
    else if(console->count) {
        event->key=(u8)console->queued[console->head];console->head=(console->head+1)%sizeof(console->queued);console->count--;
    } else event->key=(u8)console->api->read_char_nonblock();
    event->ms=milliseconds(context,session);
    if(event->ms==PY_CLOCK_UNAVAILABLE)return -1;
    if(console->api->net_poll)console->api->net_poll();
    gui_idle(console->api);return 0;
}
static int min(int a,int b){return a<b?a:b;}
static int max(int a,int b){return a>b?a:b;}
static void rect(struct GuiCanvas* c,struct PyTkRect clip,int x,int y,int w,int h,u8 color) {
    int right=min(x+w,clip.x+clip.w),bottom=min(y+h,clip.y+clip.h);
    x=max(x,clip.x);y=max(y,clip.y);
    if(right>x && bottom>y)gui_fill_rect(c,x,y,right-x,bottom-y,color);
}
static void text(struct GuiCanvas* c,struct PyTkRect clip,int x,int y,const char* value,u8 color) {
    int start=x;
    for(;*value;value++) {
        if(*value=='\n') {x=start;y+=12;continue;}
        if(x+8>clip.x+clip.w) {x=start;y+=12;}
        if(y+8>clip.y+clip.h)break;
        if(x>=clip.x && y>=clip.y && x+8<=clip.x+clip.w)gui_draw_char(c,x,y,color,*value);
        x+=8;
    }
}
static void draw_gui(void* context,void* session,const struct PyTkScene* scene) {
    (void)context;struct Session* s=session;struct GuiCanvas* c=&s->canvas;
    struct PyTkRect win=scene->window;
    gui_clear(c,17);
    char title[256];unsigned n=0,limit=(unsigned)max(0,(win.w-32)/8);
    while(scene->title[n] && scene->title[n]!='\n' && n<limit && n+1<sizeof(title)) {title[n]=scene->title[n];n++;}title[n]=0;
    gui_window_draw_standard(c,win.x,win.y,win.w,win.h,title,scene->bg,24);
    for(unsigned i=1;i<scene->count;i++) {
        const struct PyTkPaint* p=&scene->widgets[i];if(!p->visible)continue;
        struct PyTkRect b=p->box,clip=p->clip;
        rect(c,clip,b.x,b.y,b.w,b.h,p->bg);
        if(p->kind==TK_BUTTON || p->kind==TK_ENTRY) {
            u8 light=p->kind==TK_ENTRY || p->pressed?240:231,dark=p->kind==TK_ENTRY || p->pressed?231:240;
            rect(c,clip,b.x,b.y,b.w,1,light);rect(c,clip,b.x,b.y,1,b.h,light);
            rect(c,clip,b.x,b.y+b.h-1,b.w,1,dark);rect(c,clip,b.x+b.w-1,b.y,1,b.h,dark);
            if(p->focused)rect(c,clip,b.x+2,b.y+b.h-3,b.w-4,1,21);
        }
        if(p->kind==TK_ENTRY) {
            int columns=max(1,(b.w-10)/8),start=max(0,p->cursor-columns+1),at=0;
            char view[PY_TK_TEXT];
            while(p->text[start+at] && at<columns && at<PY_TK_TEXT-1) {view[at]=p->show?p->show:p->text[start+at];at++;}view[at]=0;
            text(c,clip,b.x+5,b.y+6,view,p->disabled?244:p->fg);
            if(p->focused)rect(c,clip,b.x+5+(p->cursor-start)*8,b.y+4,1,12,p->fg);
        } else if(p->kind!=TK_FRAME) {
            int length=0;while(p->text[length] && p->text[length]!='\n')length++;
            int x=b.x+max(4,(b.w-length*8)/2);
            text(c,clip,x,b.y+6,p->text,p->disabled?244:p->fg);
        }
    }
    gui_draw_mouse(c,s->mouse_x,s->mouse_y);gui_present(c);
}
static const unsigned char* font_data(void* context) {
    const struct KernelApi* api=((struct Console*)context)->api;usize size=0;
    if(!api->font_get_data)return 0;
    const unsigned char* data=api->font_get_data(FONT_KIND_GUI,&size);
    return size==FONT_GUI_BYTES?data:0;
}
static void game_draw(void* context,void* session,const struct PyGameFrame* frame) {
    (void)context;struct Session* s=session;struct GuiCanvas* c=&s->canvas;
    struct PyTkRect box=frame->window;
    gui_clear(c,17);
    if(!frame->fullscreen) {
        char title[256];unsigned n=0,limit=(unsigned)max(0,(box.w-32)/8);
        while(frame->title[n] && frame->title[n]!='\n' && n<limit && n+1<sizeof(title)) {title[n]=frame->title[n];n++;}title[n]=0;
        gui_window_draw_standard(c,box.x,box.y,box.w,box.h,title,0,24);
        box.x+=2;box.y+=16;box.w-=4;box.h-=18;
    }
    int x0=gui_map_x(c,box.x),y0=gui_map_y(c,box.y);
    int w=gui_map_x(c,box.x+box.w)-x0,h=gui_map_y(c,box.y+box.h)-y0;
    /* open_gui guarantees a private backbuffer. Avoid per-pixel divisions at
       native size; smaller fallback displays use nearest-neighbor scaling. */
    for(int y=0;y<h;y++) {
        const u8* source=frame->pixels+(y*frame->height/h)*frame->width;
        u8* dest=c->fb+(y0+y)*c->screen_w+x0;
        if(w==frame->width)for(int x=0;x<w;x++)dest[x]=source[x];
        else {
            int sx=0,step=0;
            for(int x=0;x<w;x++) {
                dest[x]=source[sx];step+=frame->width;
                while(step>=w){step-=w;sx++;}
            }
        }
    }
    if(frame->mouse_visible)gui_draw_mouse(c,s->mouse_x,s->mouse_y);
    gui_present(c);
}
static int key_capture(void* context,int enabled) {
    struct Console* c=context;
    if(!c->api->keyboard_capture || !c->api->keyboard_read_event || !c->api->keyboard_get_state)return -1;
    int rc=c->api->keyboard_capture(enabled);
    if(!rc){c->key_capture=enabled;c->head=c->count=0;}
    return rc;
}
static int key_event(void* context,struct KeyboardEvent* event) {
    return ((struct Console*)context)->api->keyboard_read_event(event);
}
static int key_state(void* context,unsigned char* held,unsigned* mods) {
    return ((struct Console*)context)->api->keyboard_get_state(held,SD_KEY_COUNT,mods);
}
const struct PyGuiHost py_sdos_gui={open_gui,close_gui,poll_gui,milliseconds,draw_gui,game_draw,font_data,key_capture,key_event,key_state};
