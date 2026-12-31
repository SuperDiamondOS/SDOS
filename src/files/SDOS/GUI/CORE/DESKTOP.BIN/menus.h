/* The right-click menu of the desktop, and what the start menu offers below Power. Included by main.c. */
enum {MENU_NONE,MENU_OPEN,MENU_SMALL,MENU_MEDIUM,MENU_LARGE,MENU_FREE,MENU_HIDE,MENU_SMOOTH,MENU_ARRANGE,MENU_REFRESH,
      MENU_FILES,MENU_TERMINAL,MENU_RECORD,MENU_PERSONAL,MENU_DISPLAY,MENU_SETTINGS,
      MENU_POWER,MENU_SHUTDOWN,MENU_REBOOT,MENU_SEMIREBOOT,MENU_SUSPEND,MENU_HIBERNATE,MENU_EXIT};
struct MenuItem {const char* label;int action;};
static const struct MenuItem desktop_menu[]={
    {"Open",MENU_OPEN},{0,0},
    {"Small icons",MENU_SMALL},{"Medium icons",MENU_MEDIUM},{"Large icons",MENU_LARGE},{0,0},
    {"Free icon movement",MENU_FREE},{"Show desktop icons",MENU_HIDE},{"Anti-aliasing",MENU_SMOOTH},{0,0},
    {"Arrange icons",MENU_ARRANGE},{"Refresh",MENU_REFRESH},{0,0},
    {"Files",MENU_FILES},{"Terminal",MENU_TERMINAL},{"Record screen",MENU_RECORD},{0,0},
    {"Personalization",MENU_PERSONAL},{"Display",MENU_DISPLAY},{"Settings",MENU_SETTINGS}};
#define DESKTOP_MENU_COUNT ((int)(sizeof(desktop_menu)/sizeof(desktop_menu[0])))
/* Only what this computer can do: see kernel_api_power_... */
static const struct MenuItem power_menu[]={
    {"Shut down",MENU_SHUTDOWN},{"Reboot",MENU_REBOOT},
#ifndef SDOS_ARM32
    {"Semireboot",MENU_SEMIREBOOT},{"Suspend",MENU_SUSPEND},
#endif
#if SDOS_HIBERNATES
    {"Hibernate",MENU_HIBERNATE},
#endif
};
#define POWER_COUNT ((int)(sizeof(power_menu)/sizeof(power_menu[0])))
static int menu_icon=-1;           /* the icon that was clicked, or -1 */
static int menu_first(void){return menu_icon>=0?0:2;}       /* no "Open" beside the icons */
static int menu_marked(int action){
    if(action>=MENU_SMALL&&action<=MENU_LARGE)return config.icon_size==action-MENU_SMALL;
    return action==MENU_FREE?config.free_icons:action==MENU_HIDE?!config.hide_icons:action==MENU_SMOOTH?config.text_aa:0;
}
static int menu_scale(const struct MonitorInfo* m){return modern()?ui_scale(m):1;}
static void desktop_menu_size(int s,int* w,int* h){
    *w=212*s;*h=8*s;for(int i=menu_first();i<DESKTOP_MENU_COUNT;i++)*h+=desktop_menu[i].label?24*s:9*s;
}
static void menu_row(struct GuiCanvas* c,int x,int y,int w,int h,int s,const struct MenuItem* item){
    if(hovered(x,y,w,h))gui_fill_rect_abs(c,x,y,w,h,modern()?238:flat_style()?appearance.panel_light:appearance.button);
    text_s(c,x+26*s,y+(h-8*s)/2,modern()?231:appearance.text,item->label,s);
    if(item->action>=MENU_SMALL&&item->action<=MENU_LARGE){if(menu_marked(item->action))round_rect(c,x+9*s,y+(h-8*s)/2,8*s,8*s,4*s,39);}
    else if(item->action>=MENU_FREE&&item->action<=MENU_SMOOTH){
        int side=12*s,bx=x+7*s,by=y+(h-side)/2,on=menu_marked(item->action);
        round_rect(c,bx,by,side,side,2*s,on?39:245);
        if(!on)round_rect(c,bx+s,by+s,side-2*s,side-2*s,s,modern()?235:appearance.panel);
        else{static const u16 tick[16]={0,0,0,0x0006,0x000E,0x001C,0x0038,0x6070,0x70E0,0x39C0,0x1F80,0x0F00,0x0600,0,0,0};art(c,tick,bx-2*s,by-2*s,s,16);}
    }
    add_hit(x,y,w,h,H_MENU,item->action,popup_bar);
}
static void paint_desktop_menu(struct GuiCanvas* c,struct DeskRect p,int s){
    round_rect(c,p.x,p.y,p.w,p.h,0,modern()?240:appearance.border);
    gui_fill_rect_abs(c,p.x+1,p.y+1,p.w-2,p.h-2,modern()?235:appearance.panel);
    int y=p.y+4*s;
    for(int i=menu_first();i<DESKTOP_MENU_COUNT;i++){
        if(!desktop_menu[i].label){gui_fill_rect_abs(c,p.x+8*s,y+4*s,p.w-16*s,s,modern()?240:appearance.border);y+=9*s;continue;}
        menu_row(c,p.x+2*s,y,p.w-4*s,24*s,s,&desktop_menu[i]);y+=24*s;
    }
}
static const int rail_actions[2]={MENU_POWER,MENU_EXIT};
/* Beside Power in the start menu. */
static void paint_power_menu(struct GuiCanvas* c,int x,int bottom,int s){
    int w=150*s,h=(POWER_COUNT*30+8)*s,y=bottom-h;
    gui_fill_rect_abs(c,x,y,w,h,240);gui_fill_rect_abs(c,x+1,y+1,w-2,h-2,235);
    for(int i=0;i<POWER_COUNT;i++)menu_row(c,x+2*s,y+4*s+i*30*s,w-4*s,30*s,s,&power_menu[i]);
}
static void settings_changed(const struct KernelApi* a){if(desk_save(a,&config))desktop_notice="The settings could not be saved.";}
/* The screen is dark and says how to go on while nothing runs. */
static int asleep;
static void paint_asleep(struct GuiCanvas* c){
    regions.count=0;hit_count=0;gui_clear(c,16);region(0,0,c->screen_w,c->screen_h);
    if(screen_count){int s=ui_scale(&screens[0]);gui_draw_text_scaled(c,screens[0].x+24*s,screens[0].y+24*s,240,"Suspended. Press a key to go on.",s);}
}
/* 1: the desktop ends. */
static int menu_action(const struct KernelApi* a,int action){
    static const char settings[]="/SDOS/GUI/APPS/SETTINGS.BIN";
    if(action==MENU_POWER){power_open=!power_open;return 0;}
    int icon=menu_icon;close_popup(a);
    if(action==MENU_OPEN){if(desktop_file_open(a,icon)<0)asset_notice="Could not open desktop item. Check shortcut command.";}
    else if(action>=MENU_SMALL&&action<=MENU_LARGE){config.icon_size=action-MENU_SMALL;settings_changed(a);}
    else if(action==MENU_FREE){config.free_icons=!config.free_icons;settings_changed(a);}
    else if(action==MENU_HIDE){config.hide_icons=!config.hide_icons;settings_changed(a);}
    else if(action==MENU_SMOOTH){config.text_aa=!config.text_aa;settings_changed(a);}
    else if(action==MENU_ARRANGE){place_count=0;desktop_page=0;places_changed=1;}
    else if(action==MENU_REFRESH){if(desktop_files_refresh(a))selected=-1;}
    else if(action==MENU_FILES)a->proc_spawn("/SDOS/GUI/APPS/FILES.BIN","",1);
    else if(action==MENU_TERMINAL)a->proc_spawn("/SDOS/GUI/CORE/GUI_TERM.BIN","",1);
    else if(action==MENU_RECORD)a->proc_spawn(RECORDER,"",1);
    else if(action==MENU_PERSONAL)a->proc_spawn(settings,"personalization",1);
    else if(action==MENU_DISPLAY)a->proc_spawn(settings,"display",1);
    else if(action==MENU_SETTINGS)a->proc_spawn(settings,"",1);
    else if(action==MENU_SHUTDOWN){if(a->power_shutdown)a->power_shutdown();}
    else if(action==MENU_REBOOT){if(a->power_reboot)a->power_reboot();}
    else if(action==MENU_SEMIREBOOT){if(!a->power_semireboot||a->power_semireboot(0))asset_notice="Semireboot refused. POWER SEMIREBOOT in a terminal says why.";}
    else if(action==MENU_SUSPEND)asleep=1;
    else if(action==MENU_HIBERNATE){if(a->power_hibernate)a->power_hibernate();asset_notice="Hibernation ended. POWER HIBERNATE in a terminal says more.";}
    else if(action==MENU_EXIT){a->desktop_start(DESKTOP_REQUEST_LOGIN);return 1;}
    return 0;
}
