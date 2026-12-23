#include "../../../files/SDOS/DRIVERS/DISPADAP/INTEL.LIB/panel.h"
#include "../media_wait/media_wait.h"

int media_wait_primary_surface(struct MediaWaitSurface* out) {
    if(!out||g_video_mode==VIDEO_MODE_TEXT)return 0;
    *out=(struct MediaWaitSurface){video_framebuffer_base(),g_video_width,g_video_height};
    return out->pixels&&out->width>0&&out->height>0;
}
void media_wait_primary_present(void){video_flush_planar(0,0,g_video_width,g_video_height);}

static int g_panel_handle;
__attribute__((weak)) int paging_write_combine(unsigned long address,unsigned long size);
static char g_surface_path[128],g_panel_path[128];
static int (*g_planar_check)(int,int);
static int (*g_planar_info)(struct IntelPanelInfo*);
static int (*g_panel_info)(struct IntelPanelInfo*);
static int display_surface_current(void) {
    int active=display_get_active_index();
    return active>=0&&g_surface_backend==g_video_backend&&g_planar_handle&&
        strings_equal_ci(g_display_drivers[active].driver_path,g_surface_path);
}

static void* primary_allocate(unsigned bytes){return kernel_api_mem_alloc(bytes);}
static unsigned primary_physical(const void* p) {
    usize address=(usize)p;
#ifdef SDOS_X86_64
    if(address>0xffffffffULL)return 0;
#endif
    return (unsigned)address;
}
static unsigned primary_uptime(void) {
    const struct KernelApi* a=kernel_api_get_table();
    return a->uptime_ms?a->uptime_ms():0;
}
static int display_surface_can_switch(const char* path) {
    if(!g_panel_handle||strings_equal_ci(path,g_panel_path))return 1;
    struct IntelPanelInfo info={.size=sizeof(info)};
    return !g_panel_info(&info)&&!(info.flags&INTEL_PANEL_IS_NATIVE)&&info.status!=PANEL_QUARANTINED;
}
static int display_surface_prepare(void) {
    if(!video_uses_surface())return 0;
    int active=display_get_active_index();
    if(active<0)return -1;
    const char* path=g_display_drivers[active].driver_path;
    if(g_planar_handle&&strings_equal_ci(path,g_surface_path))return 0;
    int reused=g_panel_handle&&strings_equal_ci(path,g_panel_path);
    int handle=reused?g_panel_handle:kernel_api_lib_open_owned(path,0);
    if(handle<=0)return -1;
    int (*mode)(int,int)=(int (*)(int,int))kernel_api_lib_get_export(handle,"display_set_mode");
    void (*present)(const u8*,int,int,int,int,int)=
        (void (*)(const u8*,int,int,int,int,int))kernel_api_lib_get_export(handle,"display_present");
    void (*palette)(u8,u8,u8,u8)=(void (*)(u8,u8,u8,u8))kernel_api_lib_get_export(handle,"display_palette");
    if(!mode||!present||!palette){if(!reused)kernel_api_lib_close(handle);return -1;}
    int (*check)(int,int)=(int (*)(int,int))kernel_api_lib_get_export(handle,"display_check_mode");
    int (*info)(struct IntelPanelInfo*)=(int (*)(struct IntelPanelInfo*))kernel_api_lib_get_export(handle,"display_panel_info");
    int (*init)(const struct IntelPanelHost*)=
        (int (*)(const struct IntelPanelHost*))kernel_api_lib_get_export(handle,"display_init");
    if(!init||!check||!info){check=0;info=0;}
    else if(!reused) {
        const struct IntelPanelHost host={sizeof(host),primary_uptime,primary_allocate,
            kernel_api_mem_free,primary_physical};
        /* Failed qualification keeps the driver's working boot-mode fallback.
           Memory callbacks bypass user ownership, and the image is never closed. */
        (void)init(&host);
        g_panel_handle=handle;g_panel_info=info;
        string_copy(g_panel_path,path,sizeof(g_panel_path));
    }
    if(g_planar_handle&&g_planar_handle!=g_panel_handle)kernel_api_lib_close(g_planar_handle);
    g_planar_handle=handle;g_surface_backend=g_video_backend;
    g_planar_mode=mode;g_planar_present=present;g_planar_palette=palette;
    g_planar_present32=(void (*)(const u8*,const u32*,int,int,int,int,int))kernel_api_lib_get_export(handle,"display_present32");
    g_planar_check=check;g_planar_info=info;
    string_copy(g_surface_path,path,sizeof(g_surface_path));return 0;
}
/* Before a restart without the firmware. In the panel's native mode the picture lies in
   memory from our heap. The next kernel takes over the screen as it is, but does not know
   that this memory is in use: what it draws would end up in its own data. So go back to
   the firmware's mode, whose memory nobody else gets. -1: the panel did not change. */
static int display_restore_boot_mode(void) {
    struct IntelPanelInfo info={.size=sizeof(info)};
    if(!g_panel_handle||!g_panel_info)return 0;
    if(g_panel_info(&info))return -1;
    if(info.status==PANEL_QUARANTINED)return -1;
    if(!(info.flags&INTEL_PANEL_IS_NATIVE)||
       (info.boot_width==info.native_width&&info.boot_height==info.native_height))return 0;
    int (*mode)(int,int)=(int (*)(int,int))kernel_api_lib_get_export(g_panel_handle,"display_set_mode");
    return mode&&!mode((int)info.boot_width,(int)info.boot_height)?0:-1;
}
int kernel_api_display_check_mode(int w,int h) {
    /* Never load a module, probe hardware, or allocate from a capability query. */
    if(w<VIDEO_MIN_WIDTH||h<VIDEO_MIN_HEIGHT||w>VIDEO_MAX_WIDTH||h>VIDEO_MAX_HEIGHT)return -1;
    if(g_video_backend==VIDEO_BACKEND_BGA)return !(w&7)&&!(h&1)?0:-1;
    if(g_video_backend==VIDEO_BACKEND_VGA)return w==320&&h==200?0:-1;
    if(g_video_backend==VIDEO_BACKEND_VGA640)return w==640&&h==480?0:-1;
    if(g_video_backend!=VIDEO_BACKEND_FRAMEBUFFER||!boot_video_valid())return -1;
    if(g_planar_check&&display_surface_current())return g_planar_check(w,h);
    return w==(int)boot_video()->width&&h==(int)boot_video()->height?0:-1;
}
int kernel_api_display_primary_info(struct MonitorPrimaryInfo* out) {
    if(!out)return -1;
    *out=(struct MonitorPrimaryInfo){.width=(u32)g_video_width,.height=(u32)g_video_height};
    if(g_video_backend==VIDEO_BACKEND_BGA)out->flags=PRIMARY_CAP_MODESET;
    if(g_video_backend!=VIDEO_BACKEND_FRAMEBUFFER)return 0;
    if(!boot_video_valid())return -1;
    out->width=out->boot_width=boot_video()->width;
    out->height=out->boot_height=boot_video()->height;out->pitch=boot_video()->pitch;
    if(g_planar_info&&display_surface_current()) {
        struct IntelPanelInfo p={.size=sizeof(p)};
        if(g_planar_info(&p)||p.version!=INTEL_PANEL_INFO_VERSION)return -1;
        out->flags=PRIMARY_CAP_INTEL_PANEL;
        if((p.flags&INTEL_PANEL_CAN_NATIVE)&&(p.boot_width!=p.native_width||p.boot_height!=p.native_height))
            out->flags|=PRIMARY_CAP_MODESET;
        if(p.flags&INTEL_PANEL_IS_NATIVE)out->flags|=PRIMARY_CAP_NATIVE;
        out->status=p.status;out->width=p.width;out->height=p.height;out->pitch=p.pitch;
        out->boot_width=p.boot_width;out->boot_height=p.boot_height;
        out->native_width=p.native_width;out->native_height=p.native_height;
        out->source_width=p.source_width;out->source_height=p.source_height;
        out->pipe=p.pipe;out->pipesrc=p.pipesrc;out->htotal=p.htotal;out->vtotal=p.vtotal;out->fitter=p.fitter;
    }
    return 0;
}
static int display_surface_mode(int width,int height) {
    if(display_surface_prepare())return -1;
    int w=width,h=height;
    if(width==0&&height==0) {
        if(g_video_backend==VIDEO_BACKEND_FRAMEBUFFER) {
            if(!boot_video_valid())return -1;
            w=(int)boot_video()->width;h=(int)boot_video()->height;
        } else {w=640;h=480;}
    }
    if(kernel_api_display_check_mode(w,h))return -1;
    usize bytes=(usize)w*(usize)h;
    if(g_surface_capacity<bytes) {
        u8* next=kernel_api_mem_realloc(g_planar_shadow,bytes);
        if(!next)return -1;
        g_planar_shadow=next;g_surface_capacity=bytes;
    }
    if(!g_planar_shadow||g_planar_mode(w,h))return -1;
    if(paging_write_combine&&g_video_backend==VIDEO_BACKEND_FRAMEBUFFER&&boot_video_valid())
        (void)paging_write_combine(boot_video()->address,(unsigned long)boot_video()->pitch*boot_video()->height);
    memory_clear(g_planar_shadow,bytes);
    g_video_mode=VIDEO_MODE_GFX_320X200X256;g_video_width=w;g_video_height=h;
    video_flush_planar(0,0,w,h);
    mouse_driver_set_bounds(w-1,h-1);(void)mouse_driver_init();return 0;
}
