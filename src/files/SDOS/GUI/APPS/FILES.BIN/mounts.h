#ifndef SDOS_FILES_MOUNTS_H
#define SDOS_FILES_MOUNTS_H
#include "storage_space.h"
struct FilesMount {
    u32 id,flags,seen,next_capacity;
    char path[32],label[80];
    int capacity_status;
    unsigned long long total,used,free;
};
struct FilesMounts {
    struct FilesMount* items;
    usize count,capacity,cursor;
    u32 generation,index,next_scan,next_io;
    int started,enumerating,turn;
};
static int files_mounts_due(u32 now,u32 deadline){return (int)(now-deadline)>=0;}
static int files_mounts_equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void files_mounts_close(const struct KernelApi* api,struct FilesMounts* mounts) {
    if(mounts->items)api->mem_free(mounts->items);*mounts=(struct FilesMounts){0};
}
static void files_mounts_invalidate(struct FilesMounts* mounts,u32 now) {
    mounts->next_scan=now;
    for(usize i=0;i<mounts->count;i++)mounts->items[i].next_capacity=now;
}
/* One bounded kernel request per timer interval, never a busy loop or a FAT
   scan from drawing. Enumeration uses the kernel's registered-volume list;
   unknown/unsupported capacity is not inferred from partition size. */
static int files_mounts_poll(const struct KernelApi* api,struct FilesMounts* m,u32 now) {
    if(!api->storage_control||!api->mem_alloc||!api->mem_free||!api->uptime_ms)return 0;
    if(m->started&&!files_mounts_due(now,m->next_io))return 0;
    if(!m->started){m->started=1;m->next_scan=now;}
    u32 interval=100U;
    for(usize i=0;i<m->count;i++)if(m->items[i].capacity_status==STORAGE_BUSY){interval=25U;break;}
    m->next_io=now+interval;
    if(!m->enumerating&&files_mounts_due(now,m->next_scan)) {
        m->generation++;if(!m->generation){m->generation=1;for(usize i=0;i<m->count;i++)m->items[i].seen=0;}
        m->enumerating=1;m->index=0;
    }
    if(m->enumerating&&(!m->turn||!m->count)) {
        m->turn=1;
        struct StorageRequest r={.size=sizeof(r),.index=m->index};
        int rc=api->storage_control(STORAGE_VOLUMES,&r,sizeof(r));
        if(rc==STORAGE_END) {
            usize before=m->count,n=0;
            for(usize i=0;i<m->count;i++)if(m->items[i].seen==m->generation)m->items[n++]=m->items[i];
            m->count=n;m->enumerating=0;m->next_scan=now+3000U;return n!=before;
        }
        if(rc!=STORAGE_OK){m->enumerating=0;m->next_scan=now+3000U;return 0;}
        if(m->index==0xFFFFFFFFU){m->enumerating=0;m->next_scan=now+3000U;return 0;}
        m->index++;
        struct StorageVolumeInfo* v=&r.info.volume;
        if(v->mount_path[0]!='/'||v->mount_path[31]||v->label[79])return 0;
        usize index=0;
        while(index<m->count&&(m->items[index].id!=v->id||!files_mounts_equal(m->items[index].path,v->mount_path)))index++;
        int changed=index==m->count;
        if(index==m->count) {
            if(m->count==m->capacity){
                usize cap=m->capacity?m->capacity*2U:8U;
                if(cap<m->capacity||cap>((usize)-1)/sizeof(struct FilesMount))return 0;
                struct FilesMount* items=api->mem_alloc(cap*sizeof(*items));if(!items)return 0;
                for(usize i=0;i<m->count;i++)items[i]=m->items[i];
                if(m->items)api->mem_free(m->items);m->items=items;m->capacity=cap;
            }
            m->items[m->count++]=(struct FilesMount){.id=v->id,.capacity_status=STORAGE_BUSY,.next_capacity=now};
        }
        struct FilesMount* mount=&m->items[index];
        if(mount->flags!=v->flags||!files_mounts_equal(mount->label,v->label))changed=1;
        mount->flags=v->flags;mount->seen=m->generation;
        for(usize i=0;i<sizeof(mount->path);i++)mount->path[i]=v->mount_path[i];
        for(usize i=0;i<sizeof(mount->label);i++)mount->label[i]=v->label[i];
        if(v->flags&STORAGE_NO_MEDIA){mount->capacity_status=STORAGE_IO;mount->total=mount->used=mount->free=0;}
        return changed;
    }
    m->turn=0;
    for(usize step=0;step<m->count;step++) {
        if(m->cursor>=m->count)m->cursor=0;
        struct FilesMount* mount=&m->items[m->cursor++];
        if(!files_mounts_due(now,mount->next_capacity))continue;
        if(mount->flags&STORAGE_NO_MEDIA){mount->next_capacity=now+5000U;continue;}
        struct StorageSpaceRequest r={.size=sizeof(r)};
        for(usize i=0;i<sizeof(r.mount_path);i++)r.mount_path[i]=mount->path[i];
        int rc=api->storage_control(STORAGE_VOLUME_SPACE,&r,sizeof(r));
        if(rc==STORAGE_OK&&(!r.total_bytes||r.free_bytes>r.total_bytes||r.used_bytes>r.total_bytes||r.used_bytes!=r.total_bytes-r.free_bytes))rc=STORAGE_INVALID;
        int changed=rc!=mount->capacity_status;
        if(rc==STORAGE_OK&&(mount->total!=r.total_bytes||mount->used!=r.used_bytes||mount->free!=r.free_bytes))changed=1;
        mount->capacity_status=rc;
        mount->total=rc==STORAGE_OK?r.total_bytes:0;mount->used=rc==STORAGE_OK?r.used_bytes:0;mount->free=rc==STORAGE_OK?r.free_bytes:0;
        mount->next_capacity=now+(rc==STORAGE_BUSY?25U:rc==STORAGE_UNSUPPORTED?30000U:5000U);
        return changed;
    }
    return 0;
}
#endif
