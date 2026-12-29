#ifndef SDOS_DESKTOP_CONFIG_H
#define SDOS_DESKTOP_CONFIG_H
#include "desktop_api.h"
#include "user_home.h"
#define DESKTOP_CONFIG_PATH SDOS_USER_SETTINGS "/DESKTOP.CFG"
#define DESKTOP_CONFIG_MAGIC 0x44534B32U
enum {BAR_BOTTOM,BAR_TOP,BAR_LEFT,BAR_RIGHT};
struct DeskMonitorConfig {u32 key;int edge,local_apps;};
struct DeskTrayPreference {char key[48];int hidden;};
struct DesktopConfig {
    u32 magic,version,size,checksum;
    int all_displays;u32 primary_key;
    int app_style,clock_seconds,clock_12hour,clock_date;
    struct DeskMonitorConfig monitors[MONITOR_MAX];
    u32 tray_count;struct DeskTrayPreference trays[DESK_TRAY_MAX];
    char wm_theme[128],desktop_theme[128],wallpaper[256];
    int wallpaper_mode;
    int text_aa;          /* version 2: smooth (anti-aliased) edges everywhere: text, icons, pictures, resized windows */
    int icon_size,free_icons,hide_icons;   /* version 3: ICONS_...; icons stand anywhere, not on the grid; no icons */
};
enum {ICONS_SMALL,ICONS_MEDIUM,ICONS_LARGE};
/* Older files end before the fields of the next version; desk_load upgrades them. */
#define DESKTOP_CONFIG_V1_SIZE __builtin_offsetof(struct DesktopConfig,text_aa)
#define DESKTOP_CONFIG_V2_SIZE __builtin_offsetof(struct DesktopConfig,icon_size)
static inline int desk_equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static inline void desk_copy(char* d,const char* s,usize n){if(!n)return;usize i=0;while(s[i]&&i+1<n){d[i]=s[i];i++;}d[i]=0;}
static inline void desk_defaults(struct DesktopConfig* c){
    *c=(struct DesktopConfig){0};c->magic=DESKTOP_CONFIG_MAGIC;c->version=3;c->size=sizeof(*c);
    c->all_displays=1;c->app_style=2;c->text_aa=1;c->icon_size=ICONS_MEDIUM;
    /* New installs start with the Modern (Windows 10 style) themes. */
    desk_copy(c->wm_theme,"/SDOS/THEMES/WM/MODERN.LIB",sizeof(c->wm_theme));
    desk_copy(c->desktop_theme,"/SDOS/THEMES/DESKTOP/MODERN.LIB",sizeof(c->desktop_theme));
}
static inline u32 desk_checksum_n(const struct DesktopConfig* c,usize size){
    const u8* p=(const u8*)c;u32 h=2166136261U;
    for(usize i=16;i<size;i++)h=(h^p[i])*16777619U;
    return h;
}
static inline u32 desk_checksum(const struct DesktopConfig* c){return desk_checksum_n(c,sizeof(*c));}
static inline int desk_valid(const struct DesktopConfig* c){
    if(c->magic!=DESKTOP_CONFIG_MAGIC||c->version!=3||c->size!=sizeof(*c)||c->checksum!=desk_checksum(c))return 0;
    if(c->all_displays<0||c->all_displays>1||c->app_style<0||c->app_style>2||c->tray_count>DESK_TRAY_MAX||
       c->clock_seconds<0||c->clock_seconds>1||c->clock_12hour<0||c->clock_12hour>1||c->clock_date<0||c->clock_date>1||
       c->wallpaper_mode<0||c->wallpaper_mode>2||c->text_aa<0||c->text_aa>1||
       c->icon_size<0||c->icon_size>ICONS_LARGE||c->free_icons<0||c->free_icons>1||c->hide_icons<0||c->hide_icons>1)return 0;
    if(c->wm_theme[127]||c->desktop_theme[127]||c->wallpaper[255])return 0;
    for(int i=0;i<MONITOR_MAX;i++)if(c->monitors[i].edge<0||c->monitors[i].edge>3||c->monitors[i].local_apps<0||c->monitors[i].local_apps>1)return 0;
    for(u32 i=0;i<c->tray_count;i++)if(c->trays[i].key[47]||c->trays[i].hidden<0||c->trays[i].hidden>1)return 0;
    return 1;
}
static inline int desk_load(const struct KernelApi* a,struct DesktopConfig* c){
    usize n=0;desk_defaults(c);
    if(!a->fs_read_file)return -1;
    const char* path=DESKTOP_CONFIG_PATH;
    if(a->fs_is_file&&!a->fs_is_file(path))path="/SDOS/CONFIG/DESKTOP.CFG";
    if(a->fs_read_file(path,c,sizeof(*c),&n)){desk_defaults(c);return -1;}
    if((n==DESKTOP_CONFIG_V1_SIZE&&c->version==1)||(n==DESKTOP_CONFIG_V2_SIZE&&c->version==2)){
        if(c->size!=n||c->checksum!=desk_checksum_n(c,n)){desk_defaults(c);return -1;}
        if(c->version==1)c->text_aa=1;
        c->version=3;c->size=sizeof(*c);c->icon_size=ICONS_MEDIUM;c->free_icons=c->hide_icons=0;c->checksum=desk_checksum(c);n=sizeof(*c);
    }
    if(n!=sizeof(*c)||!desk_valid(c)){desk_defaults(c);return -1;}
    return 0;
}
static inline int desk_save(const struct KernelApi* a,struct DesktopConfig* c){
    c->checksum=desk_checksum(c);if(!desk_valid(c))return -1;
    sdos_ensure_home(a);
    int rc=a->fs_write_file(DESKTOP_CONFIG_PATH,c,sizeof(*c));
    if(!rc&&a->desktop_control)a->desktop_control(DESK_CHANGED,0,0);
    return rc;
}
static inline struct DeskMonitorConfig* desk_monitor(struct DesktopConfig* c,u32 key){
    for(int i=0;i<MONITOR_MAX;i++)if(c->monitors[i].key==key)return &c->monitors[i];
    for(int i=0;i<MONITOR_MAX;i++)if(!c->monitors[i].key){c->monitors[i].key=key;return &c->monitors[i];}
    return &c->monitors[0];
}
static inline int desk_tray_index(struct DesktopConfig* c,const char* key){
    for(u32 i=0;i<c->tray_count;i++)if(desk_equal(c->trays[i].key,key))return i;
    if(c->tray_count==DESK_TRAY_MAX)return -1;
    int i=c->tray_count++;desk_copy(c->trays[i].key,key,48);return i;
}
static inline int desk_window_on(const struct DeskWindow* w,const struct MonitorInfo* m){
    int x=w->x+w->w/2,y=w->y+w->h/2;
    return x>=m->x&&y>=m->y&&x<m->x+m->width&&y<m->y+m->height;
}
static inline int desk_nearest_edge(const struct MonitorInfo* m,int x,int y){
    int distance=y-m->y,edge=BAR_TOP;
    int d=m->y+m->height-1-y;if(d<distance){distance=d;edge=BAR_BOTTOM;}
    d=x-m->x;if(d<distance){distance=d;edge=BAR_LEFT;}
    d=m->x+m->width-1-x;if(d<distance)edge=BAR_RIGHT;
    return edge;
}
static inline int desk_move_tray(struct DesktopConfig* c,const char* key,const char* before,int hidden){
    int from=desk_tray_index(c,key),to=before?desk_tray_index(c,before):(int)c->tray_count-1;
    if(from<0||to<0)return -1;
    struct DeskTrayPreference v=c->trays[from];v.hidden=!!hidden;
    int step=from<to?1:-1;
    for(int i=from;i!=to;i+=step)c->trays[i]=c->trays[i+step];
    c->trays[to]=v;return 0;
}
static inline void desk_clock(const struct RtcDateTime* t,const struct DesktopConfig* c,char time[16],char date[16]){
    int h=t->hour;if(c->clock_12hour){h%=12;if(!h)h=12;}
    time[0]='0'+h/10;time[1]='0'+h%10;time[2]=':';time[3]='0'+t->minute/10;time[4]='0'+t->minute%10;
    int n=5;if(c->clock_seconds){time[n++]=':';time[n++]='0'+t->second/10;time[n++]='0'+t->second%10;}
    if(c->clock_12hour){time[n++]=' ';time[n++]=t->hour<12?'A':'P';time[n++]='M';}time[n]=0;
    date[0]='0'+t->day/10;date[1]='0'+t->day%10;date[2]='/';date[3]='0'+t->month/10;date[4]='0'+t->month%10;date[5]='/';
    date[6]='2';date[7]='0';date[8]='0'+(t->year/10)%10;date[9]='0'+t->year%10;date[10]=0;
}
#endif
