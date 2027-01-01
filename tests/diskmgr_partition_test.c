#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "../src/files/SDOS/GUI/APPS/DISKMGR.BIN/disk_model.h"
_Static_assert(sizeof(struct StorageRequest)==256,"StorageRequest ABI changed");
_Static_assert(offsetof(struct StorageRequest,info)==48,"StorageRequest info offset changed");
_Static_assert(sizeof(struct StoragePartitionInfo)==208,"partition ABI changed");
static unsigned calls,writes;static int result;
static struct StorageRequest last;
static u32 last_op,unmounted;
static int control(u32 op,void* data,usize size){
    struct StorageRequest* r=data;assert(size==sizeof(*r));calls++;
    if(op==STORAGE_VOLUMES){
        if(r->index>=2)return STORAGE_END;
        r->info.volume=(struct StorageVolumeInfo){.id=71+r->index,.disk_id=r->index?0:5,.partition_id=r->index?99:11};strcpy(r->info.volume.mount_path,"/mnt/X");return 0;
    }
    if(op==STORAGE_UNMOUNT){unmounted=r->id;return 0;}
    last_op=op;
    if(op==STORAGE_PARTITION_CREATE||op==STORAGE_VOLUME_RENAME||op==STORAGE_PARTITION_FORMAT||op==STORAGE_PARTITION_DELETE||op==STORAGE_DISK_TABLE||op==STORAGE_PARTITION_PLACE){writes++;last=*r;return result;}
    if(op==STORAGE_DISKS){
        if(r->index>0)return STORAGE_END;
        r->flags=42;r->info.disk=(struct StorageDiskInfo){.id=0,.native_sector_bytes=512,.flags=STORAGE_CAPACITY_KNOWN,.sectors=1000};
        strcpy(r->info.disk.table,"MBR");return 0;
    }
    assert(op==STORAGE_PARTITIONS);
    if(r->index>=2)return STORAGE_END;
    r->info.partition=(struct StoragePartitionInfo){.disk_id=0,.number=r->index+1,.first_sector=r->index?100:500,.sectors=100};return 0;
}
int main(void){
    struct KernelApi api={.storage_control=control};struct DiskManager m={0};
    diskmgr_begin(&m,STORAGE_PARTITIONS,0);
    for(u32 now=0;m.loading||m.layout.loading;now+=25){unsigned before=calls;assert(now<1000);diskmgr_poll(&m,&api,now);assert(calls-before==1);}
    assert(m.count==1&&m.layout.count==2&&m.layout.extent_count==5);
    assert(m.layout.extents[0].first==1&&m.layout.extents[0].sectors==99);
    assert(m.layout.parts[0].first_sector==100&&m.layout.extents[2].first==200&&m.layout.extents[2].sectors==300);
    unsigned loaded_calls=calls;
    diskmgr_select(&m,0,300);
    assert(!m.layout.loading&&m.layout.extent_count==5);
    diskmgr_poll(&m,&api,1000);assert(calls==loaded_calls);
    strcpy(m.layout.first,"250");strcpy(m.layout.last,"399");
    assert(!diskmgr_prepare(&m,STORAGE_PARTITION_CREATE)&&m.confirm_operation==STORAGE_PARTITION_CREATE&&!writes);
    /* Confirmation is bound to the reviewed values, not mutable edit buffers. */
    strcpy(m.layout.first,"700");strcpy(m.layout.last,"800");
    assert(!diskmgr_confirm(&m,&api)&&writes==1&&last.id==0&&last.index==42&&last.flags==STORAGE_CONFIRM_WRITE);
    assert(last.info.partition.first_sector==250&&last.info.partition.sectors==150);
    assert(diskmgr_confirm(&m,&api)==STORAGE_INVALID&&writes==1);
    unsigned long long n;assert(diskui_lba("18446744073709551615",&n)&&n==~0ULL);
    assert(!diskui_lba("18446744073709551616",&n)&&!diskui_lba("-1",&n)&&!diskui_lba("",&n));
    diskmgr_begin(&m,STORAGE_PARTITIONS,0);
    for(u32 now=0;m.loading||m.layout.loading;now+=25){assert(now<1000);diskmgr_poll(&m,&api,now);}
    strcpy(m.layout.first,"99");strcpy(m.layout.last,"101");assert(diskmgr_prepare(&m,STORAGE_PARTITION_CREATE)==STORAGE_INVALID&&writes==1);
    strcpy(m.layout.first,"700");strcpy(m.layout.last,"699");assert(diskmgr_prepare(&m,STORAGE_PARTITION_CREATE)==STORAGE_INVALID);
    strcpy(m.rows[0].info.disk.table,"OTHER");assert(diskmgr_prepare(&m,STORAGE_PARTITION_CREATE)==STORAGE_UNSUPPORTED);
    /* Erasing: nothing before the confirmation, then mounted volumes first, and only what was shown. */
    strcpy(m.rows[0].info.disk.table,"GPT");m.layout.parts[0].id=11;disklayout_select(&m.layout,1);assert(diskmgr_partition(&m)==&m.layout.parts[0]);
    assert(!diskmgr_erase(&m,STORAGE_PARTITION_FORMAT,0)&&writes==1&&m.confirm_id==11);strcpy(m.confirm_label,"NEW");disklayout_select(&m.layout,3);
    assert(!diskmgr_confirm(&m,&api)&&unmounted==71&&last_op==STORAGE_PARTITION_FORMAT&&writes==2&&last.id==11&&last.index==42&&!strcmp(last.info.partition.label,"NEW"));
    for(u32 now=0;m.loading||m.layout.loading;now+=25){assert(now<1000);diskmgr_poll(&m,&api,now);}
    disklayout_select(&m.layout,0);assert(!diskmgr_partition(&m)&&diskmgr_erase(&m,STORAGE_PARTITION_DELETE,0)==STORAGE_INVALID&&!m.confirm_operation);
    unmounted=0;assert(!diskmgr_erase(&m,STORAGE_DISK_TABLE,"GPT")&&!diskmgr_confirm(&m,&api)&&unmounted==72&&last_op==STORAGE_DISK_TABLE&&!last.id&&!strcmp(last.info.disk.table,"GPT"));
    for(u32 now=0;m.loading||m.layout.loading;now+=25){assert(now<1000);diskmgr_poll(&m,&api,now);}
    m.rows[0].info.disk.flags|=STORAGE_PROTECTED;assert(diskmgr_erase(&m,STORAGE_DISK_TABLE,"MBR")==STORAGE_DENIED);writes=1;
    /* Moving: in MiB, only where there is room, and never without the confirmation. */
    m.rows[0].info.disk.flags&=~STORAGE_PROTECTED;disklayout_select(&m.layout,1);assert(m.layout.extents[1].partition==0);
    m.layout.parts[0].first_sector=4096;m.layout.parts[0].sectors=4096;m.room_from=2048;m.room_to=20480;
    unsigned long long a,b;strcpy(m.layout.first,"2");strcpy(m.layout.last,"2");assert(diskmgr_place_range(&m,&a,&b)==STORAGE_INVALID);
    strcpy(m.layout.last,"8");assert(!diskmgr_place_range(&m,&a,&b)&&a==4096&&b==16384);
    strcpy(m.layout.last,"9");assert(diskmgr_place_range(&m,&a,&b)==STORAGE_INVALID);strcpy(m.layout.first,"0");assert(diskmgr_place_range(&m,&a,&b)==STORAGE_INVALID);
    strcpy(m.layout.first,"1");m.create_open=2;assert(!diskmgr_place_prepare(&m)&&m.confirm_operation==STORAGE_PARTITION_PLACE&&writes==1&&!m.create_open);
    strcpy(m.layout.first,"5");unmounted=0;m.confirm_id=11;
    assert(!diskmgr_confirm(&m,&api)&&m.moving&&unmounted==71&&last_op==STORAGE_PARTITION_PLACE&&writes==2&&last.info.partition.first_sector==2048&&last.info.partition.sectors==18432);
    assert(diskmgr_moving(&m)&&!m.moving&&!strcmp(m.status,"The partition was changed."));writes=1;
    for(u32 now=0;m.loading||m.layout.loading;now+=25){assert(now<1000);diskmgr_poll(&m,&api,now);}
    struct StorageDiskInfo gpt={.flags=STORAGE_CAPACITY_KNOWN,.sectors=100000};strcpy(gpt.table,"GPT");disklayout_begin(&m.layout);
    assert(!disklayout_build(&m.layout,&gpt)&&m.layout.extents[0].first==34&&m.layout.extents[0].sectors==100000-33-34&&!strcmp(m.layout.first,"2048"));
    m.kind=STORAGE_VOLUMES;m.count=1;m.rows[0].info.volume=(struct StorageVolumeInfo){.id=7};strcpy(m.rows[0].info.volume.filesystem,"FAT32");
    strcpy(m.label,"PORTABLE");assert(!diskmgr_prepare(&m,STORAGE_VOLUME_RENAME)&&writes==1);
    strcpy(m.label,"CHANGED");result=STORAGE_MEDIA_READ_ONLY;
    assert(diskmgr_confirm(&m,&api)==STORAGE_MEDIA_READ_ONLY&&writes==2&&!strcmp(last.info.volume.label,"PORTABLE"));
    assert(!strcmp(m.status,"Media is read-only"));
    assert(disklayout_pixel(500,1000,600)==300&&disklayout_pixel(~0ULL-1,~0ULL,600)==599);
    puts("PASS DISKMGR: disk-left model, sorted extents/gaps, u64 parsing, non-append ranges, frozen confirmations, readonly errors");
    return 0;
}
