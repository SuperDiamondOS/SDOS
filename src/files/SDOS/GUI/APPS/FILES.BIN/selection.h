#ifndef SDOS_FILES_SELECTION_H
#define SDOS_FILES_SELECTION_H
#include "fs_metadata.h"
#include "storage_api.h"
struct FilesRow {struct FsDirEntry entry;u8 checked,metadata_state;struct FsMetadata metadata;};
struct FilesRows {struct FilesRow* rows;usize count,capacity;};
struct FilesClick {int row,x,y,valid;u32 time;};
static void files_rows_clear(const struct KernelApi* api,struct FilesRows* list) {
    if(list->rows)api->mem_free(list->rows);
    *list=(struct FilesRows){0};
}
static int files_rows_load(const struct KernelApi* api,const char* path,struct FilesRows* list) {
    list->count=0;
    if((!api->fs_list_dir&&!api->storage_control)||!api->mem_alloc||!api->mem_free)return -1;
    for(usize index=0;;index++) {
        struct FsDirEntry e;
        int rc=STORAGE_UNSUPPORTED;
        if(api->storage_control){
            struct FsReadDirRequest request={.size=sizeof(request),.index=(u32)index};
            usize n=0;while(path[n]&&n+1<sizeof(request.path)){request.path[n]=path[n];n++;}
            if(path[n])return -1;
            rc=api->storage_control(STORAGE_FS_READ_DIR,&request,sizeof(request));
            if(rc==STORAGE_OK)e=request.entry;
        }
        if(rc==STORAGE_UNSUPPORTED){
            if(!api->fs_list_dir)return -1;
            if(!api->fs_list_dir(path,index,&e))return 0;
        }else if(rc==STORAGE_END)return 0;
        else if(rc!=STORAGE_OK)return -1;
        if((e.name[0]=='.'&&!e.name[1])||(e.name[0]=='.'&&e.name[1]=='.'&&!e.name[2]))continue;
        if(list->count==list->capacity) {
            usize cap=list->capacity?list->capacity*2U:32U;
            if(cap<list->capacity||cap>((usize)-1)/sizeof(struct FilesRow)||cap>0x3FFFFFFFU)return -1;
            struct FilesRow* rows=api->mem_alloc(cap*sizeof(*rows));
            if(!rows)return -1;
            for(usize i=0;i<list->count;i++)rows[i]=list->rows[i];
            if(list->rows)api->mem_free(list->rows);
            list->rows=rows;list->capacity=cap;
        }
        list->rows[list->count++]=(struct FilesRow){.entry=e};
        if(api->yield&&!(index&31U))api->yield();
    }
}
static void files_select_all(struct FilesRows* list,int checked) {
    for(usize i=0;i<list->count;i++)list->rows[i].checked=(u8)checked;
}
static usize files_selection_count(const struct FilesRows* list) {
    usize n=0;for(usize i=0;i<list->count;i++)n+=list->rows[i].checked!=0;return n;
}
static int files_click_open(struct FilesClick* click,int row,int x,int y,u32 now) {
    int dx=x-click->x,dy=y-click->y;
    int open=click->valid&&row==click->row&&(u32)(now-click->time)<=400U&&dx>=-4&&dx<=4&&dy>=-4&&dy<=4;
    *click=(struct FilesClick){.row=row,.x=x,.y=y,.time=now,.valid=!open};
    return open;
}
#endif
