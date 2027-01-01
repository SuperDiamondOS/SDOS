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
    int menu_open,menu_x,menu_y,menu_at,create_open;
    u32 kind,page,index,count,selected,next_io,next_space,confirm_id;
    int loading,has_next,space_status,readonly,editing;
    u32 confirm_operation,confirm_generation;
    unsigned long long confirm_first,confirm_last;
    char mount_path[32];
    char label[12],confirm_label[12];
    const char* confirm_table;
    unsigned long long room_from,room_to;   /* create_open 2: where the partition can be */
    int moving;struct DiskuiPlace job;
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
/* Formatting, deleting, a new table: what is selected on the disk strip. */
static inline const struct StoragePartitionInfo* diskmgr_partition(const struct DiskManager* m){
    const struct DiskLayout* l=&m->layout;
    if(m->kind!=STORAGE_PARTITIONS||m->loading||!m->count||l->loading||l->status||l->selected>=l->extent_count)return 0;
    u32 at=l->extents[l->selected].partition;return at==DISKMGR_FREE?0:&l->parts[at];
}
static inline int diskmgr_erase(struct DiskManager* m,u32 operation,const char* table){
    const struct StorageRequest* r=&m->rows[m->selected];const struct StoragePartitionInfo* p=diskmgr_partition(m);int rc=STORAGE_OK;
    if(m->kind!=STORAGE_PARTITIONS||m->loading||!m->count)rc=STORAGE_BUSY;
    else if(r->info.disk.flags&STORAGE_NO_MEDIA)rc=STORAGE_IO;
    else if(r->info.disk.flags&STORAGE_READ_ONLY)rc=STORAGE_MEDIA_READ_ONLY;
    else if(operation==STORAGE_DISK_TABLE&&(r->info.disk.flags&STORAGE_PROTECTED))rc=STORAGE_DENIED;
    else if(operation!=STORAGE_DISK_TABLE&&!p)rc=STORAGE_INVALID;
    if(rc){m->status=diskui_error(rc);return rc;}
    m->confirm_id=operation==STORAGE_DISK_TABLE?r->info.disk.id:p->id;m->confirm_generation=r->flags;m->confirm_table=table;
    if(p){m->confirm_first=p->first_sector;m->confirm_last=p->first_sector+p->sectors-1;}
    diskui_copy(m->confirm_label,"DATA",sizeof(m->confirm_label));
    m->confirm_operation=operation;m->editing=0;m->status="This erases data: Enter confirms, Esc cancels";
    return STORAGE_OK;
}
/* Moving and another size: first and last in the layout are MiB then, the start and the size. */
static inline int diskmgr_place(struct DiskManager* m,const struct KernelApi* api){
    const struct StorageRequest* r=&m->rows[m->selected];const struct StoragePartitionInfo* p=diskmgr_partition(m);
    int rc=p?disklayout_writable(&m->layout,&r->info.disk):STORAGE_INVALID;
    if(rc){m->status=diskui_error(rc);return rc;}
    diskui_room(api,&r->info.disk,p,&m->room_from,&m->room_to);
    diskui_number(m->layout.first,p->first_sector>>11);diskui_number(m->layout.last,p->sectors>>11);
    m->create_open=2;m->editing=2;return STORAGE_OK;
}
/* What stays as it was keeps its exact sector: old partitions do not start at a whole MiB. */
static inline int diskmgr_place_range(const struct DiskManager* m,unsigned long long* first,unsigned long long* sectors){
    const struct StoragePartitionInfo* p=diskmgr_partition(m);
    if(!p||!diskui_lba(m->layout.first,first)||!diskui_lba(m->layout.last,sectors)||*first>0x1fffffU||*sectors>0x1fffffU)return STORAGE_INVALID;
    *first=*first==p->first_sector>>11?p->first_sector:*first<<11;*sectors=*sectors==p->sectors>>11?p->sectors:*sectors<<11;
    return *sectors&&*first>=m->room_from&&*first+*sectors<=m->room_to&&(*first!=p->first_sector||*sectors!=p->sectors)?STORAGE_OK:STORAGE_INVALID;
}
static inline int diskmgr_place_prepare(struct DiskManager* m){
    unsigned long long first,sectors;const struct StoragePartitionInfo* p=diskmgr_partition(m);
    int rc=diskmgr_place_range(m,&first,&sectors);if(rc){m->status=diskui_place_error(rc);return rc;}
    m->confirm_id=p->id;m->confirm_generation=m->rows[m->selected].flags;m->confirm_first=first;m->confirm_last=first+sectors-1;
    m->confirm_operation=STORAGE_PARTITION_PLACE;m->create_open=m->editing=0;m->status="A power cut can destroy the data: Enter confirms, Esc cancels";
    return STORAGE_OK;
}
/* 1: the picture has changed. */
static inline int diskmgr_moving(struct DiskManager* m){
    u32 percent=m->job.now.index;
    if(diskui_place_running(&m->job))return percent!=m->job.now.index;
    u32 kind=m->kind;m->moving=0;diskmgr_begin(m,kind,0);m->status=diskui_place_error(m->job.result);return 1;
}
/* After the confirmation: nothing in there stays mounted. Protected volumes do, and then the kernel refuses. */
static inline void diskmgr_unmount(struct DiskManager* m,const struct KernelApi* api){
    u32 found[DISKMGR_ROWS],count=0;struct StorageRequest r;
    for(u32 i=0;count<DISKMGR_ROWS&&!diskui_query(api,STORAGE_VOLUMES,i,&r);i++)
        if(*r.info.volume.mount_path&&(m->confirm_operation==STORAGE_DISK_TABLE?r.info.volume.disk_id:r.info.volume.partition_id)==m->confirm_id)found[count++]=r.info.volume.id;
    while(count)(void)diskui_change(api,STORAGE_UNMOUNT,found[--count],0,0);
}
static inline int diskmgr_confirm(struct DiskManager* m,const struct KernelApi* api){
    int rc=STORAGE_INVALID;
    if(m->confirm_operation==STORAGE_PARTITION_PLACE){
        diskmgr_unmount(m,api);m->moving=1;
        diskui_place_start(&m->job,api,m->confirm_id,m->confirm_generation,m->confirm_first,m->confirm_last-m->confirm_first+1);
        m->confirm_operation=m->confirm_id=0;m->status="Do not switch off the computer";return STORAGE_OK;
    }
    if(m->confirm_operation==STORAGE_PARTITION_CREATE)
        rc=diskui_create(api,m->confirm_id,m->confirm_generation,m->confirm_first,m->confirm_last);
    else if(m->confirm_operation==STORAGE_VOLUME_RENAME)
        rc=diskui_rename(api,m->confirm_id,m->confirm_label);
    else if(m->confirm_operation==STORAGE_PARTITION_FORMAT||m->confirm_operation==STORAGE_PARTITION_DELETE||m->confirm_operation==STORAGE_DISK_TABLE){
        diskmgr_unmount(m,api);
        rc=m->confirm_operation==STORAGE_DISK_TABLE?diskui_table(api,m->confirm_id,m->confirm_generation,m->confirm_table):
            diskui_partition(api,m->confirm_operation,m->confirm_id,m->confirm_generation,m->confirm_operation==STORAGE_PARTITION_FORMAT?m->confirm_label:0);
    }
    const char* done=m->confirm_operation==STORAGE_PARTITION_CREATE?"Created. Format it before you use it":"Done";
    m->confirm_operation=m->confirm_id=0;
    if(!rc){u32 kind=m->kind;diskmgr_begin(m,kind,0);}
    m->status=rc?diskui_error(rc):done;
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
