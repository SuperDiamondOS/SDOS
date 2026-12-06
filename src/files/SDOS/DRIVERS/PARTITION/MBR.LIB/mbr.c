#include "partition_util.h"
static int extended(u8 type){return type==5||type==15||type==0x85;}
static int range(const struct PartitionProbe* p,unsigned long long start,unsigned long long count){
    return start&&count&&start+count<=0x100000000ULL&&(!p->sectors||start+count<=p->sectors);
}
static int add(const struct PartitionProbe* p,struct PartitionResult* out,const u8* raw,u32 number,unsigned long long start,u32 sig){
    struct StoragePartitionInfo e={0};e.disk_id=p->disk_id;e.number=number;
    e.first_sector=start;e.sectors=pt_u32(raw+12);pt_copy(e.table,"MBR",sizeof(e.table));
    pt_hex(e.uuid,sig,8);e.uuid[8]='-';pt_hex(e.uuid+9,number,4);pt_hex(e.type,raw[4],2);
    if(!range(p,start,e.sectors))return STORAGE_INVALID;
    return pt_add(out,&e);
}
static int probe(const struct PartitionProbe* p,struct PartitionResult* out){
    u8 sector[512],table[64];u32 sig,base=0,extent=0;int rc;
    if(!p||!out||p->size!=sizeof(*p)||out->size!=sizeof(*out)||!p->read)return STORAGE_INVALID;
    out->count=out->flags=0;
    if(!p->read(p->disk_id,0,sector))return STORAGE_IO;
    if(sector[510]!=0x55||sector[511]!=0xaa)return 1;
    /* A protective MBR belongs to GPT, not to the legacy fallback. */
    for(u32 i=0;i<4;i++)if(sector[446+i*16+4]==0xee)return 1;
    if(sector[11]==0&&sector[12]==2&&sector[16]&&pt_u32(sector+36)&&!sector[17]&&!sector[18])return 1;
    sig=pt_u32(sector+440);pt_hex(out->disk_uuid,sig,8);
    for(u32 i=0;i<64;i++)table[i]=sector[446+i];
    for(u32 i=0;i<4;i++){
        const u8* e=table+i*16;u32 start=pt_u32(e+8),count=pt_u32(e+12);
        if(!e[4]){if(start||count)return STORAGE_INVALID;continue;}
        if((e[0]!=0&&e[0]!=0x80)||!range(p,start,count))return STORAGE_INVALID;
        if(extended(e[4])){if(base)return STORAGE_INVALID;base=start;extent=count;continue;}
        if((rc=add(p,out,e,i+1,start,sig)))return rc;
    }
    if(base){
        for(u32 i=0;i<out->count;i++)if(pt_overlap(base,extent,out->entries[i].first_sector,out->entries[i].sectors))return STORAGE_INVALID;
        u32 current=base,visited[PARTITION_MAX_ENTRIES],n=0;
        for(;;){
            if(n==PARTITION_MAX_ENTRIES)return STORAGE_LIMIT;
            for(u32 i=0;i<n;i++)if(visited[i]==current)return STORAGE_INVALID;
            for(u32 i=0;i<out->count;i++)if(current>=out->entries[i].first_sector&&current<out->entries[i].first_sector+out->entries[i].sectors)return STORAGE_INVALID;
            visited[n++]=current;
            if(!p->read(p->disk_id,current,sector))return STORAGE_IO;
            if(sector[510]!=0x55||sector[511]!=0xaa||!pt_zero(sector+478,32))return STORAGE_INVALID;
            const u8* e=sector+446;const u8* next=e+16;
            unsigned long long start=(unsigned long long)current+pt_u32(e+8),end=start+pt_u32(e+12);
            if(!e[4]||extended(e[4])||!pt_u32(e+8)||(e[0]!=0&&e[0]!=0x80)||start<base||end>(unsigned long long)base+extent)return STORAGE_INVALID;
            for(u32 i=0;i<n;i++)if(visited[i]>=start&&visited[i]<end)return STORAGE_INVALID;
            if((rc=add(p,out,e,4+n,start,sig)))return rc;
            if(!next[4]){if(pt_u32(next+8)||pt_u32(next+12))return STORAGE_INVALID;break;}
            unsigned long long at=(unsigned long long)base+pt_u32(next+8),last=at+pt_u32(next+12);
            if(!extended(next[4])||next[0]||!pt_u32(next+12)||at<base||at>0xffffffffULL||last>(unsigned long long)base+extent)return STORAGE_INVALID;
            current=(u32)at;
        }
    }
    return 0;
}
const struct PartitionDriver* partition_driver(void){static const struct PartitionDriver d={PARTITION_DRIVER_ABI,"MBR",probe};return &d;}
