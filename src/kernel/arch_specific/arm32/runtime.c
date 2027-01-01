#include "platform.h"
#include "fs_dispatch.h"
#include "kernel_api.h"
#include "fat32.h"
#include "terminal.h"
#include "textdisp.h"
#include "display_surface.h"
#include "desktop.h"
#include "monitors.h"
#include "task.h"
#include "users.h"
#include "ipc.h"
#include "volume.h"
#include "process.h"
#include "app_cpu.h"
#include "net_dispatch.h"
#include "audio.h"
#include "usb_hid_host.h"
#include "../../core/media_wait/media_wait.h"
#include "../../core/kernel_api/random.h"

void* memset(void* dest,int c,usize n){u8* p=dest;while(n--)*p++=(u8)c;return dest;}
void* memcpy(void* dest,const void* src,usize n){u8* d=dest;const u8* s=src;while(n--)*d++=*s++;return dest;}
void __aeabi_memclr4(void* p,usize n){memset(p,0,n);}
void __aeabi_memclr8(void* p,usize n){memset(p,0,n);}
void __aeabi_memclr(void* p,usize n){memset(p,0,n);}
void __aeabi_memcpy(void* d,const void* s,usize n){memcpy(d,s,n);}
void __aeabi_memcpy4(void* d,const void* s,usize n){memcpy(d,s,n);}
void __aeabi_memcpy8(void* d,const void* s,usize n){memcpy(d,s,n);}
void __aeabi_memset(void* d,usize n,int c){memset(d,c,n);}
void __aeabi_memset4(void* d,usize n,int c){memset(d,c,n);}

struct Block {usize size;struct Block* next;u32 free;int owner_pid;};
static struct Block* heap;
static usize heap_bytes;
void arm_runtime_init(u32 base,u32 ram_size,u32 heap_start) {
    /* Leave the kernel, DTB and bootstrap stack out of the allocator. */
    u32 end=base+ram_size;
    heap=(struct Block*)(usize)heap_start;
    heap_bytes=end-heap_start;
    *heap=(struct Block){end-(usize)heap-sizeof(*heap),0,1,-1};
}
/* The blocks from here on are RAM above 4 GiB, behind a used block that keeps
   them apart from the ordinary memory. */
static struct Block* heap_more;
void arm_runtime_more(u32 base,u32 size) {
    struct Block *first=(struct Block*)(usize)base,*last=heap;
    first[1]=(struct Block){size-2*sizeof(*first),0,1,-1};
    first[0]=(struct Block){0,first+1,0,-1};
    while(last->next)last=last->next;
    last->next=first;heap_more=first;heap_bytes+=size;
}
static void* allocate(struct Block* b,struct Block* end,usize size) {
    if(!size||size>0xFFFFFF00U)return 0;
    size=(size+15)&~15U;
    for(;b&&b!=end;b=b->next)if(b->free&&b->size>=size) {
        if(b->size>=size+sizeof(*b)+16) {
            struct Block* next=(struct Block*)((u8*)(b+1)+size);
            *next=(struct Block){b->size-size-sizeof(*b),b->next,1,-1};b->next=next;b->size=size;
        }
        b->free=0;b->owner_pid=-1;return b+1;
    }
    return 0;
}
void* kernel_api_mem_alloc(usize size){return allocate(heap,heap_more,size);}
/* One heap here: applications are not isolated from the kernel. */
void* kernel_api_image_alloc(usize size){return kernel_api_mem_alloc(size);}
void* kernel_api_user_mem_alloc(usize size) {
    void* p=size>=0x100000U&&heap_more?allocate(heap_more,0,size):0;
    return p?p:kernel_api_mem_alloc(size);
}
void kernel_api_mem_free(void* p) {
    if(!p)return;
    for(struct Block* b=heap;b;b=b->next)if(b+1==p){b->free=1;b->owner_pid=-1;break;}
    for(struct Block* b=heap;b&&b->next;) {
        if(b->free&&b->next->free){b->size+=sizeof(*b)+b->next->size;b->next=b->next->next;}
        else b=b->next;
    }
}
static void* resize(void* p,usize size) {
    if(!p)return kernel_api_user_mem_alloc(size);
    if(!size){kernel_api_mem_free(p);return 0;}
    for(struct Block* b=heap;b;b=b->next)if(b+1==p&&!b->free) {
        if(size<=b->size)return p;
        void* out=kernel_api_user_mem_alloc(size);if(!out)return 0;
        ((struct Block*)out-1)->owner_pid=b->owner_pid;
        memcpy(out,p,b->size);kernel_api_mem_free(p);return out;
    }
    return 0;
}

usize kernel_api_allocation_size(void* pointer) {
    for(struct Block* b=heap;b;b=b->next)if(b+1==pointer&&!b->free)return b->size;
    return 0;
}
void kernel_api_owned_usage(int pid,struct ProcessUsage* out) {
    for(struct Block* b=heap;b;b=b->next)if(!b->free&&b->owner_pid==pid) {
        out->heap_owned_bytes+=b->size;out->heap_allocations++;
    }
}
void kernel_api_mem_release_owner(int pid) {
    if(pid<=0)return;
    for(struct Block* b=heap;b;b=b->next)if(!b->free&&b->owner_pid==pid){b->free=1;b->owner_pid=-1;}
    for(struct Block* b=heap;b&&b->next;) {
        if(b->free&&b->next->free){b->size+=sizeof(*b)+b->next->size;b->next=b->next->next;}else b=b->next;
    }
}
void* kernel_api_user_alloc(usize size) {
    void* p=kernel_api_user_mem_alloc(size);
    if(p&&task_in_user_api())((struct Block*)p-1)->owner_pid=arm_pid();
    return p;
}
void* kernel_api_user_realloc(void* pointer,usize size) {
    return pointer?resize(pointer,size):kernel_api_user_alloc(size);
}
void kernel_api_user_free(void* pointer) {kernel_api_mem_free(pointer);}

static struct DisplaySurface* surface;
static display_present_fn present;
static char (*input_char)(void);
static int (*input_mouse)(struct MouseState*);
static void (*input_bounds)(int,int);
static int (*input_capture)(int);
static int (*input_event)(struct KeyboardEvent*);
static int (*input_state)(u8*,usize,u32*);
static int input_owner=-1;
static u8 font[8192];
static u8 gui_font[2048];
static u32 palette[256];
static int video_mode,dirty;
static volatile u32* rtc;
static void cooperate(void);
static void halt(void){arm_boot_stage|=0x80000000;for(;;)arm_board_idle();}
void arm_display_init(const struct ArmDevices* devices) {
    int h=kernel_api_lib_open(arm_display_path);
    u32 (*version)(void)=kernel_api_lib_get_export(h,"display_surface_api");
    int (*init)(u32)=kernel_api_lib_get_export(h,"display_init");
    struct DisplaySurface* (*get_surface)(void)=kernel_api_lib_get_export(h,"display_surface");
    present=kernel_api_lib_get_export(h,"display_present");
    arm_boot_stage=31;
    if(!version||version()!=DISPLAY_SURFACE_ABI||!init||!get_surface||!present||init(devices->gpu))halt();
    surface=get_surface();
    usize got=0;arm_boot_stage=32;
    if(fat32_read_file("/SDOS/FONTS/TEXT.FNT",font,sizeof(font),&got)||got!=sizeof(font))halt();
    if(fat32_read_file("/SDOS/FONTS/GUI.FNT",gui_font,sizeof(gui_font),&got)||got!=sizeof(gui_font))halt();
    h=kernel_api_lib_open("/SDOS/DRIVERS/TEXTDISP/DISPADAP.LIB");
    int (*bind)(const struct DisplaySurface*,display_present_fn,const u8*)=kernel_api_lib_get_export(h,"textdisp_bind");
    arm_boot_stage=33;
    if(!bind||bind(surface,present,font))halt();
    textdisp_refresh();
    h=kernel_api_lib_open(arm_input_path);
    init=kernel_api_lib_get_export(h,"input_init");input_char=kernel_api_lib_get_export(h,"input_read_char");
    input_mouse=kernel_api_lib_get_export(h,"input_mouse_state");input_bounds=kernel_api_lib_get_export(h,"input_set_bounds");
    input_capture=kernel_api_lib_get_export(h,"input_capture");
    input_event=kernel_api_lib_get_export(h,"input_read_event");input_state=kernel_api_lib_get_export(h,"input_get_state");
    arm_boot_stage=34;
    if(arm_usb_host_path) {
        int (*bind_usb)(const struct UsbHidHost*)=kernel_api_lib_get_export(h,"input_bind_usb");
        int usb=kernel_api_lib_open(arm_usb_host_path);
        const struct UsbHidHost* (*get_host)(void)=kernel_api_lib_get_export(usb,"usb_hid_host");
        if(!bind_usb||!get_host||bind_usb(get_host())){terminal_print("USB input driver binding failed.\n");halt();}
    }
    int keyboard=0;
    if(init&&input_char)for(u32 i=0;i<devices->input_count;i++)if(init(devices->input[i])==0)keyboard=1;
    if(!keyboard) {terminal_print("Board input initialization failed.\n");halt();}
    rtc=(volatile u32*)(usize)devices->rtc;
    static const u32 colors[16]={0,0xaa,0xaa00,0xaaaa,0xaa0000,0xaa00aa,0xaa5500,0xaaaaaa,
        0x555555,0x5555ff,0x55ff55,0x55ffff,0xff5555,0xff55ff,0xffff55,0xffffff};
    for(u32 i=0;i<16;i++)palette[i]=colors[i];
    for(u32 i=16;i<232;i++){u32 n=i-16;palette[i]=((n/36)*51<<16)|(((n/6)%6)*51<<8)|((n%6)*51);}
    for(u32 i=232;i<256;i++){u32 n=8+(i-232)*10;palette[i]=n*0x010101;}
    if(devices->net) {
        h=kernel_api_lib_open("/SDOS/DRIVERS/ETHERNET/VIRTIO.LIB");
        int (*bind)(u32)=kernel_api_lib_get_export(h,"net_device_bind");
        const struct NetDriverApi* (*get)(void)=kernel_api_lib_get_export(h,"net_driver");
        if(bind&&get&&!bind(devices->net)){
            const struct NetUdpDriverApi* (*get_udp)(void)=kernel_api_lib_get_export(h,"net_udp_driver");
            const struct NetTcpDriverApi* (*get_tcp)(void)=kernel_api_lib_get_export(h,"net_tcp_api");
            const struct NetRouteApi* (*get_route)(void)=kernel_api_lib_get_export(h,"net_route_api");
            const struct NetPortDriverApi* (*get_port)(void)=kernel_api_lib_get_export(h,"net_port_api");
            if(net_port_register("/SDOS/DRIVERS/ETHERNET/VIRTIO.LIB",get(),get_udp?get_udp():0,
                get_tcp?get_tcp():0,get_route?get_route():0,get_port?get_port():0)<0)
                terminal_print("Ethernet port registration failed.\n");
        }
    }
    if(devices->sound) {
        h=kernel_api_lib_open("/SDOS/DRIVERS/AUDIO/VIRTIO.LIB");
        int (*bind)(u32)=kernel_api_lib_get_export(h,"audio_bind_device");
        if(bind)bind(devices->sound);
    }
    kernel_api_audio_refresh();
}
static void flush_video(void){if(dirty){present(0,0,surface->width,surface->height);dirty=0;}}
static char read_nonblock(void){cooperate();if(desktop_active())return (char)desktop_key();return input_char?input_char():0;}
static char read_char(void){char c;while(!(c=read_nonblock()))sdos_cpu_relax();return c;}
static int set_mode_ex(int mode,int w,int h) {
    if(desktop_active())return mode==VIDEO_MODE_TEXT?desktop_start(DESKTOP_REQUEST_TEXT):0;
    if(mode==VIDEO_MODE_TEXT){video_mode=mode;dirty=0;return textdisp_set_active("DISPADAP");}
    if(mode!=VIDEO_MODE_GFX_320X200X256||w!=640||h!=480)return -1;
    video_mode=mode;terminal_set_text_backend(0);return 0;
}
static int set_mode(int mode){return set_mode_ex(mode,640,480);}
int desktop_physical_info(struct VideoInfo* out){if(!out)return -1;*out=(struct VideoInfo){video_mode,640,480,32,VIDEO_BACKEND_FRAMEBUFFER};return 0;}
int desktop_physical_mode(int width,int height){return width==640&&height==480?0:-1;}
int kernel_api_video_get_info(struct VideoInfo* out){int rc=desktop_physical_info(out);if(!rc)desktop_dimensions(&out->width,&out->height);return rc;}
static void pixel(int x,int y,u8 color) {
    if(!video_mode||x<0||y<0||x>=(int)surface->width||y>=(int)surface->height)return;
    ((u32*)((u8*)surface->pixels+y*surface->pitch))[x]=palette[color];dirty=1;
}
static void rect(int x,int y,int w,int h,u8 color) {
    if(w<=0||h<=0||w>65536||h>65536)return;
    int endx=x+w,endy=y+h;if(x<0)x=0;if(y<0)y=0;
    if(endx>640)endx=640;if(endy>480)endy=480;
    for(int j=y;j<endy;j++)for(int i=x;i<endx;i++)pixel(i,j,color);
}
static void clear_video(u8 color){rect(0,0,640,480,color);}
static void draw_text(int x,int y,u8 color,const char* text) {
    for(;*text;text++,x+=8)for(int r=0;r<16;r++)for(int c=0;c<8;c++)
        if(font[(u8)*text*32+r]&(128>>c))pixel(x+c,y+r,color);
}
static void blit(const u8* pixels,int stride,int x,int y,int w,int h) {
    if(!pixels||!video_mode||stride<640||w<=0||h<=0||x<0||y<0||x>=640||y>=480)return;
    if(w>640-x)w=640-x;if(h>480-y)h=480-y;
    for(int row=y;row<y+h;row++) {
        u32* dest=(u32*)((u8*)surface->pixels+row*surface->pitch);
        for(int col=x;col<x+w;col++)dest[col]=palette[pixels[row*stride+col]];
    }
    (void)present((u32)x,(u32)y,(u32)w,(u32)h);
}
void desktop_raw_blit(const u8* p,int stride,int x,int y,int w,int h){blit(p,stride,x,y,w,h);}
int desktop_raw_deep(void){return 0;}
void desktop_raw_blit32(const u8* p,const u32* deep,int stride,int x,int y,int w,int h){(void)deep;blit(p,stride,x,y,w,h);}
int desktop_raw_mouse(struct MouseState* out) {
    if(desktop_active()&&input_char)for(int i=0;i<128;i++){char c=input_char();if(!c)break;desktop_input_key(c);}
    return input_mouse?input_mouse(out):-1;
}
void kernel_api_mouse_set_bounds(int x,int y){if(!desktop_active()&&input_bounds)input_bounds(x,y);}
void desktop_raw_mouse_bounds(int x,int y){if(input_bounds)input_bounds(x,y);}
static int mouse_state(struct MouseState* out){return desktop_active()?desktop_mouse(out):desktop_raw_mouse(out);}
void arm_input_release(int pid){if(input_owner==pid){if(input_capture)input_capture(0);input_owner=-1;}}
static int capture_keys(int enabled) {
    if(!input_capture||(input_owner!=-1&&input_owner!=arm_pid()))return -1;
    if(input_capture(enabled))return -1;input_owner=enabled?arm_pid():-1;return 0;
}
static int key_event(struct KeyboardEvent* event){return input_event&&input_owner==arm_pid()?input_event(event):-1;}
static int key_state(u8* held,usize n,u32* mods){return input_state&&input_owner==arm_pid()?input_state(held,n,mods):-1;}
static void window_present(const u8* p,int stride){desktop_present(p,stride);cooperate();}
static void blit_frame(const u8* p,int stride){blit(p,stride,0,0,640,480);}
static const void* font_data(int kind,usize* size) {
    if(kind!=FONT_KIND_TEXT&&kind!=FONT_KIND_GUI){if(size)*size=0;return 0;}
    if(size)*size=kind==FONT_KIND_TEXT?sizeof(font):sizeof(gui_font);
    return kind==FONT_KIND_TEXT?font:gui_font;
}
static void put_char(char c){if(!arm_capture_char(c)&&!desktop_write(c))terminal_put_char(c);}
static void print(const char* text) {
    if(!text||!*text)return;
    if(arm_capturing()){while(*text)arm_capture_char(*text++);return;}
    if(!desktop_write(*text)){terminal_print(text);return;}
    while(*++text)desktop_write(*text);
}
static void clear(void){if(!arm_capturing()&&!desktop_clear())terminal_clear();}

static int leap(u32 year){return !(year%4)&&(year%100||!(year%400));}
static u32 month_days(u32 year,u32 month) {
    static const u8 days[12]={31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month-1]+(month==2&&leap(year));
}
static int rtc_get(struct RtcDateTime* out) {
    if(!rtc||!out)return -1;
    u32 sec=rtc[0],days=sec/86400,year=1970,month=1;
    sec%=86400;
    while(days>=(u32)(365+leap(year))){days-=365+leap(year);year++;}
    while(days>=month_days(year,month)){days-=month_days(year,month);month++;}
    if(year<2000||year>2099)return -1;
    *out=(struct RtcDateTime){(u8)(year-2000),(u8)month,(u8)(days+1),(u8)(sec/3600),(u8)((sec/60)%60),(u8)(sec%60)};return 0;
}
static int rtc_set(const struct RtcDateTime* in) {
    if(!rtc||!in||in->year>99||!in->month||in->month>12||!in->day||in->day>month_days(2000+in->year,in->month)||in->hour>23||in->minute>59||in->second>59)return -1;
    u32 days=0;for(u32 y=1970;y<2000U+in->year;y++)days+=365+leap(y);
    for(u32 m=1;m<in->month;m++)days+=month_days(2000+in->year,m);
    rtc[2]=(days+in->day-1)*86400+in->hour*3600+in->minute*60+in->second;return 0;
}
static u32 uptime_ms(void) {
    return arm_board_uptime();
}
int kernel_api_system_usage(struct SystemUsage* out,usize size) {
    /* Programs from before the last field was added pass a smaller size. */
    if(!out||size<__builtin_offsetof(struct SystemUsage,processors))return -1;
    struct SystemUsage usage={0};usage.heap_total=heap_bytes;
    for(struct Block* b=heap;b;b=b->next) {
        usage.heap_metadata+=sizeof(*b);
        if(b->free){usage.heap_free+=b->size;if(b->size>usage.heap_largest_free)usage.heap_largest_free=b->size;}
        else {usage.heap_used+=b->size;usage.allocations++;}
    }
    for(int i=1;i<task_capacity();i++)if(task_live(i))usage.process_count++;
    usage.process_capacity=task_capacity()-1;
    usage.uptime_ms=uptime_ms();usage.scheduler_ticks=task_ticks();usage.preemptions=task_preemptions();
    usage.processors=1;
    if(size>=sizeof(usage)){*out=usage;return 0;}
    for(usize i=0;i<__builtin_offsetof(struct SystemUsage,processors);i++)((u8*)out)[i]=((const u8*)&usage)[i];
    return 0;
}
static usize display_count(void){return surface?1:0;}
static int display_info(usize index,struct DisplayAdapterInfo* out) {
    if(index||!out)return -1;
    *out=(struct DisplayAdapterInfo){0};
    for(usize i=0;arm_display_name[i]&&i+1<sizeof(out->name);i++)out->name[i]=arm_display_name[i];
    for(usize i=0;arm_display_path[i]&&i+1<sizeof(out->driver_path);i++)out->driver_path[i]=arm_display_path[i];
    out->available=1;out->active=1;return 0;
}
static int same(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int select_display(const char* name){return name&&same(name,arm_display_name)?0:-1;}
static int fs_read(const char* path,void* data,usize max,usize* got) {
    if(path&&(same(path,"/dev/zero")||same(path,"/dev/urandom"))) {
        if(max&&!data)return -1;
        if(same(path,"/dev/zero"))memset(data,0,max);else random_bytes(data,max);
        if(got)*got=max;return 0;
    }
    return fat32_read_file(path,data,max,got);
}
static int lib_open(const char* path){return kernel_api_lib_open_owned(path,arm_pid());}
static int run(const char* path){return arm_run(path,"");}
/* No rings on arm32. */
int kernel_api_lib_checked(const char* path,int handle){
    if(handle<=0||users_run_allowed(path,0))return handle;
    kernel_api_lib_close(handle);return -8;
}
static void cooperate(void){
    if(!media_wait_mask()){net_poll();kernel_api_audio_poll();flush_video();desktop_pump();}
    task_yield();
    if(!media_wait_mask())desktop_pump();
}
static int net_info(struct NetInfo* out) {
    if(!out)return -1;
    *out=(struct NetInfo){0};out->available=net_is_ready();net_get_mac(out->mac);
    out->rx_packets=net_get_rx_count();out->tx_packets=net_get_tx_count();return 0;
}
static int font_set(int kind,const void* data,usize size) {
    usize wanted;void* dest=(void*)font_data(kind,&wanted);
    if(!dest||!data||size!=wanted)return -1;
    memcpy(dest,data,size);if(kind==FONT_KIND_TEXT&&video_mode==VIDEO_MODE_TEXT)textdisp_set_active("DISPADAP");return 0;
}
static void palette_set(u8 index,u8 r,u8 g,u8 b){palette[index]=((u32)r<<16)|((u32)g<<8)|b;monitors_palette(index,r,g,b);}
static void blit_320(const u8* data) {
    if(!data)return;
    for(int y=0;y<480;y++)for(int x=0;x<640;x++)pixel(x,y,data[(y*200/480)*320+x/2]);
    flush_video();
}
static void refresh(void){}
static usize gpu_count(void){return 0;} /* Display output is not 3D acceleration. */
static int gpu_info(usize index,struct GpuInfo* out){(void)index;(void)out;return -1;}
static int gpu_select(const char* name){(void)name;return -1;}
static void power_call(u32 function) {
    kernel_api_audio_stop();
    arm_board_power(function);
}
static void reboot(void){power_call(0x84000009U);print("Firmware reboot failed.\n");}
static void shutdown(void) {
    task_kernel_enter();
    kernel_api_audio_stop();
    terminal_print("Stopping system activity...\n");
    terminal_print("DEVICE IS READY TO SHUT DOWN.\n");
    terminal_print("HOLD POWER BUTTON TO POWER OFF.\n");
    if (video_mode == VIDEO_MODE_GFX_320X200X256 && surface && present) {
        palette_set(0, 16, 24, 32);
        palette_set(15, 255, 255, 255);
        if (!desktop_shutdown_ready(gui_font)) {
            clear_video(0);
            draw_text(16, 18, 15, "READY TO SHUT DOWN");
            draw_text(16, 42, 15, "HOLD POWER BUTTON");
            draw_text(16, 66, 15, "TO POWER OFF.");
        }
        /* Force final scanout even when the desktop blit left dirty clear. */
        dirty = 1;
        flush_video();
    }
    /* Presentation may need interrupts; disable them only after it completes. */
    __asm__ volatile ("cpsid if" ::: "memory");
    halt();
}
static void unsupported_suspend(void){print("Suspend/hibernation is not supported on this ARM board.\n");}
void arm_memtest_if_requested(void) {
    char flag[8]={0};usize got=0;
    if(fat32_read_file("/SDOS/BOOTFLAG",flag,7,&got)||got!=7||!same(flag,"MEMTEST"))return;
    if(fat32_delete_file("/SDOS/BOOTFLAG")){print("MEMTEST: cannot clear boot flag; test cancelled.\n");return;}
    usize total=0,done=0;u32 errors=0;
    for(struct Block* b=heap;b;b=b->next)if(b->free)total+=b->size;
    print("ARM MEMTEST: three destructive passes over free usable RAM.\nKernel, DTB, stacks and device/DMA allocations are excluded.\n");
    for(u32 pass=0;pass<3;pass++) {
        done=0;
        for(struct Block* b=heap;b;b=b->next)if(b->free) {
            volatile u32* data=(volatile u32*)(b+1);usize n=b->size/4;
            for(usize start=0;start<n;start+=16384) {
                usize end=start+16384;if(end>n)end=n;
                for(usize i=start;i<end;i++)data[i]=pass==0?0xaaaaaaaaU:pass==1?0x55555555U:(u32)(usize)&data[i];
                for(usize i=start;i<end;i++) {
                    u32 expected=pass==0?0xaaaaaaaaU:pass==1?0x55555555U:(u32)(usize)&data[i];
                    if(data[i]!=expected) {
                        if(errors++<64) {
                            char hex[]="Affected address: 0x00000000\n";
                            for(int digit=0;digit<8;digit++)hex[20+digit]="0123456789ABCDEF"[((usize)&data[i]>>(28-4*digit))&15];
                            print(hex);
                        }
                    }
                }
                done+=(end-start)*4;
                if((start&0x3ffffU)==0||end==n) {
                    char line[]="\rPass 1 of 3: 000%";line[6]=(char)('1'+pass);
                    u32 pct=done==total?100:done/(total/100+1);line[14]=(char)('0'+pct/100);line[15]=(char)('0'+pct/10%10);line[16]=(char)('0'+pct%10);
                    print(line);
                }
            }
        }
        print("\n");
    }
    print(errors?"MEMTEST finished: RAM errors detected.\n":"MEMTEST passed: no errors detected in tested memory.\n");
    print("Press enter to reboot\n");while(read_char()!='\n'){}reboot();
}
const struct KernelApi arm_api={
    .print=print,.clear=clear,.put_char=put_char,
    .read_char=read_char,.read_char_nonblock=read_nonblock,
    .set_color=terminal_set_color,.get_color=terminal_get_color,
    .power_reboot=reboot,.power_shutdown=shutdown,.power_suspend=unsupported_suspend,.power_hibernate=unsupported_suspend,
    .fs_read_file=fs_read,.fs_write_file=fat32_write_file,.fs_append_file=fat32_append_file,
    .fs_delete_file=fat32_delete_file,.fs_mkdir=fat32_mkdir,.fs_rmdir=fat32_rmdir,.fs_rename=fat32_rename,
    .fs_is_dir=fat32_is_dir,.fs_is_file=fat32_is_file,.fs_get_mount_count=fat32_get_mount_count,
    .fs_get_mount_info=fat32_get_mount_info,.fs_list_dir=fat32_list_dir,
    .fs_get_file_size=fat32_get_file_size,.fs_read_area=fat32_read_area,
    .mem_alloc=kernel_api_mem_alloc,.mem_free=kernel_api_mem_free,.mem_realloc=resize,
    .run_bin=run,.run_bin_with_args=arm_run,.get_command_line=arm_args,
    .proc_spawn=arm_spawn,.proc_list=arm_process_list,.proc_kill=arm_kill,.proc_getpid=arm_pid,
    .term_exec_capture=arm_capture,
    .lib_open=lib_open,.lib_close=kernel_api_lib_close,.lib_get_export=kernel_api_lib_get_export,
    .video_set_mode=set_mode,.video_set_mode_ex=set_mode_ex,.video_get_info=kernel_api_video_get_info,
    .video_clear=clear_video,.video_put_pixel=pixel,.video_fill_rect=rect,.video_draw_text=draw_text,
    .display_get_count=display_count,.display_get_info=display_info,.display_set_active=select_display,
    .textdisp_get_info=textdisp_get_info,.textdisp_set_active=textdisp_set_active,.yield=cooperate,
    .mouse_get_state=mouse_state,.mouse_set_bounds=kernel_api_mouse_set_bounds,
    .keyboard_capture=capture_keys,.keyboard_read_event=key_event,.keyboard_get_state=key_state,
    .video_blit_rect=blit,.video_blit_frame=blit_frame,.font_get_data=font_data,
    .font_set_data=font_set,.video_set_palette_rgb=palette_set,.video_blit_320x200=blit_320,
    .display_refresh=refresh,.gpu_refresh=refresh,.gpu_get_count=gpu_count,.gpu_get_info=gpu_info,.gpu_set_active=gpu_select,
    .net_get_info=net_info,.net_send_test=net_send_test_frame,.net_poll=net_poll,
    .net_resolve_host=net_resolve_host,.net_ping_host=net_ping_host,.net_get_debug=net_get_debug,
    .net_http_get=net_http_get,.net_tcp_connect=net_tcp_connect,.net_tcp_send=net_tcp_send,
    .net_tcp_recv=net_tcp_recv,.net_tcp_close=net_tcp_close,.wifi_control=net_wifi_control,
    .audio_refresh=kernel_api_audio_refresh,.audio_get_count=kernel_api_audio_get_count,
    .audio_get_info=kernel_api_audio_get_info,.audio_set_active=kernel_api_audio_set_active,
    .audio_open=kernel_api_audio_open,.audio_write=kernel_api_audio_write,.audio_stop=kernel_api_audio_stop,
    .audio_poll=kernel_api_audio_poll,.audio_buffered_frames=kernel_api_audio_buffered_frames,
    .audio_drain=kernel_api_audio_drain,.audio_writable_frames=kernel_api_audio_writable_frames,
    .desktop_start=desktop_start,.window_surface=desktop_surface,.window_region=desktop_region,
    .window_present=window_present,.console_attach=arm_console_attach,.console_read=desktop_console_read,
    .rtc_get_time=rtc_get,.rtc_set_time=rtc_set,.uptime_ms=uptime_ms,
    .system_usage=kernel_api_system_usage,.proc_usage=kernel_api_proc_usage,
    .monitor_control=monitor_control,.desktop_control=desktop_control,.user_control=users_control,
    .fs_symlink=volume_symlink,.fs_readlink=volume_readlink,.net_transport=net_transport,
    .storage_control=storage_control,.ipc_control=ipc_control
};
#define g_kernel_api arm_api
#include "api_gates.h"
#undef g_kernel_api
const struct KernelApi* kernel_api_get_table(void){init_api_gates();return &g_user_api;}
