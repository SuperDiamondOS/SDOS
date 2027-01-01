#ifndef SDOS_FILE_PICKER_H
#define SDOS_FILE_PICKER_H
/* The dialogs to open a file, to save one under a name and to choose a folder, drawn in the caller's own window:

     gui_open_file(api, canvas, "Open a picture", "~/pictures", "png jpg", path, sizeof(path))
     gui_save_file(api, canvas, "Save as", "~/pictures/cat.png", "png", path, sizeof(path))
     gui_pick_folder(api, canvas, "Folder for videos", "~/videos", path, sizeof(path))

   They return 1 with the full path, or 0. types are the endings that the list shows (0: all files).
   Saving starts with the folder and the name of "initial", adds the first ending if the name has
   none of them, and asks before it says yes to a file that exists. Afterwards the caller draws its
   window again, and takes the mouse button as held down. */
#include "file_associations.h"

#define PICK_PLACES 16
#define PICK_ROW 18
#define PICK_SIDE 132
#define PICK_TOP 52
#define PICK_MOST 8192              /* entries of a folder */
enum PickFor { PICK_OPEN, PICK_SAVE, PICK_A_FOLDER };
enum PickQuestion { PICK_NOTHING, PICK_REPLACE, PICK_FOLDER };

struct FilePicker {
    const struct KernelApi* a; struct GuiCanvas* c;
    const char *title, *types, *note;
    char path[512], name[FS_NAME_MAX], folder[64], full[512];
    struct { char label[24], path[64]; } places[PICK_PLACES];
    char* pool; u32* at; usize used, room;      /* each entry: '0' for a folder or '1', then the name */
    int save, folders, place_count, count, selected, top, dirty, sliding, slide_y, slide_top;
    int clicked, mouse_x, mouse_y; u32 clicked_at; u8 buttons;
    enum PickQuestion question;
};

static inline void picker_button(struct GuiCanvas* c,int x,int y,int w,const char* text){gui_fill_rect(c,x,y,w,24,24);gui_draw_text(c,x+6,y+8,231,text);}
/* Text in a box; what is too long loses its beginning (tail) or its end. */
static inline void pick_text(struct GuiCanvas* c,int x,int y,int w,u8 color,const char* text,int tail) {
    usize n=assoc_len(text),most=(usize)(w/8);
    if(tail&&n>most)for(text+=n-most;((u8)*text&0xc0U)==0x80U;)text++;
    gui_clip_rect(c,x,y,w,9);gui_draw_text(c,x,y,color,text);gui_clip_reset(c);
}
static inline int pick_ending(const char* name,const char* types) {
    const char* end=0;
    for(const char* p=name;*p;p++)if(*p=='.')end=p+1;
    while(end&&*types) {
        char type[12];usize n=0;
        while(*types&&*types!=' '){if(n+1<sizeof(type))type[n++]=*types;types++;}
        while(*types==' ')types++;
        type[n]=0;if(assoc_equal(type,end))return 1;
    }
    return 0;
}
static inline int pick_join(char* out,usize room,const char* folder,const char* name) {
    usize n=assoc_len(folder);
    if(assoc_copy(out,folder,room))return -1;
    if(n&&out[n-1]!='/'){if(n+2>room)return -1;out[n++]='/';}
    return assoc_copy(out+n,name,room-n);
}

/* ---- what the list shows ---- */
static inline int pick_order(const char* a,const char* b) {
    for(;;a++,b++) {
        u8 x=(u8)*a,y=(u8)*b;
        if(x>='A'&&x<='Z')x+=32;
        if(y>='A'&&y<='Z')y+=32;
        if(x!=y)return x<y?-1:1;
        if(!x)return 0;
    }
}
static inline int pick_keep(struct FilePicker* p,const struct FsDirEntry* e) {
    usize n=assoc_len(e->name)+2U;
    if(p->used+n>p->room) {
        usize room=p->room?p->room*2U:32768U;char* pool=p->a->mem_alloc(room);
        if(!pool)return -1;
        for(usize i=0;i<p->used;i++)pool[i]=p->pool[i];
        if(p->pool)p->a->mem_free(p->pool);
        p->pool=pool;p->room=room;
    }
    p->at[p->count++]=(u32)p->used;p->pool[p->used]=e->is_directory?'0':'1';
    assoc_copy(p->pool+p->used+1,e->name,n-1U);p->used+=n;return 0;
}
static inline const char* pick_entry(const struct FilePicker* p,int i){return p->pool+p->at[i];}
static inline void pick_load(struct FilePicker* p) {
    struct FsDirEntry e;
    p->used=0;p->count=p->top=0;p->selected=p->clicked=-1;p->note=0;p->dirty=1;
    for(usize i=0;p->a->fs_list_dir(p->path,i,&e);i++) {
        if(assoc_equal(e.name,".")||assoc_equal(e.name,".."))continue;
        if(!e.is_directory&&(p->folders||(p->types&&!pick_ending(e.name,p->types))))continue;
        if(p->count==PICK_MOST||pick_keep(p,&e)){p->note="This folder has more files than the list can show.";break;}
    }
    for(int gap=p->count/2;gap;gap/=2)for(int i=gap;i<p->count;i++) {
        u32 one=p->at[i];int j=i;
        while(j>=gap&&pick_order(p->pool+one,pick_entry(p,j-gap))<0){p->at[j]=p->at[j-gap];j-=gap;}
        p->at[j]=one;
    }
    if(!p->save&&!p->folders&&p->count)p->selected=0;
}
static inline void pick_go(struct FilePicker* p,const char* folder){if(!assoc_copy(p->path,folder,sizeof(p->path)))pick_load(p);}
static inline void pick_up(struct FilePicker* p) {
    usize n=assoc_len(p->path);
    while(n>1&&p->path[n-1]!='/')n--;
    if(n>1)n--;
    p->path[n]=0;pick_load(p);
}
static inline void pick_place(struct FilePicker* p,const char* label,const char* path) {
    char full[512];
    if(p->place_count==PICK_PLACES||sdos_expand_home_for(p->a,path,full,sizeof(full))||!p->a->fs_is_dir(full))return;
    if(assoc_copy(p->places[p->place_count].path,full,sizeof(p->places[0].path)))return;
    usize n=0;
    while(label[n]&&n+1<sizeof(p->places[0].label)){p->places[p->place_count].label[n]=label[n];n++;}
    p->places[p->place_count++].label[n]=0;
}
static inline void pick_places(struct FilePicker* p) {
    static const char* const known[][2]={{"Home",SDOS_HOME},{"Desktop",SDOS_DESKTOP},{"Pictures",SDOS_HOME "/pictures"},{"Videos",SDOS_HOME "/videos"},
        {"Music",SDOS_HOME "/music"},{"Documents",SDOS_HOME "/documents"},{"Downloads",SDOS_HOME "/downloads"},{"Whole system","/"}};
    struct FsMountInfo mount;
    for(usize i=0;i<sizeof(known)/sizeof(known[0]);i++)pick_place(p,known[i][0],known[i][1]);
    for(usize i=0;i<p->a->fs_get_mount_count();i++) {
        const char* m=mount.mount_path;
        if(!p->a->fs_get_mount_info(i,&mount)&&m[0]=='/'&&m[1]=='m'&&m[2]=='n'&&m[3]=='t'&&m[4]=='/')pick_place(p,m+5,m);
    }
}

/* ---- how it looks ---- */
static inline int pick_rows(const struct FilePicker* p){return gui_max_int(1,(p->c->view_h-PICK_TOP-(p->save?68:40))/PICK_ROW);}
static inline int pick_list_w(const struct FilePicker* p){return p->c->view_w-PICK_SIDE-24;}
static inline void pick_bar(const struct FilePicker* p,int* y,int* h) {
    int rows=pick_rows(p),all=rows*PICK_ROW;
    *h=p->count>rows?gui_max_int(16,all*rows/p->count):all;
    *y=PICK_TOP+(p->count>rows?(all-*h)*p->top/(p->count-rows):0);
}
static inline void pick_scroll(struct FilePicker* p,int top){p->top=gui_max_int(0,gui_min_int(top,p->count-pick_rows(p)));p->dirty=1;}
static inline void pick_draw(struct FilePicker* p) {
    struct GuiCanvas* c=p->c;int w=c->view_w,h=c->view_h,rows=pick_rows(p),list=pick_list_w(p),y,tall;
    gui_clear(c,232);gui_draw_window(c,0,0,w,h,p->title);gui_fill_rect(c,w-12,4,8,8,124);gui_draw_text(c,w-10,4,231,"X");
    picker_button(c,8,20,40,"Up");gui_fill_rect(c,54,20,w-54-118,24,236);pick_text(c,60,28,w-54-130,231,p->path,1);
    picker_button(c,w-112,20,104,"New folder");
    for(int i=0;i<p->place_count;i++) {
        y=PICK_TOP+i*20;if(y+18>h-36)break;
        gui_fill_rect(c,8,y,PICK_SIDE-8,18,assoc_equal(p->path,p->places[i].path)?34:238);pick_text(c,14,y+5,PICK_SIDE-20,231,p->places[i].label,0);
    }
    gui_fill_rect(c,PICK_SIDE+6,PICK_TOP,list,rows*PICK_ROW,235);
    for(int i=0;i<rows&&p->top+i<p->count;i++) {
        const char* e=pick_entry(p,p->top+i);y=PICK_TOP+i*PICK_ROW;
        if(p->top+i==p->selected)gui_fill_rect(c,PICK_SIDE+6,y,list,PICK_ROW,34);
        if(*e=='0'){gui_fill_rect(c,PICK_SIDE+12,y+4,5,2,220);gui_fill_rect(c,PICK_SIDE+12,y+6,12,8,220);}
        else{gui_fill_rect(c,PICK_SIDE+14,y+3,9,12,252);gui_fill_rect(c,PICK_SIDE+16,y+6,5,1,240);gui_fill_rect(c,PICK_SIDE+16,y+9,5,1,240);}
        pick_text(c,PICK_SIDE+32,y+5,list-34,231,e+1,0);
    }
    if(!p->count)gui_draw_text(c,PICK_SIDE+16,PICK_TOP+8,247,p->folders?"No folders in this one":p->types?"No folders and no files of this kind here":"Nothing here");
    pick_bar(p,&y,&tall);
    gui_fill_rect(c,w-14,PICK_TOP,8,rows*PICK_ROW,236);if(p->count>rows)gui_fill_rect(c,w-14,y,8,tall,245);
    if(p->save) {
        gui_draw_text(c,PICK_SIDE+6,h-56,231,"Name");gui_fill_rect(c,PICK_SIDE+46,h-62,w-PICK_SIDE-54,20,238);
        pick_text(c,PICK_SIDE+52,h-56,w-PICK_SIDE-70,231,p->name,1);
        gui_fill_rect(c,PICK_SIDE+52+gui_min_int((int)assoc_len(p->name),(w-PICK_SIDE-70)/8)*8,h-58,1,12,231);
    }
    if(p->note)pick_text(c,12,h-24,w-240,220,p->note,0);
    picker_button(c,w-216,h-32,100,p->folders?"Use this":p->save?"Save":"Open");picker_button(c,w-108,h-32,100,"Cancel");
    if(p->question) {
        int x=(w-360)/2;y=h/2-50;
        gui_fill_rect(c,x-2,y-2,364,104,250);gui_fill_rect(c,x,y,360,100,236);
        gui_draw_text(c,x+12,y+14,231,p->question==PICK_REPLACE?"This file exists already. Replace it?":"Name of the new folder");
        gui_fill_rect(c,x+12,y+32,336,20,232);pick_text(c,x+18,y+38,324,231,p->question==PICK_REPLACE?p->name:p->folder,1);
        if(p->question==PICK_FOLDER)gui_fill_rect(c,x+18+gui_min_int((int)assoc_len(p->folder),40)*8,y+36,1,12,231);
        picker_button(c,x+12,y+66,100,p->question==PICK_REPLACE?"Replace":"Create");picker_button(c,x+248,y+66,100,"Cancel");
    }
    gui_draw_mouse(c,p->mouse_x,p->mouse_y);gui_present(c);
}

/* ---- what it does: 1 when p->full is the answer ---- */
static inline int pick_bad_name(const char* name) {
    if(!*name||assoc_equal(name,".")||assoc_equal(name,".."))return 1;
    for(;*name;name++)for(const char* bad="/\\:*?\"<>|";*bad;bad++)if(*name==*bad)return 1;
    return 0;
}
static inline int pick_save(struct FilePicker* p) {
    usize n=assoc_len(p->name);p->dirty=1;
    if(pick_bad_name(p->name)){p->note=n?"A name cannot have / \\ : * ? \" < > |":"Type a name.";return 0;}
    if(p->types&&!pick_ending(p->name,p->types)) {
        if(n+2<sizeof(p->name))p->name[n++]='.';
        for(const char* t=p->types;*t&&*t!=' '&&n+1<sizeof(p->name);t++)p->name[n++]=*t;
        p->name[n]=0;
    }
    if(pick_join(p->full,sizeof(p->full),p->path,p->name)){p->note="The name is too long.";return 0;}
    if(p->a->fs_is_dir(p->full)){p->note="There is a folder with this name.";return 0;}
    if(p->a->fs_is_file(p->full)){p->question=PICK_REPLACE;return 0;}
    return 1;
}
/* The folder that is shown now. */
static inline int pick_this(struct FilePicker* p){return !assoc_copy(p->full,p->path,sizeof(p->full));}
static inline int pick_open(struct FilePicker* p,int i) {
    if(i<0||i>=p->count)return 0;
    const char* e=pick_entry(p,i);char full[512];
    if(pick_join(full,sizeof(full),p->path,e+1)){p->note="The path is too long.";p->dirty=1;return 0;}
    if(*e=='0'){pick_go(p,full);return 0;}
    if(p->save)return pick_save(p);
    return !assoc_copy(p->full,full,sizeof(p->full));
}
static inline void pick_select(struct FilePicker* p,int i) {
    if(i<0||i>=p->count)return;
    const char* e=pick_entry(p,i);int rows=pick_rows(p);
    p->selected=i;p->dirty=1;p->note=0;
    if(p->save&&*e=='1')assoc_copy(p->name,e+1,sizeof(p->name));
    if(i<p->top)p->top=i;
    if(i>=p->top+rows)p->top=i-rows+1;
}
static inline int pick_yes(struct FilePicker* p) {
    char full[512];p->dirty=1;
    if(p->question==PICK_REPLACE){p->question=PICK_NOTHING;return 1;}
    if(pick_bad_name(p->folder)||pick_join(full,sizeof(full),p->path,p->folder))return 0;
    p->question=PICK_NOTHING;
    if(p->a->fs_mkdir(full))p->note="The folder could not be made here.";else pick_go(p,full);
    return 0;
}
static inline void pick_edit(char* text,usize room,u8 key) {
    usize n=assoc_len(text);
    if(key==8||key==127){while(n&&((u8)text[n-1]&0xc0U)==0x80U)n--;if(n)text[n-1]=0;}
    else if(key>=32&&n+1<room){text[n]=(char)key;text[n+1]=0;}
}
/* 1: p->full is the answer, -1: cancelled */
static inline int pick_key(struct FilePicker* p,u8 key) {
    int enter=key=='\n'||key=='\r';p->dirty=1;
    if(p->question) {
        if(key==27)p->question=PICK_NOTHING;
        else if(enter)return pick_yes(p);
        else if(p->question==PICK_FOLDER)pick_edit(p->folder,sizeof(p->folder),key);
        return 0;
    }
    if(key==27)return -1;
    if(key==KEY_UP)pick_select(p,p->selected<0?0:p->selected-1);
    else if(key==KEY_DOWN)pick_select(p,p->selected+1);
    else if(enter)return p->folders&&p->selected<0?pick_this(p):p->save&&(p->selected<0||*pick_entry(p,p->selected)=='1')?pick_save(p):pick_open(p,p->selected);
    else if(p->save){if(key>4){p->selected=-1;p->note=0;pick_edit(p->name,sizeof(p->name),key);}}
    else if(key==8)pick_up(p);
    else if(key>32)for(int i=1;i<=p->count;i++) {
        /* the next name that begins with this letter */
        int at=(gui_max_int(p->selected,0)+i)%p->count;char one[2]={(char)key,0},first[2]={pick_entry(p,at)[1],0};
        if(assoc_equal(one,first)){pick_select(p,at);break;}
    }
    return 0;
}
static inline int pick_click(struct FilePicker* p,int x,int y) {
    int w=p->c->view_w,h=p->c->view_h,rows=pick_rows(p),bar,tall;p->dirty=1;
    if(p->question) {
        int left=(w-360)/2,top=h/2-50;
        if(gui_in_rect(x,y,left+12,top+66,100,24))return pick_yes(p);
        if(gui_in_rect(x,y,left+248,top+66,100,24))p->question=PICK_NOTHING;
        return 0;
    }
    if(gui_window_hit_close(x,y,0,0,w)||gui_in_rect(x,y,w-108,h-32,100,24))return -1;
    if(gui_in_rect(x,y,w-216,h-32,100,24))return p->folders?pick_this(p):p->save?pick_save(p):pick_open(p,p->selected);
    if(gui_in_rect(x,y,8,20,40,24))pick_up(p);
    if(gui_in_rect(x,y,w-112,20,104,24)){p->folder[0]=0;p->question=PICK_FOLDER;}
    for(int i=0;i<p->place_count&&PICK_TOP+i*20+18<=h-36;i++)if(gui_in_rect(x,y,8,PICK_TOP+i*20,PICK_SIDE-8,18)){pick_go(p,p->places[i].path);return 0;}
    if(gui_in_rect(x,y,PICK_SIDE+6,PICK_TOP,pick_list_w(p),rows*PICK_ROW)) {
        int i=p->top+(y-PICK_TOP)/PICK_ROW;u32 now=p->a->uptime_ms();
        if(i>=p->count)return 0;
        int twice=i==p->clicked&&now-p->clicked_at<500U;
        pick_select(p,i);p->clicked=i;p->clicked_at=now;
        if(twice){p->clicked=-1;return pick_open(p,i);}
    }
    pick_bar(p,&bar,&tall);
    if(p->count>rows&&gui_in_rect(x,y,w-16,PICK_TOP,12,rows*PICK_ROW)) {
        if(y<bar)pick_scroll(p,p->top-rows);else if(y>=bar+tall)pick_scroll(p,p->top+rows);
        else{p->sliding=1;p->slide_y=y;p->slide_top=p->top;}
    }
    return 0;
}
static inline int pick_mouse(struct FilePicker* p) {
    struct GuiMouseInput m;int rc=0,y,tall;
    if(gui_mouse_sample(p->c,p->a,p->buttons,&m))return 0;
    if(!p->c->managed&&(m.screen_x!=p->mouse_x||m.screen_y!=p->mouse_y))p->dirty=1;
    p->mouse_x=m.screen_x;p->mouse_y=m.screen_y;
    if(!(m.buttons&MOUSE_BTN_LEFT))p->sliding=0;
    if(p->sliding&&(m.view_x||m.view_y)) {
        int rows=pick_rows(p);pick_bar(p,&y,&tall);
        int top=gui_max_int(0,gui_min_int(p->slide_top+(m.view_y-p->slide_y)*(p->count-rows)/gui_max_int(1,rows*PICK_ROW-tall),p->count-rows));
        if(top!=p->top)pick_scroll(p,top);
    }
    if(m.left_pressed)rc=pick_click(p,m.view_x,m.view_y);
    p->buttons=m.buttons;return rc;
}
static inline int pick_run(const struct KernelApi* a,struct GuiCanvas* c,const char* title,const char* initial,const char* types,enum PickFor what,char* result,usize capacity) {
    struct FilePicker* p=a->mem_alloc(sizeof(*p));int rc=0;
    if(!p)return 0;
    *p=(struct FilePicker){.a=a,.c=c,.title=title,.types=types,.save=what==PICK_SAVE,.folders=what==PICK_A_FOLDER,.dirty=1,.buttons=MOUSE_BTN_LEFT};
    p->at=a->mem_alloc(PICK_MOST*sizeof(u32));
    if(p->at) {
        pick_places(p);
        if(sdos_expand_home_for(a,initial,p->path,sizeof(p->path))||p->path[0]!='/')assoc_copy(p->path,"/",sizeof(p->path));
        if(!a->fs_is_dir(p->path)) {
            /* A file, perhaps one that does not exist yet: its folder, or the next one above that exists. */
            const char* name=p->path;
            for(const char* q=p->path;*q;q++)if(*q=='/')name=q+1;
            if(p->save)assoc_copy(p->name,name,sizeof(p->name));
            do{usize n=assoc_len(p->path);while(n>1&&p->path[n-1]!='/')n--;if(n>1)n--;p->path[n]=0;}while(p->path[1]&&!a->fs_is_dir(p->path));
        }
        pick_load(p);
        while(!rc&&a->desktop_start(DESKTOP_EXIT_PENDING)<=0) {
            for(int i=0;i<32&&!rc;i++){u8 key=(u8)a->read_char_nonblock();if(!key)break;rc=pick_key(p,key);}
            if(!rc)rc=pick_mouse(p);
            if(!rc&&p->dirty){p->dirty=0;pick_draw(p);}
            if(!rc)gui_idle(a);
        }
        if(rc>0&&assoc_copy(result,p->full,capacity))rc=0;
        a->mem_free(p->at);
    }
    if(p->pool)a->mem_free(p->pool);
    a->mem_free(p);return rc>0;
}
static inline int gui_open_file(const struct KernelApi* a,struct GuiCanvas* c,const char* title,const char* initial,const char* types,char* result,usize capacity) {
    return pick_run(a,c,title,initial,types,PICK_OPEN,result,capacity);
}
static inline int gui_save_file(const struct KernelApi* a,struct GuiCanvas* c,const char* title,const char* initial,const char* types,char* result,usize capacity) {
    return pick_run(a,c,title,initial,types,PICK_SAVE,result,capacity);
}
static inline int gui_pick_folder(const struct KernelApi* a,struct GuiCanvas* c,const char* title,const char* initial,char* result,usize capacity) {
    return pick_run(a,c,title,initial,0,PICK_A_FOLDER,result,capacity);
}
#endif
