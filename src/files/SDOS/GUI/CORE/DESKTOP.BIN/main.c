#include "gui_common.h"
#include "desktop_config.h"
#include "shapes.h"
#include "assets.h"
#include "status.h"
#include "desktop_files.h"
#include "desktop_places.h"

static const struct {const char* label;const char* path;u8 color;} icons[]={
    {"Terminal","/SDOS/GUI/CORE/GUI_TERM.BIN",24},{"Files","/SDOS/GUI/APPS/FILES.BIN",178},
    {"Clock","/SDOS/GUI/APPS/CLOCK.BIN",30},{"Network","/SDOS/GUI/APPS/NET.BIN",25},
    {"Snake","/SDOS/GUI/GAMES/SNAKE.BIN",28},{"Memtest","/SDOS/GUI/APPS/MEMTEST.BIN",130},
    {"Settings","/SDOS/GUI/APPS/SETTINGS.BIN",60},{"WinTest","/SDOS/GUI/TEST/WINTEST.BIN",94},
    {"Text mode",0,124},{"Browser","/SDOS/GUI/APPS/BROWSER.BIN",33},{"Task manager","/SDOS/GUI/APPS/TASKMGR.BIN",23},
    {"Recorder","/SDOS/GUI/APPS/RECORDER.BIN",124},{"Paint","/SDOS/GUI/APPS/PAINT.BIN",166}
};
#define RECORDER "/SDOS/GUI/APPS/RECORDER.BIN"
#define ICON_COUNT ((int)(sizeof(icons)/sizeof(icons[0])))
struct Bar {struct MonitorInfo monitor;struct DeskRect rect;int edge,page;};
struct Hit {struct DeskRect r;int kind,value,bar,overflow;};
enum {H_START,H_APP,H_TRAY,H_CLOCK,H_OVERFLOW,H_PAGE,H_ICON,H_BAR,H_LAUNCH,H_UNLOCK,H_GRIP,H_DESKTOP_PAGE,H_SEARCH,H_MENU};
static struct DesktopConfig config;
static int desktop_settings_refresh(const struct KernelApi* a,int* revision,int force){
    int next_revision=a->desktop_control(DESK_REVISION,0,0);
    if(!force&&*revision==next_revision)return 0;
    /* Consume even a failed notification: retry only on a new change or R. */
    *revision=next_revision;
    struct DesktopConfig next;
    if(desk_load(a,&next))return 0;
    config=next;a->desktop_control(DESK_SMOOTH,&config.text_aa,sizeof(int));assets_load(a,&config,force);return 1;
}
static struct Bar bars[MONITOR_MAX];
static int bar_count,hit_count;
static struct Hit hits[512];
static struct TrayItem items[DESK_TRAY_MAX];
static int item_count;
static struct DeskWindow *app_windows,*window_scratch;
static usize app_capacity,scratch_capacity;
static int app_count;
static struct DeskRegions regions;
static struct MonitorLayout layout;
static struct MonitorInfo screens[MONITOR_MAX];
static int screen_count;
static int popup,popup_bar,hover=-1,drag_item=-1,drag_x,drag_y,dragged,selected=-1;
static struct DeskRect poprect;
static u32 hover_since;
static u8* popup_pixels;
static int unlocked,drag_bar=-1,context_x,context_y;
static int tray_shown[MONITOR_MAX][DESK_TRAY_MAX];
static struct DeskRect grid;      /* its corner and the size of a cell */
static int draw_mouse_x=-1,draw_mouse_y=-1;   /* pointer during draw(), for hover highlights */
static int flat_style(void){return (appearance.style&THEME_STYLE_FLAT)!=0;}
static int hovered(int x,int y,int w,int h){return gui_in_rect(draw_mouse_x,draw_mouse_y,x,y,w,h);}
static void add_hit(int x,int y,int w,int h,int kind,int value,int bar){
    if(hit_count<512)hits[hit_count++]=(struct Hit){{x,y,w,h},kind,value,bar,0};
}
static int bar_at(int x,int y){for(int i=0;i<bar_count;i++)if(gui_in_rect(x,y,bars[i].rect.x,bars[i].rect.y,bars[i].rect.w,bars[i].rect.h))return i;return -1;}
static int hit_at(int x,int y){for(int i=hit_count-1;i>=0;i--)if(gui_in_rect(x,y,hits[i].r.x,hits[i].r.y,hits[i].r.w,hits[i].r.h))return i;return -1;}
static void region(int x,int y,int w,int h){if(regions.count<DESK_REGION_MAX&&w>0&&h>0)regions.rects[regions.count++]=(struct DeskRect){x,y,w,h};}
static void app_icon(struct GuiCanvas* c,const u32* icon,int x,int y,int size){
    for(int yy=0;yy<size;yy++)for(int xx=0;xx<size;xx++){
        int x0=xx*DESK_ICON_SIDE/size,y0=yy*DESK_ICON_SIDE/size,x1=(xx+1)*DESK_ICON_SIDE/size,y1=(yy+1)*DESK_ICON_SIDE/size;
        if(x1<=x0)x1=x0+1;
        if(y1<=y0)y1=y0+1;
        int alpha=0,r=0,g=0,b=0;
        for(int j=y0;j<y1;j++)for(int i=x0;i<x1;i++){u32 p=icon[j*DESK_ICON_SIDE+i];int q=(int)(p>>24);
            alpha+=q;r+=q*(int)(p>>16&255);g+=q*(int)(p>>8&255);b+=q*(int)(p&255);}
        if(alpha)gui_cover_pixel(c,x+xx,y+yy,palette_near(r/alpha,g/alpha,b/alpha),alpha/((x1-x0)*(y1-y0)));
    }
}
/* Returns the window's own icon, valid until the next call, or 0. */
static const u32* task_label(const struct KernelApi* a,const struct DeskWindow* window,char text[24],u8* color){
    static struct DeskLabel own;own.task=window->task;int pid=window->pid;
    if(!a->desktop_control(DESK_LABEL_READ,&own,sizeof(own))&&own.name[0]){
        u32 sum=0;int n=0;for(;own.name[n];n++)sum=sum*31+(u8)own.name[n];
        static const u8 colors[]={24,28,94,130,60,25,30,90};*color=colors[sum%8];
        for(n=0;own.name[n]&&n<23;n++)text[n]=own.name[n];
        text[n]=0;return own.has_icon?own.icon:0;
    }
    struct ProcessInfo p;const char* name="Window";*color=67;
    for(usize i=0;a->proc_list(i,&p);i++)if(p.pid==pid){
        name=p.path;for(const char* s=p.path;*s;s++)if(*s=='/')name=s+1;
        /* Built-in apps show their start menu name ("Terminal", not GUI_TERM). */
        for(int j=0;j<ICON_COUNT;j++)if(icons[j].path&&desk_equal(p.path,icons[j].path)){*color=icons[j].color;name=icons[j].label;}
        break;
    }
    int i=0;while(name[i]&&name[i]!='.'&&i<22){text[i]=name[i];i++;}text[i]=0;return 0;
}
static void close_popup(const struct KernelApi* a);
#include "modern.h"
#include "menus.h"
static void focus_window(const struct KernelApi* a,int task){
    a->desktop_control(DESK_WINDOW_FOCUS,&task,sizeof(task));
}
static void refresh_tray(const struct KernelApi* a){
    item_count=0;
    for(u32 n=0;n<DESK_TRAY_MAX;n++){
        struct TrayItem item={.id=n};if(a->desktop_control(TRAY_LIST,&item,sizeof(item)))break;
        int old=config.tray_count,index=desk_tray_index(&config,item.key);
        if(index>=old&&index>=0)config.trays[index].hidden=builtin_kind(item.id)<0;
        items[item_count++]=item;
    }
    for(int i=1;i<item_count;i++){struct TrayItem v=items[i];int j=i;
        while(j&&desk_tray_index(&config,items[j-1].key)>desk_tray_index(&config,v.key)){items[j]=items[j-1];j--;}items[j]=v;}
}
static int refresh_layout(const struct KernelApi* a){
    struct MonitorLayout next={0};if(a->monitor_control(MONITOR_LAYOUT_GET,&next,sizeof(next)))return 0;
    int changed=next.count!=layout.count;
    for(u32 i=0;i<next.count;i++){
        const struct MonitorPlacement* p=&next.outputs[i],*q=&layout.outputs[i];
        if(p->key!=q->key||p->x!=q->x||p->y!=q->y||p->width!=q->width||p->height!=q->height||p->enabled!=q->enabled||p->mirror!=q->mirror)changed=1;
    }
    layout=next;bar_count=screen_count=0;int chosen=-1;
    for(u32 i=0;i<layout.count;i++){
        struct MonitorInfo m={.id=i};if(a->monitor_control(MONITOR_INFO,&m,sizeof(m))||!m.enabled||!m.connected||layout.outputs[i].mirror>=0)continue;
        screens[screen_count++]=m;if(m.key==config.primary_key)chosen=screen_count-1;
    }
    if(chosen<0)chosen=0;
    for(int i=0;i<screen_count;i++){
        if(!config.all_displays&&i!=chosen)continue;
        struct DeskMonitorConfig* pref=desk_monitor(&config,screens[i].key);
        struct Bar* b=&bars[bar_count++];b->monitor=screens[i];b->edge=pref->edge;
        struct MonitorInfo* m=&b->monitor;int vertical=b->edge>=BAR_LEFT;
        int thick=vertical?112:modern()?modern_bar_thickness(m):36;if(thick>(vertical?m->width:m->height))thick=vertical?m->width:m->height;
        b->rect=(struct DeskRect){m->x,m->y,vertical?thick:m->width,vertical?m->height:thick};
        if(b->edge==BAR_BOTTOM)b->rect.y+=m->height-thick;
        if(b->edge==BAR_RIGHT)b->rect.x+=m->width-thick;
    }
    if(popup_bar>=bar_count)popup=0;
    return changed;
}
static int reserve_windows(const struct KernelApi* a,usize used){
    if(used<scratch_capacity)return 0;
    usize limit=(usize)-1/sizeof(*window_scratch);
    if(!a->mem_alloc||!a->mem_free||used>=limit)return -1;
    usize next=scratch_capacity?scratch_capacity:32;
    while(next<=used){if(next>limit/2){next=used+1;break;}next*=2;}
    struct DeskWindow* data=a->mem_alloc(next*sizeof(*data));if(!data)return -1;
    for(usize i=0;i<used;i++)data[i]=window_scratch[i];
    if(window_scratch)a->mem_free(window_scratch);
    window_scratch=data;scratch_capacity=next;return 0;
}
static void free_windows(const struct KernelApi* a){
    if(app_windows)a->mem_free(app_windows);
    if(window_scratch)a->mem_free(window_scratch);
    app_windows=window_scratch=0;app_capacity=scratch_capacity=0;app_count=0;
}
static int refresh_windows(const struct KernelApi* a){
    int n=0,cursor=0,changed=0;
    for(;;){
        struct DeskWindow w={.task=cursor};if(a->desktop_control(DESK_WINDOW_LIST,&w,sizeof(w)))break;
        if(w.task<cursor||w.task==2147483647||n==2147483647)return 0;
        /* Build a separate snapshot: OOM must leave the displayed cache intact. */
        if(reserve_windows(a,(usize)n))return 0;
        window_scratch[n++]=w;cursor=w.task+1;
    }
    if(n!=app_count)changed=1;
    else for(int i=0;i<n;i++){
        const struct DeskWindow *old=&app_windows[i],*next=&window_scratch[i];
        if(old->task!=next->task||old->pid!=next->pid||old->x!=next->x||old->y!=next->y||old->w!=next->w||old->h!=next->h){changed=1;break;}
    }
    if(n){
        struct DeskWindow* old=app_windows;usize capacity=app_capacity;
        app_windows=window_scratch;app_capacity=scratch_capacity;
        window_scratch=old;scratch_capacity=capacity;
    }
    app_count=n;return changed;
}
static void tray_icon(struct GuiCanvas* c,const struct TrayItem* item,int x,int y){
    for(int yy=0;yy<16;yy++)for(int xx=0;xx<16;xx++)if(item->pixels[yy*16+xx]!=255)gui_put_pixel_abs(c,x+xx,y+yy,item->pixels[yy*16+xx]);
}
static void paint_bar(struct GuiCanvas* c,int index,int focus){
    struct Bar* b=&bars[index];struct DeskRect r=b->rect;int vertical=b->edge>=BAR_LEFT;
    if(modern()&&!vertical){paint_bar_modern(c,index,focus);return;}
    paint_panel(c,r.x,r.y,r.w,r.h);region(r.x,r.y,r.w,r.h);
    add_hit(r.x,r.y,r.w,r.h,H_BAR,0,index);
    for(int i=0;i<DESK_TRAY_MAX;i++)tray_shown[index][i]=0;
    int sx=r.x+4,sy=r.y+4;
    if(flat_style()){
        /* Flat start button: highlighted while hovered or while the menu is open. */
        if(popup==-1&&popup_bar==index)gui_fill_rect(c,r.x,r.y,36,36,appearance.panel_light);
        else if(hovered(r.x,r.y,36,36))gui_fill_rect(c,r.x,r.y,36,36,appearance.button);
    }
    start_icon(c,sx+2,sy+2,24,hovered(r.x,r.y,36,36)||(popup==-1&&popup_bar==index));
    add_hit(sx,sy,28,28,H_START,0,index);
    struct RtcDateTime t={0};char clock[16]="--:--",date[16]="";
    if(c->api->rtc_get_time&&!c->api->rtc_get_time(&t))desk_clock(&t,&config,clock,date);
    int clockw=100,cx=vertical?r.x+6:r.x+r.w-clockw-4,cy=vertical?r.y+r.h-36:r.y+4;
    if(config.clock_date){gui_draw_text(c,cx,cy+2,appearance.text,date);gui_draw_text(c,cx,cy+16,appearance.text,clock);}
    else gui_draw_text(c,cx,cy+10,appearance.text,clock);
    add_hit(cx,cy,vertical?r.w-12:clockw,28,H_CLOCK,0,index);
    int visible=0;
    for(int i=0;i<item_count;i++){int p=desk_tray_index(&config,items[i].key);if(p<0||!config.trays[p].hidden)visible++;}
    int end=vertical?cy-4:cx-4;
    int available=vertical?end-r.y-96:end-r.x-132,max_tray=available/24;
    if(max_tray<0)max_tray=0;
    if(max_tray>8)max_tray=8;
    int shown=0;
    /* Natural ordering goes left-to-right, or top-to-bottom, toward the clock. */
    int count=visible>max_tray?max_tray:visible;
    int tray_begin=end-(count+1)*24;
    {int x=vertical?r.x+8:tray_begin,y=vertical?tray_begin:r.y+4;
        gui_draw_text(c,x+7,y+9,231,"^");add_hit(x,y,24,28,H_OVERFLOW,0,index);tray_begin+=24;}
    for(int i=0;i<item_count;i++){int p=desk_tray_index(&config,items[i].key);if(p>=0&&config.trays[p].hidden)continue;if(shown>=count)break;
        int x=vertical?r.x+8:tray_begin+shown*24,y=vertical?tray_begin+shown*24:r.y+4;
        tray_icon(c,&items[i],x+4,y+6);add_hit(x,y,24,24,H_TRAY,i,index);tray_shown[index][i]=1;shown++;}
    int start=vertical?r.y+40:r.x+40,finish=end-(count+1)*24-4;
    if(unlocked){int gx=vertical?r.x+40:r.x+35,gy=vertical?r.y+8:r.y+5;
        gui_draw_text(c,gx,gy,245,":");add_hit(gx,gy,12,24,H_GRIP,0,index);start+=12;}
    int step=vertical?28:config.app_style==0?36:config.app_style==1?104:128;
    int room=(finish-start-20)/step;if(room<0)room=0;
    int local=desk_monitor(&config,b->monitor.key)->local_apps,total=0;
    for(int i=0;i<app_count;i++)if(!local||desk_window_on(&app_windows[i],&b->monitor))total++;
    if(room<=0||b->page<0||!total||b->page>(total-1)/room)b->page=0;
    int skip=b->page*room,matched=0,shown_apps=0;
    for(int index=0;index<app_count&&shown_apps<room;index++){
        const struct DeskWindow* app=&app_windows[index];
        if(local&&!desk_window_on(app,&b->monitor))continue;
        if(matched++<skip)continue;
        int i=shown_apps++,task=app->task;int x=vertical?r.x+4:start+i*step,y=vertical?start+i*step:r.y+4;
        int w=vertical?r.w-8:step-4;char label[24];u8 color;const u32* icon=task_label(c->api,app,label,&color);
        if(flat_style()){
            /* Flat app buttons: focused one lighter with a full accent
               underline, the others with a short one; hover lightens. */
            if(task==focus)gui_fill_rect(c,x,y,w,26,appearance.panel_light);
            else if(hovered(x,y,w,26))gui_fill_rect(c,x,y,w,26,appearance.button);
            if(task==focus)gui_fill_rect(c,x,y+24,w,2,appearance.accent);
            else gui_fill_rect(c,x+4,y+24,w-8,2,appearance.accent);
        }else gui_fill_rect(c,x,y,w,26,task==focus?appearance.accent:appearance.button);
        int textx=x+5;
        if(config.app_style!=1){if(icon)app_icon(c,icon,x+5,y+5,16);else{gui_fill_rect(c,x+5,y+5,16,16,color);char initial[2]={label[0],0};gui_draw_text(c,x+9,y+9,231,initial);}textx=x+26;}
        if(config.app_style!=0){int max=(x+w-textx-3)/8;if(max<0)max=0;if(max<23)label[max]=0;gui_draw_text(c,textx,y+9,231,label);}
        add_hit(x,y,w,26,H_APP,task,index);
    }
    if(room&&total>room){int x=vertical?r.x+4:start+room*step,y=vertical?start+room*step:r.y+4;
        gui_draw_text(c,x+3,y+9,231,">");add_hit(x,y,18,24,H_PAGE,0,index);}
}
static void close_popup(const struct KernelApi* a){
    if(popup>0&&builtin_kind((u32)popup)<0){struct TrayEvent e={(u32)popup,TRAY_CLOSE,0,0};a->desktop_control(TRAY_SEND,&e,sizeof(e));}
    popup=0;search_len=0;search_text[0]=0;power_open=0;menu_icon=-1;
}
static void taskbar_menu_action(const struct KernelApi* a,const struct Hit* hit,int* launch){
    if(hit->kind==H_LAUNCH)*launch=hit->value;
    else if(hit->kind==H_UNLOCK)unlocked=!unlocked;
    else return;
    close_popup(a);
}
static void popup_position(void){
    if(popup==-4){
        const struct MonitorInfo* m=&screens[0];
        for(int i=0;i<screen_count;i++)if(gui_in_rect(context_x,context_y,screens[i].x,screens[i].y,screens[i].width,screens[i].height))m=&screens[i];
        int w,h;desktop_menu_size(menu_scale(m),&w,&h);if(w>m->width)w=m->width;
        if(h>m->height)h=m->height;
        poprect=(struct DeskRect){gui_min_int(context_x,m->x+m->width-w),gui_min_int(context_y,m->y+m->height-h),w,h};return;
    }
    if(popup_bar>=bar_count)return;
    struct Bar* b=&bars[popup_bar];struct MonitorInfo* m=&b->monitor;
    int network=popup>0&&builtin_kind((u32)popup)==0;
    int w=popup==-3?200:network?380:popup==-1?280:300,h=popup==-3?92:network?410:popup==-1?44+(ICON_COUNT+2)*26:popup==-2?160:228;
    if(popup==-1&&modern()&&b->edge<BAR_LEFT){int s=ui_scale(m);w=start_menu_w(s);h=start_menu_h(s);}
    if(w>m->width)w=m->width;
    if(h>m->height-b->rect.h&&b->edge<BAR_LEFT)h=m->height-b->rect.h;
    int x=b->rect.x,y=b->rect.y;
    if(b->edge==BAR_BOTTOM){x=popup==-1?m->x:m->x+m->width-w;y=b->rect.y-h;}
    if(b->edge==BAR_TOP){x=popup==-1?m->x:m->x+m->width-w;y=b->rect.y+b->rect.h;}
    if(b->edge==BAR_LEFT){x=b->rect.x+b->rect.w;y=m->y+m->height-h;}
    if(b->edge==BAR_RIGHT){x=b->rect.x-w;y=m->y+m->height-h;}
    if(popup==-3){x=context_x;y=context_y;}
    if(x<m->x)x=m->x;
    if(x+w>m->x+m->width)x=m->x+m->width-w;
    if(y<m->y)y=m->y;
    if(y+h>m->y+m->height)y=m->y+m->height-h;
    poprect=(struct DeskRect){x,y,w,h};
}
static void paint_popup(struct GuiCanvas* c){
    if(!popup)return;
    popup_position();struct DeskRect p=poprect;
    if(popup<0)add_hit(p.x,p.y,p.w,p.h,H_MENU,MENU_NONE,popup_bar);      /* no click goes through to the icons */
    if(popup==-4){region(p.x,p.y,p.w,p.h);paint_desktop_menu(c,p,(p.w+1)/212);return;}
    if(popup==-1&&modern()&&bars[popup_bar].edge<BAR_LEFT){region(p.x,p.y,p.w,p.h);paint_start_modern(c,p);return;}
    gui_fill_rect(c,p.x,p.y,p.w,p.h,appearance.panel);gui_fill_rect(c,p.x,p.y,p.w,1,appearance.border);region(p.x,p.y,p.w,p.h);
    if(popup==-1){
        /* Start menu: every built-in app, click to launch. */
        static const struct MenuItem last[]={{"Power >",MENU_POWER},{"Exit",MENU_EXIT}},back={"< Back",MENU_POWER};
        gui_draw_text(c,p.x+12,p.y+14,appearance.text,power_open?"Power":"Apps");
        if(power_open){for(int i=0;i<=POWER_COUNT;i++)menu_row(c,p.x+4,p.y+34+i*26,p.w-8,24,1,i<POWER_COUNT?&power_menu[i]:&back);return;}
        for(int i=0;i<2;i++)menu_row(c,p.x+4,p.y+34+(ICON_COUNT+i)*26,p.w-8,24,1,&last[i]);
        for(int i=0;i<ICON_COUNT;i++){
            int y=p.y+34+i*26;
            if(hovered(p.x+4,y,p.w-8,24))gui_fill_rect(c,p.x+4,y,p.w-8,24,flat_style()?appearance.panel_light:appearance.button);
            gui_fill_rect(c,p.x+10,y+4,16,16,icons[i].color);
            char initial[2]={icons[i].label[0],0};gui_draw_text(c,p.x+14,y+8,231,initial);
            gui_draw_text(c,p.x+34,y+8,appearance.text,icons[i].label);
            add_hit(p.x+4,y,p.w-8,24,H_LAUNCH,i,popup_bar);
        }
    }else if(popup==-3){
        status_button(c,p.x+6,p.y+6,p.w-12,"Settings");add_hit(p.x+6,p.y+6,p.w-12,24,H_LAUNCH,6,popup_bar);
        status_button(c,p.x+6,p.y+34,p.w-12,"Terminal");add_hit(p.x+6,p.y+34,p.w-12,24,H_LAUNCH,0,popup_bar);
        status_button(c,p.x+6,p.y+62,p.w-12,unlocked?"Lock taskbar":"Unlock taskbar");add_hit(p.x+6,p.y+62,p.w-12,24,H_UNLOCK,0,popup_bar);
    }else if(popup==-2){
        gui_draw_text(c,p.x+12,p.y+12,231,"Tray icons - drag to reorder");
        int n=0;for(int i=0;i<item_count;i++){if(tray_shown[popup_bar][i])continue;
            int x=p.x+12+(n%9)*30,y=p.y+38+(n/9)*28;n++;
            tray_icon(c,&items[i],x+4,y+4);add_hit(x,y,26,26,H_TRAY,i,popup_bar);hits[hit_count-1].overflow=1;}
        if(!n)gui_draw_text(c,p.x+12,p.y+44,245,"Drag icons here to hide them.");
    }else{
        int kind=builtin_kind((u32)popup);
        if(kind>=0)status_popup(c,kind,p.x,p.y,p.w,p.h);
        else{
            struct TrayPopup out={(u32)popup,TRAY_POPUP_W,TRAY_POPUP_H,popup_pixels};
            if(popup_pixels&&!c->api->desktop_control(TRAY_PIXELS,&out,sizeof(out)))
                for(int y=0;y<out.height&&y+8<p.h;y++)for(int x=0;x<out.width&&x+6<p.w;x++)gui_put_pixel_abs(c,p.x+6+x,p.y+8+y,popup_pixels[y*out.width+x]);
            else gui_draw_text(c,p.x+12,p.y+16,231,"Waiting for application popup...");
        }
    }
}
/* Sizes of an icon in pixels: its picture, its text, and the box with both. */
static int icon_text=8,icon_box_w=96,icon_box_h=76,icon_unit=1,icon_screen_x,icon_screen_y;
static struct DeskRect icon_area;     /* the boxes stay in here */
static void icon_sizes(int k){
    static const int pictures[]={32,80,128},texts[]={8,12,16},widths[]={96,140,184};
    int i=config.icon_size;icon_unit=k;icon_picture=pictures[i]*k;icon_text=texts[i]*k;icon_box_w=widths[i]*k;
    icon_box_h=icon_picture+2*icon_text+28*k;
}
static void paint_icon(struct GuiCanvas* c,const struct DesktopFile* f,int ix,int iy){
    int k=icon_unit,n=icon_picture,x=ix+(icon_box_w-n)/2,y=iy+6*k;
    char label[23];const char* name=f->name;
    if(name[0]>='0'&&name[0]<='9'&&name[1]>='0'&&name[1]<='9'&&name[2]==' ')name+=3;
    desk_copy(label,name,sizeof(label));int len=0;while(label[len])len++;
    if(f->shortcut&&suffix_ci(label,".shortcut")){len-=9;label[len]=0;}
    if(f->bitmap.pixels&&f->bitmap.width&&f->bitmap.height)paint_bitmap(c,&f->bitmap,x,y,n);
    else if(f->directory)paint_folder(c,x,y,n);
    else if(f->shortcut){char initial[2]={label[0],0};round_rect(c,x+n/16,y+n/16,n*14/16,n*14/16,n/8,24);gui_draw_text_px(c,x+n/4,y+n/4,231,initial,n/2);}
    else paint_sheet(c,x,y,n);
    /* Two lines of 11 letters, divided at a blank if there is one. */
    int first=len>11?11:len,next=first;
    if(len>11)for(int i=11;i>0;i--)if(label[i]==' '){first=i;next=i+1;break;}
    char line[12];desk_copy(line,label,(usize)first+1);
    y+=n+icon_text/2+6*k;
    gui_draw_text_px(c,ix+(icon_box_w-first*icon_text)/2,y,231,line,icon_text);
    if(len>next){int rest=len-next;if(rest>11)rest=11;
        desk_copy(line,label+next,(usize)rest+1);gui_draw_text_px(c,ix+(icon_box_w-rest*icon_text)/2,y+icon_text+2*k,231,line,icon_text);}
}
/* Where an icon is on the screen. */
static void icon_place(const struct DesktopFile* f,int* x,int* y){
    if(f->free){
        *x=gui_min_int(icon_area.x+icon_area.w-icon_box_w,icon_screen_x+f->x*icon_unit);if(*x<icon_area.x)*x=icon_area.x;
        *y=gui_min_int(icon_area.y+icon_area.h-icon_box_h,icon_screen_y+f->y*icon_unit);if(*y<icon_area.y)*y=icon_area.y;
        return;
    }
    int slot=f->cell%(grid_columns*grid_rows);*x=grid.x+slot%grid_columns*grid.w;*y=grid.y+slot/grid_columns*grid.h;
}
/* Free icons go into the nearest cells when the grid is wanted again. */
static void icons_to_grid(const struct KernelApi* a){
    int size=grid_columns*grid_rows,any=0;
    for(int i=0;i<desktop_count;i++){
        struct DesktopFile* f=&desktop_files[i];if(!f->free)continue;
        int x,y,best=f->cell,page=f->cell/size;long long least=-1;icon_place(f,&x,&y);
        for(int s=0;s<size;s++){
            int cell=page*size+s,other=icon_at(cell);if(other>=0&&other!=i)continue;
            long long dx=grid.x+s%grid_columns*grid.w-x,dy=grid.y+s/grid_columns*grid.h-y,d=dx*dx+dy*dy;
            if(least<0||d<least){least=d;best=cell;}
        }
        f->free=0;f->kept=0;f->cell=best;any=1;
    }
    if(any)places_keep(a);
}
/* The cell on this page below a point, or -1. */
static int cell_at(int x,int y){
    if(x<grid.x||y<grid.y||!grid.w||!grid.h)return -1;
    int column=(x-grid.x)/grid.w,row=(y-grid.y)/grid.h;
    return column<grid_columns&&row<grid_rows?desktop_page*grid_columns*grid_rows+row*grid_columns+column:-1;
}
static void draw(struct GuiCanvas* c,int focus,int mouse_x,int mouse_y,u32 now){
    c->text_aa=config.text_aa;draw_mouse_x=mouse_x;draw_mouse_y=mouse_y;
    if(asleep){paint_asleep(c);c->api->desktop_control(DESK_REGIONS,&regions,sizeof(regions));c->api->window_present(c->fb,c->screen_w);return;}
    gui_clear(c,appearance.background);hit_count=0;regions.count=0;
    for(int i=0;i<screen_count;i++){
        if(modern()&&!wallpaper.pixels&&!config.wallpaper[0])paint_beam(c,&screens[i]);
        else paint_wallpaper(c,&config,&screens[i]);
    }
    if(screen_count){
        /* k scales the icon grid: 1 for the classic shell, the display's
           unit for the modern one. Icons keep clear of the real bar. */
        struct MonitorInfo m=screens[0];int k=modern()?ui_scale(&m):1;
        struct DeskMonitorConfig* pref=desk_monitor(&config,m.key);
        int horizontal_bar=modern()?modern_bar_thickness(&m):36;
        int x=m.x+12*k,y=m.y+(modern()?12*k:38);
        if(pref->edge==BAR_LEFT)x+=112;if(pref->edge==BAR_TOP)y+=horizontal_bar;
        int bottom=m.y+m.height-(pref->edge==BAR_BOTTOM?horizontal_bar:0)-(modern()?8*k:30);
        icon_sizes(k);int step_w=icon_box_w+4*k,step_h=icon_box_h+6*k;
        int usable=m.width-(pref->edge>=BAR_LEFT?112:0),columns=(usable-24*k)/step_w;if(columns<1)columns=1;
        /* The buttons for other pages need room below the icons, but only when there are other pages. */
        int rows=(bottom-y)/step_h,fewer=(bottom-32*k-y)/step_h,page=desktop_page;if(rows<1)rows=1;if(fewer<1)fewer=1;
        places_layout(columns,rows);if(grid_pages>1&&fewer<rows){desktop_page=page;rows=fewer;places_layout(columns,rows);}
        grid=(struct DeskRect){x,y,step_w,step_h};icon_screen_x=m.x;icon_screen_y=m.y;
        icon_area=(struct DeskRect){m.x+(pref->edge==BAR_LEFT?112:0),m.y+(pref->edge==BAR_TOP?horizontal_bar:0),usable,m.height-(pref->edge<BAR_LEFT?horizontal_bar:0)};
        if(!config.free_icons)icons_to_grid(c->api);
        int page_size=rows*columns,target=icon_moved&&icon_drag>=0&&!config.free_icons?cell_at(mouse_x,mouse_y):-1;
        if(!modern())gui_draw_text(c,x,y-24,231,"SDOS DESKTOP");
        if(target>=0){int slot=target%page_size;round_rect(c,x+slot%columns*step_w,y+slot/columns*step_h,icon_box_w,icon_box_h,4*k,modern()?26:appearance.accent);}
        if(!config.hide_icons)for(int i=0;i<desktop_count;i++){
            struct DesktopFile* f=&desktop_files[i];int slot=f->cell-desktop_page*page_size;
            if(slot<0||slot>=page_size||(icon_moved&&i==icon_drag))continue;
            int ix,iy;icon_place(f,&ix,&iy);
            if(i==selected)round_rect(c,ix,iy,icon_box_w,icon_box_h,4*k,modern()?26:appearance.accent);
            else if(modern()&&hovered(ix,iy,icon_box_w,icon_box_h))round_rect(c,ix,iy,icon_box_w,icon_box_h,4*k,25);
            paint_icon(c,f,ix,iy);
            add_hit(ix,iy,icon_box_w,icon_box_h,H_ICON,i,0);
        }
        if(grid_pages>1&&!config.hide_icons){
            int bx=x+usable-192*k,by=bottom-28*k;
            gui_fill_rect_abs(c,bx,by,168*k,20*k,24);
            gui_draw_text_scaled(c,bx+6*k,by+6*k,231,"Previous      Next",k);
            add_hit(bx,by,84*k,20*k,H_DESKTOP_PAGE,-1,0);
            add_hit(bx+84*k,by,84*k,20*k,H_DESKTOP_PAGE,1,0);}
        gui_draw_text_scaled(c,x,bottom-10*k,245,desktop_notice[0]?desktop_notice:asset_notice,k);
        if(icon_moved&&icon_drag>=0&&icon_drag<desktop_count&&mouse_x>=0)paint_icon(c,&desktop_files[icon_drag],mouse_x-icon_x,mouse_y-icon_y);
    }
    struct DeskGlass glass={0};glass.style=appearance.chrome;glass.background=c->fb;glass.stride=c->screen_w;
    if(appearance.chrome.enabled>>8)for(int i=0;i<bar_count;i++)glass.rects[glass.count++]=bars[i].rect;
    int glass_ok=!c->api->desktop_control(DESK_GLASS,&glass,sizeof(glass));
    for(int i=0;i<bar_count;i++)paint_bar(c,i,focus);
    if(!glass_ok)for(int i=0;i<bar_count;i++){struct DeskRect r=bars[i].rect;
        for(int y=r.y;y<r.y+r.h;y++)for(int x=r.x;x<r.x+r.w;x++)if(c->fb[y*c->screen_w+x]==255)c->fb[y*c->screen_w+x]=appearance.panel;}
    paint_popup(c);
    if(dragged&&drag_item>=0){int x=gui_min_int(gui_max_int(0,mouse_x+12),c->screen_w-24),y=gui_min_int(gui_max_int(0,mouse_y+12),c->screen_h-24);
        gui_fill_rect(c,x,y,24,24,appearance.accent);tray_icon(c,&items[drag_item],x+4,y+4);region(x,y,24,24);}
    int h=hit_at(mouse_x,mouse_y);
    if(h>=0&&h==hover&&now-hover_since>=500&&!popup&&hits[h].kind==H_TRAY){
        const char* label=items[hits[h].value].label;int n=0;while(label[n]&&n<44)n++;
        struct MonitorInfo* m=&bars[hits[h].bar].monitor;int w=n*8+12;if(w>m->width)w=m->width;
        int x=mouse_x,y=mouse_y-28;if(x+w>m->x+m->width)x=m->x+m->width-w;if(y<m->y)y=mouse_y+24;
        if(y+22>c->screen_h)y=c->screen_h-22;
        gui_fill_rect(c,x,y,w,22,236);gui_draw_text(c,x+6,y+7,231,label);region(x,y,w,22);
    }
    c->api->desktop_control(DESK_REGIONS,&regions,sizeof(regions));c->api->window_present(c->fb,c->screen_w);
}
void app_main(const struct KernelApi* a){
    if(!a->desktop_control)return;
    int rc;do{rc=a->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(a);}while(rc>0);
    if(rc<0||a->desktop_start(DESKTOP_SHELL)){a->desktop_start(DESKTOP_DISCONNECT);return;}
    int revision=a->desktop_control(DESK_REVISION,0,0);
    struct GuiCanvas c;gui_canvas_init(&c,a,640,480);desk_load(a,&config);a->desktop_control(DESK_SMOOTH,&config.text_aa,sizeof(int));assets_load(a,&config,1);status_init(a);
    sdos_ensure_home(a);
    /* Without EZBOOT nobody has started the service for apps yet. */
    struct UserInfo self;
    if(desktop_app_ask(a,0xffffffffU)==APPBOX_NO_SERVICE&&a->ipc_control&&a->fs_is_file(APPBOX_SERVICE)&&
       !a->user_control(USER_CURRENT,0,&self,sizeof(self))&&self.superadmin)appbox_start(a);
    places_load(a);desktop_files_refresh(a);
    popup_pixels=a->mem_alloc(TRAY_POPUP_W*TRAY_POPUP_H);
    int dirty=1,previous=0,last_focus=-1,tray_rev=-1,mouse_x=-1,mouse_y=-1;
    u32 poll=0,second=~0U,battery_time=0;int hotkeys=a->desktop_control(DESK_HOTKEY,0,0);
    for(;;){
        if(a->desktop_start(DESKTOP_EXIT_PENDING)>0)break;
        u32 now=a->uptime_ms?a->uptime_ms():0;
        if(desktop_settings_refresh(a,&revision,0)){refresh_layout(a);close_popup(a);dirty=1;}
        int hotkey=a->desktop_control(DESK_HOTKEY,0,0);if(hotkey!=hotkeys){hotkeys=hotkey;a->proc_spawn(RECORDER,"--toggle",1);}
        if(now/1000!=second){second=now/1000;int read_battery=now-battery_time>=30000;
            if(read_battery)battery_time=now;
            status_update(a,read_battery);dirty=1;
            if(second%2==0&&icon_drag<0&&desktop_apps_changed(a)&&desktop_files_refresh(a))selected=-1;}
        int rev=a->desktop_control(DESK_TRAY_REVISION,0,0);if(tray_rev!=rev&&drag_item<0){tray_rev=rev;refresh_tray(a);dirty=1;
            int there=popup<=0;for(int i=0;i<item_count;i++)there|=items[i].id==(u32)popup;
            if(!there)close_popup(a);}      /* the program took its icon away */
        if(dirty||now-poll>=250){
            poll=now;if(refresh_layout(a)){gui_canvas_init(&c,a,640,480);dirty=1;}
            if(refresh_windows(a))dirty=1;
            int f=a->desktop_start(DESKTOP_FOCUSED_TASK);if(f!=last_focus){last_focus=f;dirty=1;}
        }
        int launch=-1,file_launch=-1,action=MENU_NONE;char key=a->read_char_nonblock();
        if(popup>0&&builtin_kind((u32)popup)==0&&net_form&&wifi_enabled){
            network_text_key(key);
            if(key)dirty=1;
        }else if(popup==-1&&modern()&&key&&key!=27){
            /* Typing in the open start menu searches the app list. */
            search_key(a,key,&launch);dirty=1;
        }else{
            if(key>='1'&&key<='9')launch=key-'1';
            if(key=='b'||key=='B')launch=9;
            if(key=='t'||key=='T')launch=10;
            if(key=='r'||key=='R'){
                if(desktop_settings_refresh(a,&revision,1))refresh_layout(a);
                if(desktop_files_refresh(a))selected=-1;
                icon_drag=-1;icon_moved=0;
                dirty=1;
            }
        }
        if(key==27){close_popup(a);dirty=1;}
        struct MouseState m;
        if(!a->mouse_get_state(&m)){
            mouse_x=m.x;mouse_y=m.y;int h=hit_at(m.x,m.y);
            if(h!=hover){hover=h;hover_since=now;dirty=1;}
            if(h>=0&&now-hover_since>=500&&now-hover_since<600)dirty=1;
            int pressed=(m.buttons&1)&&!(previous&1),released=!(m.buttons&1)&&(previous&1);
            if((m.buttons&2)&&!(previous&2)){int b=bar_at(m.x,m.y);if(b>=0){close_popup(a);popup=-3;popup_bar=b;context_x=m.x;context_y=m.y;dirty=1;}
                else if(!(popup&&gui_in_rect(m.x,m.y,poprect.x,poprect.y,poprect.w,poprect.h))&&m.x>=0&&screen_count){
                    close_popup(a);popup=-4;popup_bar=0;context_x=m.x;context_y=m.y;menu_icon=selected=h>=0&&hits[h].kind==H_ICON?hits[h].value:-1;dirty=1;}}
            if(pressed){
                if(popup>0&&gui_in_rect(m.x,m.y,poprect.x,poprect.y,poprect.w,poprect.h)){
                    int x=m.x-poprect.x,y=m.y-poprect.y,kind=builtin_kind(popup);
                    if(kind==0){
                        network_click(a,x,y,poprect.w);
                    }else if(kind==1){
                        if(y>=48&&y<80){volume=(x-16)*100/(poprect.w-32);if(volume<0)volume=0;if(volume>100)volume=100;a->desktop_control(DESK_VOLUME,&volume,sizeof(volume));}
                        if(y>=108&&y<212){struct AudioInfo info;int index=(y-108)/26;if(!a->audio_get_info(index,&info)&&info.available)a->audio_set_active(info.name);}
                    }else if(kind<0){struct TrayEvent e={(u32)popup,TRAY_CLICK,x-6,y-8};a->desktop_control(TRAY_SEND,&e,sizeof(e));}
                    dirty=1;
                }else if(h>=0){
                    struct Hit hit=hits[h];popup_bar=hit.bar;
                    if(hit.kind==H_ICON){icon_drag=hit.value;icon_moved=0;icon_x=m.x-hit.r.x;icon_y=m.y-hit.r.y;drag_x=m.x;drag_y=m.y;selected=hit.value;close_popup(a);}
                    if(hit.kind==H_DESKTOP_PAGE){desktop_page+=hit.value;if(desktop_page<0)desktop_page=0;if(desktop_page>=grid_pages)desktop_page=grid_pages-1;close_popup(a);}
                    if(hit.kind==H_APP){focus_window(a,hit.value);close_popup(a);}
                    if(hit.kind==H_START){int old=popup;close_popup(a);popup=old==-1?0:-1;}
                    if(hit.kind==H_SEARCH){if(popup!=-1){close_popup(a);popup=-1;}}
                    if(hit.kind==H_CLOCK){launch=2;close_popup(a);}
                    if(hit.kind==H_PAGE){bars[hit.bar].page++;close_popup(a);}
                    if(hit.kind==H_OVERFLOW){int old=popup;close_popup(a);popup=old==-2?0:-2;}
                    if(hit.kind==H_TRAY){drag_item=hit.value;drag_x=m.x;drag_y=m.y;dragged=0;}
                    taskbar_menu_action(a,&hit,&launch);
                    if(hit.kind==H_MENU)action=hit.value;
                    if((hit.kind==H_BAR||hit.kind==H_GRIP)&&unlocked){drag_bar=hit.bar;close_popup(a);}
                    dirty=1;
                }else if(popup||selected>=0){close_popup(a);selected=-1;dirty=1;}
            }
            /* The queued release retains the final pointer position even if
               drawing was too slow to observe the last held-button sample. */
            if(((m.buttons&1)||released)&&drag_bar>=0){
                struct MonitorInfo target=bars[drag_bar].monitor;
                if(!config.all_displays)for(int i=0;i<screen_count;i++)if(gui_in_rect(m.x,m.y,screens[i].x,screens[i].y,screens[i].width,screens[i].height))target=screens[i];
                desk_monitor(&config,target.key)->edge=desk_nearest_edge(&target,m.x,m.y);
                if(!config.all_displays)config.primary_key=target.key;
                refresh_layout(a);dirty=1;
            }
            if(released&&drag_bar>=0){drag_bar=-1;desk_save(a,&config);dirty=1;}
            /* An icon opens when the button goes up, unless it was moved in between. */
            if(icon_drag>=0&&m.x>=0&&((m.buttons&1)||released)){
                if(gui_abs_int(m.x-drag_x)>5||gui_abs_int(m.y-drag_y)>5)icon_moved=1;
                if(icon_moved)dirty=1;
            }
            if(icon_drag>=0&&!(m.buttons&1)){
                if(m.x<0||icon_drag>=desktop_count){}          /* another window took the mouse */
                else if(!icon_moved)file_launch=icon_drag;
                else{
                    int cell=h>=0&&hits[h].kind==H_DESKTOP_PAGE?desktop_page+hits[h].value:-1;
                    if(cell>=0&&cell<grid_pages){cell=first_free(cell);if(cell>=0)desktop_page=cell/(grid_columns*grid_rows);}
                    else cell=bar_at(m.x,m.y)<0?cell_at(m.x,m.y):-1;
                    if(config.free_icons&&bar_at(m.x,m.y)<0&&!(h>=0&&hits[h].kind==H_DESKTOP_PAGE))
                        place_free(a,icon_drag,(gui_max_int(icon_area.x,m.x-icon_x)-icon_screen_x)/icon_unit,(gui_max_int(icon_area.y,m.y-icon_y)-icon_screen_y)/icon_unit);
                    else place_icon(a,icon_drag,cell);
                }
                icon_drag=-1;icon_moved=0;dirty=1;
            }
            if(((m.buttons&1)||released)&&drag_item>=0&&(gui_abs_int(m.x-drag_x)>5||gui_abs_int(m.y-drag_y)>5)){
                dragged=1;dirty=1;
                if(h>=0&&hits[h].kind==H_OVERFLOW){if(popup!=-2)close_popup(a);popup=-2;popup_bar=hits[h].bar;}
            }
            if(released&&drag_item>=0){
                if(dragged){
                    int valid=0,hidden=0;const char* before=0;
                    if(h>=0&&hits[h].kind==H_TRAY){valid=1;hidden=hits[h].overflow;before=items[hits[h].value].key;}
                    else if((h>=0&&hits[h].kind==H_OVERFLOW)||(popup==-2&&gui_in_rect(m.x,m.y,poprect.x,poprect.y,poprect.w,poprect.h))){valid=1;hidden=1;}
                    else if(bar_at(m.x,m.y)>=0)valid=1;
                    if(valid&&!desk_move_tray(&config,items[drag_item].key,before,hidden)){desk_save(a,&config);tray_rev=-1;}
                }else if(!dragged){u32 id=items[drag_item].id;int old=popup;close_popup(a);
                    if(old!=(int)id){popup=(int)id;if(builtin_kind(id)<0){struct TrayEvent e={id,TRAY_OPEN,0,0};a->desktop_control(TRAY_SEND,&e,sizeof(e));}}}
                drag_item=-1;dirty=1;
            }
            previous=m.buttons;
        }
        if(action){dirty=1;if(menu_action(a,action))break;}
        if(launch>=0){dirty=1;if(!icons[launch].path){a->desktop_start(DESKTOP_REQUEST_TEXT);break;}a->proc_spawn(icons[launch].path,"",1);}
        /* One click opens an icon; the second one of a double click must not open it again. */
        if(file_launch>=0){static int opened=-1;static u32 opened_at;int twice=file_launch==opened&&now-opened_at<600;opened=file_launch;opened_at=now;if(twice)file_launch=-1;}
        if(file_launch>=0){selected=file_launch;dirty=1;if(desktop_file_open(a,file_launch)<0)asset_notice="Could not open desktop item. Check shortcut command.";}
        if(connect_pending){network_message="Connecting...";dirty=1;}
        if(scan_pending){network_message="Scanning for Wi-Fi networks...";dirty=1;}
        if(dirty){draw(&c,last_focus,mouse_x,mouse_y,now);dirty=0;}
        if(asleep){
            u32 from=a->uptime_ms?a->uptime_ms():0;for(int i=0;i<200&&(!a->uptime_ms||a->uptime_ms()-from<300);i++)gui_idle(a);   /* until it is on the screen */
            if(a->power_suspend)a->power_suspend();
            for(int i=0;i<16&&a->read_char_nonblock();i++){}
            asleep=0;dirty=1;previous=0;continue;
        }
        /* Pictures are read in the size and quality that they are shown in. */
        if((icon_loaded!=icon_picture||icon_smooth!=config.text_aa)&&icon_drag<0){icon_loaded=icon_picture;icon_smooth=config.text_aa;if(desktop_files_refresh(a))selected=-1;dirty=1;}
        if(places_changed){places_changed=0;if(places_save(a)){desktop_notice="The new place could not be saved.";dirty=1;}}
        if(scan_pending||connect_pending)gui_idle(a);
        if(scan_pending){
            scan_pending=0;net_page=0;networks=(struct WifiNetworkList){0};
            int result=a->wifi_control?a->wifi_control(WIFI_CONTROL_SCAN,0,&networks,sizeof(networks)):-1;
            network_message=result==-2?"Disconnect before scanning.":result?"Scan failed / no supported Wi-Fi adapter.":networks.count?"Choose a network to connect.":"No networks found. Try scanning again.";
            dirty=1;
        }
        if(connect_pending){
            connect_pending=0;struct WifiConnectRequest request={0};desk_copy(request.ssid,net_ssid,sizeof(request.ssid));desk_copy(request.password,net_password,sizeof(request.password));request.open=!request.password[0];
            if(net_selected>=0&&net_selected<(int)networks.count&&(!networks.networks[net_selected].ssid[0]||desk_equal(request.ssid,networks.networks[net_selected].ssid))){
                request.use_bssid=1;for(int i=0;i<6;i++)request.bssid[i]=networks.networks[net_selected].bssid[i];}
            if(wifi.connected&&a->wifi_control)a->wifi_control(WIFI_CONTROL_DISCONNECT,0,&wifi,sizeof(wifi));
            int result=a->wifi_control?a->wifi_control(WIFI_CONTROL_CONNECT,&request,&wifi,sizeof(wifi)):-1;
            for(usize i=0;i<sizeof(request.password);i++)request.password[i]=0;
            for(int i=0;i<65;i++)net_password[i]=0;
            network_message=result?"Connection failed; check WIFI STATUS.":"Wi-Fi connected.";status_update(a,0);dirty=1;
            if(!result)net_form=0;
        }
        gui_idle(a);
    }
    close_popup(a);if(theme_handle)a->lib_close(theme_handle);if(battery_handle>0)a->lib_close(battery_handle);
    desktop_files_free(a);
    if(places)a->mem_free(places);
    free_windows(a);
    if(wallpaper.pixels)a->mem_free(wallpaper.pixels);
    if(wallpaper.alpha)a->mem_free(wallpaper.alpha);
    if(popup_pixels)a->mem_free(popup_pixels);
    gui_canvas_close(&c);
    a->desktop_start(DESKTOP_DISCONNECT);
}
