#ifndef SDOS_DISKMGR_LAYOUT_H
#define SDOS_DISKMGR_LAYOUT_H
#include "storage_view.h"
#define DISKMGR_PARTS 256U
#define DISKMGR_EXTENTS (DISKMGR_PARTS*2U+1U)
#define DISKMGR_FREE 0xffffffffU
struct DiskExtent {unsigned long long first,sectors;u32 partition;};
struct DiskLayout {
    struct StoragePartitionInfo parts[DISKMGR_PARTS];
    struct DiskExtent extents[DISKMGR_EXTENTS];
    u32 cursor,count,extent_count,selected,top;
    int loading,status;
    char first[24],last[24];
};
static inline void disklayout_begin(struct DiskLayout* l){
    l->cursor=l->count=l->extent_count=l->selected=l->top=0;
    l->first[0]=l->last[0]=0;l->loading=1;l->status=STORAGE_BUSY;
}
static inline void disklayout_select(struct DiskLayout* l,u32 index){
    if(index>=l->extent_count)return;
    l->selected=index;const struct DiskExtent* e=&l->extents[index];
    /* A new partition starts at a whole MiB, if there is room for that. */
    unsigned long long first=(e->first+2047U)&~2047ULL;if(e->partition!=DISKMGR_FREE||e->sectors<=4096)first=e->first;
    diskui_number(l->first,first);diskui_number(l->last,e->first+e->sectors-1);
}
static inline int disklayout_build(struct DiskLayout* l,const struct StorageDiskInfo* d){
    l->extent_count=0;l->loading=0;
    for(u32 i=1;i<l->count;i++){
        struct StoragePartitionInfo p=l->parts[i];u32 j=i;
        while(j&&l->parts[j-1].first_sector>p.first_sector){l->parts[j]=l->parts[j-1];j--;}
        l->parts[j]=p;
    }
    /* A GPT has its first copy before sector 34, the second one in the last 33 sectors. */
    int gpt=diskui_equal(d->table,"GPT");unsigned long long at=gpt?34:1,end=d->sectors-(gpt&&d->sectors>33?33:0);
    for(u32 i=0;i<l->count;i++){
        const struct StoragePartitionInfo* p=&l->parts[i];
        if(!p->sectors||p->first_sector<at||p->first_sector>~0ULL-p->sectors||
           ((d->flags&STORAGE_CAPACITY_KNOWN)&&p->first_sector+p->sectors>d->sectors)){
            l->extent_count=0;return l->status=STORAGE_INVALID;
        }
        if(p->first_sector>at)l->extents[l->extent_count++]=(struct DiskExtent){at,p->first_sector-at,DISKMGR_FREE};
        l->extents[l->extent_count++]=(struct DiskExtent){p->first_sector,p->sectors,i};
        at=p->first_sector+p->sectors;
    }
    if((d->flags&STORAGE_CAPACITY_KNOWN)&&at<end)
        l->extents[l->extent_count++]=(struct DiskExtent){at,end-at,DISKMGR_FREE};
    if(l->extent_count)disklayout_select(l,0);
    return l->status=STORAGE_OK;
}
static inline int disklayout_poll(struct DiskLayout* l,const struct KernelApi* api,const struct StorageDiskInfo* d){
    if(!l->loading)return 0;
    struct StorageRequest r;int rc=diskui_query(api,STORAGE_PARTITIONS,l->cursor++,&r);
    if(rc==STORAGE_END){disklayout_build(l,d);return 1;}
    if(rc){l->loading=0;l->status=rc;return 1;}
    if(r.info.partition.disk_id==d->id){
        if(l->count==DISKMGR_PARTS){l->loading=0;l->status=STORAGE_LIMIT;return 1;}
        l->parts[l->count++]=r.info.partition;
    }
    if(l->cursor>DISKMGR_PARTS){l->loading=0;l->status=STORAGE_LIMIT;}
    return 1;
}
static inline int disklayout_writable(const struct DiskLayout* l,const struct StorageDiskInfo* d){
    if(l->loading)return STORAGE_BUSY;
    if(l->status)return l->status;
    if(d->flags&STORAGE_NO_MEDIA)return STORAGE_IO;
    if(d->flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(d->table_status<0||!(d->flags&STORAGE_CAPACITY_KNOWN)||d->native_sector_bytes!=512||
       d->sectors>0x100000000ULL||(*d->table&&!diskui_equal(d->table,"MBR")&&!diskui_equal(d->table,"GPT")))return STORAGE_UNSUPPORTED;
    if(!diskui_equal(d->table,"GPT"))for(u32 i=0;i<l->count;i++)if(l->parts[i].number>4)return STORAGE_UNSUPPORTED;
    return STORAGE_OK;
}
static inline int disklayout_range(const struct DiskLayout* l,unsigned long long* first,unsigned long long* last){
    if(!diskui_lba(l->first,first)||!diskui_lba(l->last,last)||!*first||*last<*first||*last>0xffffffffULL)return STORAGE_INVALID;
    for(u32 i=0;i<l->extent_count;i++){
        const struct DiskExtent* e=&l->extents[i];
        if(e->partition==DISKMGR_FREE&&*first>=e->first&&*last-e->first<e->sectors)return STORAGE_OK;
    }
    return STORAGE_INVALID;
}
/* Fixed-point fractional position, avoiding an i686 64-bit divide helper. */
static inline u32 disklayout_pixel(unsigned long long lba,unsigned long long total,u32 width){
    if(!total)return 0;
    if(lba>=total)return width;
    u32 fraction=0;
    for(u32 i=0;i<16;i++){
        fraction<<=1;
        if(lba>=total-lba){lba-=total-lba;fraction|=1;}else lba+=lba;
    }
    return (fraction*width)>>16;
}
#endif
