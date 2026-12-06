#include "sdvm.h"
#include "../../../GUI/CORE/GUI.BIN/gui_common.h"

struct VmDisplay {
    struct GuiCanvas canvas;
    struct GuiWindowFrame frame;
    int dragging,dx,dy,mx,my;
    u8 buttons;
    u16 serial[2000];unsigned cursor,escape,param[2],which;
    int serial_active;u32 last,last_input,hash;int dirty;
};
static u8 color(unsigned r,unsigned g,unsigned b){return (u8)(16+(r*5/255)*36+(g*5/255)*6+b*5/255);}
static u8 text_color(unsigned n){
    unsigned bright=n&8?85:0;
    return color((n&4?170:0)+bright,(n&2?170:0)+bright,(n&1?170:0)+bright);
}
int vm_display_open(struct Vm* v){
    const struct KernelApi* a=v->api;
    if(!a->video_get_info||!a->window_surface||!a->window_present||!a->window_region||
       !a->desktop_start||!a->proc_list||!a->yield)return 0;
    struct VmDisplay* d=a->mem_alloc(sizeof(*d));if(!d)return 0;vm_zero(d,sizeof(*d));
    int connected=1;
    for(int tries=0;tries<10000&&connected>0;tries++){
        connected=a->desktop_start(DESKTOP_CONNECT);if(connected>0)a->yield();
    }
    if(connected){a->desktop_start(DESKTOP_DISCONNECT);a->mem_free(d);return 0;}
    int w=640,h=480;gui_load_resolution(a,&w,&h);
    gui_canvas_init(&d->canvas,a,w,h);
    if(!d->canvas.managed){gui_canvas_close(&d->canvas);a->desktop_start(DESKTOP_DISCONNECT);a->mem_free(d);return 0;}
    gui_window_init_centered(&d->frame,&d->canvas,6,12,160,120,"SDVM - guest display",16,24);
    d->frame.w=gui_min_int(652,d->canvas.view_w*7/8);d->frame.h=gui_min_int(434,d->canvas.view_h*4/5);
    d->frame.x=(d->canvas.view_w-d->frame.w)/2;d->frame.y=(d->canvas.view_h-d->frame.h)/2;
    for(unsigned i=0;i<2000;i++)d->serial[i]=0x0720;
    d->last=a->uptime_ms()-40;d->last_input=d->last;d->dirty=1;v->display=d;return 1;
}
void vm_display_close(struct Vm* v){
    struct VmDisplay* d=v->display;if(!d)return;
    const struct KernelApi* a=v->api;v->display=0;
    gui_canvas_close(&d->canvas);
    int manager=a->desktop_start(DESKTOP_DISCONNECT);
    if(manager>0)for(;;){
        struct ProcessInfo p;int live=0;
        for(usize i=0;a->proc_list(i,&p)>0;i++)if(p.pid==manager)live=1;
        if(!live)break;
        a->yield();
    }
    a->mem_free(d);
}
void vm_guest_char(struct Vm* v,char c){
    struct VmDisplay* d=v->display;
    if(!d){v->api->put_char(c);return;}
    d->serial_active=1;
    d->dirty=1;
    if(d->escape){
        if(d->escape==1){d->escape=c=='['?2:0;d->param[0]=d->param[1]=d->which=0;return;}
        if(c>='0'&&c<='9'){if(d->param[d->which]<1000)d->param[d->which]=d->param[d->which]*10+c-'0';return;}
        if(c==';'){d->which=1;return;}
        if(c=='H'||c=='f'){unsigned y=d->param[0]?d->param[0]-1:0,x=d->param[1]?d->param[1]-1:0;d->cursor=(y<25?y:24)*80+(x<80?x:79);}
        if(c=='J'&&d->param[0]==2)for(unsigned i=0;i<2000;i++)d->serial[i]=0x0720;
        if(c=='K')for(unsigned i=d->cursor;i<(d->cursor/80+1)*80;i++)d->serial[i]=0x0720;
        d->escape=0;return;
    }
    if(c==27){d->escape=1;return;}
    if(c=='\r')d->cursor-=d->cursor%80;
    else if(c=='\n')d->cursor=(d->cursor/80+1)*80;
    else if(c=='\b'){if(d->cursor)d->cursor--;}
    else if(c=='\t')d->cursor=(d->cursor+8)&~7U;
    else if((u8)c>=32)d->serial[d->cursor++]=0x0700|(u8)c;
    if(d->cursor>=2000){for(unsigned i=0;i<1920;i++)d->serial[i]=d->serial[i+80];for(unsigned i=1920;i<2000;i++)d->serial[i]=0x0720;d->cursor=1920;}
}
static void render(struct Vm* v,struct VmDisplay* d){
    struct GuiCanvas* c=&d->canvas;struct GuiWindowFrame* f=&d->frame;
    gui_clear(c,17);gui_window_draw_frame(c,f);
    int x0=f->x+4,y0=f->y+17,w=f->w-8,h=f->h-34;
    gui_fill_rect(c,x0,y0,w,h,0);
    if(vm_video_active(v)){
        unsigned sw=v->video.reg[1],sh=v->video.reg[2];
        int dw=w,dh=(int)((unsigned)w*sh/sw);
        if(dh>h){dh=h;dw=(int)((unsigned)h*sw/sh);}
        int ox=x0+(w-dw)/2,oy=y0+(h-dh)/2;
        for(int y=0;y<dh;y++)for(int x=0;x<dw;x++){
            u32 p=vm_video_pixel(v,(unsigned)x*sw/(unsigned)dw,(unsigned)y*sh/(unsigned)dh);
            gui_put_pixel_abs(c,ox+x,oy+y,color((p>>16)&255,(p>>8)&255,p&255));
        }
    }else if(v->dev.video_mode==0x13){
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            unsigned n=v->ram[0xa0000+(y*200/h)*320+x*320/w];u8* p=v->dev.palette[n];
            gui_put_pixel_abs(c,x0+x,y0+y,color(p[0]*255/63,p[1]*255/63,p[2]*255/63));
        }
    } else {
        const u16* cells=d->serial_active?d->serial:(const u16*)(v->ram+0xb8000);
        usize bytes=0;const u8* font=v->api->font_get_data(FONT_KIND_GUI,&bytes);
        if(font&&bytes==FONT_GUI_BYTES){
            /* Scale the entire 80x25 text surface; never crop long guest lines. */
            for(int y=0;y<h;y++)for(int x=0;x<w;x++){
                unsigned sx=x*640/w,sy=y*200/h,cell=cells[(sy/8)*80+sx/8];
                unsigned ink=font[(cell&255)*8+sy%8]&(0x80>>(sx%8));
                gui_put_pixel_abs(c,x0+x,y0+y,text_color(ink?(cell>>8)&15:(cell>>12)&7));
            }
        }
    }
    gui_draw_text(c,f->x+5,f->y+f->h-13,231,"Right Ctrl+Esc / X: stop");
    gui_draw_mouse(c,d->mx,d->my);gui_present(c);
}
int vm_input(struct Vm* v){
    const struct KernelApi* a=v->api;struct VmDisplay* d=v->display;
    if(d){
        u32 now=a->uptime_ms();
        if(now-d->last_input<8)return 0;
        d->last_input=now;
        struct GuiMouseInput m;
        if(!gui_mouse_sample(&d->canvas,a,d->buttons,&m)){
            if(d->mx!=m.screen_x||d->my!=m.screen_y||d->buttons!=m.buttons)d->dirty=1;
            d->buttons=m.buttons;d->mx=m.screen_x;d->my=m.screen_y;
            if(m.left_pressed&&gui_window_hit_close_frame(m.view_x,m.view_y,&d->frame))return -1;
            if(m.left_pressed&&gui_window_hit_title_frame(m.view_x,m.view_y,&d->frame)){d->dragging=1;d->dx=m.view_x-d->frame.x;d->dy=m.view_y-d->frame.y;}
            if(!(m.buttons&1))d->dragging=0;
            if(d->dragging){d->frame.x=m.view_x-d->dx;d->frame.y=m.view_y-d->dy;gui_window_clamp_frame(&d->canvas,&d->frame);}
        }
        if(now-d->last>=40){
            d->last=now;
            /* The guest may write VGA RAM without exits; hash only the active
               surface and redraw changes, not every VM exit or mouse poll. */
            {
                const u8* p=v->ram+(v->dev.video_mode==0x13?0xa0000:0xb8000);
                unsigned size=v->dev.video_mode==0x13?64000:4000;u32 hash=2166136261U;
                if(vm_video_active(v)){
                    p=v->ram+v->video.base;
                    size=((unsigned)v->video.reg[9]+v->video.reg[2])*v->video.reg[6]*4U;
                    for(unsigned i=0;i<11;i++)hash=(hash^v->video.reg[i])*16777619U;
                }
                for(unsigned i=0;i<size;i++)hash=(hash^p[i])*16777619U;
                for(unsigned i=0;i<768;i++)hash=(hash^((u8*)v->dev.palette)[i])*16777619U;
                if(hash!=d->hash){d->hash=hash;d->dirty=1;d->serial_active=0;}
            }
            if(d->dirty){render(v,d);d->dirty=0;}
        }
    }
    return vm_keyboard_poll(v);
}
