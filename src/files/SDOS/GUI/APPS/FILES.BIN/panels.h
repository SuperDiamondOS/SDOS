#ifndef SDOS_FILES_PANELS_H
#define SDOS_FILES_PANELS_H
static struct FilesRect files_mount_rect(const struct FilesUi* u) {
    if(u->mounts_popup)return files_panel_rect(u,400,360);
    return (struct FilesRect){u->wx+8,u->wy+FILES_HEADER_Y,148,18+u->rows*ROW_HEIGHT+16};
}
static int files_mount_rows(struct FilesRect r){return gui_max_int(1,(r.h-46)/62);}
static void files_draw_mounts(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;struct FilesRect r=files_mount_rect(u);
    files_panel(c,r,"Volumes",60);
    int rows=files_mount_rows(r);
    int max_scroll=gui_max_int(0,(int)u->mounts.count-rows);
    if(u->mount_scroll>max_scroll)u->mount_scroll=max_scroll;
    if(u->mount_scroll<0)u->mount_scroll=0;
    gui_clip_rect(c,r.x+4,r.y+21,r.w-8,r.h-43);
    for(int row=0;row<rows;row++) {
        int index=u->mount_scroll+row,y=r.y+23+row*62;
        if(index>=(int)u->mounts.count)break;
        struct FilesMount* m=&u->mounts.items[index];
        if(files_same_path(u->path,m->path))gui_fill_rect(c,r.x+4,y,r.w-8,59,238);
        gui_draw_text(c,r.x+8,y+1,231,m->label[0]?m->label:m->path);
        gui_draw_text(c,r.x+8,y+12,250,m->path);
        gui_fill_rect(c,r.x+8,y+25,r.w-16,6,240);
        if(m->capacity_status==STORAGE_OK) {
            int low=m->free<=(~0ULL/10U)&&m->free*10U<m->total;
            unsigned used=files_ratio(m->used,m->total,100);
            gui_fill_rect(c,r.x+8,y+25,(int)files_ratio(m->used,m->total,(unsigned)(r.w-16)),6,(u8)(low?196:39));
            char text[64];files_format_size(m->used,text);append_text(text," used (",sizeof(text));
            append_number(text,used,sizeof(text));append_text(text,"%)",sizeof(text));
            if(m->flags&STORAGE_READ_ONLY)append_text(text," RO",sizeof(text));
            gui_draw_text(c,r.x+8,y+35,231,text);
            files_format_size(m->free,text);append_text(text," free",sizeof(text));
            gui_draw_text(c,r.x+8,y+46,(u8)(low?203:250),text);
        }else{
            const char* text=m->flags&STORAGE_NO_MEDIA?"No media":m->capacity_status==STORAGE_BUSY?"Calculating...":
                m->capacity_status==STORAGE_DENIED?"Access denied":"Space unknown";
            gui_draw_text(c,r.x+8,y+37,250,text);
        }
    }
    if(!u->mounts.count)gui_draw_text(c,r.x+8,r.y+30,250,u->mounts.enumerating?"Checking...":"No mounts");
    gui_clip_reset(c);
    gui_fill_rect(c,r.x+6,r.y+r.h-19,28,14,60);gui_draw_text(c,r.x+12,r.y+r.h-16,231,"^");
    gui_fill_rect(c,r.x+38,r.y+r.h-19,28,14,60);gui_draw_text(c,r.x+44,r.y+r.h-16,231,"v");
    if(u->mounts_popup){gui_fill_rect(c,r.x+r.w-66,r.y+r.h-19,60,14,60);gui_draw_text(c,r.x+r.w-60,r.y+r.h-16,231,"Close");}
}
static int files_mount_click(struct FilesUi* u,int x,int y) {
    struct FilesRect r=files_mount_rect(u);
    if(!gui_in_rect(x,y,r.x,r.y,r.w,r.h))return 0;
    if(gui_in_rect(x,y,r.x+6,r.y+r.h-19,28,14))u->mount_scroll--;
    else if(gui_in_rect(x,y,r.x+38,r.y+r.h-19,28,14))u->mount_scroll++;
    else if(u->mounts_popup&&gui_in_rect(x,y,r.x+r.w-66,r.y+r.h-19,60,14))u->mounts_popup=0;
    else if(y>=r.y+23&&y<r.y+r.h-22){
        int index=u->mount_scroll+(y-r.y-23)/62;
        if(index>=0&&index<(int)u->mounts.count){
            const char* path=u->mounts.items[index].path;
            if(!u->api->fs_is_dir||!u->api->fs_is_dir(path))files_show_error(u,"Volume unavailable","Cannot open this mounted volume. Check the drive connection and your access permissions.",0);
            else{string_copy(u->path,path,sizeof(u->path));u->mounts_popup=0;files_rescan(u);u->status[0]=0;}
        }
    }
    u->dirty=1;u->click.valid=0;return 1;
}
static int files_columns_row_height(struct FilesRect r){return gui_max_int(12,gui_min_int(22,(r.h-64)/FILES_COLUMN_COUNT));}
static void files_draw_columns(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;struct FilesRect r=files_panel_rect(u,392,220);
    files_panel(c,r,"Columns: show, hide and reorder",60);int rh=files_columns_row_height(r);
    gui_clip_rect(c,r.x+4,r.y+22,r.w-8,r.h-51);
    for(int i=0;i<FILES_COLUMN_COUNT;i++){
        int id=u->column_draft.order[i],y=r.y+25+i*rh;
        if(i==u->column_selected)gui_fill_rect(c,r.x+4,y-2,r.w-8,rh,238);
        gui_fill_rect(c,r.x+10,y,10,10,151);gui_fill_rect(c,r.x+11,y+1,8,8,231);
        if(u->column_draft.visible&(1U<<id))gui_fill_rect(c,r.x+13,y+3,4,4,34);
        gui_draw_text(c,r.x+26,y+1,231,files_column_names[id]);
        char width[24]="";append_number(width,u->column_draft.width[id],sizeof(width));append_text(width," px",sizeof(width));
        gui_draw_text(c,r.x+r.w-118,y+1,250,width);
        gui_fill_rect(c,r.x+r.w-52,y-1,20,12,60);gui_draw_text(c,r.x+r.w-46,y+1,231,"^");
        gui_fill_rect(c,r.x+r.w-28,y-1,20,12,60);gui_draw_text(c,r.x+r.w-22,y+1,231,"v");
    }
    gui_clip_reset(c);
    gui_fill_rect(c,r.x+8,r.y+r.h-25,64,17,60);gui_draw_text(c,r.x+12,r.y+r.h-20,231,"Reset");
    gui_fill_rect(c,r.x+r.w-140,r.y+r.h-25,62,17,34);gui_draw_text(c,r.x+r.w-134,r.y+r.h-20,231,"Apply");
    gui_fill_rect(c,r.x+r.w-70,r.y+r.h-25,62,17,60);gui_draw_text(c,r.x+r.w-66,r.y+r.h-20,231,"Cancel");
}
static void files_columns_apply(struct FilesUi* u) {
    u->columns=u->column_draft;u->columns_open=0;u->metadata_pending=1;
    files_clamp_scroll(u);files_columns_store(u);
}
static void files_columns_click(struct FilesUi* u,int x,int y) {
    struct FilesRect r=files_panel_rect(u,392,220);int rh=files_columns_row_height(r);
    if(gui_in_rect(x,y,r.x+8,r.y+r.h-25,64,17)){files_columns_default(&u->column_draft);u->column_selected=0;}
    else if(gui_in_rect(x,y,r.x+r.w-140,r.y+r.h-25,62,17))files_columns_apply(u);
    else if(gui_in_rect(x,y,r.x+r.w-70,r.y+r.h-25,62,17))u->columns_open=0;
    else if(gui_in_rect(x,y,r.x+4,r.y+23,r.w-8,FILES_COLUMN_COUNT*rh)) {
        int row=(y-r.y-23)/rh;if(row>=FILES_COLUMN_COUNT)row=FILES_COLUMN_COUNT-1;
        u->column_selected=row;
        if(x<r.x+24){if(files_columns_toggle(&u->column_draft,u->column_draft.order[row]))
            files_show_error(u,"Keep one column","At least one column must stay visible.",1);}
        else if(x>=r.x+r.w-52&&x<r.x+r.w-30)u->column_selected=files_columns_move(&u->column_draft,row,-1);
        else if(x>=r.x+r.w-28)u->column_selected=files_columns_move(&u->column_draft,row,1);
    }
    u->dirty=1;
}
static void files_draw_error(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;struct FilesRect r=files_panel_rect(u,448,212);
    files_panel(c,r,u->error_title,(u8)(u->error_warning?136:160));
    gui_clip_rect(c,r.x+8,r.y+24,r.w-16,r.h-54);
    files_text_wrap(c,r.x+12,r.y+30,r.w-24,(r.h-64)/11,231,u->error_text);gui_clip_reset(c);
    gui_fill_rect(c,r.x+r.w-88,r.y+r.h-26,76,18,60);gui_draw_text(c,r.x+r.w-78,r.y+r.h-21,231,"Dismiss");
}
static void files_draw_copy(struct FilesUi* u) {
    struct GuiCanvas* c=&u->canvas;struct FilesRect r=files_panel_rect(u,424,184);
    files_panel(c,r,u->copy_scanning?"Copy: discovering files...":"Copying files",60);
    gui_clip_rect(c,r.x+8,r.y+23,r.w-16,r.h-50);
    const char* name=u->copy_source;for(const char* p=name;*p;p++)if(*p=='/'&&p[1])name=p+1;
    files_text_wrap(c,r.x+10,r.y+27,r.w-20,2,231,name);
    unsigned percent=u->copy_total.bytes?files_ratio(u->copy_done,u->copy_total.bytes,100):files_ratio(u->copy_files,u->copy_total.files,100);
    gui_fill_rect(c,r.x+10,r.y+53,r.w-20,8,240);
    if(!u->copy_scanning)gui_fill_rect(c,r.x+10,r.y+53,(int)((unsigned)(r.w-20)*percent/100U),8,39);
    char text[96]="";
    if(u->copy_scanning)string_copy(text,"Counting files; no writes yet.",sizeof(text));
    else {
        append_number(text,percent,sizeof(text));append_text(text,"%   ",sizeof(text));
        char size[32];files_format_size(u->copy_done,size);append_text(text,size,sizeof(text));append_text(text," / ",sizeof(text));
        files_format_size(u->copy_total.bytes,size);append_text(text,size,sizeof(text));
    }
    gui_draw_text(c,r.x+10,r.y+68,231,text);
    text[0]=0;append_text(text,"Files: ",sizeof(text));append_number(text,u->copy_files,sizeof(text));
    if(!u->copy_scanning){append_text(text," / ",sizeof(text));append_number(text,u->copy_total.files,sizeof(text));}
    append_text(text,"  Folders: ",sizeof(text));append_number(text,u->copy_dirs,sizeof(text));
    gui_draw_text(c,r.x+10,r.y+83,250,text);
    text[0]=0;
    unsigned long long recent_bytes,recent_files;
    u32 recent_ms=files_transfer_window(&u->copy_stats,&recent_bytes,&recent_files);
    if(u->copy_scanning)string_copy(text,"Escape or Cancel stops discovery.",sizeof(text));
    else files_transfer_speed_text(recent_bytes,recent_ms,text);
    gui_draw_text(c,r.x+10,r.y+98,250,text);
    if(!u->copy_scanning){
        files_transfer_eta_text(u->copy_total.bytes?u->copy_done:u->copy_files,
            u->copy_total.bytes?u->copy_total.bytes:u->copy_total.files,
            recent_ms>=500U?files_transfer_rate(u->copy_total.bytes?recent_bytes:recent_files,recent_ms):0,text);
        gui_draw_text(c,r.x+10,r.y+113,250,text);
    }
    gui_clip_reset(c);
    gui_fill_rect(c,r.x+r.w-82,r.y+r.h-26,70,18,124);gui_draw_text(c,r.x+r.w-74,r.y+r.h-21,231,"Cancel");
}
#endif
