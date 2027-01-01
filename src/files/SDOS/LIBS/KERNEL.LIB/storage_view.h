#ifndef SDOS_STORAGE_VIEW_H
#define SDOS_STORAGE_VIEW_H
#include "user_api.h"
#include "storage_space.h"

static inline void diskui_copy(char* out,const char* in,usize cap){
    usize n=0;if(!cap)return;
    while(in&&in[n]&&n+1<cap){unsigned char c=(unsigned char)in[n];out[n]=c<32||c==127?'?':(char)c;n++;}
    out[n]=0;
}
static inline int diskui_equal(const char* a,const char* b){
    while(*a&&*b){char x=*a++,y=*b++;if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return 0;}
    return !*a&&!*b;
}
static inline int diskui_id(const char* text,u32* id){
    u32 value=0;if(!text||!*text)return 0;
    for(;*text;text++){
        if(*text<'0'||*text>'9'||value>429496729U||(value==429496729U&&*text>'5'))return 0;
        value=value*10U+(u32)(*text-'0');
    }
    if(!value)return 0;
    *id=value;return 1;
}
/* No 64-bit divide helper dependency in the flat i686 app ABI. */
static inline void diskui_number(char out[24],unsigned long long value){
    char reverse[24];u32 n=0;
    do {
        unsigned long long quotient=0;u32 remainder=0;
        for(int bit=63;bit>=0;bit--){
            remainder=(remainder<<1)|(u32)((value>>bit)&1U);
            if(remainder>=10){remainder-=10;quotient|=1ULL<<bit;}
        }
        reverse[n++]=(char)('0'+remainder);value=quotient;
    }while(value);
    u32 i=0;while(n)out[i++]=reverse[--n];out[i]=0;
}
static inline void diskui_bytes(char out[32],unsigned long long value){
    static const char* const units[]={" B"," KiB"," MiB"," GiB"," TiB"," PiB"," EiB"};
    u32 unit=0,remainder=0;
    while(value>=1024&&unit<6){remainder=(u32)(value&1023);value>>=10;unit++;}
    diskui_number(out,value);usize n=0;while(out[n])n++;
    if(unit){out[n++]='.';out[n++]=(char)('0'+remainder*10U/1024U);out[n]=0;}
    diskui_copy(out+n,units[unit],32-n);
}
static inline void diskui_capacity(char out[32],unsigned long long sectors,int known){
    if(!known)diskui_copy(out,"Unknown",32);
    else if(sectors>(~0ULL>>9))diskui_copy(out,"Beyond byte range",32);
    else diskui_bytes(out,sectors<<9);
}
static inline const char* diskui_medium(u32 medium){
    static const char* const names[]={"Unknown","CD-ROM","DVD","Blu-ray","SD","USB"};
    return medium<6?names[medium]:"Unknown";
}
static inline const char* diskui_class(u32 cls){
    return cls==STORAGE_BLOCK?"Block":cls==STORAGE_REMOVABLE?"Removable":"Unknown";
}
static inline const char* diskui_access(u32 flags){
    return flags&STORAGE_NO_MEDIA?"No media":flags&STORAGE_READ_ONLY?"Read-only":"Read-write";
}
static inline const char* diskui_error(int status){
    switch(status){
        case STORAGE_OK:return "Complete";
        case STORAGE_END:return "End of list";
        case STORAGE_DENIED:return "Denied: permission or protected mount";
        case STORAGE_IO:return "I/O failure, stale or missing medium";
        case STORAGE_BUSY:return "Busy, or mount path is already in use";
        case STORAGE_UNSUPPORTED:return "Not supported by this filesystem/API";
        case STORAGE_LIMIT:return "Storage registry or memory limit";
        case STORAGE_NO_SPACE:return "No free space";
        case STORAGE_EXISTS:return "Already exists";
        case STORAGE_MEDIA_READ_ONLY:return "Media is read-only";
        case STORAGE_DAMAGED:return "This volume has errors";
        default:return "Invalid request, path or volume ID";
    }
}
static inline int diskui_lba(const char* text,unsigned long long* out){
    unsigned long long value=0;if(!text||!*text)return 0;
    for(;*text;text++){
        if(*text<'0'||*text>'9'||value>1844674407370955161ULL||
           (value==1844674407370955161ULL&&*text>'5'))return 0;
        value=value*10U+(unsigned)(*text-'0');
    }
    *out=value;return 1;
}
static inline int diskui_create(const struct KernelApi* api,u32 disk,u32 generation,unsigned long long first,unsigned long long last){
    if(!first||last<first||last>0xffffffffULL)return STORAGE_INVALID;
    struct StorageRequest r={.size=sizeof(r),.id=disk,.index=generation,.flags=STORAGE_CONFIRM_WRITE};
    r.info.partition.first_sector=first;r.info.partition.sectors=last-first+1;
    diskui_copy(r.info.partition.type,"0C",sizeof(r.info.partition.type));
    return api->storage_control?api->storage_control(STORAGE_PARTITION_CREATE,&r,sizeof(r)):STORAGE_UNSUPPORTED;
}
/* DELETE or FORMAT; label: the new volume's name (FORMAT). */
static inline int diskui_partition(const struct KernelApi* api,u32 operation,u32 id,u32 generation,const char* label){
    struct StorageRequest r={.size=sizeof(r),.id=id,.index=generation,.flags=STORAGE_CONFIRM_WRITE};
    if(label)diskui_copy(r.info.partition.label,label,sizeof(r.info.partition.label));
    return api->storage_control?api->storage_control(operation,&r,sizeof(r)):STORAGE_UNSUPPORTED;
}
/* An empty partition table, "MBR" or "GPT". */
static inline int diskui_table(const struct KernelApi* api,u32 disk,u32 generation,const char* table){
    struct StorageRequest r={.size=sizeof(r),.id=disk,.index=generation,.flags=STORAGE_CONFIRM_WRITE};
    diskui_copy(r.info.disk.table,table,sizeof(r.info.disk.table));
    return api->storage_control?api->storage_control(STORAGE_DISK_TABLE,&r,sizeof(r)):STORAGE_UNSUPPORTED;
}
static inline int diskui_query(const struct KernelApi* api,u32 kind,u32 index,struct StorageRequest* r){
    *r=(struct StorageRequest){.size=sizeof(*r),.index=index};
    return api->storage_control?api->storage_control(kind,r,sizeof(*r)):STORAGE_UNSUPPORTED;
}
/* Moving a partition and changing its size. */
#define DISKUI_MIB 2048U
/* The place that a partition can have: from *from up to *to. Whole MiB, except where it is now. */
static inline void diskui_room(const struct KernelApi* api,const struct StorageDiskInfo* d,const struct StoragePartitionInfo* p,unsigned long long* from,unsigned long long* to){
    unsigned long long end=d->sectors>0x100000000ULL?0x100000000ULL:d->sectors,first=DISKUI_MIB,here=p->first_sector+p->sectors;struct StorageRequest r;
    if(diskui_equal(d->table,"GPT")&&end>33)end-=33;
    for(u32 i=0;i<65536U&&!diskui_query(api,STORAGE_PARTITIONS,i,&r);i++){
        const struct StoragePartitionInfo* o=&r.info.partition;
        if(o->disk_id!=d->id||o->id==p->id)continue;
        if(o->first_sector<p->first_sector){if(o->first_sector+o->sectors>first)first=o->first_sector+o->sectors;}
        else if(o->first_sector<end)end=o->first_sector;
    }
    first=(first+DISKUI_MIB-1U)&~(unsigned long long)(DISKUI_MIB-1U);end&=~(unsigned long long)(DISKUI_MIB-1U);
    *from=first<p->first_sector?first:p->first_sector;*to=end>here?end:here;
}
/* It runs in a thread of its own, while the program shows how far it is. */
struct DiskuiPlace {const struct KernelApi* api;struct StorageRequest request,now;volatile int done;int result,thread;};
static inline void diskui_place_thread(void* job){
    struct DiskuiPlace* j=job;j->result=j->api->storage_control(STORAGE_PARTITION_PLACE,&j->request,sizeof(j->request));
    __sync_synchronize();j->done=1;
}
static inline void diskui_place_start(struct DiskuiPlace* j,const struct KernelApi* api,u32 id,u32 generation,unsigned long long first,unsigned long long sectors){
    *j=(struct DiskuiPlace){.api=api,.request={.size=sizeof(j->request),.id=id,.index=generation,.flags=STORAGE_CONFIRM_WRITE},.thread=-1};
    j->request.info.partition.first_sector=first;j->request.info.partition.sectors=sectors;
    if(api->thread_create)j->thread=api->thread_create(diskui_place_thread,j,0);
    if(j->thread<0)diskui_place_thread(j);
}
/* 1: still at it; now.index is the percent and now.info.partition.label what happens. 0: see result. */
static inline int diskui_place_running(struct DiskuiPlace* j){
    if(j->done){if(j->thread>=0)(void)j->api->thread_join(j->thread,0xffffffffU);j->thread=-1;return 0;}
    struct StorageRequest r={.size=sizeof(r)};
    if(!j->api->storage_control(STORAGE_PLACE_PROGRESS,&r,sizeof(r)))j->now=r;
    return 1;
}
/* In text mode, before the question. */
static inline void diskui_place_warning(const struct KernelApi* api){
    static const char* const lines[]={
        "****************************************************************",
        "*                          WARNING !                           *",
        "*                                                              *",
        "*   IF THE POWER FAILS OR THE COMPUTER IS SWITCHED OFF WHILE   *",
        "*   THIS RUNS, EVERYTHING ON THIS PARTITION CAN BE LOST.       *",
        "*                                                              *",
        "*   Make a backup first, and connect a laptop to its charger.  *",
        "*   It can take hours on a large disk. It cannot be stopped.   *",
        "****************************************************************"};
    u8 color=api->get_color?api->get_color():7;
    for(u32 i=0;i<sizeof(lines)/sizeof(*lines);i++){
        if(api->set_color)api->set_color(0x4f);
        api->print(lines[i]);if(api->set_color)api->set_color(color);api->print("\n");
    }
}
static inline const char* diskui_place_error(int rc){
    switch(rc){
        case STORAGE_OK:return "The partition was changed.";
        case STORAGE_IO:return "The disk has reported an error. The volume may be damaged.";
        case STORAGE_NO_SPACE:return "Too small for its files, or for FAT32 (often 260 MiB). Nothing was changed.";
        case STORAGE_DAMAGED:return "The volume has errors. Nothing was changed.";
        case STORAGE_UNSUPPORTED:return "Only FAT32 and SDFS. Encrypted SDFS can be moved, but keeps its size.";
        case STORAGE_DENIED:return "Denied: not superadmin, or a system needs this partition where it is.";
        case STORAGE_BUSY:return "It is mounted, or the disk has changed. Nothing was changed.";
        case STORAGE_LIMIT:return "Not enough memory. Nothing was changed.";
        case STORAGE_INVALID:return "There is no room for it at that place.";
        default:return diskui_error(rc);
    }
}
static inline int diskui_rename(const struct KernelApi* api,u32 volume,const char* label){
    struct StorageRequest r={.size=sizeof(r),.id=volume,.flags=STORAGE_CONFIRM_WRITE};
    usize n=0;if(!label||!*label)return STORAGE_INVALID;
    while(label[n]){if(n>=11)return STORAGE_INVALID;r.info.volume.label[n]=label[n];n++;}
    return api->storage_control?api->storage_control(STORAGE_VOLUME_RENAME,&r,sizeof(r)):STORAGE_UNSUPPORTED;
}
static inline int diskui_change(const struct KernelApi* api,u32 operation,u32 id,const char* path,int readonly){
    if(operation!=STORAGE_MOUNT&&operation!=STORAGE_UNMOUNT&&operation!=STORAGE_RESCAN)return STORAGE_INVALID;
    struct StorageRequest r={.size=sizeof(r),.id=id,.flags=readonly?STORAGE_READ_ONLY:0};
    usize n=0;if(path){while(path[n]){if(n+1>=sizeof(r.path))return STORAGE_INVALID;r.path[n]=path[n];n++;}}
    return api->storage_control?api->storage_control(operation,&r,sizeof(r)):STORAGE_UNSUPPORTED;
}
static inline int diskui_space(const struct KernelApi* api,const char* path,struct StorageSpaceRequest* r){
    *r=(struct StorageSpaceRequest){.size=sizeof(*r)};
    usize n=0;if(!path||!*path)return STORAGE_INVALID;
    while(path[n]){if(n+1>=sizeof(r->mount_path))return STORAGE_INVALID;r->mount_path[n]=path[n];n++;}
    int rc=api->storage_control?api->storage_control(STORAGE_VOLUME_SPACE,r,sizeof(*r)):STORAGE_UNSUPPORTED;
    if(rc==STORAGE_OK&&(r->free_bytes>r->total_bytes||r->used_bytes!=r->total_bytes-r->free_bytes))rc=STORAGE_IO;
    if(rc)r->total_bytes=r->used_bytes=r->free_bytes=0;
    return rc;
}
#endif
