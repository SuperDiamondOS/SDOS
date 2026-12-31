#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "desktop.h"
#include "desktop_api.h"
#include "screen_capture.h"
#include "task.h"
#include "kernel_api.h"
#include "desktop_api.h"
#include "clipboard_api.h"
#include "desktop_color.h"
#include <string.h>
#include "../src/kernel/core/media_wait/media_wait_render.h"
extern volatile u32 desktop_debug[10];
extern volatile usize desktop_focus_cells;
#define MOCK_SLOTS 8192
static int current=1,live[MOCK_SLOTS],allocations,presents,capacity=32;
static void* sidecars[MOCK_SLOTS][TASK_DATA_COUNT];
static int fail_after=-1,fail_store,spawn_grow,spawn_fail;
static int spawns,hotplug,wide,canvas_ready,bound_x,bound_y;
static u8 output[640*480];
static struct MouseState mouse={320,240,0,0,0};
static int spawn(const char* path,const char* args,int background) {
    assert(!strcmp(path,"/SDOS/GUI/CORE/WM.BIN")&&!strcmp(args,"--session")&&background);
    if(spawn_fail)return -1;
    if(spawn_grow){void* before=task_data(current,TASK_DATA_DESKTOP);assert(before);assert(!task_reserve(5000));assert(task_data(current,TASK_DATA_DESKTOP)==before);}
    spawns++;live[1]=1;return 101;
}
static int list(usize i,struct ProcessInfo* p){if(i||!live[1])return 0;p->pid=101;return 1;}
const struct KernelApi* kernel_api_get_table(void) {
    static const struct KernelApi api={.proc_spawn=spawn,.proc_list=list};return &api;
}
int task_current(void){return current;}
/* Clipboard identities are exercised with real users.c in clipboard_test.c. */
int users_identity(u32* uid,u32* groups){(void)uid;(void)groups;return 0;}
int users_uid_exists(u32 uid){(void)uid;return 0;}
u32 users_owner(u32 uid){return uid;}
int users_normalize_path(const char* path,char* out,usize cap){(void)path;(void)out;(void)cap;return -1;}
/* Clipboard identity denial must precede all filesystem path operations. */
int users_fs_prepare_mode(const char* path,char* out,usize cap,int write,int follow_last){
    (void)path;(void)out;(void)cap;(void)write;(void)follow_last;
    assert(!"unexpected clipboard filesystem authorization");return -1;
}
int fs_dispatch_path(const char* path){
    (void)path;assert(!"unexpected clipboard filesystem dispatch");return 0;
}
int fat32_canonical_path(const char* path,char* out,usize cap){
    (void)path;(void)out;(void)cap;
    assert(!"unexpected clipboard path canonicalization");return -1;
}
int volume_readlink(const char* link,char* target,usize cap){
    (void)link;(void)target;(void)cap;
    assert(!"unexpected clipboard symlink lookup");return -1;
}
int kernel_api_audio_volume(int value){return value<0?100:value;}
int kernel_api_audio_capture(void* request,usize size){(void)request;(void)size;return -1;}
int task_capacity(void){return capacity;}
int task_reserve(int id){if(id<0||id>=MOCK_SLOTS)return -1;while(id>=capacity)capacity*=2;return 0;}
void* task_data(int id,unsigned key){return id>=0&&id<capacity&&key<TASK_DATA_COUNT?sidecars[id][key]:0;}
int task_set_data(int id,unsigned key,void* data){
    if(id<0||id>=capacity||key>=TASK_DATA_COUNT)return -1;
    if(data&&fail_store)return -1;
    sidecars[id][key]=data;return 0;
}
int task_live(int id){return id>=0&&id<capacity&&live[id];}
void* kernel_api_mem_alloc(usize n){if(!fail_after)return 0;if(fail_after>0)fail_after--;void* p=calloc(1,n);if(p)allocations++;return p;}
void* kernel_api_user_mem_alloc(usize n){return kernel_api_mem_alloc(n);}
void kernel_api_mem_free(void* p){if(p){assert((usize)p!=desktop_focus_cells);allocations--;free(p);}}
int kernel_api_video_get_info(struct VideoInfo* out){*out=(struct VideoInfo){1,640,480,32,3};return 0;}
void kernel_api_mouse_set_bounds(int x,int y){assert(x==639&&y==479);}
void desktop_raw_mouse_bounds(int x,int y){bound_x=x;bound_y=y;}
int desktop_raw_mouse(struct MouseState* out){*out=mouse;mouse.dx=mouse.dy=0;return 0;}
void desktop_raw_blit(const u8* p,int stride,int x,int y,int w,int h){
    assert(p&&stride==640&&x>=0&&y>=0&&x+w<=640&&y+h<=480);presents++;
    for(int row=y;row<y+h;row++)memcpy(output+row*640+x,p+row*stride+x,w);
}
int monitors_begin(int* w,int* h){assert(*w==640&&*h==480);return 0;}
int monitor_control(u32 op,void* data,usize size){(void)op;(void)data;(void)size;return -1;}
void monitors_end(void){}
u32 media_wait_mask(void){return 0;}
void monitors_current_palette(u8 rgb[768]){memset(rgb,0,768);}
int monitors_poll(void){int changed=hotplug;hotplug=0;return changed;}
void monitors_extent(int* w,int* h){if(wide){*w=1280;*h=720;}}
void monitors_canvas_ready(int w,int h){if(wide)assert(w==1280&&h==720);canvas_ready++;}
void monitors_pointer_extent(int* w,int* h){*w=wide?1280:640;*h=wide?720:480;}
void monitors_recover_window(int* x,int* y,int w){(void)x;(void)y;(void)w;}
void monitors_constrain_pointer(int* x,int* y){(void)x;(void)y;}
void monitors_present(const u8* p,int stride,int x,int y,int w,int h){
    if(stride==640){desktop_raw_blit(p,stride,x,y,w,h);return;}
    assert(stride==1280&&x>=0&&y>=0&&x+w<=1280&&y+h<=720);
    assert(p[700*stride+1200]==17);presents++;
}
static int raw_deep=1;int desktop_raw_deep(void){return raw_deep;}
static u32 exact_out[640*480];static int deep_presents;
void monitors_present32(const u8* p,const u32* deep,int stride,int x,int y,int w,int h){
    monitors_present(p,stride,x,y,w,h);if(stride!=640)return;
    if(deep)deep_presents++;
    for(int row=y;row<y+h;row++)for(int col=x;col<x+w;col++)exact_out[row*640+col]=deep?deep[row*640+col]:0;
}
static void deep_test(void) {
    struct MouseState start=mouse;struct DeskRect size={0};struct DeskSurface32 s;struct GuiSurface surface;
    current=2;live[2]=1;assert(desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))==-1);
    current=1;mouse=(struct MouseState){630,470,0,0,0};assert(!desktop_start(DESKTOP_START));desktop_pump();
    int base=allocations;
    current=2;assert(!desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))&&size.w==640&&size.h==480);
    size=(struct DeskRect){0,0,100,80};assert(desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))==-1); /* not connected yet */
    assert(desktop_control(DESK_SURFACE32,&s,sizeof(s))==-1&&!desktop_start(DESKTOP_CONNECT));
    assert(desktop_control(DESK_SURFACE32,&s,sizeof(s))==-1);
    size.w=641;assert(desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))==-1);
    size.w=95;assert(desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))==-1);
    size.w=100;assert(!desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size)));
    assert(!desktop_surface(&surface)&&surface.width==100&&surface.height==80);
    assert(desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))==-1); /* too late */
    struct DeskRect part={10,20,3,2};assert(desktop_control(DESK_PRESENT32,&part,sizeof(part))==-1);
    memset(surface.back,42,100*80);desktop_present(surface.back,100);
    current=1;desktop_pump();assert(!deep_presents);
    current=2;int before=allocations;fail_after=0;
    assert(desktop_control(DESK_SURFACE32,&s,sizeof(s))==-1&&allocations==before);fail_after=-1;
    assert(desktop_control(DESK_SURFACE32,&s,sizeof(s)-1)==-1);
    raw_deep=0;assert(desktop_control(DESK_SURFACE32,&s,sizeof(s))==-1&&allocations==before);raw_deep=1;
    assert(!desktop_control(DESK_SURFACE32,&s,sizeof(s))&&s.width==100&&s.height==80&&!s.pixels[0]);
    struct DeskSurface32 again;assert(!desktop_control(DESK_SURFACE32,&again,sizeof(again))&&again.pixels==s.pixels);
    struct DeskWindow at={.task=2};assert(!desktop_control(DESK_WINDOW,&at,sizeof(at))&&at.w==100&&at.h==80);
    s.pixels[20*100+10]=0xff123456;s.pixels[21*100+12]=0xffffffff;s.pixels[20*100+11]=0x00abcdef;
    assert(!desktop_control(DESK_PRESENT32,&part,sizeof(part)));
    struct DeskRect bad[]={{-1,0,5,5},{0,0,101,1},{99,0,2,1},{0,79,1,2},{0,0,0,1},{2147483647,0,2,1},{1,1,2147483647,1}};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++)assert(desktop_control(DESK_PRESENT32,&bad[i],sizeof(bad[i]))==-1);
    current=1;desktop_pump();assert(deep_presents==1);
    int p=(at.y+20)*640+at.x+10;
    assert(exact_out[p]==0xff123456&&output[p]==23&&exact_out[p+642]==0xffffffff&&output[p+642]==231);
    assert(!exact_out[p+1]&&output[p+1]==42); /* no marker: the 256-colour picture */
    /* The pointer and another window lie over the exact pixels; both leave them as they were. */
    mouse.x=at.x+10;mouse.y=at.y+20;desktop_pump();assert(!exact_out[p]&&output[p]!=23);
    mouse.x=630;mouse.y=470;desktop_pump();assert(exact_out[p]==0xff123456);
    current=3;live[3]=1;assert(!desktop_surface(&surface));memset(surface.back,99,(usize)surface.width*surface.height);desktop_present(surface.back,surface.width);
    struct DeskWindow over={.task=3};assert(!desktop_control(DESK_WINDOW,&over,sizeof(over)));
    current=1;desktop_pump();int covered=at.x+10>=over.x&&at.y+20>=over.y;assert(!covered||(!exact_out[p]&&output[p]==99));
    int selected=2;assert(!desktop_control(DESK_WINDOW_FOCUS,&selected,sizeof(selected)));desktop_pump();assert(exact_out[p]==0xff123456);
    desktop_release(3);live[3]=0;
    /* Screenshots show the nearest of the 256 colours. */
    u8* shot=malloc(640*480);struct ScreenCapture c={.size=sizeof(c),.version=SCREEN_CAPTURE_VERSION,.width=640,.height=480,.stride=640,.capacity=640*480,.pixels=shot};
    assert(!desktop_control(DESK_CAPTURE,&c,sizeof(c))&&shot[p]==23&&shot[p+642]==231);free(shot);
    /* The end of the window: nothing stays behind. */

    desktop_release(2);live[2]=0;desktop_pump();if(exact_out[p]||allocations!=base)fprintf(stderr,"left: %x, %d instead of %d, wide output %d\n",exact_out[p],allocations,base,bound_x);assert(!exact_out[p]&&allocations==base);
    int count=deep_presents;hotplug=1;desktop_pump();assert(deep_presents==count);
    /* A game over the whole screen: its picture up to the edges. A smaller one keeps the frame. */
    struct DeskChrome style={.enabled=1|DESK_CHROME_FRAME,.border=32,.inactive_border=33},none={0};
    current=1;desktop_pump();mouse.x=300;mouse.y=200;       /* not over a corner */
    for(int whole=1;whole>=0;whole--) {
        current=1;assert(!desktop_control(DESK_THEME,&style,sizeof(style)));
        current=2;live[2]=1;assert(!desktop_start(DESKTOP_CONNECT));size=(struct DeskRect){0,0,whole?640:600,whole?480:400};
        assert(!desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))&&!desktop_surface(&surface)&&!desktop_control(DESK_SURFACE32,&s,sizeof(s)));
        for(int i=0;i<size.w*size.h;i++)s.pixels[i]=0xff123456;
        part=(struct DeskRect){0,0,size.w,size.h};assert(!desktop_control(DESK_PRESENT32,&part,sizeof(part)));
        current=1;desktop_pump();at=(struct DeskWindow){.task=2};current=2;assert(!desktop_control(DESK_WINDOW,&at,sizeof(at))&&at.w==size.w&&at.h==size.h);
        int first=at.y*640+at.x,last=(at.y+at.h-1)*640+at.x+at.w-1,grip=last-640-2;
        if(whole)assert(!at.x&&!at.y&&exact_out[first]==0xff123456&&exact_out[last]==0xff123456&&exact_out[grip]==0xff123456);
        else assert(output[first]==32&&!exact_out[first]&&output[last]==32&&!exact_out[last]);
        desktop_release(2);live[2]=0;current=1;desktop_pump();
    }
    assert(!desktop_control(DESK_THEME,&none,sizeof(none)));
    /* The desktop grows while a window has exact colours. */
    current=2;live[2]=1;assert(!desktop_surface(&surface)&&surface.width==520&&!desktop_control(DESK_SURFACE32,&s,sizeof(s)));
    part=(struct DeskRect){0,0,520,380};assert(!desktop_control(DESK_PRESENT32,&part,sizeof(part)));
    current=1;desktop_pump();assert(allocations==base+4);wide=hotplug=1;desktop_pump();assert(allocations==base+4);
    desktop_release(2);live[2]=0;desktop_pump();wide=0;hotplug=1;assert(allocations==base);
    current=1;assert(!desktop_start(DESKTOP_STOP)&&!allocations);mouse=start;
    puts("PASS exact colours: window size, bounds, marker, overlap, pointer, screenshot, resizing, whole screen and release");
}
static void media_overlay_test(void) {
    current=1;live[1]=1;assert(!desktop_start(DESKTOP_START));
    struct GuiSurface original,surface;assert(!desktop_surface(&original));
    memset(original.back,42,640*480);desktop_present(original.back,640);
    u8* old=malloc(sizeof(output));u8* expected=malloc(sizeof(output));assert(old&&expected);
    memcpy(old,output,sizeof(output));int focus=desktop_start(DESKTOP_FOCUSED_TASK),base=allocations;
    desktop_input_key('P');
    for(u32 mask=1;mask<=3;mask++) {
        assert(desktop_media_wait(mask));assert(allocations==base+1);
        media_wait_draw8(expected,640,480,0,0,640,480,mask);assert(!memcmp(output,expected,sizeof(output)));
        int before=presents;desktop_input_key('!');desktop_pump();assert(presents==before);
        struct MouseState blocked;assert(!desktop_key()&&!desktop_mouse(&blocked)&&blocked.x==-1&&!blocked.buttons);
        assert(!desktop_surface(&surface)&&surface.back==original.back&&surface.front==original.front);
        assert(surface.back[123]==42&&surface.front[123]==42&&desktop_start(DESKTOP_FOCUSED_TASK)==focus);
    }
    assert(desktop_media_wait(0)&&allocations==base&&!memcmp(output,old,sizeof(output)));
    assert(desktop_key()=='P'&&!desktop_key());
    free(old);free(expected);assert(!desktop_start(DESKTOP_STOP)&&!allocations);
    puts("PASS desktop media overlay: SYS/DATA/both fullscreen notices, frozen composition, unchanged windows/focus and exact frame restoration");
}
static void dynamic_storage_test(void) {
    assert(!allocations&&!desktop_active());
    assert(!task_reserve(511));current=511;live[current]=1;
    struct GuiSurface surface;struct MouseState m;u16 cells[2000];
    fail_after=0;
    assert(!desktop_has_surface()&&!desktop_write('x')&&!desktop_clear());
    assert(desktop_key()==-1&&desktop_mouse(&m)==-1&&desktop_console_read(cells,2000)==-1);
    assert(!desktop_control(DESK_DETACH_CONSOLE,0,0)&&!desktop_start(DESKTOP_DISCONNECT));
    assert(!desktop_inherit(510,511)&&!task_data(510,TASK_DATA_DESKTOP));
    desktop_release(511);desktop_release(-1);desktop_release(2147483647);
    assert(desktop_inherit(capacity,511)==-1&&desktop_inherit(510,-1)==-1);
    assert(desktop_surface(&surface)==-1&&!allocations);
    int old_spawns=spawns;
    assert(desktop_start(DESKTOP_CONNECT)==-1&&spawns==old_spawns&&!allocations);
    fail_after=-1;spawn_fail=1;
    assert(desktop_start(DESKTOP_CONNECT)==-1&&!task_data(511,TASK_DATA_DESKTOP)&&!allocations);
    spawn_fail=0;fail_after=0;
    current=1;
    assert(desktop_start(DESKTOP_START)==-1&&!desktop_active()&&!allocations);
    fail_after=1;
    assert(desktop_start(DESKTOP_START)==-1&&!desktop_active()&&!allocations);
    fail_after=-1;fail_store=1;
    assert(desktop_start(DESKTOP_START)==-1&&!desktop_active()&&!allocations);
    fail_store=0;

    assert(!desktop_start(DESKTOP_START));
    void* owner_sidecar=task_data(1,TASK_DATA_DESKTOP);assert(owner_sidecar);
    int baseline=allocations;
    current=511;fail_after=0;
    assert(!desktop_key()&&!desktop_mouse(&m)&&m.x==-1&&m.y==-1&&!m.buttons);
    assert(!task_data(511,TASK_DATA_DESKTOP));
    assert(desktop_surface(&surface)==-1&&!task_data(511,TASK_DATA_DESKTOP)&&allocations==baseline);
    fail_after=1;
    assert(desktop_surface(&surface)==-1&&!task_data(511,TASK_DATA_DESKTOP)&&allocations==baseline);
    fail_after=0;
    assert(desktop_inherit(511,1)==-1&&!task_data(511,TASK_DATA_DESKTOP)&&allocations==baseline);
    fail_after=-1;assert(!desktop_inherit(511,1));
    void* child_sidecar=task_data(511,TASK_DATA_DESKTOP);assert(child_sidecar);
    baseline=allocations;fail_after=0;
    assert(desktop_surface(&surface)==-1&&task_data(511,TASK_DATA_DESKTOP)==child_sidecar&&allocations==baseline);
    fail_after=-1;desktop_release(511);baseline=allocations;
    current=510;
    for(int failure=0;failure<3;failure++) {
        fail_after=failure;
        assert(desktop_console_attach(511)==-1);
        assert(!task_data(510,TASK_DATA_DESKTOP)&&!task_data(511,TASK_DATA_DESKTOP)&&allocations==baseline);
    }
    fail_after=-1;assert(!desktop_console_attach(511));
    current=511;assert(desktop_write('A')==1);
    current=510;assert(!desktop_console_read(cells,2000)&&cells[0]==0x741);
    desktop_release(510);assert(!task_data(510,TASK_DATA_DESKTOP));
    current=511;assert(!desktop_write('B')&&!desktop_clear());
    current=510;assert(!desktop_console_attach(509));
    current=511;assert(!desktop_write('C')); /* Reused owner id cannot capture an old child. */
    desktop_release(509);desktop_release(510);desktop_release(511);
    assert(allocations==baseline);

    assert(!task_reserve(5000));assert(task_data(1,TASK_DATA_DESKTOP)==owner_sidecar);
    struct GuiSurface first={0};
    for(int id=2;id<=258;id++) {
        current=id;live[id]=1;assert(!desktop_surface(&surface));
        if(id==2)first=surface;
        desktop_present(surface.back,surface.width);
    }
    assert(desktop_start(DESKTOP_WINDOW_COUNT)==257);
    assert(desktop_start(DESKTOP_WINDOW_TASK_BASE+256)==258);
    current=2;assert(!desktop_surface(&surface)&&surface.front==first.front&&surface.back==first.back);
    void* stable=task_data(2,TASK_DATA_DESKTOP);
    current=5000;live[current]=1;assert(!desktop_surface(&surface));desktop_present(surface.back,surface.width);
    assert(desktop_start(DESKTOP_WINDOW_COUNT)==258);
    struct DeskWindow geometry={.task=5000};assert(!desktop_control(DESK_WINDOW,&geometry,sizeof(geometry)));
    int focused=5000;assert(!desktop_control(DESK_WINDOW_FOCUS,&focused,sizeof(focused)));
    assert(desktop_start(DESKTOP_FOCUSED_TASK)==5000);
    desktop_input_key('H');assert(desktop_key()=='H');
    struct DeskWindow entry={.task=0};int enumerated=0,last_task=-1;
    while(!desktop_control(DESK_WINDOW_LIST,&entry,sizeof(entry))){
        assert(entry.task>last_task);last_task=entry.task;enumerated++;entry.task++;
    }
    assert(enumerated==258&&last_task==5000);
    focused=-1;assert(desktop_control(DESK_WINDOW_FOCUS,&focused,sizeof(focused))==-1);
    focused=2147483647;assert(desktop_control(DESK_WINDOW_FOCUS,&focused,sizeof(focused))==-1);
    assert(desktop_control(DESK_WINDOW_FOCUS,0,sizeof(focused))==-1);
    assert(desktop_control(DESK_WINDOW_LIST,0,sizeof(entry))==-1);
    entry.task=-1;assert(desktop_control(DESK_WINDOW_LIST,&entry,sizeof(entry))==-1);
    entry.task=0;assert(desktop_control(DESK_WINDOW_LIST,&entry,sizeof(entry)-1)==-1);
    assert(desktop_start(DESKTOP_WINDOW_PID_BASE+0x1000)==-1);
    geometry.task=-1;assert(desktop_control(DESK_WINDOW,&geometry,sizeof(geometry))==-1);
    geometry.task=2147483647;assert(desktop_control(DESK_WINDOW,&geometry,sizeof(geometry))==-1);
    assert(task_data(2,TASK_DATA_DESKTOP)==stable);
    current=1;assert(!desktop_start(DESKTOP_FOCUS_TASK_BASE+200));desktop_input_key('Q');
    current=200;assert(desktop_key()=='Q');
    for(int id=2;id<=258;id+=2){desktop_release(id);live[id]=0;}
    assert(desktop_start(DESKTOP_WINDOW_COUNT)==129);
    current=1;desktop_pump();
    for(int id=3;id<=258;id+=2){desktop_release(id);live[id]=0;}
    desktop_release(5000);live[5000]=0;
    assert(desktop_start(DESKTOP_WINDOW_COUNT)==0);
    current=1;assert(!desktop_start(DESKTOP_STOP)&&!allocations);

    current=511;live[511]=1;spawn_grow=1;
    assert(desktop_start(DESKTOP_CONNECT)==1);spawn_grow=0;
    assert(!desktop_start(DESKTOP_DISCONNECT)&&!allocations);
    current=1;assert(!desktop_start(DESKTOP_START)&&!desktop_start(DESKTOP_STOP)&&!allocations);
    for(int id=0;id<capacity;id++)assert(!task_data(id,TASK_DATA_DESKTOP));
}
static void pointer_lock_test(void) {
    int on=1,off=0;struct DeskPointer p;struct GuiSurface surface;struct MouseState start=mouse;
    current=2;live[2]=1;assert(desktop_control(DESK_POINTER_LOCK,&on,sizeof(on))==-1);
    current=1;assert(!desktop_start(DESKTOP_START));assert(desktop_control(DESK_POINTER_LOCK,&on,sizeof(on))==-1); /* never the desktop itself */
    current=2;assert(!desktop_surface(&surface));memset(surface.back,42,(usize)surface.width*surface.height);desktop_present(surface.back,surface.width);
    current=1;desktop_pump();
    current=2;assert(desktop_control(DESK_POINTER_READ,&p,sizeof(p))==-1);
    assert(desktop_control(DESK_POINTER_LOCK,&on,1)==-1&&desktop_control(DESK_POINTER_LOCK,0,sizeof(on))==-1);
    assert(!desktop_control(DESK_POINTER_LOCK,&on,sizeof(on)));
    current=1;desktop_pump();int stopped=desktop_debug[4];
    mouse.x=639;mouse.dx=900;mouse.dy=-700;mouse.buttons=1;desktop_pump(); /* further than the screen is wide */
    mouse.dx=5;mouse.dy=6;mouse.buttons=0;desktop_pump();assert(desktop_debug[4]==(u32)stopped);
    current=2;assert(!desktop_control(DESK_POINTER_READ,&p,sizeof(p))&&p.dx==905&&p.dy==-694&&p.buttons==1);
    assert(!desktop_control(DESK_POINTER_READ,&p,sizeof(p))&&!p.dx&&!p.dy&&!p.buttons);
    /* Another window in front: the pointer is free, and locked again when the first returns. */
    current=3;live[3]=1;assert(!desktop_surface(&surface));desktop_present(surface.back,surface.width);
    current=1;desktop_pump();
    current=3;assert(desktop_control(DESK_POINTER_READ,&p,sizeof(p))==-1&&desktop_control(DESK_POINTER_LOCK,&off,sizeof(off))==-1);
    current=2;assert(desktop_control(DESK_POINTER_READ,&p,sizeof(p))==-1);
    current=1;mouse.x=100;mouse.y=100;desktop_pump();assert(desktop_debug[4]!=(u32)stopped);
    desktop_release(3);live[3]=0;current=2;assert(!desktop_control(DESK_POINTER_READ,&p,sizeof(p)));
    assert(!desktop_control(DESK_POINTER_LOCK,&off,sizeof(off))&&desktop_control(DESK_POINTER_READ,&p,sizeof(p))==-1);
    assert(!desktop_control(DESK_POINTER_LOCK,&on,sizeof(on)));desktop_release(2);assert(!desktop_surface(&surface));desktop_present(surface.back,surface.width);
    assert(desktop_control(DESK_POINTER_READ,&p,sizeof(p))==-1); /* a new task with the same number has no lock */
    desktop_release(2);live[2]=0;mouse=start;current=1;assert(!desktop_start(DESKTOP_STOP)&&!allocations);
    puts("PASS locked pointer: only the focused window, movement past the edges, buttons, focus changes and release");
}
static void focus_diagnostic_test(void) {
    assert(!desktop_focus_cells&&!allocations);
    current=1;assert(!desktop_start(DESKTOP_START));
    struct GuiSurface surface;
    current=5000;live[5000]=1;assert(!desktop_surface(&surface));desktop_present(surface.back,surface.width);
    assert(!desktop_console_attach(5001));live[5001]=1;
    current=5001;assert(desktop_write('X')==1);
    current=1;desktop_pump();
    assert(desktop_debug[5]==5000&&desktop_focus_cells);
    usize original=desktop_focus_cells;
    assert(((const u16*)original)[0]==0x758);
    desktop_pump();assert(desktop_focus_cells==original); /* Also refreshed without dirty pixels. */
    current=2;live[2]=1;assert(!desktop_surface(&surface));desktop_present(surface.back,surface.width);
    current=1;desktop_pump();assert(desktop_debug[5]==2&&!desktop_focus_cells);
    int selected=5000;assert(!desktop_control(DESK_WINDOW_FOCUS,&selected,sizeof(selected)));
    desktop_pump();assert(desktop_focus_cells==original);
    current=5001;assert(desktop_write('Y')==1);
    assert(((const u16*)desktop_focus_cells)[1]==0x759);
    desktop_release(5000);live[5000]=0;assert(!desktop_focus_cells);
    assert(!desktop_write('Z')); /* No stale console reference after owner release. */
    current=1;desktop_pump();assert(desktop_debug[5]==2&&!desktop_focus_cells);
    desktop_release(5001);live[5001]=0;desktop_release(2);live[2]=0;
    assert(!desktop_start(DESKTOP_STOP)&&!desktop_focus_cells&&!allocations);
    assert(!desktop_start(DESKTOP_START)&&!desktop_focus_cells);
    assert(!desktop_console_attach(3));current=3;live[3]=1;assert(desktop_write('R')==1);
    current=1;desktop_pump();assert(desktop_focus_cells&&((const u16*)desktop_focus_cells)[0]==0x752);
    desktop_release(3);live[3]=0;
    assert(!desktop_start(DESKTOP_STOP)&&!desktop_focus_cells&&!allocations);
}
int main(void) {
    struct ClipboardData clipboard={0};
    assert(desktop_control(DESK_CLIPBOARD_GET,&clipboard,sizeof(clipboard))==CLIPBOARD_DENIED);
    assert(desktop_control(DESK_CLIPBOARD_GET,&clipboard,sizeof(clipboard)-1)==CLIPBOARD_INVALID);
    for(int iteration=0;iteration<20;iteration++) {
        current=1;live[1]=1;
        assert(desktop_start(DESKTOP_EXIT_PENDING)==0);
        assert(desktop_start(DESKTOP_START)==0);
        struct GuiSurface main,child;
        assert(desktop_surface(&main)==0);
        desktop_present(main.back,main.width);
        desktop_inherit(2,1);live[2]=1;current=2;
        assert(desktop_surface(&child)==0);
        assert(child.back!=main.back&&child.width==520);
        memset(child.back,252,child.width*child.height);
        desktop_region(70,60,380,260);
        int old_presents=presents;
        desktop_present(child.back,child.width);
        assert(presents==old_presents); /* A client cannot scan out or draw a cursor. */
        current=1;desktop_pump();assert(presents>old_presents);
        assert(output[54*640+66]==252&&output[54*640+65]==17);
        assert(output[54*640+446]==17); /* No surrounding 520x380 canvas. */
        mouse=(struct MouseState){76,59,0,0,1};desktop_pump();
        mouse.x+=30;mouse.y+=20;desktop_pump();mouse.buttons=0;desktop_pump();
        assert(output[54*640+66]==17&&output[74*640+96]==252);
        current=2;struct MouseState relative;desktop_mouse(&relative);
        assert(relative.x==80&&relative.y==65);
        /* Corner resizing keeps the app's buffers valid and inverse-maps input. */
        current=1;mouse=(struct MouseState){474,332,0,0,1};desktop_pump();
        mouse.x=600;mouse.y=400;desktop_pump();mouse.buttons=0;desktop_pump();
        assert(output[200*640+500]==252);
        current=2;struct GuiSurface resized;assert(!desktop_surface(&resized));
        assert(resized.back==child.back&&resized.width==child.width);
        desktop_region(70,60,380,260); /* App redraw must not undo WM resize. */
        desktop_mouse(&relative);assert(relative.x>=70&&relative.x<450&&relative.y>=60&&relative.y<320);
        desktop_inherit(3,2);live[3]=1;
        assert(desktop_console_attach(3)==0);
        current=3;assert(desktop_write('A')==1);
        current=2;u16 cells[2000];assert(desktop_console_read(cells,2000)==0&&cells[0]==0x741);
        /* Nested text command has no surface but belongs to this desktop. */
        desktop_inherit(4,3);live[4]=1;current=4;
        struct GuiSurface gui_child;assert(!desktop_surface(&gui_child));
        current=1;assert(!desktop_start(DESKTOP_FOCUS_TASK_BASE+2));desktop_input_key('Z');
        current=3;assert(desktop_key()=='Z'); /* GUI child must not capture console input. */
        current=4;
        assert(desktop_start(DESKTOP_REQUEST_TEXT)==0);
        assert(desktop_start(DESKTOP_EXIT_PENDING)==1);
        assert(desktop_key()==27);
        current=1;assert(desktop_start(DESKTOP_STOP)==-2);assert(desktop_key()!=27);
        current=0;assert(desktop_start(DESKTOP_REQUEST_TEXT)==-1);
        current=4;desktop_release(4);live[4]=0;
        current=3;assert(desktop_key()==27);desktop_release(3);live[3]=0;
        current=2;assert(desktop_key()==27);desktop_release(2);live[2]=0;
        current=1;assert(desktop_start(DESKTOP_STOP)==0);
        assert(!desktop_active()&&!desktop_start(DESKTOP_EXIT_PENDING));
        assert(allocations==0);
    }
    /* Concurrent connection requests reserve one manager, even before it runs. */
    current=2;live[2]=1;assert(desktop_start(DESKTOP_CONNECT)==1);
    current=3;live[3]=1;assert(desktop_start(DESKTOP_CONNECT)==1&&spawns==1);
    current=1;assert(desktop_start(DESKTOP_START)==0);
    assert(desktop_start(DESKTOP_CLIENTS)==2);
    current=2;assert(desktop_start(DESKTOP_CONNECT)==0);
    struct GuiSurface client;assert(!desktop_surface(&client));
    assert(!desktop_start(DESKTOP_DISCONNECT));
    current=3;assert(desktop_start(DESKTOP_DISCONNECT)==0);
    current=1;assert(!desktop_start(DESKTOP_CLIENTS));assert(!desktop_start(DESKTOP_STOP));
    assert(allocations==0);
    /* A manager that exits during startup does not strand the next attempt. */
    current=2;assert(desktop_start(DESKTOP_CONNECT)==1);live[1]=0;
    assert(desktop_start(DESKTOP_CONNECT)==-1);
    assert(desktop_start(DESKTOP_CONNECT)==1&&spawns==3);
    assert(desktop_start(DESKTOP_DISCONNECT)==0);
    current=1;assert(!desktop_start(DESKTOP_START));assert(!desktop_start(DESKTOP_STOP));
    current=1;assert(!desktop_start(DESKTOP_START));
    struct GuiSurface before,after;assert(!desktop_surface(&before));
    desktop_present(before.back,before.width);
    wide=hotplug=1;desktop_pump();assert(canvas_ready&&bound_x==1279&&bound_y==719);
    assert(!desktop_surface(&after)&&after.back==before.back&&after.front==before.front);
    int stable_w,stable_h;assert(desktop_dimensions(&stable_w,&stable_h)&&stable_w==640&&stable_h==480);
    desktop_present(before.back,before.width); /* no stale-pointer reads during canvas growth */
    wide=0;hotplug=1;desktop_pump();assert(bound_x==639&&bound_y==479);
    assert(!desktop_start(DESKTOP_STOP)&&!allocations);
    current=1;assert(!desktop_start(DESKTOP_START));
    current=2;live[2]=1;assert(!desktop_start(DESKTOP_SHELL));
    assert(!desktop_surface(&client));desktop_present(client.back,client.width);
    current=3;live[3]=1;assert(desktop_start(DESKTOP_SHELL)==-1);
    assert(!desktop_surface(&client));desktop_present(client.back,client.width);
    current=1;desktop_pump();assert(desktop_start(DESKTOP_WINDOW_COUNT)==1);
    struct TrayItem item={0};strcpy(item.key,"test.app");strcpy(item.label,"Test popup");
    current=3;assert(!desktop_control(TRAY_PUT,&item,sizeof(item))&&item.id);
    u32 saved_id=item.id;u8 pixels[64];memset(pixels,42,sizeof(pixels));
    struct TrayPopup popup={item.id,8,8,pixels};assert(!desktop_control(TRAY_POPUP,&popup,sizeof(popup)));
    current=2;assert(desktop_control(TRAY_REMOVE,&item.id,sizeof(item.id))<0);
    struct TrayEvent event={item.id,TRAY_OPEN,0,0};assert(!desktop_control(TRAY_SEND,&event,sizeof(event)));
    struct DeskRegions regions={.count=2,.rects={{0,0,640,36},{500,100,140,140}}};
    assert(!desktop_control(DESK_REGIONS,&regions,sizeof(regions)));
    memset(pixels,0,sizeof(pixels));assert(!desktop_control(TRAY_PIXELS,&popup,sizeof(popup))&&pixels[63]==42);
    regions.rects[0].w=999999;assert(desktop_control(DESK_REGIONS,&regions,sizeof(regions))<0);
    current=3;assert(desktop_control(TRAY_EVENT,&event,sizeof(event))==1&&event.type==TRAY_OPEN);
    assert(!desktop_control(TRAY_EVENT,&event,sizeof(event)));
    struct DeskWindow geometry={.task=3};assert(!desktop_control(DESK_WINDOW,&geometry,sizeof(geometry))&&geometry.w>0);
    /* Glass must reveal app pixels, not a fake wallpaper-colored gradient. */
    struct GuiSurface app_surface,shell_surface;assert(!desktop_surface(&app_surface));
    memset(app_surface.back,196,app_surface.width*app_surface.height);desktop_present(app_surface.back,app_surface.width);
    current=2;assert(!desktop_surface(&shell_surface));
    memset(shell_surface.back,17,shell_surface.width*shell_surface.height);
    struct DeskGlass glass={.count=1,.style={0x8001,74,25,117,66},.rects={{0,80,640,36}},.background=shell_surface.back,.stride=640};
    assert(!desktop_control(DESK_GLASS,&glass,sizeof(glass)));
    glass.rects[0].w=641;assert(desktop_control(DESK_GLASS,&glass,sizeof(glass))<0);glass.rects[0].w=640;
    for(int y=80;y<116;y++)memset(shell_surface.back+y*640,255,640);
    regions.count=1;regions.rects[0]=glass.rects[0];assert(!desktop_control(DESK_REGIONS,&regions,sizeof(regions)));
    desktop_present(shell_surface.back,640);current=1;mouse=(struct MouseState){600,440,0,0,0};desktop_pump();
    assert(output[90*640+20]==desk_blend(74,17,128));
    assert(output[90*640+100]==desk_blend(74,196,128));
    current=3;assert(desktop_control(DESK_GLASS,&glass,sizeof(glass))<0);
    current=1;assert(!desktop_start(DESKTOP_FOCUS_TASK_BASE+3));
    mouse=(struct MouseState){100,90,0,0,2};desktop_pump();
    assert(desktop_start(DESKTOP_FOCUSED_TASK)==2); /* Right-click activates shell too. */
    mouse.buttons=0;desktop_pump();
    current=1;
    assert(desktop_start(DESKTOP_WINDOW_TASK_BASE)==3);
    assert(!desktop_start(DESKTOP_FOCUS_TASK_BASE+2));assert(desktop_start(DESKTOP_FOCUSED_TASK)==2);
    current=2;assert(!desktop_start(DESKTOP_REQUEST_TEXT));
    current=3;assert(desktop_key()==27);desktop_release(3);live[3]=0;
    current=2;event.id=saved_id;assert(desktop_control(TRAY_SEND,&event,sizeof(event))<0);
    current=2;desktop_release(2);live[2]=0;
    current=1;assert(!desktop_start(DESKTOP_STOP)&&!allocations);
    assert(presents>=40);dynamic_storage_test();deep_test();pointer_lock_test();focus_diagnostic_test();media_overlay_test();
    puts("PASS desktop: sessions, 257 windows, full-ID operations, stable storage, OOM and console diagnostic lifetime");
}
