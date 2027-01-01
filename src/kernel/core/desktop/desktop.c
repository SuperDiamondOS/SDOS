#include "desktop.h"
#include "kernel_api.h"
#include "task.h"
#include "mouse_cursor.h"
#include "monitors.h"
#include "desktop_api.h"
#include "screen_capture.h"
#include "sound_capture.h"
#include "audio.h"
#include "desktop_color.h"
#include "shutdown_screen.h"
#include "clipboard_store.h"
#include "../media_wait/media_wait_render.h"
#include "../media_wait/media_wait.h"
extern int users_can_control(int task) __attribute__((weak));
#define COLS 80
#define ROWS 25
struct Window {
    int id;
    struct Window *next,*below,*above;
    u8 *front,*back;
    u32* deep;               /* DESK_SURFACE32 */
    int want_w,want_h;       /* DESK_SURFACE_SIZE */
    struct DeskLabel* label; /* DESK_LABEL */
    int width,height,x,y,sx,sy,w,h,sw,sh,resized,visible;
    int console,reader,parent,member,pid;
    char keys[128];unsigned read,write;
    struct MouseState clicks[16];unsigned click_read,click_write;
    u16* cells;int row,col;
    int escape;
};
static struct Window *window_list,*order_first,*order_last;
static int active,owner,focus,width,height,order_count,exit_pending;
static int manager_pid,shell=-1;
int desktop_can_terminate(int task) {return !active || task!=owner;}
static u8 *frame;
static int frame_ready;
/* Exact colours beside frame while a window has some; 0: the index in frame counts. */
static u32* canvas;
static int deep_windows;
static void canvas_free(void){if(canvas)kernel_api_mem_free(canvas);canvas=0;}
static u8 cube_level(u32 v){return (u8)(v<48?0:v<115?1:(v-35)/40);}
/* Per channel, for whole pictures: a comparison and a division per channel are felt there. */
static u8 cube_part[3][256];
static void prepare_nearest(void){if(!cube_part[2][255])for(u32 v=0;v<256;v++){u8 c=cube_level(v);cube_part[0][v]=(u8)(16+36*c);cube_part[1][v]=(u8)(6*c);cube_part[2][v]=c;}}
static u8 nearest(u32 rgb){return (u8)(cube_part[0][rgb>>16&255]+cube_part[1][rgb>>8&255]+cube_part[2][rgb&255]);}
static void plot(usize at,u8 color){frame[at]=color;if(canvas)canvas[at]=0;}
static u8* media_overlay;
static u32 media_overlay_mask;
static int dirty,x0,y0,x1,y1,busy,drag=-1,drag_x,drag_y;
static int resize=-1,resize_left,resize_right,resize_top;
static int bar_x,bar_y,bar_w,bar_h;
static struct DeskRegions shell_regions;
static struct DeskChrome chrome;
static struct DeskGlass glass;
static u8* glass_base;
static usize glass_capacity;
static u8 half_blend[256][256];
static int blend_ready;
static int smooth=1;                /* DESK_SMOOTH */
static void prepare_blend(void){if(!blend_ready){for(int i=0;i<256;i++)for(int j=0;j<256;j++)half_blend[i][j]=desk_blend(i,j,128);blend_ready=1;}}
static u8 blend(u8 fg,u8 bg,u32 style){int alpha=(style>>8)&255;return alpha==128?half_blend[fg][bg]:desk_blend(fg,bg,alpha?alpha:255);}
static int glass_at(int x,int y){for(u32 i=0;i<glass.count;i++){struct DeskRect* r=&glass.rects[i];if(x>=r->x&&y>=r->y&&x<r->x+r->w&&y<r->y+r->h)return (int)i;}return -1;}
static u32 config_revision,tray_revision,tray_next_id;
struct TraySlot {struct TrayItem item;int owner;u8* popup;int w,h;struct TrayEvent events[16];u32 read,write;};
static struct TraySlot tray[DESK_TRAY_MAX];
static struct MouseState mouse;
static int pointer_lock=-1;static struct DeskPointer pointer_moved;
static int pointer_locked(void){return pointer_lock>=0&&pointer_lock==focus;}
/* Read-only diagnostic counters for automated compositor smoke tests. */
volatile u32 desktop_debug[10];
/* Read-only snapshot for QEMU: native-width address of 80x25 u16 cells, or 0. */
volatile usize desktop_focus_cells;
static int min(int a,int b){return a<b?a:b;}
static int max(int a,int b){return a>b?a:b;}
static struct Window* window_find(int id) {
    return task_data(id,TASK_DATA_DESKTOP);
}
/* Sidecars never move when the scheduler grows. Read-only paths never allocate. */
static struct Window* window_get(int id) {
    if(id<0||id>=task_capacity())return 0;
    struct Window* w=window_find(id);
    if(w)return w;
    struct Window* next=kernel_api_mem_alloc(sizeof(*next));
    if(!next)return 0;
    w=window_find(id);
    if(w){kernel_api_mem_free(next);return w;}
    *next=(struct Window){.id=id,.parent=-1};
    if(task_set_data(id,TASK_DATA_DESKTOP,next)){kernel_api_mem_free(next);return 0;}
    struct Window** link=&window_list;
    while(*link&&(*link)->id<id)link=&(*link)->next;
    next->next=*link;*link=next;return next;
}
static void order_remove(struct Window* w) {
    if(w!=order_first&&!w->below&&!w->above)return;
    if(w->below)w->below->above=w->above;else order_first=w->above;
    if(w->above)w->above->below=w->below;else order_last=w->below;
    w->below=w->above=0;order_count--;
}
static void order_insert(struct Window* w,int bottom) {
    if(bottom){w->above=order_first;if(order_first)order_first->below=w;else order_last=w;order_first=w;}
    else {w->below=order_last;if(order_last)order_last->above=w;else order_first=w;order_last=w;}
    order_count++;
}
static void invalidate(int x,int y,int w,int h) {
    int right=min(width,x+w),bottom=min(height,y+h);x=max(0,x);y=max(0,y);
    if(x>=right || y>=bottom)return;
    if(!dirty){x0=x;y0=y;x1=right;y1=bottom;dirty=1;}
    else{x0=min(x0,x);y0=min(y0,y);x1=max(x1,right);y1=max(y1,bottom);}
}
static void bounds(struct Window* w){invalidate(w->x,w->y,w->w,w->h);}
static int hit(struct Window* w,int x,int y){return w->visible && x>=w->x && y>=w->y && x<w->x+w->w && y<w->y+w->h;}
static int shell_hit(int x,int y){
    for(u32 i=0;i<shell_regions.count;i++){struct DeskRect* r=&shell_regions.rects[i];if(x>=r->x&&y>=r->y&&x<r->x+r->w&&y<r->y+r->h)return 1;}return 0;
}
static struct DeskRect work_area(int x,int y){
    struct DeskRect area={0,0,width,height};struct MonitorLayout layout;
    if(!monitor_control(MONITOR_LAYOUT_GET,&layout,sizeof(layout)))for(u32 i=0;i<layout.count;i++){
        struct MonitorPlacement* p=&layout.outputs[i];
        if(p->enabled&&p->mirror<0&&x>=p->x&&y>=p->y&&x<p->x+p->width&&y<p->y+p->height){area=(struct DeskRect){p->x,p->y,p->width,p->height};break;}}
    struct DeskRect screen=area;
    for(u32 i=0;i<shell_regions.count;i++){const struct DeskRect* r=&shell_regions.rects[i];
        if(r->x==screen.x&&r->w==screen.w&&r->h<=40){
            if(r->y==screen.y){area.y+=r->h;area.h-=r->h;}
            else if(r->y+r->h==screen.y+screen.h)area.h-=r->h;
        }else if(r->y==screen.y&&r->h==screen.h&&r->w<=112){
            if(r->x==screen.x){area.x+=r->w;area.w-=r->w;}
            else if(r->x+r->w==screen.x+screen.w)area.w-=r->w;
        }
    }return area;
}
static void raise_window(int id) {
    struct Window* w=window_find(id);if(!w)return;
    struct Window* before=focus==id?0:window_find(focus);
    focus=id;if(before&&before->front)bounds(before);
    if(id==owner||id==shell)return; /* The desktop never rises above apps. */
    if(w->front){order_remove(w);order_insert(w,0);}
    bounds(w);
}
static void queue(int id,char key) {
    struct Window* w=window_find(id);if(!w)return;
    if(w->write-w->read<sizeof(w->keys))w->keys[w->write++%sizeof(w->keys)]=key;
}
static int hotkeys;
void desktop_hotkey(void){if(active)hotkeys=(hotkeys+1)&0x7fffffff;}
void desktop_input_key(char c){if(active && c && !media_overlay_mask && !media_wait_mask())queue(focus,c);}
static void cursor_pixel(int x,int y,u8 color) {
    if(x>=x0 && y>=y0 && x<x1 && y<y1)plot((usize)y*width+x,color);
}
static void compose(void) {
    if(!dirty || !frame)return;
    prepare_nearest();
    if(!deep_windows)canvas_free();
    else if(!canvas) {
        usize count=(usize)width*height;canvas=kernel_api_mem_alloc(count*sizeof(u32));
        if(canvas)for(usize i=0;i<count;i++)canvas[i]=0;
    }
    struct Window* background=window_find(shell>=0?shell:owner);
    /* Close-box hover: the topmost window under the pointer, if the pointer
       is inside its title band and over (or right next to) a 124 pixel. */
    int hover_id=-1,hover_x0=0,hover_x1=-1,hover_y0=0,hover_y1=-1;
    if((chrome.enabled&DESK_CHROME_HOVER)&&!(shell>=0&&shell_hit(mouse.x,mouse.y)))
        for(struct Window* w=order_last;w;w=w->below){
            if(w->id==owner||w->id==shell||!hit(w,mouse.x,mouse.y))continue;
            int title_h=max(12,16*w->h/w->sh);
            if(mouse.y<w->y+title_h&&w->front){
                /* Source-space bounding box of the 124 pixels within 12
                   source pixels of the pointer, in the 16-row title band. */
                int sx=w->sx+(mouse.x-w->x)*w->sw/w->w,band=w->sy+16;
                if(band>w->height)band=w->height;
                int x0=w->width,x1=-1,y0=w->height,y1=-1;
                for(int yy=w->sy;yy<band;yy++)for(int xx=max(0,sx-12);xx<min(w->width,sx+13);xx++)
                    if(w->front[yy*w->width+xx]==124){x0=min(x0,xx);x1=max(x1,xx);y0=min(y0,yy);y1=max(y1,yy);}
                /* The pointer must be on the box itself (2 px slack); the
                   cross glyph may extend two pixels past its right edge. */
                int sy=w->sy+(mouse.y-w->y)*w->sh/w->h;
                if(x1>=0&&sx>=x0-2&&sx<=x1+2&&sy>=y0-2&&sy<=y1+2){
                    hover_id=w->id;hover_x0=x0;hover_x1=x1+2;hover_y0=y0;hover_y1=y1;
                }
            }
            break;
        }
    /* What lies under a window that fills the whole changed area is not drawn. A title
       bar may show what is under it. */
    struct Window* cover=0;
    for(struct Window* w=order_last;w&&!cover;w=w->below)
        if(w->id!=owner&&w->id!=shell&&w->visible&&w->front&&w->x<=x0&&w->x+w->w>=x1&&w->y+w->h>=y1&&
           y0>=w->y+(chrome.enabled?max(12,16*w->h/w->sh):0))cover=w;
    if(canvas&&!cover)for(int y=y0;y<y1;y++){u32* row=canvas+(usize)y*width;for(int x=x0;x<x1;x++)row[x]=0;}
    if(!cover)for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++){
        frame[y*width+x]=background&&background->front&&x<background->width&&y<background->height?
            background->front[y*background->width+x]:17;
        if(frame[y*width+x]==255&&glass_base&&glass_at(x,y)>=0)frame[y*width+x]=glass_base[y*width+x];
    }
    const u8 *red=cube_part[0],*green=cube_part[1],*blue=cube_part[2];
    for(struct Window* w=cover?cover:order_first;w;w=w->above) {
        int id=w->id;
        if(id==owner || id==shell || !w->visible)continue;
        int left=max(x0,w->x),top=max(y0,w->y),right=min(x1,w->x+w->w),bottom=min(y1,w->y+w->h);
        int step=w->sw/w->w,remainder=w->sw%w->w;
        int start=(left-w->x)*w->sw;
        int title_h=max(12,16*w->h/w->sh),focused=id==focus;
        /* A window that is not shown in its own size: each pixel is the middle of the four
           below its quarters. Full colour pictures are left as they are, games need the time. */
        int soft=smooth&&!w->deep&&(w->w!=w->sw||w->h!=w->sh);
        if(soft)prepare_blend();
        for(int y=top;y<bottom;y++) {
            int src_y=w->sy+(y-w->y)*w->sh/w->h;
            usize below=soft&&y-w->y>=title_h?(usize)(w->sy+((y-w->y)*2+1)*w->sh/(2*w->h)-src_y)*w->width:0;
            int soft_row=soft&&y-w->y>=title_h;
            int src_x=w->sx+start/w->w,fraction=start%w->w;
            const u32* deep_row=w->deep&&canvas&&step==1&&!remainder?w->deep+(usize)src_y*w->width:0;
            u8* frame_row=frame+(usize)y*width;u32* canvas_row=canvas?canvas+(usize)y*width:0;
            for(int x=left;x<right;x++) {
                /* A picture of its own size: straight over, up to a pixel without full colour. */
                if(deep_row) {
                    while(x<right&&deep_row[src_x]>>24==255U){u32 p=deep_row[src_x++];frame_row[x]=(u8)(red[p>>16&255]+green[p>>8&255]+blue[p&255]);canvas_row[x++]=p;}
                    if(x>=right)break;
                }
                u8 pixel=w->front[src_y*w->width+src_x];
                if(soft_row){
                    const u8* p=w->front+(usize)src_y*w->width+src_x;int next=(2*fraction+w->sw)/(2*w->w);
                    if(next||below)pixel=half_blend[half_blend[p[0]][p[next]]][half_blend[p[below]][p[below+next]]];
                }
                u32 exact=w->deep?w->deep[src_y*w->width+src_x]:0;
                if(exact>>24==255U)pixel=nearest(exact);
                else exact=0;
                if(!exact&&chrome.enabled&&y-w->y<title_h){
                    int ink=pixel==231||pixel==15||pixel==0;
                    if(id==hover_id&&src_x>=hover_x0&&src_x<=hover_x1&&src_y>=hover_y0&&src_y<=hover_y1)
                        pixel=ink?231:196;   /* hovered close box: red, white cross */
                    else if(chrome.enabled&DESK_CHROME_TEXT)
                        /* Light title bar: recolor the app's title text; its
                           red close box becomes part of the bar. */
                        pixel=ink?(focused?chrome.text:chrome.inactive_text):
                              blend(focused?(y-w->y<8?chrome.top:chrome.bottom):chrome.inactive,frame[y*width+x],chrome.enabled);
                    else if(!ink&&pixel!=124)
                        pixel=blend(focused?(y-w->y<8?chrome.top:chrome.bottom):chrome.inactive,frame[y*width+x],chrome.enabled);
                }
                frame[y*width+x]=pixel;
                if(canvas)canvas[(usize)y*width+x]=exact;
                src_x+=step;fraction+=remainder;
                if(fraction>=w->w){fraction-=w->w;src_x++;}
            }
        }
        /* A game or video over the whole screen: no edge and no grip on its picture. */
        if(w->deep&&w->x<=0&&w->y<=0&&w->x+w->w>=width&&w->y+w->h>=height)continue;
        /* A visible grip belongs to the WM, not to any app's drawing code. */
        if(chrome.enabled){
            u8 edge=chrome.enabled&DESK_CHROME_FRAME&&!focused?chrome.inactive_border:chrome.border;
            for(int y=top;y<bottom;y++){if(w->x>=left&&w->x<right)plot((usize)y*width+w->x,edge);
                if(w->x+w->w-1>=left&&w->x+w->w-1<right)plot((usize)y*width+w->x+w->w-1,edge);}
            if(chrome.enabled&DESK_CHROME_FRAME)for(int x=left;x<right;x++){
                if(w->y>=top&&w->y<bottom)plot((usize)w->y*width+x,edge);
                if(w->y+w->h-1>=top&&w->y+w->h-1<bottom)plot((usize)(w->y+w->h-1)*width+x,edge);}
        }
        for(int d=2;d<=8;d+=3)for(int p=0;p<d;p++) {
            int x=w->x+w->w-2-p,y=w->y+w->h-2-(d-1-p);
            if(x>=left&&x<right&&y>=top&&y<bottom)plot((usize)y*width+x,245);
        }
    }
    if(shell>=0&&background&&background->front) for(u32 i=0;i<shell_regions.count;i++) {
        struct DeskRect* r=&shell_regions.rects[i];
        int left=max(x0,r->x),top=max(y0,r->y);
        int right=min(x1,min(r->x+r->w,background->width));
        int bottom=min(y1,min(r->y+r->h,background->height));
        for(int y=top;y<bottom;y++)for(int x=left;x<right;x++){
            u8 pixel=background->front[y*background->width+x];int g=pixel==255?glass_at(x,y):-1;
            if(g>=0){struct DeskRect* r=&glass.rects[g];pixel=blend(y-r->y<r->h/2?glass.style.top:glass.style.bottom,frame[y*width+x],glass.style.enabled);}
            plot((usize)y*width+x,pixel);
        }
    }
    if(!pointer_locked())for(int y=0;y<SDOS_MOUSE_CURSOR_HEIGHT;y++)for(int x=0;x<SDOS_MOUSE_CURSOR_WIDTH;x++) {
        if(!(sdos_mouse_cursor_bitmap[y]&(1U<<(7-x))))continue;
        for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++)cursor_pixel(mouse.x+x+dx,mouse.y+y+dy,196);
    }
    if(!pointer_locked())for(int y=0;y<SDOS_MOUSE_CURSOR_HEIGHT;y++)for(int x=0;x<SDOS_MOUSE_CURSOR_WIDTH;x++)
        if(sdos_mouse_cursor_bitmap[y]&(1U<<(7-x)))cursor_pixel(mouse.x+x,mouse.y+y,0);
    monitors_present32(frame,canvas,width,x0,y0,x1-x0,y1-y0);dirty=0;frame_ready=1;desktop_debug[3]++;
}
static int desktop_capture(void* data,usize size) {
    if(!data || size!=sizeof(struct ScreenCapture))return -2;
    struct ScreenCapture* out=data;
    if(out->size!=sizeof(*out) || (out->version!=SCREEN_CAPTURE_VERSION&&out->version!=SCREEN_CAPTURE_TRUE_COLOR) || out->flags)return -2;
    int exact=out->version==SCREEN_CAPTURE_TRUE_COLOR;
    if(!active || !frame || (!frame_ready&&!(media_overlay_mask&&media_overlay)) || busy || width<=0 || height<=0)return -1;
    u32 w=out->width,h=out->height,stride=out->stride,capacity=out->capacity;
    u8* pixels=out->pixels;
    u32 most_w=exact?SCREEN_CAPTURE_TRUE_MAX_WIDTH:SCREEN_CAPTURE_MAX_WIDTH,most_h=exact?SCREEN_CAPTURE_TRUE_MAX_HEIGHT:SCREEN_CAPTURE_MAX_HEIGHT;
    if(pixels && (!w || !h || w>most_w || h>most_h || (exact&&(stride|(u32)(usize)pixels)&3U) ||
       w>(u32)width || h>(u32)height || stride<(exact?w*4U:w) || stride>capacity/h ||
       (usize)pixels>~(usize)0-(usize)capacity))return -2;
    /* The desktop_control API gate defers preemption. This path never yields;
       busy also excludes reentrant capture during composition/resize. */
    const u8* source=media_overlay_mask&&media_overlay?media_overlay:frame;
    monitors_current_palette(out->palette);
    if(pixels&&exact) {
        u32 color[256],step=(u32)width/w,rest=(u32)width%w;
        for(int i=0;i<256;i++)color[i]=(u32)out->palette[3*i]<<16|(u32)out->palette[3*i+1]<<8|out->palette[3*i+2];
        for(u32 y=0;y<h;y++) {
            usize at=(usize)((y*(u32)height)/h)*(u32)width;u32 part=0;
            u32* dest=(u32*)(void*)(pixels+(usize)y*stride);const u32* deep=source==frame?canvas:0;
            for(u32 x=0;x<w;x++) {
                dest[x]=deep&&deep[at]?deep[at]&0xffffffU:color[source[at]];
                at+=step;part+=rest;if(part>=w){part-=w;at++;}
            }
        }
    } else if(pixels)for(u32 y=0;y<h;y++) {
        const u8* row=source+(usize)((y*(u32)height)/h)*(u32)width;
        u8* dest=pixels+(usize)y*stride;
        for(u32 x=0;x<w;x++)dest[x]=row[(x*(u32)width)/w];
    }
    out->source_width=(u32)width;out->source_height=(u32)height;
    const struct KernelApi* api=kernel_api_get_table();
    out->timestamp_ms=api&&api->uptime_ms?api->uptime_ms():0;
    return 0;
}
int desktop_active(void){return active;}
int desktop_media_wait(u32 mask) {
    if(!active||!frame)return 0;
    if(!mask) {
        if(media_overlay){monitors_present32(frame,canvas,width,0,0,width,height);kernel_api_mem_free(media_overlay);}
        media_overlay=0;media_overlay_mask=0;return 1;
    }
    if(!media_overlay)media_overlay=kernel_api_mem_alloc((usize)width*height);
    if(!media_overlay)return 0;
    if(mask==media_overlay_mask)return 1;
    media_wait_draw8(media_overlay,width,height,0,0,width,height,mask);
    struct MonitorLayout layout;
    if(!monitor_control(MONITOR_LAYOUT_GET,&layout,sizeof(layout)))
        for(u32 i=0;i<layout.count&&i<MONITOR_MAX;i++) {
            const struct MonitorPlacement* p=&layout.outputs[i];
            if(p->enabled&&p->mirror<0)
                media_wait_draw8(media_overlay,width,height,p->x,p->y,p->width,p->height,mask);
        }
    /* Only scanout changes; compositor frame, window buffers and input stay intact. */
    media_overlay_mask=mask;monitors_present(media_overlay,width,0,0,width,height);return 1;
}
int desktop_shutdown_ready(const u8* font) {
    if (!active || !frame || !font) return 0;
    busy = 1;
    dirty = 0;
    for (usize i = 0; i < (usize)width * height; i++) frame[i] = 0;
    struct MonitorLayout layout;
    if (!monitor_control(MONITOR_LAYOUT_GET, &layout, sizeof(layout))) {
        for (u32 i = 0; i < layout.count && i < MONITOR_MAX; i++) {
            const struct MonitorPlacement* p = &layout.outputs[i];
            /* Mirrored outputs receive their source through monitors_present. */
            if (p->enabled && p->mirror < 0)
                shutdown_screen_draw(frame, width, height, p->x, p->y,
                                     p->width, p->height, font);
        }
    } else {
        shutdown_screen_draw(frame, width, height, 0, 0, width, height, font);
    }
    monitors_present(frame, width, 0, 0, width, height);
    return 1;
}
int desktop_has_surface(void){struct Window* w=window_find(task_current());return active&&w&&w->front!=0;}
static void close_surface(int id) {
    struct Window* w=window_find(id);if(!w)return;
    if(w->front){bounds(w);kernel_api_mem_free(w->front);w->front=w->back=0;}
    if(w->deep){kernel_api_mem_free(w->deep);w->deep=0;deep_windows--;}
    w->want_w=w->want_h=0;
    if(w->label){kernel_api_mem_free(w->label);w->label=0;tray_revision++;}
    w->visible=0;w->read=w->write=w->click_read=w->click_write=0;
    order_remove(w);
    desktop_debug[1]=order_count;
    if(focus==id){focus=order_last?order_last->id:owner;struct Window* next=window_find(focus);if(next&&next->front)bounds(next);}      /* its title changes */
    if(shell==id){shell=-1;bar_w=bar_h=0;shell_regions.count=0;glass.count=0;
        if(glass_base)kernel_api_mem_free(glass_base);
        glass_base=0;glass_capacity=0;invalidate(0,0,width,height);}
    if(drag==id)drag=-1;
    if(resize==id)resize=-1;
}
int desktop_start(int enabled) {
    int id=task_current();
    if(enabled==DESKTOP_STATUS)return active;
    if(enabled==DESKTOP_SHELL_STATUS)return active&&shell>=0;
    if(enabled==DESKTOP_SHELL) {
        if(!active||id==owner||(shell>=0&&shell!=id))return -1;
        struct Window* w=window_get(id);if(!w)return -1;
        shell=id;bar_w=bar_h=0;shell_regions.count=0;w->member=1;focus=id;return 0;
    }
    if(enabled==DESKTOP_FOCUSED_TASK)return active?focus:-1;
    if(enabled==DESKTOP_WINDOW_COUNT) {
        int count=0;for(struct Window* w=window_list;w;w=w->next)if(w->id!=owner&&w->id!=shell&&w->visible)count++;
        return count;
    }
    if(enabled>=DESKTOP_WINDOW_TASK_BASE&&enabled<DESKTOP_FOCUS_TASK_BASE) {
        int index=enabled-DESKTOP_WINDOW_TASK_BASE;
        for(struct Window* w=window_list;w;w=w->next)if(w->id!=owner&&w->id!=shell&&w->visible) {
            if(!index--)return w->id;
        }
        return -1;
    }
    if(enabled>=DESKTOP_WINDOW_PID_BASE&&enabled<DESKTOP_WINDOW_PID_BASE+0x1000) {
        struct Window* w=window_find(enabled-DESKTOP_WINDOW_PID_BASE);return w?w->pid:0;
    }
    if(enabled>=DESKTOP_FOCUS_TASK_BASE&&enabled<DESKTOP_WINDOW_PID_BASE) {
        int target=enabled-DESKTOP_FOCUS_TASK_BASE;
        struct Window* w=window_find(target);if(!active||!w||!w->visible)return -1;
        raise_window(target);return 0;
    }
    if(enabled==DESKTOP_CLIENTS) {
        int count=0;for(struct Window* w=window_list;w;w=w->next)if(w->id!=owner&&w->member&&task_live(w->id))count++;
        return count;
    }
    if(enabled==DESKTOP_DISCONNECT) {
        if(active&&id==owner)return -1;
        close_surface(id);struct Window* w=window_find(id);if(w)w->member=w->console!=0;
        if(w&&!w->member&&!w->cells)desktop_release(id);
        /* WM persists until TEXT; a returning app must not wait for it. */
        return 0;
    }
    if(enabled==DESKTOP_CONNECT) {
        if(exit_pending)return -1;
        const struct KernelApi* api=kernel_api_get_table();
        if(!api||!api->proc_spawn||!api->proc_list)return -1;
        /* Reserve the client before spawning: an automatic manager must not
           exit in the gap before this client allocates its first surface. */
        int fresh=!window_find(id);struct Window* w=window_get(id);if(!w)return -1;
        int was_member=w->member;
        w->member=1;
        if(active)return 0;
        if(manager_pid) {
            struct ProcessInfo p;
            for(usize i=0;api->proc_list(i,&p);i++)if(p.pid==manager_pid)return 1;
            manager_pid=0;w->member=was_member;if(fresh)desktop_release(id);return -1;
        }
        manager_pid=api->proc_spawn("/SDOS/GUI/CORE/WM.BIN","--session",1);
        if(manager_pid<=0){manager_pid=0;w->member=was_member;if(fresh)desktop_release(id);return -1;}
        return 1;
    }
    if(enabled==DESKTOP_EXIT_PENDING)return active?exit_pending:0;
    if(enabled==DESKTOP_REQUEST_TEXT||enabled==DESKTOP_REQUEST_LOGIN) {
        struct Window* w=window_find(id);if(!active||!w||!w->member)return -1;
        if(!exit_pending)exit_pending=enabled==DESKTOP_REQUEST_LOGIN?DESKTOP_EXIT_LOGIN:1;
        return 0;
    }
    if(!enabled) {
        if(!active || task_current()!=owner)return -1;
        for(struct Window* w=window_list;w;w=w->next)if(w->id!=owner&&(w->front||(w->member&&task_live(w->id))))return -2;
        int old=owner;active=0;frame_ready=0;exit_pending=0;manager_pid=0;desktop_debug[0]=0;desktop_focus_cells=0;desktop_release(old);kernel_api_mem_free(frame);frame=0;canvas_free();monitors_end();return 0;
    }
    if(enabled!=DESKTOP_START)return -1;
    if(active)return task_current()==owner?0:-1;
    struct VideoInfo info;
    if(kernel_api_video_get_info(&info) || info.mode==VIDEO_MODE_TEXT)return -1;
    width=info.width;height=info.height;
    if(monitors_begin(&width,&height))return -1;
    kernel_api_mouse_set_bounds(width-1,height-1);
    frame_ready=0;frame=kernel_api_mem_alloc((usize)width*height);if(!frame){monitors_end();return -1;}
    struct Window* w=window_get(id);
    if(!w){kernel_api_mem_free(frame);frame=0;monitors_end();return -1;}
    owner=focus=task_current();shell=-1;order_count=0;order_first=order_last=0;active=1;exit_pending=0;drag=resize=-1;desktop_debug[0]=1;
    desktop_focus_cells=0;
    w->member=1;
    mouse.x=width/2;mouse.y=height/2;mouse.buttons=0;
    invalidate(0,0,width,height);return 0;
}
int desktop_dimensions(int* w,int* h) {
    if(!active)return 0;
    struct Window* surface=window_find(task_current());
    if(surface&&surface->front){*w=surface->width;*h=surface->height;return 1;}
    int whole=task_current()==owner||task_current()==shell;
    *w=whole?width:surface&&surface->want_w?surface->want_w:520;
    *h=whole?height:surface&&surface->want_h?surface->want_h:380;
    return 1;
}
int desktop_surface(struct GuiSurface* out) {
    if(!active || !out)return -1;
    int id=task_current(),fresh=!window_find(id);struct Window* w=window_get(id);if(!w)return -1;
    if(id==shell&&w->front&&(w->width!=width||w->height!=height)) {
        /* The shell explicitly reacquires its surface after layout changes.
           Other clients keep their existing buffers throughout resizing. */
        usize count=(usize)width*height;u8* next=kernel_api_user_mem_alloc(count*2);
        if(next) {
            for(usize i=0;i<count*2;i++)next[i]=17;
            u8* old=w->front;w->front=next;w->back=next+count;
            w->width=w->w=w->sw=width;w->height=w->h=w->sh=height;
            kernel_api_mem_free(old);invalidate(0,0,width,height);
        }
    }
    if(!w->front) {
        const struct KernelApi* api=kernel_api_get_table();
        int surface_w,surface_h;desktop_dimensions(&surface_w,&surface_h);
        usize count=(usize)surface_w*surface_h;
        u8* pixels=kernel_api_user_mem_alloc(count*2);   /* apps draw into it */
        if(!pixels){if(fresh)desktop_release(id);return -1;}
        w->width=surface_w;w->height=surface_h;w->front=pixels;
        w->pid=api&&api->proc_getpid?api->proc_getpid():0;
        w->back=w->front+count;
        for(usize i=0;i<count*2;i++)w->front[i]=17;
        w->x=(id==owner||id==shell)?0:20+(int)(((u32)id*23U)%(u32)max(1,width-w->width+20));
        w->y=(id==owner||id==shell)?0:20+(int)(((u32)id*17U)%(u32)max(1,height-w->height+20));
        w->sx=w->sy=0;w->w=w->sw=w->width;w->h=w->sh=w->height;
        if(id!=owner&&id!=shell) {
            w->w=min(w->w,width);w->h=min(w->h,height);
            w->resized=w->w!=w->sw||w->h!=w->sh;
            w->x=min(w->x,width-w->w);w->y=min(w->y,height-w->h);
            struct DeskRect area=work_area(w->x,w->y);          /* not under the taskbar */
            if(w->w<=area.w)w->x=max(area.x,min(w->x,area.x+area.w-w->w));
            if(w->h<=area.h)w->y=max(area.y,min(w->y,area.y+area.h-w->h));
        }
        order_insert(w,id==owner||id==shell);
        if(id!=owner&&id!=shell)focus=id;
        desktop_debug[1]=order_count;
        /* Once a child has its own window, it no longer reads from its parent's
           console. Keep print redirection without blocking terminal input. */
        if(w->console) {
            struct Window* console=window_find(w->console-1);
            if(console&&console->reader==id) {
                console->reader=0;
                struct Window* parent=window_find(w->parent);
                if(parent&&w->parent>0&&task_live(w->parent)&&parent->console==w->console)
                    console->reader=w->parent;
            }
        }
    }
    w->member=1;*out=(struct GuiSurface){w->back,w->front,w->width,w->height};return 0;
}
void desktop_region(int x,int y,int ww,int hh) {
    if(!active)return;
    int id=task_current();struct Window* w=window_find(id);if(!w)return;
    if(!w->front || id==owner)return;
    x=max(0,x);y=max(0,y);ww=min(ww,w->width-x);hh=min(hh,w->height-y);
    if(ww<=0 || hh<=0)return;
    if(id==shell) {
        if(x!=bar_x||y!=bar_y||ww!=bar_w||hh!=bar_h) {
            invalidate(bar_x,bar_y,bar_w,bar_h);
            bar_x=x;bar_y=y;bar_w=ww;bar_h=hh;invalidate(x,y,ww,hh);
            shell_regions.count=1;shell_regions.rects[0]=(struct DeskRect){x,y,ww,hh};
        }return;
    }
    if(w->sx!=x || w->sy!=y || w->sw!=ww || w->sh!=hh) {
        bounds(w);w->sx=x;w->sy=y;w->sw=ww;w->sh=hh;
        if(!w->resized){w->w=ww;w->h=hh;}bounds(w);
    }
}
usize desktop_present_size(int stride) {
    struct Window* w=active?window_find(task_current()):0;
    return !w||!w->front||stride<w->width||w->height<=0?0:(usize)stride*(usize)(w->height-1)+(usize)w->width;
}
void desktop_present(const u8* pixels,int stride) {
    if(!active || !pixels)return;
    int id=task_current();struct Window* w=window_find(id);if(!w)return;
    if(!w->front || stride<w->width)return;
    int left=w->width,top=w->height,right=-1,bottom=-1;
    for(int y=0;y<w->height;y++)for(int x=0;x<w->width;x++) {
        u8 p=pixels[y*stride+x];
        if(w->front[y*w->width+x]!=p){w->front[y*w->width+x]=p;left=min(left,x);right=max(right,x);top=min(top,y);bottom=max(bottom,y);}
    }
    if(!w->visible){w->visible=1;bounds(w);}
    if(right>=left) {
        if(w->resized)bounds(w);
        else invalidate(w->x+left-w->sx,w->y+top-w->sy,right-left+1,bottom-top+1);
    }
    desktop_debug[2]++;desktop_pump();
}
void desktop_pump(void) {
    /* Clients only submit buffers/events. The single WM.BIN owner drives
       mouse dispatch, movement, stacking, cursor drawing and scanout. */
    if(!active || busy || media_overlay_mask || media_wait_mask() || task_current()!=owner)return;
    busy=1;
    if(monitors_poll()) {
        int next_w=width,next_h=height;
        monitors_extent(&next_w,&next_h);
        if(next_w!=width||next_h!=height) {
            /* Never invalidate app-owned surface pointers on monitor hotplug.
               Only the compositor canvas grows; existing windows stay intact. */
            u8* next=kernel_api_mem_alloc((usize)next_w*next_h);
            if(next) {
                frame_ready=0;kernel_api_mem_free(frame);canvas_free();frame=next;width=next_w;height=next_h;glass.count=0;
            }
        }
        monitors_canvas_ready(width,height);
        int pointer_w,pointer_h;monitors_pointer_extent(&pointer_w,&pointer_h);
        desktop_raw_mouse_bounds(pointer_w-1,pointer_h-1);
        for(struct Window* w=window_list;w;w=w->next)if(w->id!=owner&&w->id!=shell&&w->visible)
            monitors_recover_window(&w->x,&w->y,w->w);
        invalidate(0,0,width,height);
    }
    struct MouseState state;
    if(pointer_locked()) {
        /* A driver may queue single reports: take what there is. */
        for(int i=0;i<64&&!desktop_raw_mouse(&state);i++) {
            pointer_moved.dx+=state.dx;pointer_moved.dy+=state.dy;pointer_moved.buttons|=state.buttons;
            if(!state.dx&&!state.dy&&state.buttons==mouse.buttons)break;
            mouse.buttons=state.buttons;
        }
    } else if(!desktop_raw_mouse(&state)) {
        monitors_constrain_pointer(&state.x,&state.y);
        if(state.x!=mouse.x || state.y!=mouse.y || state.buttons!=mouse.buttons) {
            desktop_debug[4]++;
            invalidate(mouse.x-1,mouse.y-1,12,18);
            invalidate(state.x-1,state.y-1,12,18);
            /* A close box under the old or new pointer may change color. */
            if(chrome.enabled&DESK_CHROME_HOVER){invalidate(mouse.x-48,mouse.y-48,96,96);invalidate(state.x-48,state.y-48,96,96);}
            if((state.buttons&3) & ~(mouse.buttons&3)) {
                int id=shell>=0?shell:owner;
                int on_bar=shell>=0&&shell_hit(state.x,state.y);
                if(!on_bar)for(struct Window* w=order_last;w;w=w->below)if(w->id!=owner&&w->id!=shell&&hit(w,state.x,state.y)){id=w->id;break;}
                if(focus==shell&&id!=shell)queue(shell,27);
                raise_window(id);
                struct Window* w=window_find(id);
                if(!w){busy=0;return;}
                if((state.buttons&1)&&id!=owner&&id!=shell&&state.y>=w->y+w->h-12&&
                   (state.x>=w->x+w->w-12||state.x<w->x+12)) {
                    resize=id;resize_left=state.x<w->x+12;
                    resize_right=w->x+w->w;resize_top=w->y;
                } else if((state.buttons&1)&&id!=owner && id!=shell && state.y<w->y+max(12,16*w->h/w->sh)) {
                    if(state.x>=w->x+w->w-16)queue(id,27);
                    else{drag=id;drag_x=state.x-w->x;drag_y=state.y-w->y;}
                }
            }
            int grabbed=drag>=0||resize>=0;
            if(!(state.buttons&1))drag=resize=-1;
            if(drag>=0) {
                struct Window* w=window_find(drag);if(!w){drag=-1;busy=0;return;}bounds(w);
                struct DeskRect area=work_area(state.x,state.y);
                w->x=max(0,min(width-w->w,state.x-drag_x));
                w->y=max(area.y,min(area.y+area.h-16,state.y-drag_y));
                if(w->x<area.x&&w->x>=area.x-112)w->x=area.x;
                bounds(w);
            }
            if(resize>=0) {
                struct Window* w=window_find(resize);if(!w){resize=-1;busy=0;return;}bounds(w);
                if(resize_left) {
                    w->x=max(0,min(resize_right-96,state.x));w->w=resize_right-w->x;
                } else w->w=max(96,min(width-w->x,state.x-w->x+1));
                struct DeskRect area=work_area(state.x,state.y);
                w->h=max(64,min(area.y+area.h-resize_top,state.y-resize_top+1));
                w->resized=1;bounds(w);
            }
            if(state.buttons!=mouse.buttons && drag<0&&resize<0&&!grabbed) {
                struct Window* w=window_find(focus);
                if(w&&w->click_write-w->click_read<16)w->clicks[w->click_write++%16]=state;
            }
            mouse=state;
        }
    }
    struct Window* focused=window_find(focus);
    desktop_debug[5]=focus;desktop_debug[6]=focused?focused->w:0;desktop_debug[7]=focused?focused->h:0;
    desktop_debug[8]=focused?focused->x:0;desktop_debug[9]=focused?focused->y:0;
    desktop_focus_cells=(usize)(focused?focused->cells:0);
    compose();busy=0;
}
int desktop_mouse(struct MouseState* out) {
    desktop_pump();
    if(!active || !out)return -1;
    if(media_overlay_mask || media_wait_mask()){*out=(struct MouseState){-1,-1,0,0,0};return 0;}
    int id=task_current();struct Window* w=window_find(id);
    *out=mouse;out->dx=out->dy=0;
    if(!w||(id!=focus&&!(id==shell&&shell_hit(mouse.x,mouse.y))) || drag>=0||resize>=0){out->x=out->y=-1;out->buttons=0;return 0;}
    if(w->click_read!=w->click_write)*out=w->clicks[w->click_read++%16];
    if(id!=owner&&id!=shell) {
        out->x=(out->x-w->x)*w->sw/max(1,w->w)+w->sx;
        out->y=(out->y-w->y)*w->sh/max(1,w->h)+w->sy;
    }
    return 0;
}
int desktop_key(void) {
    if(!active)return -1;
    if(media_overlay_mask || media_wait_mask())return 0;
    int id=task_current();struct Window* w=window_find(id);if(!w)return 0;
    /* Apps unwind their own stacks, including nested console commands. Never
       free a running app underneath disk I/O or an in-flight kernel call. */
    if(exit_pending && id!=owner && w->member)return 27;
    if(w->console && !w->front) {
        struct Window* console=window_find(w->console-1);
        if(!console||console->reader!=id)return 0;
        w=console;
    }
    if(w->read==w->write)return 0;
    return (u8)w->keys[w->read++%sizeof(w->keys)];
}
int desktop_inherit(int child,int parent) {
    if(child<=0||child>=task_capacity()||parent<0||parent>=task_capacity()||child==parent)return -1;
    struct Window* p=window_find(parent);
    if(!p||(!p->console&&!(active&&p->member)))return 0;
    struct Window* w=window_get(child);if(!w)return -1;
    w->parent=parent;w->member=active&&p->member;w->console=p->console;
    struct Window* console=w->console?window_find(w->console-1):0;
    if(console)console->reader=child;
    return 0;
}
/* A thread prints into its process' console but never takes its keyboard. */
int desktop_share_console(int child,int parent) {
    if(child<=0||child>=task_capacity()||parent<0||parent>=task_capacity()||child==parent)return -1;
    struct Window* p=window_find(parent);
    if(!p||!p->console)return 0;
    struct Window* w=window_get(child);if(!w)return -1;
    w->console=p->console;w->parent=parent;
    return 0;
}
/* Gives the keyboard of the console to the program that started this one, or if that has ended to another one there. */
static void console_leave(struct Window* w) {
    struct Window* c=w->console?window_find(w->console-1):0;
    if(!c||c->reader!=w->id)return;
    c->reader=0;
    struct Window* p=window_find(w->parent);
    if(p&&w->parent>0&&task_live(w->parent)&&p->console==w->console)c->reader=w->parent;
    else for(struct Window* other=window_list;other;other=other->next)
        if(other->id>0&&other!=w&&other->console==w->console&&task_live(other->id)){c->reader=other->id;break;}
}
void desktop_release(int id) {
    if(pointer_lock==id)pointer_lock=-1;
    for(int i=0;i<DESK_TRAY_MAX;i++)if(tray[i].item.id&&tray[i].owner==id){
        if(tray[i].popup)kernel_api_mem_free(tray[i].popup);
        tray[i]=(struct TraySlot){0};tray_revision++;}
    struct Window* w=window_find(id);if(!w)return;
    console_leave(w);close_surface(id);
    if(w->cells){
        if(desktop_focus_cells==(usize)w->cells)desktop_focus_cells=0;
        kernel_api_mem_free(w->cells);
    }
    /* Remove references before a task id can be reused for an unrelated process. */
    for(struct Window* other=window_list;other;other=other->next) {
        if(other->console&&other->console-1==id)other->console=0;
        if(other->parent==id)other->parent=-1;
        if(other->reader==id)other->reader=0;
    }
    struct Window** link=&window_list;
    while(*link&&*link!=w)link=&(*link)->next;
    if(*link)*link=w->next;
    task_set_data(id,TASK_DATA_DESKTOP,0);kernel_api_mem_free(w);
}

int desktop_control(u32 op,void* data,usize size){
    if(op==DESK_CAPTURE)return desktop_capture(data,size);
    if(op==DESK_SOUND)return kernel_api_audio_capture(data,size);
    if(op==DESK_HOTKEY)return hotkeys;
    if(op>=DESK_CLIPBOARD_SET&&op<=DESK_CLIPBOARD_CLEAR)
        return clipboard_control(op,data,size);
    int caller=task_current();
    if(op==DESK_DETACH_CONSOLE){
        struct Window* w=window_find(caller);if(!w)return 0;
        console_leave(w);w->console=0;return 0;
    }
    if(op==DESK_REVISION)return (int)config_revision;
    if(op==DESK_TRAY_REVISION)return (int)tray_revision;
    if(op==DESK_CHANGED){config_revision++;return 0;}
    if(op==DESK_VOLUME){if(!data||size!=sizeof(int))return -1;int* v=data;int rc=kernel_api_audio_volume(*v);if(rc<0)return rc;*v=rc;return 0;}
    if(op==DESK_POINTER_LOCK){
        if(!data||size!=sizeof(int))return -1;
        if(!*(int*)data){if(pointer_lock!=caller)return -1;pointer_lock=-1;}
        else{
            struct Window* w=window_find(caller);
            if(!active||!w||!w->visible||caller==owner||caller==shell||caller!=focus)return -1;
            pointer_lock=caller;pointer_moved=(struct DeskPointer){0,0,mouse.buttons};
        }
        invalidate(mouse.x-1,mouse.y-1,12,18);return 0;
    }
    if(op==DESK_POINTER_READ){
        if(!data||size!=sizeof(struct DeskPointer)||!active||pointer_lock!=caller||!pointer_locked())return -1;
        *(struct DeskPointer*)data=pointer_moved;pointer_moved=(struct DeskPointer){0,0,mouse.buttons};return 0;
    }
    if(op==DESK_COUNTERS){
        if(!data||size!=sizeof(desktop_debug))return -1;
        for(int i=0;i<10;i++)((u32*)data)[i]=desktop_debug[i];
        return 0;
    }
    if(op==DESK_LABEL){
        struct Window* w=window_find(caller);const struct DeskLabel* in=data;
        if(!active||!in||size!=sizeof(*in)||!w||!w->front||in->name[sizeof(in->name)-1])return -1;
        if(!w->label&&!(w->label=kernel_api_mem_alloc(sizeof(*in))))return -1;
        *w->label=*in;w->label->task=caller;tray_revision++;return 0;
    }
    if(op==DESK_LABEL_READ){
        if(!active||!data||size!=sizeof(struct DeskLabel))return -1;
        struct Window* w=window_find(*(int*)data);if(!w||!w->label)return -1;
        *(struct DeskLabel*)data=*w->label;return 0;
    }
    if(op==DESK_SURFACE_SIZE){
        if(!active||!data||size!=sizeof(struct DeskRect))return -1;
        struct DeskRect* r=data;
        if(!r->w){*r=(struct DeskRect){0,0,width,height};return 0;}
        struct Window* w=window_find(caller);
        if(!w||w->front||caller==owner||caller==shell||r->w<96||r->h<64||r->w>width||r->h>height)return -1;
        w->want_w=r->w;w->want_h=r->h;return 0;
    }
    if(op==DESK_SURFACE32){
        struct Window* w=window_find(caller);
        if(!active||!data||size!=sizeof(struct DeskSurface32)||!w||!w->front||caller==owner||caller==shell||!desktop_raw_deep())return -1;
        if(!w->deep){
            usize count=(usize)w->width*w->height;
            u32* deep=kernel_api_user_mem_alloc(count*sizeof(u32));if(!deep)return -1;
            for(usize i=0;i<count;i++)deep[i]=0;
            w->deep=deep;deep_windows++;
        }
        *(struct DeskSurface32*)data=(struct DeskSurface32){w->deep,w->width,w->height};return 0;
    }
    if(op==DESK_PRESENT32){
        struct Window* w=window_find(caller);
        if(!active||!data||size!=sizeof(struct DeskRect)||!w||!w->deep)return -1;
        struct DeskRect r=*(struct DeskRect*)data;
        if(r.x<0||r.y<0||r.w<=0||r.h<=0||r.w>w->width-r.x||r.h>w->height-r.y)return -1;
        if(!w->visible||w->resized){w->visible=1;bounds(w);}
        else invalidate(w->x+r.x-w->sx,w->y+r.y-w->sy,r.w,r.h);
        desktop_debug[2]++;return 0;
    }
    if(op==DESK_FOCUSED)return active&&caller==focus;
    if(op==DESK_SMOOTH){
        if(!data)return smooth;
        if(size!=sizeof(int)||!active||(caller!=shell&&caller!=owner))return -1;
        if(smooth!=!!*(int*)data){smooth=!smooth;invalidate(0,0,width,height);}
        return 0;
    }
    if(op==DESK_WINDOW_FOCUS){
        if(!active||!data||size!=sizeof(int))return -1;
        int id=*(int*)data;struct Window* w=window_find(id);
        if(!w||!w->visible||(caller!=shell&&caller!=owner&&users_can_control&&!users_can_control(id)))return -1;
        raise_window(id);return 0;
    }
    if(op==DESK_WINDOW_LIST){
        if(!active||!data||size!=sizeof(struct DeskWindow))return -1;
        struct DeskWindow* out=data;int cursor=out->task;if(cursor<0)return -1;
        struct Window* previous=cursor?window_find(cursor-1):0;
        for(struct Window* w=previous?previous->next:window_list;w;w=w->next)
            if(w->id>=cursor&&w->visible&&w->id!=owner&&w->id!=shell){
                *out=(struct DeskWindow){w->id,w->pid,w->x,w->y,w->w,w->h};return 0;
            }
        return -1;
    }
    if(op==DESK_WINDOW){
        if(!data||size!=sizeof(struct DeskWindow))return -1;
        struct DeskWindow* out=data;int id=out->task;
        struct Window* w=window_find(id);
        if(!active||!w||!w->visible||id==shell||id==owner)return -1;
        *out=(struct DeskWindow){id,w->pid,w->x,w->y,w->w,w->h};return 0;
    }
    if(op==DESK_REGIONS){
        if(!active||caller!=shell||!data||size!=sizeof(struct DeskRegions))return -1;
        struct DeskRegions* in=data;if(in->count>DESK_REGION_MAX)return -1;
        for(u32 i=0;i<in->count;i++){struct DeskRect* r=&in->rects[i];
            if(r->x<0||r->y<0||r->w<=0||r->h<=0||r->w>width||r->h>height||r->x>width-r->w||r->y>height-r->h)return -1;}
        for(u32 i=0;i<shell_regions.count;i++){struct DeskRect* r=&shell_regions.rects[i];invalidate(r->x,r->y,r->w,r->h);}
        shell_regions=*in;for(u32 i=0;i<shell_regions.count;i++){struct DeskRect* r=&shell_regions.rects[i];invalidate(r->x,r->y,r->w,r->h);}return 0;
    }
    if(op==DESK_THEME){if(!data||size!=sizeof(chrome)||!active||(caller!=shell&&caller!=owner))return -1;
        chrome=*(struct DeskChrome*)data;if(chrome.enabled)prepare_blend();invalidate(0,0,width,height);return 0;}
    if(op==DESK_GLASS){
        if(!active||caller!=shell||!data||size!=sizeof(struct DeskGlass))return -1;
        const struct DeskGlass* in=data;
        if(in->count>MONITOR_MAX||(in->count&&(!in->background||in->stride!=width)))return -1;
        for(u32 i=0;i<in->count;i++){const struct DeskRect* r=&in->rects[i];
            if(r->x<0||r->y<0||r->w<=0||r->h<=0||r->w>width||r->h>height||r->x>width-r->w||r->y>height-r->h)return -1;}
        usize bytes=(usize)width*height;
        if(in->count&&glass_capacity<bytes){u8* next=kernel_api_mem_alloc(bytes);if(!next)return -1;
            if(glass_base)kernel_api_mem_free(glass_base);
            glass_base=next;glass_capacity=bytes;}
        for(u32 i=0;i<in->count;i++){const struct DeskRect* r=&in->rects[i];
            for(int y=r->y;y<r->y+r->h;y++)for(int x=r->x;x<r->x+r->w;x++)glass_base[y*width+x]=in->background[y*in->stride+x];}
        glass=*in;glass.background=0;if(glass.count)prepare_blend();
        if(!glass.count&&glass_base){kernel_api_mem_free(glass_base);glass_base=0;glass_capacity=0;}
        return 0;
    }
    if(!data||size<sizeof(u32))return -1;
    u32 id=*(u32*)data;struct TraySlot* slot=0;
    if(op==TRAY_LIST){
        if(size!=sizeof(struct TrayItem))return -1;
        for(int i=0;i<DESK_TRAY_MAX;i++)if(tray[i].item.id&&!id--){*(struct TrayItem*)data=tray[i].item;return 0;}
        return -1;
    }
    for(int i=0;i<DESK_TRAY_MAX;i++)if(tray[i].item.id==id&&id){slot=&tray[i];break;}
    if(op==TRAY_PUT){
        if(size!=sizeof(struct TrayItem))return -1;
        struct TrayItem* in=data;
        if(in->key[47]||in->label[63]||!in->key[0])return -1;
        if(!id){for(int i=0;i<DESK_TRAY_MAX;i++)if(!tray[i].item.id){slot=&tray[i];break;}
            if(!slot)return -2;
            slot->owner=caller;do{tray_next_id++;}while(!tray_next_id);id=tray_next_id;
        }else if(!slot||slot->owner!=caller)return -1;
        slot->item=*in;slot->item.id=in->id=id;
        const struct KernelApi* a=kernel_api_get_table();slot->item.pid=a->proc_getpid?a->proc_getpid():0;
        tray_revision++;return 0;
    }
    if(!slot)return -1;
    if(op==TRAY_SEND){
        if(caller!=shell||size!=sizeof(struct TrayEvent))return -1;
        struct TrayEvent* e=data;if(e->type<TRAY_OPEN||e->type>TRAY_CLOSE)return -1;
        if(slot->write-slot->read==16)return -2;
        slot->events[slot->write++%16]=*e;return 0;
    }
    if(op==TRAY_PIXELS||op==TRAY_POPUP){
        if(size!=sizeof(struct TrayPopup)||(op==TRAY_PIXELS?caller!=shell:caller!=slot->owner))return -1;
        struct TrayPopup* p=data;
        if(op==TRAY_POPUP){
            if(p->width<1||p->width>TRAY_POPUP_W||p->height<1||p->height>TRAY_POPUP_H||!p->pixels)return -1;
            usize n=(usize)p->width*p->height;u8* copy=kernel_api_mem_alloc(n);if(!copy)return -2;
            for(usize i=0;i<n;i++)copy[i]=p->pixels[i];
            if(slot->popup)kernel_api_mem_free(slot->popup);
            slot->popup=copy;slot->w=p->width;slot->h=p->height;tray_revision++;return 0;
        }
        if(!slot->popup)return -2;
        if(!p->pixels||p->width<slot->w||p->height<slot->h)return -1;
        p->width=slot->w;p->height=slot->h;for(int i=0;i<slot->w*slot->h;i++)p->pixels[i]=slot->popup[i];return 0;
    }
    if(slot->owner!=caller)return -1;
    if(op==TRAY_REMOVE){if(slot->popup)kernel_api_mem_free(slot->popup);*slot=(struct TraySlot){0};tray_revision++;return 0;}
    if(op==TRAY_EVENT){if(size!=sizeof(struct TrayEvent))return -1;if(slot->read==slot->write)return 0;
        *(struct TrayEvent*)data=slot->events[slot->read++%16];return 1;}
    return -1;
}
int desktop_console_attach(int child) {
    if(!active || child<=0 || child>=task_capacity())return -1;
    int id=task_current();if(id==child)return -1;
    int fresh_parent=!window_find(id),fresh_child=!window_find(child);
    struct Window* w=window_get(id);if(!w)return -1;
    struct Window* c=window_get(child);
    if(!c){if(fresh_parent)desktop_release(id);return -1;}
    if(!w->cells){
        u16* cells=kernel_api_mem_alloc(COLS*ROWS*2);
        if(!cells){if(fresh_child)desktop_release(child);if(fresh_parent)desktop_release(id);return -1;}
        w->cells=cells;for(int i=0;i<COLS*ROWS;i++)w->cells[i]=0x0720;
    }
    c->console=id+1;c->parent=id;w->reader=child;return 0;
}
int desktop_console_read(u16* cells,usize count) {
    struct Window* w=window_find(task_current());
    if(!w||!w->cells || !cells || count<COLS*ROWS)return -1;
    for(int i=0;i<COLS*ROWS;i++)cells[i]=w->cells[i];
    return 0;
}
int desktop_clear(void) {
    struct Window* current=window_find(task_current());if(!current||!current->console)return 0;
    struct Window* w=window_find(current->console-1);if(!w||!w->cells)return 0;
    for(int i=0;i<COLS*ROWS;i++)w->cells[i]=0x0720;
    w->row=w->col=w->escape=0;return 1;
}
int desktop_write(char c) {
    struct Window* current=window_find(task_current());if(!current||!current->console)return 0;
    struct Window* w=window_find(current->console-1);if(!w||!w->cells)return 0;
    /* Strip CSI safely; terminal emulation can expand without leaking to VGA. */
    if(c==27){w->escape=1;return 1;}
    if(w->escape){if(w->escape==1 && c=='[')w->escape=2;else if(c>='@' && c<='~')w->escape=0;return 1;}
    if(c=='\n'){w->row++;w->col=0;}
    else if(c=='\r')w->col=0;
    else if(c=='\b'){if(w->col)w->cells[w->row*COLS+--w->col]=0x0720;}
    else if((u8)c>=32){w->cells[w->row*COLS+w->col++]=0x0700|(u8)c;if(w->col==min(COLS,max(1,(w->width-8)/8))){w->col=0;w->row++;}}
    if(w->row>=ROWS){for(int i=0;i<(ROWS-1)*COLS;i++)w->cells[i]=w->cells[i+COLS];for(int i=(ROWS-1)*COLS;i<ROWS*COLS;i++)w->cells[i]=0x0720;w->row=ROWS-1;}
    return 1;
}
