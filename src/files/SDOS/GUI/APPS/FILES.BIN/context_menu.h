#ifndef SDOS_FILES_CONTEXT_MENU_H
#define SDOS_FILES_CONTEXT_MENU_H
#define FILES_MENU_WIDTH 152
#define FILES_MENU_HEIGHT 116
#define FILES_NEW_FILE_KEY 'n'
#define FILES_NEW_FOLDER_KEY 'f'
struct FilesMenu {int open,x,y,w,h,can_copy,can_paste,can_open;};
static void files_menu_open(struct FilesMenu* m,int x,int y,int width,int height,
                            int can_copy,int can_paste) {
    *m=(struct FilesMenu){.open=width>0&&height>0,.w=FILES_MENU_WIDTH,
        .h=FILES_MENU_HEIGHT,.can_copy=can_copy,.can_paste=can_paste};
    if(m->w>width)m->w=width;
    if(m->h>height)m->h=height;
    if(x>width-m->w)x=width-m->w;
    if(y>height-m->h)y=height-m->h;
    m->x=x<0?0:x;m->y=y<0?0:y;
}
/* Return the existing text-key command for a clicked row, never click through. */
static char files_menu_click(struct FilesMenu* m,int x,int y) {
    char key=0;
    if(m->open&&x>=m->x+2&&x<m->x+m->w-2&&y>=m->y+2&&y<m->y+m->h-2) {
        int row=(y-m->y-2)/16;
        if(row==0&&m->can_open)key='\n';
        else if(row==1&&m->can_copy)key=3;
        else if(row==2&&m->can_paste)key=22;
        else if(row==3)key=1;
        else if(row==4)key=4;
        else if(row==5)key=FILES_NEW_FILE_KEY;
        else if(row==6)key=FILES_NEW_FOLDER_KEY;
    }
    m->open=0;return key;
}
#endif
