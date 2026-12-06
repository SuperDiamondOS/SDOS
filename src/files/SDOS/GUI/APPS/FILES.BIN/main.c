#include "gui_common.h"
#include "file_copy.h"
#include "context_menu.h"
#include "selection.h"
#include "columns.h"
#include "copy_scan.h"
#include "mounts.h"

#define PATH_BUF 512
#define STATUS_BUF 256
#define ROW_HEIGHT 16
#define FILES_HEADER_Y 32
#define FILES_BODY_Y 50

static void string_copy(char* dst,const char* src,usize cap) {
    usize i=0;if(!cap)return;while(src[i]&&i+1<cap){dst[i]=src[i];i++;}dst[i]=0;
}
static usize string_length(const char* s){usize n=0;while(s[n])n++;return n;}
static void append_text(char* dst,const char* text,usize cap) {
    usize n=string_length(dst);if(n<cap)string_copy(dst+n,text,cap-n);
}
static void append_number(char* dst,usize value,usize cap) {
    char tmp[24];usize n=0;do {tmp[n++]=(char)('0'+value%10U);value/=10U;}while(value&&n<sizeof(tmp));
    while(n){char c[2]={tmp[--n],0};append_text(dst,c,cap);}
}
#include "transfer_stats.h"
static void parent_path(char* path) {
    usize n=string_length(path);while(n>1&&path[n-1]!='/')n--;if(n>1)n--;path[n]=0;
}
static int has_bin_extension(const char* path) {
    usize n=string_length(path);return n>=4&&files_same_path(path+n-4,".BIN");
}

struct FilesUi {
    const struct KernelApi* api;
    struct GuiCanvas canvas;
    struct FilesRows list;
    struct FilesMenu menu;
    struct FilesClick click;
    struct FilesColumns columns,column_draft;
    struct FilesMounts mounts;
    char path[PATH_BUF],status[STATUS_BUF];
    int selected,scroll,mouse_x,mouse_y,prev_left,prev_right;
    int wx,wy,ww,wh,rows,dragging,drag_x,drag_y;
    int table_x,table_w,hscroll,sidebar,mounts_popup,mount_scroll;
    int columns_open,column_selected,column_drag,column_drag_x,column_drag_width,column_changed;
    int hdrag,hdrag_x,hdrag_offset,dirty,metadata_pending;
    int error_open,error_warning,copy_open,copy_scanning,copy_cancel;
    int create_open,create_directory,create_cursor,create_scroll;
    char create_name[FS_NAME_MAX],create_error[192];
    char error_title[48],error_text[512],copy_source[512];
    struct FilesCopyTotals copy_total;
    struct FilesTransferClock copy_clock;
    struct FilesTransferStats copy_stats;
    unsigned long long copy_done,copy_base;
    u32 copy_files,copy_base_files,copy_dirs,copy_base_dirs,copy_started,progress_time;
};
static void files_layout(struct FilesUi* u) {
    u->ww=u->canvas.view_w-20;u->wh=u->canvas.view_h-20;
    if(u->ww<160)u->ww=u->canvas.view_w;
    if(u->wh<140)u->wh=u->canvas.view_h;
    if(u->wx+u->ww>u->canvas.view_w)u->wx=u->canvas.view_w-u->ww;
    if(u->wy+u->wh>u->canvas.view_h)u->wy=u->canvas.view_h-u->wh;
    if(u->wx<0)u->wx=0;if(u->wy<0)u->wy=0;
    u->sidebar=u->ww>=560;
    u->table_x=u->wx+(u->sidebar?164:8);u->table_w=u->ww-(u->sidebar?172:16);
    u->rows=(u->wh-138)/ROW_HEIGHT;if(u->rows<1)u->rows=1;
}
static void files_surface_refresh(struct FilesUi* u) {
    if(u->api->window_surface){struct GuiSurface surface;
        if(!u->api->window_surface(&surface)&&(surface.width!=u->canvas.screen_w||
           surface.height!=u->canvas.screen_h||surface.back!=u->canvas.fb||surface.front!=u->canvas.current_fb)) {
            gui_canvas_init(&u->canvas,u->api,surface.width,surface.height);
            files_layout(u);u->menu.open=0;u->dirty=1;u->metadata_pending=1;
        }
    }
}
static void files_rescan(struct FilesUi* u) {
    int error=files_rows_load(u->api,u->path,&u->list);
    u->selected=0;u->scroll=0;u->click.valid=0;u->menu.open=0;
    u->dirty=1;u->metadata_pending=1;
    if(error)string_copy(u->status,"Listing incomplete: allocation or filesystem API failure.",sizeof(u->status));
}
static void files_show_error(struct FilesUi* u,const char* title,const char* text,int warning) {
    string_copy(u->error_title,title,sizeof(u->error_title));string_copy(u->error_text,text,sizeof(u->error_text));
    u->error_open=1;u->error_warning=warning;u->dirty=1;u->menu.open=0;u->click.valid=0;
}
static int files_client_width(const struct FilesUi* u){return gui_max_int(1,u->table_w-36);}
static void files_clamp_scroll(struct FilesUi* u) {
    int max=gui_max_int(0,files_columns_total(&u->columns)-files_client_width(u));
    if(u->hscroll<0)u->hscroll=0;if(u->hscroll>max)u->hscroll=max;
    if(u->selected<0)u->selected=0;if(u->selected>(int)u->list.count)u->selected=(int)u->list.count;
    if(u->selected<u->scroll){u->scroll=u->selected;u->metadata_pending=1;u->dirty=1;}
    if(u->selected>=u->scroll+u->rows){u->scroll=u->selected-u->rows+1;u->metadata_pending=1;u->dirty=1;}
}
static int files_metadata_visible(const struct FilesUi* u) {
    int x=-u->hscroll,width=files_client_width(u);
    for(int i=0;i<FILES_COLUMN_COUNT;i++) {
        int id=u->columns.order[i];if(!(u->columns.visible&(1U<<id)))continue;
        if(id>=FILES_COLUMN_CREATED&&x<width&&x+u->columns.width[id]>0)return 1;
        x+=u->columns.width[id];
    }
    return 0;
}
static int files_metadata_step(struct FilesUi* u) {
    if(!u->metadata_pending||u->copy_open||u->columns_open||u->error_open||u->create_open)return 0;
    if(!files_metadata_visible(u)){u->metadata_pending=0;return 0;}
    for(int i=0;i<u->rows;i++) {
        int index=u->scroll+i-1;if(index<0||index>=(int)u->list.count)continue;
        struct FilesRow* row=&u->list.rows[index];if(row->metadata_state)continue;
        row->metadata_state=2;
        struct FsMetadataRequest r={.size=sizeof(r)};
        if(!files_join(r.path,sizeof(r.path),u->path,row->entry.name)&&u->api->storage_control&&
           !u->api->storage_control(STORAGE_FS_METADATA_GET,&r,sizeof(r))) {
            row->metadata=r.info;row->metadata_state=1;
        }
        u->dirty=1;return 1;
    }
    u->metadata_pending=0;return 0;
}
static void files_columns_store(struct FilesUi* u) {
    if(files_columns_save(u->api,&u->columns))
        files_show_error(u,"Settings not saved","Columns are applied for this session, but could not be saved to your home directory. Check permissions, free space and the drive connection.",1);
    else string_copy(u->status,"Column settings saved for this user.",sizeof(u->status));
    u->dirty=1;
}
static void files_columns_open(struct FilesUi* u) {
    u->column_draft=u->columns;u->column_selected=0;u->columns_open=1;
    u->menu.open=0;u->click.valid=0;u->dirty=1;
}
static void files_text_wrap(struct GuiCanvas* c,int x,int y,int width,int lines,u8 color,const char* text) {
    int columns=gui_max_int(1,width/8);
    for(int line=0;line<lines&&*text;line++) {
        char buffer[128];int n=0;
        while(*text&&*text!='\n'&&n<columns&&n+1<(int)sizeof(buffer))buffer[n++]=*text++;
        if(*text=='\n')text++;buffer[n]=0;gui_draw_text(c,x,y+line*11,color,buffer);
    }
}
struct FilesRect {int x,y,w,h;};
static struct FilesRect files_panel_rect(const struct FilesUi* u,int width,int height) {
    int w=gui_min_int(width,u->ww-8),h=gui_min_int(height,u->wh-8);
    return (struct FilesRect){u->wx+(u->ww-w)/2,u->wy+(u->wh-h)/2,w,h};
}
static void files_panel(struct GuiCanvas* c,struct FilesRect r,const char* title,u8 color) {
    gui_fill_rect(c,r.x,r.y,r.w,r.h,color);gui_fill_rect(c,r.x+2,r.y+20,r.w-4,r.h-22,235);
    gui_clip_rect(c,r.x+6,r.y+4,r.w-12,12);gui_draw_text(c,r.x+6,r.y+6,231,title);gui_clip_reset(c);
}
static int files_button_width(const struct FilesUi* u){return gui_min_int(76,gui_max_int(24,(u->ww-32)/5));}
static int files_button_x(const struct FilesUi* u,int i){return u->wx+8+i*(files_button_width(u)+4);}
static void files_draw_status(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;int x=u->wx,y=u->wy,w=u->ww,h=u->wh;
    gui_fill_rect(c,x+6,y+h-74,w-12,46,232);
    gui_clip_rect(c,x+8,y+h-72,w-16,44);
    gui_draw_text(c,x+8,y+h-70,231,"Double-click opens; check boxes select.");
    files_text_wrap(c,x+8,y+h-58,w-16,3,229,u->status);gui_clip_reset(c);
}
static void files_icon(struct GuiCanvas* c,int x,int y,int folder) {
    if(folder){
        gui_fill_rect(c,x,y,6,3,179);gui_fill_rect(c,x,y+2,12,9,136);
        gui_fill_rect(c,x+1,y+4,10,6,221);
    }else{
        gui_fill_rect(c,x+2,y,9,12,151);gui_fill_rect(c,x+3,y+1,7,10,231);
        gui_fill_rect(c,x+4,y+4,5,1,244);gui_fill_rect(c,x+4,y+7,5,1,244);
    }
}
#include "panels.h"
#include "create_dialog.h"
static void files_draw(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;int x=u->wx,y=u->wy,w=u->ww,h=u->wh;
    gui_clear(c,0);gui_fill_rect(c,0,0,c->view_w,c->view_h,17);
    gui_draw_window(c,x,y,w,h,"FILES");
    gui_fill_rect(c,x+8,y+16,56,12,60);gui_draw_text(c,x+12,y+18,231,"Drives");
    gui_clip_rect(c,x+70,y+14,w-78,14);gui_draw_text(c,x+72,y+17,223,u->path);gui_clip_reset(c);
    int lx=u->table_x,lw=u->table_w,ly=y+FILES_BODY_Y,left=lx+36,right=lx+lw;
    gui_fill_rect(c,lx,y+FILES_HEADER_Y,lw,16,60);
    gui_draw_text(c,lx+5,y+FILES_HEADER_Y+4,231,"+");
    int cx=left-u->hscroll;
    for(int col=0;col<FILES_COLUMN_COUNT;col++) {
        int id=u->columns.order[col];if(!(u->columns.visible&(1U<<id)))continue;
        int cw=u->columns.width[id],clipx=gui_max_int(cx,left),end=gui_min_int(cx+cw,right);
        if(end>clipx){
            gui_clip_rect(c,clipx,y+FILES_HEADER_Y,end-clipx,16);
            gui_draw_text(c,cx+4,y+FILES_HEADER_Y+4,231,files_column_names[id]);
            gui_fill_rect(c,cx+cw-1,y+FILES_HEADER_Y,1,16,244);gui_clip_reset(c);
        }
        cx+=cw;
    }
    gui_fill_rect(c,lx,ly,lw,u->rows*ROW_HEIGHT,236);
    for(int row=0;row<u->rows;row++) {
        int index=u->scroll+row,ry=ly+row*ROW_HEIGHT;
        if(index>(int)u->list.count)break;
        gui_fill_rect(c,lx+1,ry,lw-2,ROW_HEIGHT-1,(u8)(index==u->selected?34:236));
        if(index>0){
            struct FilesRow* item=&u->list.rows[index-1];
            gui_fill_rect(c,lx+4,ry+3,9,9,151);gui_fill_rect(c,lx+5,ry+4,7,7,231);
            if(item->checked){gui_fill_rect(c,lx+6,ry+6,2,3,34);gui_fill_rect(c,lx+8,ry+5,3,2,34);}
            files_icon(c,lx+19,ry+2,item->entry.is_directory);
            cx=left-u->hscroll;
            for(int col=0;col<FILES_COLUMN_COUNT;col++) {
                int id=u->columns.order[col];if(!(u->columns.visible&(1U<<id)))continue;
                int cw=u->columns.width[id],clipx=gui_max_int(cx,left),end=gui_min_int(cx+cw,right);
                if(end>clipx) {
                    char text[64];gui_clip_rect(c,clipx,ry,end-clipx,ROW_HEIGHT-1);
                    gui_draw_text(c,cx+4,ry+4,231,files_column_text(id,item,text));gui_clip_reset(c);
                }
                cx+=cw;
            }
        }else{
            files_icon(c,lx+19,ry+2,1);gui_clip_rect(c,left,ry,right-left,ROW_HEIGHT-1);
            gui_draw_text(c,left+4,ry+4,231,".. (parent folder)");gui_clip_reset(c);
        }
    }
    int sy=ly+u->rows*ROW_HEIGHT+2,track=gui_max_int(1,lw-36);
    int total=files_columns_total(&u->columns),view=files_client_width(u),max=gui_max_int(0,total-view);
    int thumb=max?gui_max_int(20,track*view/gui_max_int(1,total)):track;if(thumb>track)thumb=track;
    int offset=max?(track-thumb)*u->hscroll/max:0;
    gui_fill_rect(c,lx,sy,lw,12,238);gui_draw_text(c,lx+2,sy+2,231,"<");gui_draw_text(c,lx+lw-12,sy+2,231,">");
    gui_fill_rect(c,lx+18+offset,sy+2,thumb,8,60);
    int by=y+h-24,bw=files_button_width(u);
    const char* labels[]={"Open","Up","Reload","Columns","Close"};
    const char* compact[]={"Open","Up","R","Cols","X"};
    for(int i=0;i<5;i++){
        int bx=files_button_x(u,i);gui_fill_rect(c,bx,by,bw,16,(u8)(i==4?124:60));
        gui_clip_rect(c,bx+2,by,bw-4,16);gui_draw_text(c,bx+4,by+4,231,bw<60?compact[i]:labels[i]);gui_clip_reset(c);
    }
    files_draw_status(u);
    gui_fill_rect(c,x+w-14,y+3,10,10,124);gui_draw_text(c,x+w-12,y+4,231,"X");
    if(u->sidebar&&!u->mounts_popup)files_draw_mounts(u);
    if(u->menu.open) {
        struct FilesMenu* m=&u->menu;
        gui_fill_rect(c,m->x,m->y,m->w,m->h,151);gui_fill_rect(c,m->x+1,m->y+1,m->w-2,m->h-2,236);
        const char* items[]={"Open       Enter","Copy      Ctrl+C","Paste     Ctrl+V","Select all Ctrl+A","Clear selection","New file       N","New folder     F"};
        for(int i=0;i<7;i++) {
            int enabled=i==0?m->can_open:i==1?m->can_copy:i==2?m->can_paste:1;
            gui_clip_rect(c,m->x+2,m->y+2,m->w-4,m->h-4);
            gui_draw_text(c,m->x+5,m->y+6+i*16,(u8)(enabled?231:244),items[i]);gui_clip_reset(c);
        }
    }
    if(u->mounts_popup)files_draw_mounts(u);
    if(u->columns_open)files_draw_columns(u);
    if(u->create_open)files_draw_create(u);
    if(u->copy_open)files_draw_copy(u);
    if(u->error_open)files_draw_error(u);
    gui_draw_mouse(c,u->mouse_x,u->mouse_y);gui_present(c);u->dirty=0;
}
static void files_paint(struct FilesUi* u) {if(u->dirty)files_draw(u);}
static int files_clipboard_add(struct ClipboardData* clip,const char* path,const char* name) {
    char full[512];if(files_join(full,sizeof(full),path,name))return -1;
    usize n=string_length(full);
    if(clip->length+n+1>=sizeof(clip->data))return -1;
    for(usize i=0;i<=n;i++)clip->data[clip->length++]=full[i];
    return 0;
}
static void files_copy_selection(struct FilesUi* u) {
    struct ClipboardData clip={.format=CLIPBOARD_FILES};
    usize count=files_selection_count(&u->list);
    for(usize i=0;i<u->list.count;i++) {
        if(count?!u->list.rows[i].checked:((int)i+1!=u->selected))continue;
        if(files_clipboard_add(&clip,u->path,u->list.rows[i].entry.name)) {
            string_copy(u->status,"Too many/long paths for clipboard; previous copy kept.",sizeof(u->status));
            files_show_error(u,"Copy selection too large",u->status,1);return;
        }
    }
    if(!clip.length){string_copy(u->status,"Select files or folders first.",sizeof(u->status));return;}
    usize first=string_length(clip.data);
    if(first+1==clip.length){clip.format=CLIPBOARD_FILE;clip.length=(u32)first;}
    int rc=u->api->desktop_control?u->api->desktop_control(DESK_CLIPBOARD_SET,&clip,sizeof(clip)):CLIPBOARD_INVALID;
    string_copy(u->status,rc==CLIPBOARD_FULL?"Clipboard path list is full; previous copy kept.":
        rc?"Copy rejected: unavailable, denied, or symbolic link.":"Copied references. Navigate to a folder, then Paste.",sizeof(u->status));
    if(rc)files_show_error(u,"Cannot copy selection",u->status,0);
}
static int files_progress_pump(struct FilesUi* u) {
    char key=u->api->read_char_nonblock?u->api->read_char_nonblock():0;
    if(key==27)return 1;
    files_surface_refresh(u);
    struct GuiMouseInput mouse;
    if(u->api->mouse_get_state&&!gui_mouse_sample(&u->canvas,u->api,(u8)(u->prev_left?MOUSE_BTN_LEFT:0),&mouse)){
        u->mouse_x=mouse.screen_x;u->mouse_y=mouse.screen_y;
        int left=!!(mouse.buttons&MOUSE_BTN_LEFT);
        struct FilesRect r=files_panel_rect(u,424,184);
        if(left&&!u->prev_left&&gui_in_rect(mouse.view_x,mouse.view_y,r.x+r.w-82,r.y+r.h-26,70,18))return 1;
        u->prev_left=left;u->prev_right=!!(mouse.buttons&MOUSE_BTN_RIGHT);
    }
    u32 now=u->api->uptime_ms?u->api->uptime_ms():u->progress_time+100U;
    if(!u->copy_scanning&&u->api->uptime_ms){
        files_clock_update(&u->copy_clock,now);files_transfer_sample(&u->copy_stats,now,u->copy_done,u->copy_files);
    }
    if((u32)(now-u->progress_time)<100U&&!u->dirty)return 0;
    u->progress_time=now;
    if(!u->canvas.api)return 0;
    if(u->dirty||!u->canvas.managed)files_draw(u);
    else {
        /* Keep the completed list/frame intact: repaint only this popup. */
        files_draw_copy(u);gui_note_window(&u->canvas,u->wx,u->wy,u->ww,u->wh);gui_present(&u->canvas);
    }
    return 0;
}
static int files_copy_progress(void* opaque,const struct FilesCopyProgress* p) {
    struct FilesUi* u=opaque;
    u->copy_done=u->copy_base+p->bytes_done;u->copy_files=u->copy_base_files+p->files;u->copy_dirs=u->copy_base_dirs+p->directories;
    string_copy(u->copy_source,p->source?p->source:"",sizeof(u->copy_source));
    return files_progress_pump(u);
}
static int files_scan_progress(void* opaque,const char* path,const struct FilesCopyTotals* totals) {
    struct FilesUi* u=opaque;u->copy_total=*totals;u->copy_files=totals->files;u->copy_dirs=totals->directories;
    string_copy(u->copy_source,path,sizeof(u->copy_source));return files_progress_pump(u);
}
static void files_paste(struct FilesUi* u) {
    struct ClipboardData clip={0};
    if(!u->api->desktop_control||u->api->desktop_control(DESK_CLIPBOARD_GET,&clip,sizeof(clip))) {
        string_copy(u->status,"Shared clipboard unavailable.",sizeof(u->status));files_show_error(u,"Paste failed",u->status,0);return;
    }
    if(clip.format!=CLIPBOARD_FILE&&clip.format!=CLIPBOARD_FILES) {
        string_copy(u->status,clip.format==CLIPBOARD_TEXT?"Clipboard contains text, not file references.":"Clipboard is empty.",sizeof(u->status));return;
    }
    if(!clip.length||clip.length>=sizeof(clip.data)||clip.data[clip.length]){files_show_error(u,"Paste failed","The clipboard contains invalid file references.",0);return;}
    u32 pos=0,completed=0;int warnings=0,partial=0;
    u->copy_open=1;u->copy_scanning=1;u->copy_cancel=0;u->dirty=1;u->error_open=0;
    u->copy_files=u->copy_dirs=u->copy_base_files=u->copy_base_dirs=0;
    u->copy_done=u->copy_base=0;u->copy_source[0]=0;u->copy_total=(struct FilesCopyTotals){0};
    enum FilesCopyResult result=files_scan_clipboard(u->api,&clip,&u->copy_total,files_scan_progress,u);
    u->copy_scanning=0;u->copy_files=u->copy_dirs=0;
    u->copy_started=u->api->uptime_ms?u->api->uptime_ms():0;u->progress_time=u->copy_started;
    files_clock_start(&u->copy_clock,u->copy_started);
    files_transfer_start(&u->copy_stats,u->copy_started);
    while(result==FILES_COPY_OK&&pos<clip.length) {
        u32 end=pos;while(end<clip.length&&clip.data[end])end++;
        if(end==pos||end-pos>=512U||(clip.format==CLIPBOARD_FILES&&end==clip.length)) {result=FILES_COPY_INVALID;break;}
        struct FilesCopyProgress report={0};
        result=files_copy_to_ex(u->api,clip.data+pos,u->path,files_copy_progress,u,&report);
        u->copy_done=u->copy_base+report.bytes_done;u->copy_files=u->copy_base_files+report.files;
        if(u->api->uptime_ms){
            u32 now=u->api->uptime_ms();files_clock_update(&u->copy_clock,now);
            files_transfer_sample(&u->copy_stats,now,u->copy_done,u->copy_files);
        }
        partial=report.partial;
        if(result!=FILES_COPY_OK&&result!=FILES_COPY_METADATA)break;
        completed++;warnings|=result==FILES_COPY_METADATA;pos=end+1;
        u->copy_base+=report.bytes_done;u->copy_base_files+=report.files;u->copy_base_dirs+=report.directories;
        result=FILES_COPY_OK;
    }
    u->copy_open=0;
    files_rescan(u);
    if(result==FILES_COPY_OK&&warnings)result=FILES_COPY_METADATA;
    string_copy(u->status,partial?"Partial SDCP*.TMP kept. ":"",sizeof(u->status));append_number(u->status,completed,sizeof(u->status));
    append_text(u->status," item(s) complete. ",sizeof(u->status));append_text(u->status,files_copy_message(result),sizeof(u->status));
    if(result!=FILES_COPY_OK)files_show_error(u,result==FILES_COPY_NO_SPACE?"Not enough disk space":
        result==FILES_COPY_METADATA?"Copy finished with a warning":result==FILES_COPY_CANCELLED?"Copy stopped":"Copy failed",u->status,
        result==FILES_COPY_METADATA||result==FILES_COPY_CANCELLED);
    files_mounts_invalidate(&u->mounts,u->api->uptime_ms?u->api->uptime_ms():0);
}
static void files_open(struct FilesUi* u) {
    char target[512];
    if(!u->selected){parent_path(u->path);files_rescan(u);return;}
    if(u->selected>(int)u->list.count)return;
    struct FsDirEntry* e=&u->list.rows[u->selected-1].entry;
    if(files_join(target,sizeof(target),u->path,e->name)) {string_copy(u->status,"Path is too long.",sizeof(u->status));return;}
    if(e->is_directory){string_copy(u->path,target,sizeof(u->path));u->status[0]=0;files_rescan(u);}
    else {
        int pid=u->api->proc_spawn?u->api->proc_spawn(has_bin_extension(target)?target:"/SDOS/GUI/APPS/OPEN.BIN",has_bin_extension(target)?"":target,1):-1;
        string_copy(u->status,pid<0?"Open failed.":"Opened application.",sizeof(u->status));
    }
}
static int files_hit_row(struct FilesUi* u,int x,int y) {
    if(!gui_in_rect(x,y,u->table_x,u->wy+FILES_BODY_Y,u->table_w,u->rows*ROW_HEIGHT))return -1;
    int row=u->scroll+(y-u->wy-FILES_BODY_Y)/ROW_HEIGHT;return row<=(int)u->list.count?row:-1;
}

static int files_header_boundary(const struct FilesUi* u,int x,int y) {
    if(!gui_in_rect(x,y,u->table_x+34,u->wy+FILES_HEADER_Y,u->table_w-34,16))return -1;
    int position=u->table_x+36-u->hscroll;
    for(int col=0;col<FILES_COLUMN_COUNT;col++){
        int id=u->columns.order[col];if(!(u->columns.visible&(1U<<id)))continue;
        position+=u->columns.width[id];
        if(x>=position-3&&x<=position+3)return id;
    }
    return -1;
}
static void files_horizontal_click(struct FilesUi* u,int x) {
    int lx=u->table_x,lw=u->table_w;
    if(x<lx+16)u->hscroll-=64;
    else if(x>=lx+lw-16)u->hscroll+=64;
    else{
        int max=gui_max_int(0,files_columns_total(&u->columns)-files_client_width(u));
        int track=gui_max_int(1,lw-36);
        u->hscroll=(x-lx-18)*max/track;
        files_clamp_scroll(u);u->hdrag=1;u->hdrag_x=x;u->hdrag_offset=u->hscroll;
    }
    files_clamp_scroll(u);u->dirty=1;u->metadata_pending=1;u->click.valid=0;
}
static void files_modal_key(struct FilesUi* u,char key) {
    if(u->error_open){if(key==27||key=='\n'||key=='\r'||key==' '){u->error_open=0;u->dirty=1;}return;}
    if(u->create_open){files_create_key(u,key);return;}
    if(u->columns_open){
        if(key==27)u->columns_open=0;
        else if(key=='\n'||key=='\r'||key==19)files_columns_apply(u);
        else if(key==KEY_UP&&u->column_selected>0)u->column_selected--;
        else if(key==KEY_DOWN&&u->column_selected+1<FILES_COLUMN_COUNT)u->column_selected++;
        else if(key==KEY_LEFT)u->column_selected=files_columns_move(&u->column_draft,u->column_selected,-1);
        else if(key==KEY_RIGHT)u->column_selected=files_columns_move(&u->column_draft,u->column_selected,1);
        else if(key==' '&&files_columns_toggle(&u->column_draft,u->column_draft.order[u->column_selected]))
            files_show_error(u,"Keep one column","At least one column must stay visible.",1);
        if(key)u->dirty=1;return;
    }
    if(u->mounts_popup){
        if(key==27)u->mounts_popup=0;
        else if(key==KEY_UP)u->mount_scroll--;
        else if(key==KEY_DOWN)u->mount_scroll++;
        if(key)u->dirty=1;
    }
}
static void files_mouse(struct FilesUi* u,struct GuiMouseInput* m,char* key,int overlay_at_start) {
    int x=m->view_x,y=m->view_y,left=!!(m->buttons&MOUSE_BTN_LEFT),right=!!(m->buttons&MOUSE_BTN_RIGHT);
    if(!u->canvas.managed&&(m->screen_x!=u->mouse_x||m->screen_y!=u->mouse_y))u->dirty=1;
    u->mouse_x=m->screen_x;u->mouse_y=m->screen_y;
    int press=left&&!u->prev_left;
    if(overlay_at_start){
        if(press){
            if(u->error_open){struct FilesRect r=files_panel_rect(u,448,212);
                if(gui_in_rect(x,y,r.x+r.w-88,r.y+r.h-26,76,18)){u->error_open=0;u->dirty=1;}
            }else if(u->create_open)files_create_click(u,x,y);
            else if(u->columns_open)files_columns_click(u,x,y);
            else if(u->mounts_popup)files_mount_click(u,x,y);
        }
        goto finish;
    }
    if(u->column_drag) {
        if(left){
            int id=u->column_drag-1,width=u->column_drag_width+x-u->column_drag_x;
            width=gui_max_int(FILES_COLUMN_MIN,gui_min_int(FILES_COLUMN_MAX,width));
            if(width!=u->columns.width[id]){u->columns.width[id]=(u16)width;u->column_changed=1;u->dirty=1;u->metadata_pending=1;files_clamp_scroll(u);}
        }else{u->column_drag=0;if(u->column_changed){u->column_changed=0;files_columns_store(u);}}
        goto finish;
    }
    if(u->hdrag){
        if(left){int track=gui_max_int(1,u->table_w-36),total=files_columns_total(&u->columns),view=files_client_width(u);
            int thumb=gui_max_int(20,track*view/gui_max_int(1,total));if(thumb>track)thumb=track;
            int max=gui_max_int(0,total-view);
            int offset=u->hdrag_offset+(x-u->hdrag_x)*max/gui_max_int(1,track-thumb);
            if(offset!=u->hscroll){u->hscroll=offset;files_clamp_scroll(u);u->dirty=1;u->metadata_pending=1;}
        }else u->hdrag=0;
        goto finish;
    }
    if(right&&!u->prev_right&&gui_in_rect(x,y,u->wx,u->wy,u->ww,u->wh)) {
        u->click.valid=0;u->dragging=0;u->dirty=1;
        if(gui_in_rect(x,y,u->table_x,u->wy+FILES_HEADER_Y,u->table_w,16))files_columns_open(u);
        else{
            int row=files_hit_row(u,x,y);
            if(row>=0){u->selected=row;if(row>0&&!u->list.rows[row-1].checked){files_select_all(&u->list,0);u->list.rows[row-1].checked=1;}}
            struct ClipboardData clip={0};
            int paste=u->api->desktop_control&&!u->api->desktop_control(DESK_CLIPBOARD_GET,&clip,sizeof(clip))&&(clip.format==CLIPBOARD_FILE||clip.format==CLIPBOARD_FILES);
            files_menu_open(&u->menu,x-u->wx,y-u->wy,u->ww,u->wh,files_selection_count(&u->list)>0,paste);
            u->menu.can_open=row>=0;u->menu.x+=u->wx;u->menu.y+=u->wy;
        }
    }else if(press){
        u->dirty=1;
        if(u->menu.open){*key=files_menu_click(&u->menu,x,y);u->click.valid=0;}
        else if(gui_in_rect(x,y,u->wx+u->ww-14,u->wy+3,10,10))*key='q';
        else if(gui_in_rect(x,y,u->wx+2,u->wy+2,u->ww-20,12)){u->dragging=1;u->drag_x=x-u->wx;u->drag_y=y-u->wy;u->click.valid=0;}
        else if(gui_in_rect(x,y,u->wx+8,u->wy+16,56,12)){u->mounts_popup=1;u->click.valid=0;}
        else if(u->sidebar&&files_mount_click(u,x,y)){}
        else if(gui_in_rect(x,y,u->table_x,u->wy+FILES_HEADER_Y,u->table_w,16)){
            int id=files_header_boundary(u,x,y);
            if(id>=0){u->column_drag=id+1;u->column_drag_x=x;u->column_drag_width=u->columns.width[id];u->column_changed=0;}
            else if(x<u->table_x+16)files_select_all(&u->list,files_selection_count(&u->list)!=u->list.count);
            u->click.valid=0;
        }else if(gui_in_rect(x,y,u->table_x,u->wy+FILES_BODY_Y+u->rows*ROW_HEIGHT+2,u->table_w,12))files_horizontal_click(u,x);
        else{
            int button=-1;
            for(int i=0;i<5;i++)if(gui_in_rect(x,y,files_button_x(u,i),u->wy+u->wh-24,files_button_width(u),16))button=i;
            if(button==0)*key='\n';
            else if(button==1)*key='b';
            else if(button==2)*key='r';
            else if(button==3)files_columns_open(u);
            else if(button==4)*key='q';
            else{
                int row=files_hit_row(u,x,y);
                if(row>=0){
                    u->selected=row;
                    if(row>0&&x<u->table_x+16){u->list.rows[row-1].checked^=1;u->click.valid=0;}
                    else{
                        files_select_all(&u->list,0);if(row>0)u->list.rows[row-1].checked=1;
                        if(u->api->uptime_ms&&files_click_open(&u->click,row,x,y,u->api->uptime_ms()))*key='\n';
                    }
                }else{files_select_all(&u->list,0);u->click.valid=0;}
            }
        }
    }
    if(!left)u->dragging=0;
    if(u->dragging){
        int nx=x-u->drag_x,ny=y-u->drag_y;
        if(nx!=u->wx||ny!=u->wy){u->wx=nx;u->wy=ny;files_layout(u);u->dirty=1;u->metadata_pending=1;}
    }
finish:
    u->prev_left=left;u->prev_right=right;
}

void app_main(const struct KernelApi* api) {
    if(!api->video_set_mode||!api->mouse_get_state||!api->read_char_nonblock||!api->mem_alloc||!api->mem_free) {
        if(api->print)api->print("GUI FILES APIs unavailable.\n");return;
    }
    struct FilesUi* u=api->mem_alloc(sizeof(*u));if(!u)return;
    *u=(struct FilesUi){.api=api,.wx=10,.wy=10,.dirty=1};
    int bad_config=files_columns_load(api,&u->columns);
    int vw=GUI_DEFAULT_WIDTH,vh=GUI_DEFAULT_HEIGHT;gui_load_resolution(api,&vw,&vh);
    if(gui_enter_graphics_mode(api,vw,vh)){api->mem_free(u);return;}
    gui_canvas_init(&u->canvas,api,vw,vh);files_layout(u);gui_sync_mouse_bounds(&u->canvas);
    u->mouse_x=u->canvas.screen_w/2;u->mouse_y=u->canvas.screen_h/2;
    string_copy(u->path,"/",sizeof(u->path));
    const char* initial=api->get_command_line?api->get_command_line():"";
    char initial_path[512];
    if(initial[0]&&!files_normalize(initial,initial_path,sizeof(initial_path))&&api->fs_is_dir&&api->fs_is_dir(initial_path))string_copy(u->path,initial_path,sizeof(u->path));
    files_rescan(u);
    if(bad_config)string_copy(u->status,"Invalid column settings ignored; using defaults.",sizeof(u->status));
    int running=1;
    while(running) {
        char key=api->read_char_nonblock();files_surface_refresh(u);files_clamp_scroll(u);
        int overlay=u->error_open||u->columns_open||u->mounts_popup||u->create_open;
        if(overlay){files_modal_key(u,key);key=0;}
        struct GuiMouseInput m;
        u8 previous=(u8)((u->prev_left?MOUSE_BTN_LEFT:0)|(u->prev_right?MOUSE_BTN_RIGHT:0));
        if(!gui_mouse_sample(&u->canvas,api,previous,&m))files_mouse(u,&m,&key,overlay);
        if(u->menu.open&&key==27){u->menu.open=0;key=0;u->dirty=1;}
        if(key){u->menu.open=0;u->click.valid=0;u->dirty=1;}
        if(key==3)files_copy_selection(u);
        else if(key==22)files_paste(u);
        else if(key==1)files_select_all(&u->list,1);
        else if(key==4)files_select_all(&u->list,0);
        else if(key==' '&&u->selected>0&&u->selected<=(int)u->list.count)u->list.rows[u->selected-1].checked^=1;
        else if(key=='q'||key=='Q'||key==27)running=0;
        else if(key==KEY_UP)u->selected--;
        else if(key==KEY_DOWN)u->selected++;
        else if(key==KEY_LEFT||key==KEY_RIGHT){u->hscroll+=key==KEY_LEFT?-64:64;u->metadata_pending=1;}
        else if(key=='b'||key=='B'){parent_path(u->path);files_rescan(u);}
        else if(key=='r'||key=='R'){files_rescan(u);files_mounts_invalidate(&u->mounts,api->uptime_ms?api->uptime_ms():0);}
        else if(key=='c'||key=='C')files_columns_open(u);
        else if(key=='d'||key=='D'){u->mounts_popup=1;u->click.valid=0;}
        else if(key==FILES_NEW_FILE_KEY||key=='N')files_create_open(u,0);
        else if(key==FILES_NEW_FOLDER_KEY||key=='F')files_create_open(u,1);
        else if(key=='\n'||key=='\r')files_open(u);
        files_clamp_scroll(u);
        int loaded=files_metadata_step(u);
        if(!loaded&&!u->columns_open&&!u->error_open&&!u->create_open&&api->uptime_ms&&
           files_mounts_poll(api,&u->mounts,api->uptime_ms())&&(u->sidebar||u->mounts_popup))u->dirty=1;
        files_paint(u);gui_idle(api);
    }
    files_mounts_close(api,&u->mounts);files_rows_clear(api,&u->list);gui_canvas_close(&u->canvas);api->mem_free(u);
}
