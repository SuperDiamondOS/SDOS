#ifndef SDOS_DISPLAY_SETTINGS_H
#define SDOS_DISPLAY_SETTINGS_H
#include "monitor_api.h"
#define DISPLAY_SETTINGS_PATH "/home/_system/.AppData/SDOS/settings/DISPLAYS.CFG"
#define DISPLAY_SETTINGS_LEGACY_PATH "/SDOS/CONFIG/DISPLAYS.CFG"
struct DisplaySettingsFile {u32 magic,version;struct MonitorLayout layout;};
static inline int display_settings_admin(const struct KernelApi* api) {
    struct UserInfo user={0};
    return api->user_control&&!api->user_control(USER_CURRENT,0,&user,sizeof(user))&&user.superadmin;
}
static inline int display_settings_save(const struct KernelApi* api) {
    if(!api->monitor_control||!api->fs_write_file)return -1;
    if(api->monitor_control(MONITOR_LAYOUT_STATUS,0,0))return -1;
    struct DisplaySettingsFile f={.magic=0x53444953U,.version=1};
    if(api->monitor_control(MONITOR_LAYOUT_GET,&f.layout,sizeof(f.layout)))return -1;
    return api->fs_write_file(DISPLAY_SETTINGS_PATH,&f,sizeof(f));
}
static inline int display_settings_load(const struct KernelApi* api) {
    if(!api->monitor_control||!api->fs_read_file)return -1;
    struct DisplaySettingsFile f;usize bytes=0;int legacy=0;
    if(api->fs_read_file(DISPLAY_SETTINGS_PATH,&f,sizeof(f),&bytes)) {
        /* Never bypass protected settings or replace an existing unreadable file. */
        if(!display_settings_admin(api)||!api->fs_is_file||!api->fs_is_dir||
           api->fs_is_file(DISPLAY_SETTINGS_PATH)!=0||api->fs_is_dir(DISPLAY_SETTINGS_PATH)!=0)return -1;
        /* A dangling link is still an existing destination, not a first run. */
        if(api->fs_readlink) {
            char target[1024];
            if(!api->fs_readlink(DISPLAY_SETTINGS_PATH,target,sizeof(target)))return -1;
        }
        bytes=0;
        if(api->fs_read_file(DISPLAY_SETTINGS_LEGACY_PATH,&f,sizeof(f),&bytes))return -1;
        legacy=1;
    }
    if(bytes!=sizeof(f)||
       f.magic!=0x53444953U||f.version!=1||f.layout.count>MONITOR_MAX)return -1;
    struct MonitorLayout current;
    if(api->monitor_control(MONITOR_LAYOUT_GET,&current,sizeof(current))||current.count>MONITOR_MAX)return -1;
    int map[MONITOR_MAX];for(u32 i=0;i<MONITOR_MAX;i++)map[i]=-1;
    for(u32 i=0;i<f.layout.count;i++)for(u32 j=0;j<current.count;j++)
        if(f.layout.outputs[i].key==current.outputs[j].key)map[i]=(int)j;
    for(u32 i=0;i<f.layout.count;i++)if(map[i]>=0) {
        struct MonitorPlacement p=f.layout.outputs[i];
        if(p.id!=i||p.mirror < -1||p.mirror>=(int)f.layout.count)return -1;
        p.id=(u32)map[i];
        if(p.mirror>=0)p.mirror=map[p.mirror];
        struct MonitorInfo info={.id=p.id};
        if(api->monitor_control(MONITOR_INFO,&info,sizeof(info)))return -1;
        if(!info.connected)p.enabled=0;
        if(info.flags&MONITOR_FIXED_MODE){p.width=info.width;p.height=info.height;}
        current.outputs[p.id]=p;
    }
    for(u32 i=0;i<current.count;i++)if(current.outputs[i].mirror>=0&&
       ((u32)current.outputs[i].mirror>=current.count||
        !current.outputs[current.outputs[i].mirror].enabled))current.outputs[i].mirror=-1;
    int rc=api->monitor_control(MONITOR_LAYOUT_SET,&current,sizeof(current));
    if(rc)return rc;
    /* Copy the accepted source, not a possibly still-pending live layout. Keep legacy intact. */
    if(legacy)return api->fs_write_file?api->fs_write_file(DISPLAY_SETTINGS_PATH,&f,sizeof(f)):-1;
    return 0;
}
/* Without saved settings a built-in panel gets its real resolution, not the small
   mode in which the machine was started. */
static inline int display_settings_default(const struct KernelApi* api) {
    struct MonitorPrimaryInfo primary;struct MonitorLayout layout;
    if(api->monitor_control(MONITOR_PRIMARY_INFO,&primary,sizeof(primary))||
       (primary.flags&(PRIMARY_CAP_INTEL_PANEL|PRIMARY_CAP_MODESET))!=(PRIMARY_CAP_INTEL_PANEL|PRIMARY_CAP_MODESET)||
       (primary.flags&PRIMARY_CAP_NATIVE)||!primary.native_width||!primary.native_height)return -1;
    if(api->monitor_control(MONITOR_LAYOUT_GET,&layout,sizeof(layout))||!layout.count||layout.count>MONITOR_MAX)return -1;
    struct MonitorPlacement* p=&layout.outputs[0];
    int grown=(int)primary.native_width-p->width,edge=p->x+p->width;
    p->width=(int)primary.native_width;p->height=(int)primary.native_height;
    for(u32 i=1;i<layout.count;i++)if(layout.outputs[i].x>=edge&&layout.outputs[i].mirror<0)layout.outputs[i].x+=grown;
    if(!api->monitor_control(MONITOR_LAYOUT_SET,&layout,sizeof(layout)))return 0;
    /* A display that is not connected must keep its place. */
    if(api->monitor_control(MONITOR_LAYOUT_GET,&layout,sizeof(layout)))return -1;
    layout.outputs[0].width=(int)primary.native_width;layout.outputs[0].height=(int)primary.native_height;
    return api->monitor_control(MONITOR_LAYOUT_SET,&layout,sizeof(layout));
}
static inline void display_settings_bootstrap(const struct KernelApi* api) {
    /* A normal user (or unavailable user service) must not consume the global latch.
       Admin bootstrap remains one-shot even on I/O failure; GUIEDIT LOAD retries. */
    if(api->monitor_control&&api->fs_read_file&&display_settings_admin(api)&&
       !api->monitor_control(MONITOR_CONFIG_ONCE,0,0)&&display_settings_load(api))
        (void)display_settings_default(api);
}
#endif
