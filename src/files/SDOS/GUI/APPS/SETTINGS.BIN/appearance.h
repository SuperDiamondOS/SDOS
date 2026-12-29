#include "desktop_config.h"
#include "theme_picker.h"
#include "file_picker.h"
static const char* theme_name(const char* path){if(!*path)return "None";const char* n=path;for(;*path;path++)if(*path=='/')n=path+1;return n;}
static void desktop_settings(const struct KernelApi* a,struct GuiCanvas* c){
    struct DesktopConfig cfg;desk_load(a,&cfg);struct MonitorLayout l={0};a->monitor_control(MONITOR_LAYOUT_GET,&l,sizeof(l));
    int page=0,monitor=0,previous=MOUSE_BTN_LEFT,dirty=1,selected=0,scroll=0,editing=0;
    const char* message="Apply saves settings and refreshes the desktop.";
    for(u32 n=0;n<DESK_TRAY_MAX;n++){struct TrayItem t={.id=n};if(a->desktop_control(TRAY_LIST,&t,sizeof(t)))break;
        int old=cfg.tray_count,i=desk_tray_index(&cfg,t.key);if(i>=old&&i>=0)cfg.trays[i].hidden=!(t.key[0]=='s'&&t.key[1]=='d'&&t.key[2]=='o'&&t.key[3]=='s'&&t.key[4]=='.');}
    for(;;){
        if(a->desktop_start(DESKTOP_EXIT_PENDING)>0)break;
        struct DeskMonitorConfig* m=desk_monitor(&cfg,l.count?l.outputs[monitor].key:0);
        if(dirty){
            gui_clear(c,232);gui_draw_window(c,0,0,c->view_w,c->view_h,"SETTINGS - Personalization");
            close_box(c);
            button(c,12,26,150,"Taskbar + clock",page==0?34:24);button(c,170,26,150,"Tray icons",page==1?34:24);button(c,328,26,164,"Themes + wallpaper",page==2?34:24);
            if(page==0){
                button(c,12,58,216,"Selected monitor",24);value(c,240,64,monitor);
                button(c,12,86,240,cfg.all_displays?"Taskbars: every display":"Taskbar: one display",24);
                button(c,264,86,228,"Use selected as primary",24);
                static const char* edges[]={"Edge: bottom","Edge: top","Edge: left","Edge: right"};
                button(c,12,114,240,edges[m->edge],24);
                button(c,264,114,228,m->local_apps?"Apps: on this monitor":"Apps: all monitors",24);
                static const char* styles[]={"App buttons: icons","App buttons: names","App buttons: icons + names"};
                button(c,12,150,300,styles[cfg.app_style],24);
                button(c,12,186,240,cfg.clock_12hour?"Clock: 12 hour + AM/PM":"Clock: 24 hour",24);
                button(c,264,186,228,cfg.clock_seconds?"Show HH:MM:SS":"Show HH:MM",24);
                button(c,12,214,300,cfg.clock_date?"Date: DD/MM/YYYY above clock":"Date: hidden",24);
                gui_draw_text(c,12,250,245,"Edge and app filtering are saved per display.");
                gui_draw_text(c,12,266,245,"Mirrored displays share their source taskbar.");
            }else if(page==1){
                gui_draw_text(c,12,60,245,"Select an item, then move it or change visibility.");
                for(int i=0;i<7&&i+scroll<(int)cfg.tray_count;i++){
                    int n=i+scroll;char label[64];desk_copy(label,cfg.trays[n].key,48);
                    button(c,12,80+i*26,330,label,n==selected?34:24);
                    gui_draw_text(c,352,87+i*26,231,cfg.trays[n].hidden?"Overflow":"On taskbar");
                }
                button(c,12,270,68,"Up",24);button(c,88,270,68,"Down",24);button(c,164,270,160,"Show / overflow",24);
                button(c,332,270,76,"Prev",24);button(c,416,270,76,"Next",24);
            }else{
                gui_draw_text(c,12,62,231,"Window manager theme");button(c,12,78,480,theme_name(cfg.wm_theme),24);
                gui_draw_text(c,12,112,231,"Desktop / taskbar theme");button(c,12,128,480,theme_name(cfg.desktop_theme),24);
                gui_draw_text(c,12,166,231,"Wallpaper: absolute PNG/JPEG file path");
                gui_fill_rect(c,12,184,380,24,editing?238:236);
                usize n=0;while(cfg.wallpaper[n])n++;const char* shown=cfg.wallpaper+(n>44?n-44:0);gui_draw_text(c,18,192,231,shown);
                button(c,400,184,92,"Browse...",24);
                button(c,12,220,120,"No wallpaper",24);button(c,140,220,120,"Built-in waves",24);
                static const char* modes[]={"Fit","Fill / crop","Stretch"};button(c,268,220,224,modes[cfg.wallpaper_mode],24);
                static const char* sizes[]={"Icons: small","Icons: medium","Icons: large"};
                button(c,12,250,156,cfg.text_aa?"Anti-aliasing: on":"Anti-aliasing: off",24);button(c,176,250,140,sizes[cfg.icon_size],24);
                button(c,324,250,168,cfg.free_icons?"Icons: anywhere":"Icons: on a grid",24);
                gui_draw_text(c,12,284,245,"Theme folders: /SDOS/THEMES/{WM,DESKTOP}");
            }
            gui_draw_text(c,12,306,231,message);
            button(c,12,c->view_h-36,130,"Apply + save",34);button(c,152,c->view_h-36,130,"Defaults",124);button(c,292,c->view_h-36,200,"Back",24);gui_present(c);dirty=0;
        }
        int save=0,back=0;char key=a->read_char_nonblock();if(key==27)back=1;
        if(editing&&page==2){usize n=0;while(cfg.wallpaper[n])n++;
            if(key==8&&n)cfg.wallpaper[n-1]=0;
            else if((u8)key>=32&&(u8)key<127&&n+1<sizeof(cfg.wallpaper)){cfg.wallpaper[n]=key;cfg.wallpaper[n+1]=0;}
            else if(key=='\n'||key=='\r')save=1;
            if(key)dirty=1;}
        struct GuiMouseInput mouse;if(!gui_mouse_sample(c,a,previous,&mouse)){
            if(mouse.left_pressed){int x=mouse.view_x,y=mouse.view_y;
                if(hit(x,y,c->view_w-18,2,16)||hit(x,y,292,c->view_h-36,200))back=1;
                else if(hit(x,y,12,c->view_h-36,130))save=1;
                else if(hit(x,y,152,c->view_h-36,130)){desk_defaults(&cfg);message="Defaults selected. Apply to save.";}
                else if(hit(x,y,12,26,150)){page=0;editing=0;}
                else if(hit(x,y,170,26,150)){page=1;editing=0;}
                else if(hit(x,y,328,26,164)){page=2;editing=0;}
                else if(page==0){
                    if(hit(x,y,12,58,216)&&l.count)monitor=(monitor+1)%l.count;
                    else if(hit(x,y,12,86,240))cfg.all_displays=!cfg.all_displays;
                    else if(hit(x,y,264,86,228)&&l.count)cfg.primary_key=l.outputs[monitor].key;
                    else if(hit(x,y,12,114,240))m->edge=(m->edge+1)%4;
                    else if(hit(x,y,264,114,228))m->local_apps=!m->local_apps;
                    else if(hit(x,y,12,150,300))cfg.app_style=(cfg.app_style+1)%3;
                    else if(hit(x,y,12,186,240))cfg.clock_12hour=!cfg.clock_12hour;
                    else if(hit(x,y,264,186,228))cfg.clock_seconds=!cfg.clock_seconds;
                    else if(hit(x,y,12,214,300))cfg.clock_date=!cfg.clock_date;
                }else if(page==1){
                    for(int i=0;i<7&&i+scroll<(int)cfg.tray_count;i++)if(hit(x,y,12,80+i*26,330))selected=i+scroll;
                    int to=selected;if(hit(x,y,12,270,68)&&selected>0)to--;
                    if(hit(x,y,88,270,68)&&selected+1<(int)cfg.tray_count)to++;
                    if(to!=selected){struct DeskTrayPreference temp=cfg.trays[to];cfg.trays[to]=cfg.trays[selected];cfg.trays[selected]=temp;selected=to;}
                    if(hit(x,y,164,270,160)&&selected<(int)cfg.tray_count)cfg.trays[selected].hidden=!cfg.trays[selected].hidden;
                    if(hit(x,y,332,270,76)&&scroll>=7)scroll-=7;
                    if(hit(x,y,416,270,76)&&scroll+7<(int)cfg.tray_count)scroll+=7;
                }else{
                    if(hit(x,y,12,78,480))save=choose_theme(a,c,"/SDOS/THEMES/WM",THEME_WM,cfg.wm_theme);
                    else if(hit(x,y,12,128,480))save=choose_theme(a,c,"/SDOS/THEMES/DESKTOP",THEME_DESKTOP,cfg.desktop_theme);
                    else if(hit(x,y,400,184,92)){gui_pick_file(a,c,"Choose PNG/JPEG wallpaper","/",cfg.wallpaper,sizeof(cfg.wallpaper),0);editing=0;previous=MOUSE_BTN_LEFT;}
                    else if(gui_in_rect(x,y,12,184,380,24))editing=1;
                    else if(hit(x,y,12,220,120)){cfg.wallpaper[0]=0;editing=0;}
                    else if(hit(x,y,140,220,120)){desk_copy(cfg.wallpaper,"@waves",256);editing=0;}
                    else if(hit(x,y,268,220,224))cfg.wallpaper_mode=(cfg.wallpaper_mode+1)%3;
                    else if(hit(x,y,12,250,156))cfg.text_aa=!cfg.text_aa;
                    else if(hit(x,y,176,250,140))cfg.icon_size=(cfg.icon_size+1)%3;
                    else if(hit(x,y,324,250,168))cfg.free_icons=!cfg.free_icons;
                }dirty=1;
            }previous=mouse.buttons;
        }
        if(save){message=desk_save(a,&cfg)?"Save failed. Previous file may need recovery.":"Saved. Desktop updated.";dirty=1;}
        if(back)break;
        gui_idle(a);
    }
}
