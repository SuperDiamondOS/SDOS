#include "monitors.h"
#include "desktop.h"
#include "kernel_api.h"
/* Last presented canvas, for remote debugging screenshots (remote_dbg.c). */
static const u8* last_frame;static int last_stride;
#include "gpudisp.h"
#include "task.h"

#define MAX_WIDTH 8192
#define MAX_HEIGHT 4320
struct Output {
    struct MonitorInfo info;
    int provider_index, positioned, custom_mode, scanning;
    int mirror;
    u8* mirror_pixels;
};
static struct Output outputs[MONITOR_MAX];
static int output_count, initialized, running;
static const struct GpuDisplayProvider* provider;
static u32 colors[256], last_poll;
static int colors_ready;
static int palette_dirty;
static struct MonitorLayout pending;
static int layout_pending,layout_status;
static int config_loaded;
static int refresh_requested;
static struct MonitorPollInfo poll_info;

static void copy(char* d,const char* s,usize n) {
    usize i=0;for(;s[i]&&i+1<n;i++)d[i]=s[i];d[i]=0;
}
static void palette_init(void) {
    if(colors_ready)return;
    colors_ready=1;
    static const u32 basic[16]={0,0x800000,0x008000,0x808000,0x000080,0x800080,
        0x008080,0xc0c0c0,0x808080,0xff0000,0x00ff00,0xffff00,0x0000ff,
        0xff00ff,0x00ffff,0xffffff};
    static const u32 cube[6]={0,95,135,175,215,255};
    for(u32 i=0;i<16;i++)colors[i]=basic[i];
    for(u32 i=16;i<232;i++){u32 n=i-16;colors[i]=(cube[n/36]<<16)|(cube[(n/6)%6]<<8)|cube[n%6];}
    for(u32 i=232;i<256;i++)colors[i]=(8+(i-232)*10)*0x010101U;
}
void monitors_palette(u8 index,u8 r,u8 g,u8 b) {
    palette_init();u32 color=((u32)r<<16)|((u32)g<<8)|b;
    if(colors[index]!=color&&running)palette_dirty=1;
    colors[index]=color;
}
void monitors_current_palette(u8 rgb[768]) {
    if(!rgb)return;
    palette_init();
    for(u32 i=0;i<256;i++) {
        rgb[i*3]=(u8)(colors[i]>>16);
        rgb[i*3+1]=(u8)(colors[i]>>8);
        rgb[i*3+2]=(u8)colors[i];
    }
}
#ifndef SDOS_ARM32
static int host_open(const char* path) { return kernel_api_lib_open_owned(path,0); }
static void* host_allocate(u32 bytes) {return kernel_api_mem_alloc(bytes);}
static u32 host_physical(const void* pointer) {
    /* The shared x86 kernel heap is contiguous and identity mapped below 4 GiB. */
    usize address=(usize)pointer;
#ifdef SDOS_X86_64
    if(address>0xffffffffULL)return 0;
#endif
    return (u32)address;
}
static int host_list(u32 index,char* name,u32 capacity) {
    if(!name||capacity<256)return -1;
    struct FsDirEntry entry;
    int rc=kernel_api_fs_list_dir("/SDOS/DRIVERS/GPU",index,&entry);
    if(rc<=0)return rc;
    copy(name,entry.is_directory?"":entry.name,capacity);
    return 1;
}
#endif
static void load_provider(void) {
#ifndef SDOS_ARM32
    if(provider)return;
    /* Kernel ownership keeps callbacks alive after GUIEDIT/GUI exit. */
    int h=host_open("/SDOS/DRIVERS/DISPADAP/GPUDISP.LIB");
    if(h<=0)return;
    const struct GpuDisplayProvider* (*get)(void)=
        (const struct GpuDisplayProvider* (*)(void))kernel_api_lib_get_export(h,"gpudisp_api");
    const struct GpuDisplayProvider* p=get?get():0;
    if(!p||p->abi_version!=GPUDISP_ABI_VERSION||p->size<sizeof(*p)||
       !p->count||!p->info||!p->set_mode||!p->present||!p->refresh) {
        kernel_api_lib_close(h);return;
    }
    int (*init)(const struct GpuDisplayHost*)=(int (*)(const struct GpuDisplayHost*))
        kernel_api_lib_get_export(h,"gpudisp_init");
    static struct GpuDisplayHost host;
    host=(struct GpuDisplayHost){sizeof(host),host_list,host_open,
        kernel_api_lib_get_export,kernel_api_lib_close,kernel_api_get_table()->uptime_ms,
        host_allocate,kernel_api_mem_free,host_physical};
    if(!init||init(&host)){kernel_api_lib_close(h);return;}
    provider=p;
#endif
}
static int primary_info(struct MonitorPrimaryInfo* out) {
#ifndef SDOS_ARM32
    return kernel_api_display_primary_info(out);
#else
    struct VideoInfo physical;
    if(desktop_physical_info(&physical))return -1;
    *out=(struct MonitorPrimaryInfo){.width=(u32)physical.width,.height=(u32)physical.height};return 0;
#endif
}
static void primary_flags(void) {
    struct MonitorPrimaryInfo info;
    outputs[0].info.flags&=~MONITOR_FIXED_MODE;
    if(primary_info(&info)||!(info.flags&PRIMARY_CAP_MODESET))outputs[0].info.flags|=MONITOR_FIXED_MODE;
}
static void initialize(void) {
    if(initialized)return;
    initialized=1;palette_init();
    struct Output* o=&outputs[0];
    o->info=(struct MonitorInfo){.id=0,.key=0xffffffffU,.flags=MONITOR_PRIMARY,
        .connected=1,.enabled=1,.width=640,.height=480};
    copy(o->info.name,"PRIMARY (selected DISPADAP)",sizeof(o->info.name));
    o->provider_index=-1;o->mirror=-1;output_count=1;
    struct MonitorPrimaryInfo info;
    if(!primary_info(&info)&&info.width>=320&&info.height>=200) {
        o->info.width=(int)info.width;o->info.height=(int)info.height;
    }
    primary_flags();
}
static int refresh(void) {
    initialize();load_provider();
    if(!provider)return 0;
    const struct KernelApi* api=kernel_api_get_table();
    u32 start=api->uptime_ms?api->uptime_ms():0;
    int status=provider->refresh();
    poll_info.completed_ms=api->uptime_ms?api->uptime_ms():start;
    poll_info.last_ms=poll_info.completed_ms-start;
    poll_info.samples++;
    if(poll_info.last_ms>poll_info.max_ms)poll_info.max_ms=poll_info.last_ms;
    poll_info.automatic_paused=!api->uptime_ms||poll_info.last_ms>MONITOR_POLL_BUDGET_MS;
    if(poll_info.automatic_paused)poll_info.slow_samples++;
    if(status<0&&status!=GPUDISP_ERR_CAPACITY)return MONITOR_ERR_UNAVAILABLE;
    u32 count=provider->count();if(count>MONITOR_MAX-1)count=MONITOR_MAX-1;
    int previous[MONITOR_MAX];
    for(int j=1;j<output_count;j++){previous[j]=outputs[j].info.connected;outputs[j].info.connected=0;}
    for(u32 i=0;i<count;i++) {
        struct GpuDisplayOutput hw={0};
        if(provider->info(i,&hw)||hw.size<sizeof(hw))continue;
        int slot=-1;
        for(int j=1;j<output_count;j++)if(outputs[j].info.key==hw.key){slot=j;break;}
        if(slot<0) {
            if(output_count==MONITOR_MAX)break;
            slot=output_count++;struct Output* o=&outputs[slot];
            o->info=(struct MonitorInfo){.id=(u32)slot,.key=hw.key,.enabled=1,
                .x=slot*640,.width=640,.height=480};
            o->provider_index=(int)i;
            o->mirror=-1;
            copy(o->info.name,hw.name,sizeof(o->info.name));
            if(hw.flags&GPUDISP_OUTPUT_FIXED_MODE) {
                o->info.width=(int)hw.width;o->info.height=(int)hw.height;
            }
            if(hw.flags&GPUDISP_OUTPUT_UNAVAILABLE)o->info.enabled=0;
            previous[slot]=0;
            int right=0;
            for(int j=0;j<slot;j++)if(outputs[j].info.enabled&&outputs[j].info.x+outputs[j].info.width>right)
                right=outputs[j].info.x+outputs[j].info.width;
            o->info.x=right;
        }
        struct Output* o=&outputs[slot];
        o->provider_index=(int)i;
        o->info.flags&=MONITOR_MODE_FAILED;
        if(hw.flags&GPUDISP_OUTPUT_FIXED_MODE)o->info.flags|=MONITOR_FIXED_MODE;
        if(hw.flags&GPUDISP_OUTPUT_HOTPLUG)o->info.flags|=MONITOR_HOTPLUG;
        if(hw.flags&GPUDISP_OUTPUT_UNAVAILABLE)o->info.flags|=MONITOR_UNAVAILABLE;
        o->info.connected=hw.connected!=0;
        if(previous[slot]!=o->info.connected)o->info.flags&=~MONITOR_MODE_FAILED;
        if(running&&!previous[slot]&&o->info.connected&&!o->positioned) {
            int right=0;
            for(int j=0;j<output_count;j++)if(j!=slot&&outputs[j].scanning&&outputs[j].info.connected&&
                outputs[j].info.x+outputs[j].info.width>right)right=outputs[j].info.x+outputs[j].info.width;
            o->info.x=right;o->info.y=0;
        }
    }
    return 0;
}
static int valid_size(const struct MonitorInfo* m) {
    return m->width>=320&&m->width<=3840&&m->height>=200&&m->height<=2160;
}
static int valid(const struct MonitorInfo* m) {
    return valid_size(m)&&m->x>=0&&m->y>=0&&m->x<=MAX_WIDTH-m->width&&m->y<=MAX_HEIGHT-m->height&&
        (m->enabled==0||m->enabled==1);
}
static void get_layout(struct MonitorLayout* layout) {
    *layout=(struct MonitorLayout){.count=(u32)output_count};
    for(int i=0;i<output_count;i++) {
        struct MonitorInfo* m=&outputs[i].info;
        layout->outputs[i]=(struct MonitorPlacement){m->id,m->key,m->enabled,m->x,m->y,m->width,m->height,outputs[i].mirror};
    }
}
static int supports_mode(const struct Output* o,int w,int h) {
    if(o->provider_index>=0&&(o->info.flags&MONITOR_FIXED_MODE)&&(w!=o->info.width||h!=o->info.height))return MONITOR_ERR_UNAVAILABLE;
    if(o->provider_index>=0)return provider->check_mode?provider->check_mode(o->provider_index,w,h):0;
#ifndef SDOS_ARM32
    return kernel_api_display_check_mode(w,h)?MONITOR_ERR_UNAVAILABLE:0;
#else
    struct VideoInfo physical;
    if(desktop_physical_info(&physical))return MONITOR_ERR_UNAVAILABLE;
    if(physical.backend==VIDEO_BACKEND_BGA)return w<=1920&&h<=1080&&!(w&7)&&!(h&1)?0:MONITOR_ERR_UNAVAILABLE;
    if(physical.backend==VIDEO_BACKEND_VGA)return w==320&&h==200?0:MONITOR_ERR_UNAVAILABLE;
    if(physical.mode!=VIDEO_MODE_TEXT)return w==physical.width&&h==physical.height?0:MONITOR_ERR_UNAVAILABLE;
    return w==o->info.width&&h==o->info.height?0:MONITOR_ERR_UNAVAILABLE;
#endif
}
static int check_layout(const struct MonitorLayout* layout) {
    if(layout->count!=(u32)output_count)return MONITOR_ERR_INVALID;
    int enabled=0;
    for(int i=0;i<output_count;i++) {
        const struct MonitorPlacement* p=&layout->outputs[i];
        struct Output* o=&outputs[i];struct MonitorInfo m=o->info;
        if(p->id!=(u32)i||p->key!=m.key||p->mirror < -1||p->mirror>=output_count||p->mirror==i)return MONITOR_ERR_INVALID;
        m.enabled=p->enabled;m.x=p->x;m.y=p->y;m.width=p->width;m.height=p->height;
        if(!valid(&m))return MONITOR_ERR_INVALID;
        if(o->provider_index>=0&&(m.flags&MONITOR_FIXED_MODE)&&(m.width!=o->info.width||m.height!=o->info.height))return MONITOR_ERR_UNAVAILABLE;
        if(!m.enabled)continue;
        if(p->mirror>=0) {
            const struct MonitorPlacement* source=&layout->outputs[p->mirror];
            if(!source->enabled||source->mirror>=0||!outputs[p->mirror].info.connected)return MONITOR_ERR_INVALID;
        }
        /* Discovery retains enabled hotplug preferences even without a sink.
           Carry only an unchanged dormant output; do not validate absent EDID
           modes or let it count as the last usable display. */
        if(!m.connected) {
            if(!o->info.enabled||m.x!=o->info.x||m.y!=o->info.y||
               m.width!=o->info.width||m.height!=o->info.height||p->mirror!=o->mirror)
                return MONITOR_ERR_UNAVAILABLE;
            continue;
        }
        if(m.flags&MONITOR_UNAVAILABLE)return MONITOR_ERR_UNAVAILABLE;
        if(supports_mode(o,m.width,m.height))return MONITOR_ERR_UNAVAILABLE;
        enabled++;
    }
    return enabled?0:MONITOR_ERR_LAST_DISPLAY;
}
static void assign_layout(const struct MonitorLayout* layout) {
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];const struct MonitorPlacement* p=&layout->outputs[i];
        if(p->enabled&&!o->info.connected)continue; /* Keep dormant auto-positioning. */
        o->custom_mode|=o->info.width!=p->width||o->info.height!=p->height;
        o->positioned=1;o->mirror=p->mirror;
        o->info.enabled=p->enabled;o->info.x=p->x;o->info.y=p->y;
        o->info.width=p->width;o->info.height=p->height;
    }
}
int monitor_control(u32 op,void* data,usize size) {
    if(op==MONITOR_KERNEL_CALL_INFO)return task_kernel_call_info(data,size)?MONITOR_ERR_INVALID:0;
    if(op>MONITOR_PRIMARY_INFO)return MONITOR_ERR_INVALID;
    if(op==MONITOR_PRIMARY_INFO) {
        if(!data||size<sizeof(struct MonitorPrimaryInfo))return MONITOR_ERR_INVALID;
        return primary_info(data)?MONITOR_ERR_UNAVAILABLE:0;
    }
    if(op==MONITOR_POLL_INFO) {
        if(!data||size<sizeof(poll_info))return MONITOR_ERR_INVALID;
        *(struct MonitorPollInfo*)data=poll_info;return 0;
    }
    if(op==MONITOR_REFRESH&&(running||desktop_active())) {
        refresh_requested=1;return 0;
    }
    if(op>=MONITOR_CONFIGURE&&op<=MONITOR_RESET&&(running||desktop_active()))return MONITOR_ERR_BUSY;
    if(!initialized)refresh();
    if(op==MONITOR_CONFIG_ONCE){int already=config_loaded;config_loaded=1;return already;}
    if(op==MONITOR_LAYOUT_STATUS)return layout_pending?1:layout_status;
    if(op==MONITOR_LAYOUT_GET||op==MONITOR_LAYOUT_SET) {
        if(!data||size<sizeof(struct MonitorLayout))return MONITOR_ERR_INVALID;
        if(op==MONITOR_LAYOUT_GET){get_layout(data);return 0;}
        if(layout_pending)return MONITOR_ERR_BUSY;
        int rc=check_layout(data);if(rc)return rc;
        layout_status=0;
        if(running||desktop_active()){pending=*(struct MonitorLayout*)data;layout_pending=1;}
        else assign_layout(data);
        return 0;
    }
    if(op==MONITOR_COUNT)return output_count;
    if(op==MONITOR_REFRESH)return refresh();
    if(op==MONITOR_DRIVER_INFO) {
        if(!data||size<sizeof(struct MonitorDriverInfo))return MONITOR_ERR_INVALID;
        struct MonitorDriverInfo* d=data;
        if(d->id>=(u32)output_count)return MONITOR_ERR_INVALID;
        struct Output* o=&outputs[d->id];struct GpuDisplayOutput hw={0};
        if(!d->id) {
            struct MonitorPrimaryInfo p;
            if(primary_info(&p))return MONITOR_ERR_UNAVAILABLE;
            u32 flags=p.flags&PRIMARY_CAP_MODESET?GPUDISP_OUTPUT_MODESET:GPUDISP_OUTPUT_FIXED_MODE;
            if((p.flags&PRIMARY_CAP_INTEL_PANEL)&&p.status==13)flags|=GPUDISP_OUTPUT_UNAVAILABLE;
            *d=(struct MonitorDriverInfo){0,p.status,flags,p.width,p.height,p.pitch};return 0;
        }
        if(o->provider_index>=0&&provider->info((u32)o->provider_index,&hw))return MONITOR_ERR_UNAVAILABLE;
        *d=(struct MonitorDriverInfo){d->id,hw.reserved,hw.flags,hw.width,hw.height,hw.pitch};return 0;
    }
    if(op==MONITOR_RESET) {
        for(int i=0;i<output_count;i++) {
            outputs[i].info.enabled=i==0;outputs[i].info.x=i*640;outputs[i].info.y=0;
            if(!(outputs[i].info.flags&MONITOR_FIXED_MODE)) {
                outputs[i].info.width=640;outputs[i].info.height=480;
            }
            outputs[i].positioned=outputs[i].custom_mode=0;
            outputs[i].mirror=-1;
        }return 0;
    }
    if(!data||size<sizeof(struct MonitorInfo))return MONITOR_ERR_INVALID;
    struct MonitorInfo* m=data;if(m->id>=(u32)output_count)return MONITOR_ERR_INVALID;
    struct Output* o=&outputs[m->id];
    if(op==MONITOR_INFO){if(!m->id)primary_flags();*m=o->info;return 0;}
    if(op==MONITOR_CHECK_MODE) {
        if(!valid_size(m))return MONITOR_ERR_INVALID;
        return supports_mode(o,m->width,m->height);
    }
    if(!valid(m))return MONITOR_ERR_INVALID;
    if(m->enabled&&(o->info.flags&MONITOR_UNAVAILABLE))return MONITOR_ERR_UNAVAILABLE;
    if(o->provider_index>=0&&(o->info.flags&MONITOR_FIXED_MODE)&&
       (m->width!=o->info.width||m->height!=o->info.height))return MONITOR_ERR_UNAVAILABLE;
    if(m->enabled&&supports_mode(o,m->width,m->height))return MONITOR_ERR_UNAVAILABLE;
    if(m->enabled&&!o->info.connected)return MONITOR_ERR_UNAVAILABLE;
    int enabled=0;
    for(int i=0;i<output_count;i++)if((i==(int)m->id?m->enabled:outputs[i].info.enabled)&&outputs[i].info.connected&&
        !(outputs[i].info.flags&(MONITOR_UNAVAILABLE|MONITOR_MODE_FAILED)))enabled++;
    if(!enabled)return MONITOR_ERR_LAST_DISPLAY;
    if(m->width!=o->info.width||m->height!=o->info.height)o->custom_mode=1;
    if(m->x!=o->info.x||m->y!=o->info.y)o->positioned=1;
    o->info.enabled=m->enabled;o->info.x=m->x;o->info.y=m->y;
    o->info.width=m->width;o->info.height=m->height;
    return 0;
}
void monitors_end(void) {
    last_frame=0;
    for(int i=1;i<output_count;i++)if(outputs[i].scanning) {
        provider->set_mode((u32)outputs[i].provider_index,0,0,0);
        outputs[i].scanning=0;
    }
    for(int i=0;i<output_count;i++) {
        kernel_api_mem_free(outputs[i].mirror_pixels);outputs[i].mirror_pixels=0;
    }
    outputs[0].scanning=0;running=0;layout_pending=0;
}
int monitors_begin(int* width,int* height) {
    if(!width||!height||running)return -1;
    refresh();
    struct Output* primary=&outputs[0];
    if(primary->custom_mode && primary->info.enabled) {
        const struct KernelApi* api=kernel_api_get_table();
        if(!api->video_set_mode_ex||api->video_set_mode_ex(VIDEO_MODE_GFX_320X200X256,primary->info.width,primary->info.height))return -1;
    }
    struct VideoInfo physical;
    if(desktop_physical_info(&physical)||physical.mode==VIDEO_MODE_TEXT)return -1;
    primary->info.width=physical.width;primary->info.height=physical.height;
    primary->info.flags=MONITOR_PRIMARY;
    primary_flags();
    int right=0,bottom=0,next_x=0;
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        if(!m->enabled||!m->connected||(m->flags&MONITOR_UNAVAILABLE))continue;
        if(!o->positioned){m->x=next_x;m->y=0;}
        if(!valid(m)){monitors_end();return -1;}
        if(i&&provider->set_mode((u32)o->provider_index,(u32)m->width,(u32)m->height,1)) {
            m->flags|=MONITOR_MODE_FAILED;continue;
        }
        m->flags&=~MONITOR_MODE_FAILED;
        o->scanning=1;
        if(o->mirror>=0) {
            o->mirror_pixels=kernel_api_mem_alloc((usize)m->width*m->height);
            if(!o->mirror_pixels){monitors_end();return -1;}
            continue;
        }
        if(m->x+m->width>right)right=m->x+m->width;
        if(m->y+m->height>bottom)bottom=m->y+m->height;
        next_x=right;
    }
    if(!right||!bottom){monitors_end();return -1;}
    *width=right;*height=bottom;running=1;last_poll=poll_info.completed_ms;
    refresh_requested=0;palette_dirty=0;return 0;
}
int monitors_last_frame(const u8** pixels,int* stride,int* width,int* height) {
    if(!running||!last_frame)return -1;
    *pixels=last_frame;*stride=last_stride;monitors_extent(width,height);return 0;
}
void monitors_present(const u8* pixels,int stride,int x,int y,int w,int h) {
    monitors_present32(pixels,0,stride,x,y,w,h);
}
void monitors_present32(const u8* pixels,const u32* deep,int stride,int x,int y,int w,int h) {
    if(!running||!pixels||stride<=0||w<=0||h<=0)return;
    last_frame=pixels;last_stride=stride;
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        if(!o->scanning||!m->connected)continue;
        struct MonitorInfo* area=o->mirror>=0?&outputs[o->mirror].info:m;
        int left=x>area->x?x:area->x,top=y>area->y?y:area->y;
        int right=x+w<area->x+area->width?x+w:area->x+area->width;
        int bottom=y+h<area->y+area->height?y+h:area->y+area->height;
        if(left>=right||top>=bottom)continue;
        if(o->mirror>=0) {
            if(!o->mirror_pixels)continue;
            int dx=(left-area->x)*m->width/area->width;
            int dy=(top-area->y)*m->height/area->height;
            int dr=((right-area->x)*m->width+area->width-1)/area->width;
            int db=((bottom-area->y)*m->height+area->height-1)/area->height;
            int step=area->width/m->width,remainder=area->width%m->width;
            for(int yy=dy;yy<db;yy++) {
                const u8* row=pixels+(usize)(area->y+yy*area->height/m->height)*stride+area->x;
                int source=dx*area->width/m->width,fraction=(dx*area->width)%m->width;
                for(int xx=dx;xx<dr;xx++) {
                    o->mirror_pixels[(usize)yy*m->width+xx]=row[source];
                    source+=step;fraction+=remainder;
                    if(fraction>=m->width){fraction-=m->width;source++;}
                }
            }
            if(!i)desktop_raw_blit(o->mirror_pixels,m->width,dx,dy,dr-dx,db-dy);
            else provider->present((u32)o->provider_index,o->mirror_pixels,m->width,dx,dy,dr-dx,db-dy,colors);
            continue;
        }
        const u8* local=pixels+(usize)m->y*(usize)stride+m->x;
        if(!i&&deep)desktop_raw_blit32(local,deep+(usize)m->y*(usize)stride+m->x,stride,left-m->x,top-m->y,right-left,bottom-top);
        else if(!i)desktop_raw_blit(local,stride,left-m->x,top-m->y,right-left,bottom-top);
        else provider->present((u32)o->provider_index,local,(u32)stride,
            left-m->x,top-m->y,right-left,bottom-top,colors);
    }
}
int monitors_poll(void) {
    if(!running)return 0;
    int changed=palette_dirty||layout_pending;palette_dirty=0;
    if(!provider)return changed;
    const struct KernelApi* api=kernel_api_get_table();
    u32 now=api->uptime_ms?api->uptime_ms():0;
    if(!refresh_requested&&(poll_info.automatic_paused||(u32)(now-last_poll)<1000))return changed;
    refresh_requested=0;
    int old_count=output_count,previous[MONITOR_MAX];
    for(int i=1;i<output_count;i++)previous[i]=outputs[i].info.connected;
    refresh();
    /* No catch-up burst after a slow call. A provider cannot safely be
       interrupted mid-DDC/modeset, so quarantine slow automatic probes. */
    last_poll=api->uptime_ms?api->uptime_ms():now;
    if(old_count!=output_count)changed=1;
    for(int i=1;i<output_count;i++) {
        struct Output* o=&outputs[i];
        if(i>=old_count||previous[i]!=o->info.connected)changed=1;
        if(!o->info.connected&&o->scanning) {
            provider->set_mode((u32)o->provider_index,0,0,0);o->scanning=0;
        }
        if(o->info.connected&&o->info.enabled&&!o->scanning&&
           !(o->info.flags&(MONITOR_UNAVAILABLE|MONITOR_MODE_FAILED)))changed=1;
    }
    return changed;
}
void monitors_extent(int* w,int* h) {
    if(layout_pending) {
        for(u32 i=0;i<pending.count;i++) {
            struct MonitorPlacement* p=&pending.outputs[i];
            if(!p->enabled||!outputs[i].info.connected||p->mirror>=0)continue;
            if(p->x+p->width>*w)*w=p->x+p->width;
            if(p->y+p->height>*h)*h=p->y+p->height;
        }
    }
    for(int i=0;i<output_count;i++) {
        if(outputs[i].mirror>=0)continue;
        struct MonitorInfo* m=&outputs[i].info;
        if(!m->enabled||!m->connected||!valid(m)||
           (m->flags&(MONITOR_UNAVAILABLE|MONITOR_MODE_FAILED)))continue;
        if(m->x+m->width>*w)*w=m->x+m->width;
        if(m->y+m->height>*h)*h=m->y+m->height;
    }
}
void monitors_canvas_ready(int width,int height) {
    if(!running)return;
    if(layout_pending) {
        struct Output old[MONITOR_MAX];u8* buffers[MONITOR_MAX]={0};u8* blank=0;
        int rc=check_layout(&pending);
        if(!rc&&outputs[0].scanning&&!pending.outputs[0].enabled) {
            usize bytes=(usize)outputs[0].info.width*outputs[0].info.height;
            blank=kernel_api_mem_alloc(bytes);
            if(!blank)rc=MONITOR_ERR_UNAVAILABLE;
            else for(usize i=0;i<bytes;i++)blank[i]=0;
        }
        for(int i=0;i<output_count&&!rc;i++) {
            const struct MonitorPlacement* p=&pending.outputs[i];
            if(!outputs[i].info.connected)continue;
            if(p->enabled&&p->mirror<0&&(p->x+p->width>width||p->y+p->height>height))rc=MONITOR_ERR_UNAVAILABLE;
            if(p->enabled&&p->mirror>=0) {
                buffers[i]=kernel_api_mem_alloc((usize)p->width*p->height);
                if(!buffers[i])rc=MONITOR_ERR_UNAVAILABLE;
            }
        }
        if(!rc) {
            for(int i=0;i<output_count;i++)old[i]=outputs[i];
            assign_layout(&pending);
            for(int i=0;i<output_count&&!rc;i++) {
                struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
                int change=m->width!=old[i].info.width||m->height!=old[i].info.height;
                int scan=m->enabled&&m->connected;
                if(!i) {
                    if(scan&&change&&desktop_physical_mode(m->width,m->height))rc=MONITOR_ERR_UNAVAILABLE;
                } else {
                    if(old[i].scanning&&(!scan||change))provider->set_mode(o->provider_index,0,0,0);
                    if(scan&&(!old[i].scanning||change)&&provider->set_mode(o->provider_index,m->width,m->height,1))rc=MONITOR_ERR_UNAVAILABLE;
                }
                o->scanning=scan;
            }
            if(rc) {
                /* Restore modes before publishing old coordinates again. */
                if((outputs[0].info.width!=old[0].info.width||outputs[0].info.height!=old[0].info.height)&&
                   desktop_physical_mode(old[0].info.width,old[0].info.height)) {
                    old[0].scanning=0;old[0].info.flags|=MONITOR_MODE_FAILED;
                }
                for(int i=1;i<output_count;i++) {
                    if(outputs[i].scanning)provider->set_mode(outputs[i].provider_index,0,0,0);
                    if(old[i].scanning&&provider->set_mode(old[i].provider_index,old[i].info.width,old[i].info.height,1)) {
                        old[i].scanning=0;old[i].info.flags|=MONITOR_MODE_FAILED;
                    }
                }
                for(int i=0;i<output_count;i++)outputs[i]=old[i];
            } else {
                if(blank)desktop_raw_blit(blank,old[0].info.width,0,0,old[0].info.width,old[0].info.height);
                for(int i=0;i<output_count;i++) {
                if(outputs[i].info.enabled&&!outputs[i].info.connected)continue;
                kernel_api_mem_free(old[i].mirror_pixels);outputs[i].mirror_pixels=buffers[i];buffers[i]=0;
                if(outputs[i].scanning)outputs[i].info.flags&=~MONITOR_MODE_FAILED;
                }
            }
        }
        kernel_api_mem_free(blank);
        for(int i=0;i<output_count;i++)kernel_api_mem_free(buffers[i]);
        layout_pending=0;layout_status=rc;
    }
    for(int i=1;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        struct MonitorInfo* area=o->mirror>=0?&outputs[o->mirror].info:m;
        if(o->scanning||!m->enabled||!m->connected||!valid(m)||
           (m->flags&(MONITOR_UNAVAILABLE|MONITOR_MODE_FAILED))||
           area->x+area->width>width||area->y+area->height>height)continue;
        if(provider->set_mode((u32)o->provider_index,m->width,m->height,1))m->flags|=MONITOR_MODE_FAILED;
        else o->scanning=1;
    }
}
void monitors_pointer_extent(int* w,int* h) {
    *w=*h=1;
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        if(!o->scanning||!m->connected||o->mirror>=0)continue;
        if(m->x+m->width>*w)*w=m->x+m->width;
        if(m->y+m->height>*h)*h=m->y+m->height;
    }
}
void monitors_recover_window(int* x,int* y,int width) {
    struct MonitorInfo* fallback=0;
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        if(!o->scanning||!m->connected||o->mirror>=0)continue;
        if(!fallback)fallback=m;
        if(*x+width>m->x&&*x<m->x+m->width&&*y>=m->y&&*y+16<=m->y+m->height)return;
    }
    if(fallback){*x=fallback->x+20;*y=fallback->y+20;}
}
void monitors_constrain_pointer(int* x,int* y) {
    int best=0x7fffffff,bx=*x,by=*y;
    for(int i=0;i<output_count;i++) {
        struct Output* o=&outputs[i];struct MonitorInfo* m=&o->info;
        if(!o->scanning||!m->connected||o->mirror>=0)continue;
        int px=*x<m->x?m->x:*x>=m->x+m->width?m->x+m->width-1:*x;
        int py=*y<m->y?m->y:*y>=m->y+m->height?m->y+m->height-1:*y;
        int dx=px-*x,dy=py-*y;int distance=dx*dx+dy*dy;
        if(distance<best){best=distance;bx=px;by=py;}
    }
    *x=bx;*y=by;
}
