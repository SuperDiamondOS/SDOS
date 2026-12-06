#ifndef SDOS_FILE_PICKER_H
#define SDOS_FILE_PICKER_H
#include "file_associations.h"
static inline void picker_button(struct GuiCanvas* c,int x,int y,int w,const char* text){gui_fill_rect(c,x,y,w,24,24);gui_draw_text(c,x+6,y+8,231,text);}
/* Paged directory reads keep the picker usable in directories of any size. */
static inline int gui_pick_file(const struct KernelApi* a,struct GuiCanvas* c,const char* title,const char* initial,char* result,usize capacity,int executables){
    char path[512];if(sdos_expand_home_for(a,initial,path,sizeof(path)))assoc_copy(path,"/",sizeof(path));
    struct FsDirEntry entries[12];int count=0,selected=0,offset=0,dirty=1,reload=1,previous=MOUSE_BTN_LEFT;
    while(a->desktop_start(DESKTOP_EXIT_PENDING)<=0){
        int rows=(c->view_h-110)/20;if(rows<1)rows=1;if(rows>12)rows=12;
        if(reload){count=0;struct FsDirEntry e;int visible=0;for(usize i=0;a->fs_list_dir(path,i,&e);i++){
            if(assoc_equal(e.name,".")||assoc_equal(e.name,".."))continue;
            char key[40];if(executables&&!e.is_directory&&(assoc_key(e.name,0,key)||!assoc_equal(key,"text.bin")))continue;
            if(visible++<offset)continue;entries[count++]=e;if(count==rows)break;}
            if(selected>=count)selected=count?count-1:0;reload=0;dirty=1;}
        if(dirty){gui_clear(c,232);gui_draw_window(c,0,0,c->view_w,c->view_h,title);picker_button(c,c->view_w-30,1,28,"X");
            usize n=assoc_len(path);gui_draw_text(c,12,30,231,path+(n>58?n-58:0));
            picker_button(c,12,48,70,"Up");picker_button(c,90,48,80,"Previous");picker_button(c,178,48,70,"Next");
            for(int i=0;i<count;i++){int y=80+i*20;gui_fill_rect(c,12,y,c->view_w-24,19,i==selected?34:236);char label[62];assoc_copy(label,entries[i].is_directory?"[DIR] ":"      ",sizeof(label));for(int j=0;j<54&&entries[i].name[j];j++){label[j+6]=entries[i].name[j];label[j+7]=0;}gui_draw_text(c,16,y+6,231,label);}
            picker_button(c,12,c->view_h-28,120,"Open / select");picker_button(c,144,c->view_h-28,110,"Cancel");gui_present(c);dirty=0;}
        int open=0,up=0;unsigned char key=(unsigned char)a->read_char_nonblock();if(key==27)return 0;if(key=='\n'||key=='\r')open=1;
        if(key==KEY_UP&&selected>0){selected--;dirty=1;}if(key==KEY_DOWN&&selected+1<count){selected++;dirty=1;}
        struct GuiMouseInput m;if(!gui_mouse_sample(c,a,previous,&m)){
            if(m.left_pressed){int x=m.view_x,y=m.view_y;
                if(gui_in_rect(x,y,c->view_w-30,1,28,24)||gui_in_rect(x,y,144,c->view_h-28,110,24))return 0;
                if(gui_in_rect(x,y,12,48,70,24))up=1;
                if(gui_in_rect(x,y,90,48,80,24)&&offset){offset=offset>rows?offset-rows:0;reload=1;}
                if(gui_in_rect(x,y,178,48,70,24)&&count==rows){offset+=rows;reload=1;}
                if(gui_in_rect(x,y,12,80,c->view_w-24,count*20)){selected=(y-80)/20;dirty=1;}
                if(gui_in_rect(x,y,12,c->view_h-28,120,24))open=1;
            }previous=m.buttons;
        }
        if(up){usize n=assoc_len(path);while(n>1&&path[n-1]!='/')n--;if(n>1)n--;path[n]=0;offset=selected=0;reload=1;}
        if(open&&count){char child[512];assoc_copy(child,path,sizeof(child));usize n=assoc_len(child);if(n>1)child[n++]='/';if(!assoc_copy(child+n,entries[selected].name,sizeof(child)-n)){
            if(entries[selected].is_directory){assoc_copy(path,child,sizeof(path));offset=selected=0;reload=1;}else if(!assoc_copy(result,child,capacity))return 1;}}
        gui_idle(a);
    }return 0;
}
#endif
