#include "gui_common.h"
#include "desktop_api.h"
#define SELF "/SDOS/GUI/TEST/WINTEST.BIN"
#define MAX_WORKERS 32
static int alive(const struct KernelApi* a,int pid){struct ProcessInfo p;for(usize i=0;a->proc_list(i,&p);i++)if(p.pid==pid)return 1;return 0;}
static void number(char* s,unsigned n){char r[12];int i=0,j=0;do{r[i++]='0'+n%10;n/=10;}while(n);while(i)s[j++]=r[--i];s[j]=0;}
void app_main(const struct KernelApi* a){
    const char* args=a->get_command_line?a->get_command_line():"";
    int worker=args[0]=='-'&&args[1]=='w';unsigned seed=(unsigned)a->proc_getpid()*2654435761U;
    int rc;do{rc=a->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(a);}while(rc>0);if(rc<0)return;
    a->desktop_control(DESK_DETACH_CONSOLE,0,0);
    struct GuiCanvas c;gui_canvas_init(&c,a,worker?300:420,worker?220:150);
    int pids[MAX_WORKERS]={0},count=0,paused=0,previous=0;u32 last=0;
    if(!worker)for(int i=0;i<3;i++){int pid=a->proc_spawn(SELF,"-w",1);if(pid>0)pids[count++]=pid;}
    while(a->desktop_start(DESKTOP_EXIT_PENDING)<=0){
        char key=a->read_char_nonblock();if(key==27||key=='q'||key=='Q')break;
        if(key==' ')paused=!paused;
        if(!worker){
            for(int i=0;i<count;)if(!alive(a,pids[i]))pids[i]=pids[--count];else i++;
            if((key=='+'||key=='=')&&count<MAX_WORKERS){int pid=a->proc_spawn(SELF,"-w",1);if(pid>0)pids[count++]=pid;}
            if(key=='-'&&count)a->proc_kill(pids[--count]);
        }
        struct GuiMouseInput m;if(!gui_mouse_sample(&c,a,previous,&m)){
            if(m.left_pressed&&gui_in_rect(m.view_x,m.view_y,c.view_w-18,2,16,14))break;
            previous=m.buttons;
        }
        u32 now=a->uptime_ms();
        if(!last||now-last>=(worker?100U:250U)){
            last=now;
            if(!worker||!paused){
                gui_clear(&c,236);
                gui_draw_window(&c,0,0,c.view_w,c.view_h,worker?"WINTEST - real noise window":"WINTEST - window controller");
                if(worker){for(int y=18;y<c.view_h-2;y++)for(int x=2;x<c.view_w-2;x++){
                    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;gui_put_pixel_abs(&c,x,y,(u8)(16+seed%216));}}
                else{char n[16];number(n,count);gui_draw_text(&c,12,32,231,"Real windows / independent processes:");gui_draw_text(&c,12,48,231,n);
                    gui_draw_text(&c,12,72,231,"+ add    - close last    Q close all");gui_draw_text(&c,12,92,245,"Drag / resize using the window manager.");}
                gui_fill_rect(&c,c.view_w-18,2,16,13,124);gui_draw_text(&c,c.view_w-14,5,231,"X");gui_present(&c);
            }
        }gui_idle(a);
    }
    for(int i=0;i<count;i++)if(alive(a,pids[i]))a->proc_kill(pids[i]);
    gui_canvas_close(&c);
    a->desktop_start(DESKTOP_DISCONNECT);
}
