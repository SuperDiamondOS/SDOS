#include "gui_common.h"
#include "desktop_api.h"
void app_main(const struct KernelApi* a){
    if(!a->desktop_control)return;
    int rc;
    do{rc=a->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(a);}while(rc>0);if(rc<0)return;
    a->desktop_control(DESK_DETACH_CONSOLE,0,0);
    struct TrayItem item={0};const char* key="example.traytest";const char* label="Tray API example";
    for(int i=0;key[i];i++)item.key[i]=key[i];
    for(int i=0;label[i];i++)item.label[i]=label[i];
    for(int y=0;y<16;y++)for(int x=0;x<16;x++)item.pixels[y*16+x]=(x<2||x>13||y<2||y>13)?255:(x+y)%2?82:24;
    if(a->desktop_control(TRAY_PUT,&item,sizeof(item)))return;
    u8* pixels=a->mem_alloc(240*96);if(!pixels)return;
    struct GuiCanvas c={.api=a,.fb=pixels,.view_w=240,.view_h=96,.screen_w=240,.screen_h=96,.use_backbuffer=1};
    int clicks=0;
    while(a->desktop_start(DESKTOP_STATUS)&&!a->desktop_start(DESKTOP_EXIT_PENDING)){
        struct TrayEvent e={.id=item.id};
        if(a->desktop_control(TRAY_EVENT,&e,sizeof(e))==1&&(e.type==TRAY_OPEN||e.type==TRAY_CLICK)){
            if(e.type==TRAY_CLICK)clicks++;
            gui_clear(&c,24);gui_draw_text(&c,12,12,231,"Application-owned popup");
            gui_draw_text(&c,12,36,231,"Click to change the counter");char text[4]={'0'+(clicks/100)%10,'0'+(clicks/10)%10,'0'+clicks%10,0};
            gui_draw_text(&c,12,62,231,text);struct TrayPopup p={item.id,240,96,pixels};a->desktop_control(TRAY_POPUP,&p,sizeof(p));
        }gui_idle(a);
    }
    a->desktop_control(TRAY_REMOVE,&item.id,sizeof(item.id));a->mem_free(pixels);a->desktop_start(DESKTOP_DISCONNECT);
}
