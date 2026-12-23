#ifndef SDOS_DISKMGR_MODEL_H
#define SDOS_DISKMGR_MODEL_H
#include "storage_view.h"
#include "partition_layout.h"

#define DISKMGR_ROWS 12U
struct DiskManager {
    struct StorageRequest rows[DISKMGR_ROWS];
    struct StorageSpaceRequest space;
    struct DiskLayout layout;
    struct StoragePartitionInfo overview[DISKMGR_PARTS];
    u32 overview_count,overview_cursor;
    int overview_loading,overview_status;
    int menu_open,menu_x,menu_y,create_open;
    u32 kind,page,index,count,selected,next_io,next_space,confirm_id;
    int loading,has_next,space_status,readonly,editing;
    u32 confirm_operation,confirm_generation;
    unsigned long long confirm_first,confirm_last;
    char mount_path[32];
    char label[12],confirm_label[12];
    const char* status;
};
static inline void diskmgr_begin(struct DiskManager* m,u32 kind,u32 page){
    m->kind=kind;m->page=page;m->index=m->count=m->selected=0;
    m->loading=1;m->has_next=0;m->next_io=0;m->next_space=0;m->confirm_id=0;
    m->space=(struct StorageSpaceRequest){0};m->space_status=STORAGE_BUSY;
    m->mount_path[0]=0;m->editing=0;m->readonly=1;m->status="Loading storage records...";
    m->label[0]=0;m->confirm_operation=0;
    m->overview_count=m->overview_cursor=0;m->overview_loading=kind==STORAGE_PARTITIONS;
    m->overview_status=0;m->menu_open=m->create_open=0;
    disklayout_begin(&m->layout);
}
static inline void diskmgr_row_layout(const struct DiskManager* m,u32 row,struct DiskLayout* out){
    disklayout_begin(out);
    if(row>=m->count)return;
    if(m->overview_loading)return;
    if(m->overview_status){out->loading=0;out->status=m->overview_status;return;}
    for(u32 i=0;i<m->overview_count;i++)if(m->overview[i].disk_id==m->rows[row].info.disk.id)
        out->parts[out->count++]=m->overview[i];
    disklayout_build(out,&m->rows[row].info.disk);
}
static inline void diskmgr_select(struct DiskManager* m,u32 index,u32 now){
    if(index>=m->count)return;
    m->selected=index;m->space=(struct StorageSpaceRequest){0};m->space_status=STORAGE_BUSY;
    m->next_space=now;m->mount_path[0]=0;m->editing=0;m->confirm_id=0;m->readonly=1;
    m->confirm_operation=0;m->label[0]=0;
    m->menu_open=m->create_open=0;
    if(m->kind==STORAGE_PARTITIONS)diskmgr_row_layout(m,index,&m->layout);
}
static inline int diskmgr_due(u32 now,u32 deadline){return (int)(now-deadline)>=0;}
static inline int diskmgr_poll(struct DiskManager* m,const struct KernelApi* api,u32 now){
    if(m->next_io&&!diskmgr_due(now,m->next_io))return 0;
    m->next_io=now+25U;
    if(m->loading){
        struct StorageRequest r;int rc=diskui_query(api,m->kind==STORAGE_PARTITIONS?STORAGE_DISKS:m->kind,m->page+m->index,&r);
        if(rc==STORAGE_END){m->loading=0;if(!m->count)m->status="No records on this page";else if(!m->status||diskui_equal(m->status,"Loading storage records..."))m->status="Ready";return 1;}
        if(rc){m->loading=0;m->status=diskui_error(rc);return 1;}
        if(m->count==DISKMGR_ROWS){m->loading=0;m->has_next=1;if(m->status&&diskui_equal(m->status,"Loading storage records..."))m->status="Ready";return 1;}
        m->rows[m->count++]=r;m->index++;return 1;
    }
    if(m->kind==STORAGE_PARTITIONS&&m->count){
        if(!m->overview_loading)return 0;
        struct StorageRequest r;int rc=diskui_query(api,STORAGE_PARTITIONS,m->overview_cursor++,&r);
        if(rc==STORAGE_END){m->overview_loading=0;diskmgr_row_layout(m,m->selected,&m->layout);return 1;}
        if(rc||m->overview_count==DISKMGR_PARTS){
            m->overview_loading=0;m->overview_status=rc?rc:STORAGE_LIMIT;
            diskmgr_row_layout(m,m->selected,&m->layout);return 1;
        }
        m->overview[m->overview_count++]=r.info.partition;
        return 1;
    }
    if(m->kind!=STORAGE_VOLUMES||!m->count||(m->next_space&&!diskmgr_due(now,m->next_space)))return 0;
    const struct StorageVolumeInfo* v=&m->rows[m->selected].info.volume;
    if(!v->mount_path[0]||v->mount_path[31]){m->space_status=STORAGE_INVALID;m->next_space=now+5000U;return 0;}
    m->space_status=diskui_space(api,v->mount_path,&m->space);
    m->next_space=now+(m->space_status==STORAGE_BUSY?25U:m->space_status==STORAGE_UNSUPPORTED?30000U:5000U);
    return 1;
}
static inline int diskmgr_prepare(struct DiskManager* m,u32 operation){
    if(m->loading||!m->count)return STORAGE_BUSY;
    int rc=STORAGE_INVALID;
    if(operation==STORAGE_PARTITION_CREATE&&m->kind==STORAGE_PARTITIONS){
        const struct StorageRequest* r=&m->rows[m->selected];
        rc=disklayout_writable(&m->layout,&r->info.disk);
        if(!rc)rc=disklayout_range(&m->layout,&m->confirm_first,&m->confirm_last);
        if(!rc){m->confirm_id=r->info.disk.id;m->confirm_generation=r->flags;}
    }else if(operation==STORAGE_VOLUME_RENAME&&m->kind==STORAGE_VOLUMES){
        const struct StorageVolumeInfo* v=&m->rows[m->selected].info.volume;
        rc=v->flags&STORAGE_PROTECTED?STORAGE_DENIED:v->mount_path[0]?STORAGE_BUSY:
            v->flags&STORAGE_READ_ONLY?STORAGE_MEDIA_READ_ONLY:!diskui_equal(v->filesystem,"FAT32")?STORAGE_UNSUPPORTED:
            !m->label[0]?STORAGE_INVALID:STORAGE_OK;
        if(!rc){m->confirm_id=v->id;diskui_copy(m->confirm_label,m->label,sizeof(m->confirm_label));}
    }
    if(rc){m->status=diskui_error(rc);return rc;}
    m->confirm_operation=operation;m->editing=0;
    m->status="Persistent change: Enter confirms, Esc cancels";
    return STORAGE_OK;
}
static inline int diskmgr_confirm(struct DiskManager* m,const struct KernelApi* api){
    int rc=STORAGE_INVALID;
    if(m->confirm_operation==STORAGE_PARTITION_CREATE)
        rc=diskui_create(api,m->confirm_id,m->confirm_generation,m->confirm_first,m->confirm_last);
    else if(m->confirm_operation==STORAGE_VOLUME_RENAME)
        rc=diskui_rename(api,m->confirm_id,m->confirm_label);
    m->confirm_operation=m->confirm_id=0;
    if(!rc){u32 kind=m->kind;diskmgr_begin(m,kind,0);}
    m->status=rc?diskui_error(rc):"Saved. To use a new partition: DISKCLI FORMAT";
    return rc;
}
static inline int diskmgr_action(struct DiskManager* m,const struct KernelApi* api,u32 operation){
    u32 id=0;
    if(operation!=STORAGE_RESCAN){
        if(m->loading||m->kind!=STORAGE_VOLUMES||!m->count)return STORAGE_INVALID;
        const struct StorageVolumeInfo* v=&m->rows[m->selected].info.volume;
        if(v->flags&STORAGE_PROTECTED){m->status=diskui_error(STORAGE_DENIED);return STORAGE_DENIED;}
        if((operation==STORAGE_MOUNT&&v->mount_path[0])||(operation==STORAGE_UNMOUNT&&!v->mount_path[0])){
            m->status="Select an unmounted/mounted volume first";return STORAGE_INVALID;
        }
        id=v->id;
        if(operation==STORAGE_UNMOUNT&&m->confirm_id!=id){m->confirm_id=id;m->status="Unmount selected volume? Enter confirms, Esc cancels";return STORAGE_BUSY;}
    }
    int rc=diskui_change(api,operation,id,m->mount_path,m->readonly);
    m->confirm_id=0;
    if(rc==STORAGE_OK){u32 kind=m->kind;diskmgr_begin(m,kind,0);}
    m->status=diskui_error(rc);return rc;
}
#endif
