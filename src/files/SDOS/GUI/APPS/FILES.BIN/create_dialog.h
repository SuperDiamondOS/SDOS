#ifndef SDOS_FILES_CREATE_DIALOG_H
#define SDOS_FILES_CREATE_DIALOG_H
static int files_new_name_valid(const char* name){
    usize n=0;if(!name||!name[0]||name[0]==' ')return 0;
    while(name[n]){
        u8 ch=(u8)name[n];
        if(n+1>=FS_NAME_MAX||ch<32||ch==127||ch=='/'||ch=='\\'||ch==':'||ch=='*'||ch=='?'||
           ch=='"'||ch=='<'||ch=='>'||ch=='|')return 0;
        n++;
    }
    return name[n-1]!=' '&&name[n-1]!='.';
}
static void files_create_open(struct FilesUi* u,int directory){
    u->create_open=1;u->create_directory=directory;u->create_cursor=u->create_scroll=0;
    u->create_name[0]=u->create_error[0]=0;u->menu.open=0;u->click.valid=0;u->dirty=1;
}
static void files_create_error(struct FilesUi* u,const char* text){
    string_copy(u->create_error,text,sizeof(u->create_error));u->dirty=1;
}
static void files_create_submit(struct FilesUi* u){
    if(!files_new_name_valid(u->create_name)){
        files_create_error(u,"Enter one name, not a path. Avoid / \\ : * ? \" < > | and trailing dots/spaces.");return;
    }
    char path[512];
    if(files_join(path,sizeof(path),u->path,u->create_name)){
        files_create_error(u,"This folder path and name are too long. Choose a shorter name.");return;
    }
    if(!u->api->fs_is_file||!u->api->fs_is_dir||!u->api->storage_control){
        files_create_error(u,"The filesystem creation APIs are unavailable.");return;
    }
    struct FsCanonicalRequest check={.size=sizeof(check),.write_access=1};
    string_copy(check.path,path,sizeof(check.path));
    int rc=u->api->storage_control(STORAGE_FS_CANONICAL,&check,sizeof(check));
    if(rc){files_create_error(u,rc==STORAGE_MEDIA_READ_ONLY?"This media is read only.":
        "Cannot access this folder for writing. Check permissions and the drive connection.");return;}
    if(files_exists(u->api,path)){
        files_create_error(u,"That name already exists. Choose another; existing items are never replaced.");return;
    }
    if(u->create_directory)rc=u->api->fs_mkdir?u->api->fs_mkdir(path):STORAGE_UNSUPPORTED;
    else {
        /* There is deliberately no fs_write_file fallback: a preflight exists
           check cannot prevent another process creating the same name. */
        struct FsCreateRequest request={.size=sizeof(request)};
        string_copy(request.path,path,sizeof(request.path));
        rc=u->api->storage_control(STORAGE_FS_CREATE,&request,sizeof(request));
    }
    if(rc){
        const char* message=rc==STORAGE_EXISTS?"That name already exists. Choose another; existing items are never replaced.":
            rc==STORAGE_NO_SPACE?"Not enough disk space. Free some space or choose another volume.":
            rc==STORAGE_MEDIA_READ_ONLY?"This media is read only.":
            rc==STORAGE_DENIED?"Creation denied. Check folder permissions.":
            rc==STORAGE_UNSUPPORTED?"Safe file creation is not supported by this kernel or filesystem.":
            rc==STORAGE_BUSY?"The filesystem is busy. Please try Create again.":
            "Could not create the item. Check permissions, name collisions and the drive connection.";
        files_create_error(u,message);return;
    }
    u->create_open=0;string_copy(u->status,u->create_directory?"Folder created.":"Empty file created.",sizeof(u->status));
    files_rescan(u);
    for(usize i=0;i<u->list.count;i++)if(files_same_path(u->list.rows[i].entry.name,u->create_name)){u->selected=(int)i+1;break;}
    files_clamp_scroll(u);files_mounts_invalidate(&u->mounts,u->api->uptime_ms?u->api->uptime_ms():0);
}
static void files_create_key(struct FilesUi* u,char key){
    if(!key)return;
    if(key==27){u->create_open=0;u->dirty=1;return;}
    if(key=='\n'||key=='\r'){files_create_submit(u);return;}
    usize n=string_length(u->create_name);int cursor=u->create_cursor;
    if(cursor<0)cursor=0;if(cursor>(int)n)cursor=(int)n;
    if(key==KEY_LEFT){if(cursor)cursor--;}
    else if(key==KEY_RIGHT){if(cursor<(int)n)cursor++;}
    else if(key==8){
        if(cursor){for(usize i=(usize)--cursor;i<n;i++)u->create_name[i]=u->create_name[i+1];u->create_error[0]=0;}
    }else if((u8)key==127){
        if(cursor<(int)n){for(usize i=(usize)cursor;i<n;i++)u->create_name[i]=u->create_name[i+1];u->create_error[0]=0;}
    }else if((u8)key>=32&&(u8)key<127){
        if(n+1>=sizeof(u->create_name))files_create_error(u,"Name limit reached (255 bytes).");
        else{for(usize i=n+1;i>(usize)cursor;i--)u->create_name[i]=u->create_name[i-1];u->create_name[cursor++]=key;u->create_error[0]=0;}
    }
    u->create_cursor=cursor;u->dirty=1;
}
static void files_draw_create(struct FilesUi* u){
    struct GuiCanvas* c=&u->canvas;struct FilesRect r=files_panel_rect(u,448,180);
    files_panel(c,r,u->create_directory?"New folder":"New file",60);
    gui_clip_rect(c,r.x+8,r.y+23,r.w-16,r.h-53);
    gui_draw_text(c,r.x+10,r.y+26,250,"Name:");
    gui_fill_rect(c,r.x+10,r.y+40,r.w-20,20,151);gui_fill_rect(c,r.x+11,r.y+41,r.w-22,18,232);
    int chars=gui_max_int(1,(r.w-32)/8);
    if(u->create_cursor<u->create_scroll)u->create_scroll=u->create_cursor;
    if(u->create_cursor>=u->create_scroll+chars)u->create_scroll=u->create_cursor-chars+1;
    if(u->create_scroll<0)u->create_scroll=0;
    gui_clip_rect(c,r.x+14,r.y+43,r.w-28,14);
    gui_draw_text(c,r.x+14,r.y+46,231,u->create_name+u->create_scroll);
    gui_fill_rect(c,r.x+14+(u->create_cursor-u->create_scroll)*8,r.y+44,1,13,231);
    gui_clip_rect(c,r.x+10,r.y+66,r.w-20,r.h-98);
    files_text_wrap(c,r.x+10,r.y+68,r.w-20,(r.h-100)/11,(u8)(u->create_error[0]?203:250),
        u->create_error[0]?u->create_error:"Enter creates; Escape cancels. Existing items are never overwritten.");
    gui_clip_reset(c);
    gui_fill_rect(c,r.x+r.w-164,r.y+r.h-27,72,18,34);gui_draw_text(c,r.x+r.w-158,r.y+r.h-22,231,"Create");
    gui_fill_rect(c,r.x+r.w-82,r.y+r.h-27,72,18,60);gui_draw_text(c,r.x+r.w-76,r.y+r.h-22,231,"Cancel");
}
static void files_create_click(struct FilesUi* u,int x,int y){
    struct FilesRect r=files_panel_rect(u,448,180);
    if(gui_in_rect(x,y,r.x+r.w-164,r.y+r.h-27,72,18))files_create_submit(u);
    else if(gui_in_rect(x,y,r.x+r.w-82,r.y+r.h-27,72,18))u->create_open=0;
    else if(gui_in_rect(x,y,r.x+10,r.y+40,r.w-20,20)){
        int cursor=u->create_scroll+gui_max_int(0,(x-r.x-14)/8),length=(int)string_length(u->create_name);
        u->create_cursor=gui_min_int(cursor,length);
    }
    u->dirty=1;
}
#endif
