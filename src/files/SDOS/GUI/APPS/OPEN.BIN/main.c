#include "gui_common.h"
#include "file_picker.h"
void app_main(const struct KernelApi* a){
    char path[512],program[512]="",handler[530];const char* arg=a->get_command_line();if(assoc_copy(path,arg,sizeof(path)))return;
    usize n=assoc_len(path);if(n>=2&&path[0]=='"'&&path[n-1]=='"'){for(usize i=1;i<n-1;i++)path[i-1]=path[i];path[n-2]=0;}
    if(!a->fs_is_file(path))return;
    int rc=assoc_launch(a,path,1);if(!rc)return;
    int connect;do{connect=a->desktop_start(DESKTOP_CONNECT);if(connect>0)gui_idle(a);}while(connect>0);if(connect<0)return;
    struct GuiCanvas c;gui_canvas_init(&c,a,520,380);int dirty=1,previous=0,always=0,textmode=0;const char* message=rc==-2?"Choose an application for this file.":"The configured application could not start.";
    while(a->desktop_start(DESKTOP_EXIT_PENDING)<=0){
        if(dirty){gui_clear(&c,232);gui_draw_window(&c,0,0,c.view_w,c.view_h,"Open with");picker_button(&c,c.view_w-30,1,28,"X");
            gui_draw_text(&c,12,40,231,message);usize len=assoc_len(path);gui_draw_text(&c,12,66,245,path+(len>58?len-58:0));
            picker_button(&c,12,104,180,"Choose application...");len=assoc_len(program);gui_draw_text(&c,12,142,231,program+(len>58?len-58:0));
            picker_button(&c,12,184,300,always?"[X] Always open this file type":"[ ] Always open this file type");
            picker_button(&c,12,218,300,textmode?"[X] Text app in terminal window":"[ ] Text app in terminal window");
            picker_button(&c,12,c.view_h-36,120,"Open");picker_button(&c,144,c.view_h-36,120,"Cancel");gui_present(&c);dirty=0;}
        int browse=0,open=0;char k=a->read_char_nonblock();if(k==27)break;
        struct GuiMouseInput m;if(!gui_mouse_sample(&c,a,previous,&m)){
            if(m.left_pressed){int x=m.view_x,y=m.view_y;if(gui_in_rect(x,y,c.view_w-30,1,28,24)||gui_in_rect(x,y,144,c.view_h-36,120,24))break;
                if(gui_in_rect(x,y,12,104,180,24))browse=1;
                if(gui_in_rect(x,y,12,184,300,24)){always=!always;dirty=1;}
                if(gui_in_rect(x,y,12,218,300,24)){textmode=!textmode;dirty=1;}
                if(gui_in_rect(x,y,12,c.view_h-36,120,24))open=1;
            }previous=m.buttons;}
        if(browse){if(gui_open_file(a,&c,"Choose a .BIN application",*program?program:"/SDOS","bin",program,sizeof(program))){
            const char* prefix="/SDOS/TERM/";int i=0;while(prefix[i]&&prefix[i]==program[i])i++;textmode=!prefix[i];}
            previous=MOUSE_BTN_LEFT;dirty=1;}
        if(open&&*program){assoc_copy(handler,textmode?"terminal:":"",sizeof(handler));assoc_copy(handler+assoc_len(handler),program,sizeof(handler)-assoc_len(handler));
            if(assoc_launch_handler(a,handler,path,1))message="Application failed to start.";
            else if(always&&assoc_set(a,path,1,handler))message="Opened, but association could not be saved.";
            else break;dirty=1;}
        gui_idle(a);
    }gui_canvas_close(&c);a->desktop_start(DESKTOP_DISCONNECT);
}
