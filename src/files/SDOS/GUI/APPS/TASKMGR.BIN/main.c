#include "gui_common.h"
#include "task_model.h"

static struct TaskModel model;
static void text(struct GuiCanvas* c,int x,int y,int cols,u8 color,const char* s) {
    char line[128];int i=0;if(cols>127)cols=127;
    while(i<cols&&s[i]){line[i]=s[i];i++;}line[i]=0;
    gui_draw_text(c,x,y,color,line);
}
static void number(struct GuiCanvas* c,int x,int y,int cols,usize n) {
    char b[24];task_number(b,n);text(c,x,y,cols,231,b);
}
static void metric(struct GuiCanvas* c,int x,int y,int cols,const char* label,usize n,const char* suffix) {
    char line[128],digits[24];int i=0;task_number(digits,n);
    while(*label&&i<127)line[i++]=*label++;
    for(int j=0;digits[j]&&i<127;j++)line[i++]=digits[j];
    while(*suffix&&i<127)line[i++]=*suffix++;
    line[i]=0;
    text(c,x,y,cols,231,line);
}
static void button(struct GuiCanvas* c,int x,int y,int w,const char* label,u8 color) {
    gui_fill_rect(c,x,y,w,14,color);text(c,x+4,y+3,(w-8)/8,231,label);
}
static void draw(struct GuiCanvas* c,int x,int y,int w,int h,int visible) {
    int cols=(w-16)/8,bottom=y+h-38;
    gui_clear(c,17);gui_draw_window(c,x,y,w,h,"TASK MANAGER");
    gui_fill_rect(c,x+w-16,y+3,12,11,124);text(c,x+w-14,y+4,1,231,"X");
    if(model.usage_valid) {
        metric(c,x+8,y+20,cols,"Heap used: ",model.usage.heap_used/1024," KiB");
        metric(c,x+8,y+31,cols,"Heap free: ",model.usage.heap_free/1024," KiB");
        metric(c,x+8,y+42,cols,"Tasks: ",model.usage.process_count," (Up/Down selects)");
        gui_fill_rect(c,x+8,y+54,w-16,4,240);
        usize total=model.usage.heap_total/1024,used=model.usage.heap_used/1024;
        int filled=total?(int)(used*(usize)(w-16)/total):0;
        gui_fill_rect(c,x+8,y+54,filled,4,34);
        if(w>=440)metric(c,x+280,y+20,(w-288)/8,"Up: ",model.usage.uptime_ms/1000," s");
    }else text(c,x+8,y+24,cols,196,"Memory statistics unavailable");
    text(c,x+8,y+62,cols,229,w>=440?"PID   CPU%   HEAP KiB STACK   IMAGE   NAME":"PID   CPU%   HEAP KiB NAME");
    for(int r=0;r<visible&&r+model.top<model.count;r++) {
        const struct TaskRow* row=&model.rows[r+model.top];int yy=y+74+r*12;
        gui_fill_rect(c,x+4,yy-1,w-8,12,row->pid==model.selected?34:232);
        number(c,x+8,yy,5,(usize)row->pid);
        char cpu[16];if(row->cpu_valid)task_cpu_text(cpu,row->cpu_permille);
        text(c,x+56,yy,7,229,row->cpu_valid?cpu:"--");
        if(row->usage_valid)number(c,x+112,yy,8,row->usage.heap_owned_bytes/1024);
        else text(c,x+112,yy,8,229,"--");
        if(w>=440) {
            if(row->usage_valid) {
                number(c,x+184,yy,7,row->usage.stack_reserved_bytes/1024);
                number(c,x+248,yy,7,row->usage.image_reserved_bytes/1024);
            }else {text(c,x+184,yy,7,229,"--");text(c,x+248,yy,7,229,"--");}
            text(c,x+312,yy,(w-320)/8,231,task_name(row->path));
        }else text(c,x+184,yy,(w-192)/8,231,task_name(row->path));
    }
    if(model.confirm_pid) {
        metric(c,x+8,bottom-12,cols,"End tree ",(usize)model.confirm_pid,"? Unsaved work lost.");
        button(c,x+8,bottom,56,"Yes",124);button(c,x+70,bottom,72,"Cancel",60);
    }else {
        if(model.status)text(c,x+8,bottom-12,cols,229,model.status);
        else {
            int selected=task_selected_index(&model);
            if(w<440&&selected>=0&&model.rows[selected].usage_valid) {
                metric(c,x+8,bottom-23,cols,"Stack KiB: ",model.rows[selected].usage.stack_reserved_bytes/1024,"");
                metric(c,x+8,bottom-12,cols,"Image KiB: ",model.rows[selected].usage.image_reserved_bytes/1024,"");
            }else text(c,x+8,bottom-12,cols,229,"CPU: interval, 100 Hz (includes kernel calls)");
        }
        button(c,x+8,bottom,88,"End task",124);button(c,x+102,bottom,72,"Refresh",60);
        button(c,x+w-70,bottom,28,"^",60);button(c,x+w-36,bottom,28,"v",60);
    }
    text(c,x+8,y+h-16,cols,229,model.truncated?"Out of memory: incomplete list":"Heap=API; S/I=reserved KiB; not RSS");
}
void app_main(const struct KernelApi* api) {
    if(!api->proc_list||!api->read_char_nonblock||!api->mouse_get_state||!api->desktop_start||!api->yield) {
        api->print("TASKMGR: required APIs unavailable.\n");return;
    }
    int vw=GUI_DEFAULT_WIDTH,vh=GUI_DEFAULT_HEIGHT;struct GuiCanvas c;
    int connected=1;
    for(int tries=0;tries<10000&&connected>0;tries++) {
        connected=api->desktop_start(DESKTOP_CONNECT);
        if(connected>0)gui_idle(api);
    }
    if(connected){api->desktop_start(DESKTOP_DISCONNECT);api->print("TASKMGR: desktop unavailable.\n");return;}
    gui_load_resolution(api,&vw,&vh);
    gui_canvas_init(&c,api,vw,vh);gui_sync_mouse_bounds(&c);
    if(!c.managed){gui_canvas_close(&c);api->desktop_start(DESKTOP_DISCONNECT);return;}
    int w=gui_min_int(c.view_w-16,504),h=gui_min_int(c.view_h-16,352),x=8,y=8;
    int visible=(h-136)/12;if(visible<1)visible=1;
    int mx=0,my=0,drag=0,dx=0,dy=0,dirty=1,running=1;u8 buttons=0;
    u32 refreshed=api->uptime_ms?api->uptime_ms():0;
    task_refresh(&model,api);
    while(running) {
        u32 now=api->uptime_ms?api->uptime_ms():refreshed;
        if((u32)(now-refreshed)>=1000U){task_refresh(&model,api);refreshed=now;dirty=1;}
        int move=0,end=0,yes=0,cancel=0,refresh=0;
        struct GuiMouseInput mouse;
        if(gui_mouse_sample(&c,api,buttons,&mouse)==0) {
            if(mx!=mouse.screen_x||my!=mouse.screen_y){mx=mouse.screen_x;my=mouse.screen_y;if(!c.managed)dirty=1;}
            if(!(mouse.buttons&MOUSE_BTN_LEFT))drag=0;
            if(mouse.left_pressed) {
                int px=mouse.view_x,py=mouse.view_y,by=y+h-38;
                if(gui_in_rect(px,py,x+w-16,y+3,12,12))running=0;
                else if(gui_in_rect(px,py,x,y,w,16)&&!c.managed){drag=1;dx=px-x;dy=py-y;}
                else if(gui_in_rect(px,py,x+4,y+73,w-8,visible*12)&&!model.confirm_pid) {
                    int i=model.top+(py-y-73)/12;if(i<model.count)model.selected=model.rows[i].pid;
                    dirty=1;
                }else if(model.confirm_pid) {
                    yes=gui_in_rect(px,py,x+8,by,56,14);cancel=gui_in_rect(px,py,x+70,by,72,14);
                }else {
                    end=gui_in_rect(px,py,x+8,by,88,14);refresh=gui_in_rect(px,py,x+102,by,72,14);
                    if(gui_in_rect(px,py,x+w-70,by,28,14))move=-1;
                    if(gui_in_rect(px,py,x+w-36,by,28,14))move=1;
                }
            }
            if(drag){x=gui_max_int(0,gui_min_int(c.view_w-w,mouse.view_x-dx));y=gui_max_int(0,gui_min_int(c.view_h-h,mouse.view_y-dy));dirty=1;}
            buttons=mouse.buttons;
        }
        char key=api->read_char_nonblock();
        if(model.confirm_pid) {
            if(key=='y'||key=='Y')yes=1;
            if(key==27||key=='n'||key=='N')cancel=1;
        }else {
            if(key==KEY_UP)move=-1;
            if(key==KEY_DOWN)move=1;
            if(key=='t'||key=='T')end=1;
            if(key=='r'||key=='R')refresh=1;
            if(key=='q'||key=='Q'||key==27)running=0;
        }
        if(move&&!model.confirm_pid) {
            int i=task_selected_index(&model)+move;
            if(i>=0&&i<model.count)model.selected=model.rows[i].pid;
            dirty=1;
        }
        if(end&&model.selected){model.confirm_pid=model.selected;dirty=1;}
        if(yes&&model.confirm_pid) {
            model.status=task_terminate(api,model.confirm_pid);model.confirm_pid=0;refresh=1;
        }
        if(cancel){model.confirm_pid=0;dirty=1;}
        if(refresh){task_refresh(&model,api);refreshed=now;dirty=1;}
        task_scroll(&model,visible);
        if(dirty&&running){draw(&c,x,y,w,h,visible);gui_draw_mouse(&c,mx,my);gui_present(&c);dirty=0;}
        gui_idle(api);
    }
    gui_canvas_close(&c);
    int manager=api->desktop_start(DESKTOP_DISCONNECT);
    struct ProcessInfo process;
    while(manager>0&&task_find(api,manager,&process))gui_idle(api);
    task_model_release(&model,api);
}
