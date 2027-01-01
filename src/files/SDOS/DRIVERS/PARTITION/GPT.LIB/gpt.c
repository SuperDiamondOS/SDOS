#include "partition_util.h"
struct Header {unsigned long long at,other,first,last,array;u32 count,size,crc;u8 guid[16];};
static u32 crc32(u32 crc,const u8* p,u32 n){while(n--){crc^=*p++;for(int i=0;i<8;i++)crc=(crc>>1)^(0xedb88320U&-(crc&1));}return crc;}
static void guid(char* out,const u8* p){
    pt_hex(out,pt_u32(p),8);out[8]='-';pt_hex(out+9,(u32)p[4]|(u32)p[5]<<8,4);out[13]='-';
    pt_hex(out+14,(u32)p[6]|(u32)p[7]<<8,4);out[18]='-';pt_hex(out+19,(u32)p[8]<<8|p[9],4);out[23]='-';
    for(u32 i=10;i<16;i++)pt_hex(out+24+(i-10)*2,p[i],2);
}
static int header(const struct PartitionProbe* p,u32 at,struct Header* h){
    u8 b[512];if(!p->read(p->disk_id,at,b))return STORAGE_IO;
    const char* sig="EFI PART";for(u32 i=0;i<8;i++)if(b[i]!=(u8)sig[i])return 1;
    u32 size=pt_u32(b+12),saved=pt_u32(b+16);
    if(pt_u32(b+8)!=0x10000||size<92||size>512||pt_u32(b+20))return STORAGE_INVALID;
    for(u32 i=16;i<20;i++)b[i]=0;
    if((crc32(~0U,b,size)^~0U)!=saved)return STORAGE_INVALID;
    h->at=pt_u64(b+24);h->other=pt_u64(b+32);h->first=pt_u64(b+40);h->last=pt_u64(b+48);h->array=pt_u64(b+72);
    h->count=pt_u32(b+80);h->size=pt_u32(b+84);h->crc=pt_u32(b+88);
    for(u32 i=0;i<16;i++)h->guid[i]=b[56+i];
    if(h->at!=at||h->other<1||h->other==at||h->first<2||h->first>h->last||
       !h->count||h->count>4096||h->size<128||h->size>4096||(h->size%128)||pt_zero(h->guid,16))return STORAGE_INVALID;
    if(h->other>0xffffffffULL||h->last>0xffffffffULL||h->array>0xffffffffULL)return STORAGE_UNSUPPORTED;
    unsigned long long n=((unsigned long long)h->count*h->size+511)/512,end=h->array+n;
    if(h->array<2||end>0x100000000ULL||
       (p->sectors&&(h->other>=p->sectors||h->last>=p->sectors||end>p->sectors))||
       pt_overlap(h->array,n,h->first,h->last-h->first+1)||
       (at>=h->first&&at<=h->last)||(h->other>=h->first&&h->other<=h->last)||
       (at>=h->array&&at<end)||(h->other>=h->array&&h->other<end))return STORAGE_INVALID;
    if(at==1){if(h->other<=h->last||end>h->first||(p->sectors&&h->other!=p->sectors-1))return STORAGE_INVALID;}
    else if(h->other!=1||at<=h->last||h->array<=h->last||end>at)return STORAGE_INVALID;
    u32 crc=~0U,remain=h->count*h->size,lba=(u32)h->array;
    while(remain){if(!p->read(p->disk_id,lba++,b))return STORAGE_IO;u32 take=remain<512?remain:512;crc=crc32(crc,b,take);remain-=take;}
    return (crc^~0U)==h->crc?0:STORAGE_INVALID;
}
static int probe(const struct PartitionProbe* p,struct PartitionResult* out){
    struct Header a={0},b={0};u8 raw[512];
    if(!p||!out||p->size!=sizeof(*p)||out->size!=sizeof(*out)||!p->read)return STORAGE_INVALID;
    out->count=out->flags=0;
    if(!p->read(p->disk_id,0,raw))return STORAGE_IO;
    int protective=0;for(u32 i=0;i<4;i++)if(raw[446+i*16+4]==0xee)protective=1;
    int ar=header(p,1,&a);u32 backup=0;
    if(!ar)backup=(u32)a.other;
    else if(p->sectors>2&&p->sectors<=0x100000000ULL)backup=(u32)(p->sectors-1);
    else if(protective&&p->sectors>0x100000000ULL)return STORAGE_UNSUPPORTED;
    int br=backup?header(p,backup,&b):1;
    if(ar&&br)return ar==1&&!protective?1:ar<0?ar:STORAGE_INVALID;
    if(!ar&&!br){
        /* Only the entries may differ: the power was cut between the two copies. Then the first one counts. */
        if(a.other!=b.at||b.other!=a.at||a.first!=b.first||a.last!=b.last||a.count!=b.count||a.size!=b.size)return STORAGE_INVALID;
        for(u32 i=0;i<16;i++)if(a.guid[i]!=b.guid[i])return STORAGE_INVALID;
    }
    const struct Header* h=ar?&b:&a;if(ar)out->flags|=STORAGE_BACKUP_TABLE;
    guid(out->disk_uuid,h->guid);
    for(u32 i=0;i<h->count;i++){
        unsigned long long offset=(unsigned long long)i*h->size;u32 lba=(u32)(h->array+offset/512),pos=(u32)(offset%512);
        if(!p->read(p->disk_id,lba,raw))return STORAGE_IO;
        /* Entry size is a multiple of 128: its base fields never straddle a sector. */
        const u8* e=raw+pos;if(pt_zero(e,16))continue;
        struct StoragePartitionInfo v={0};v.disk_id=p->disk_id;v.number=i+1;v.flags=out->flags;
        v.first_sector=pt_u64(e+32);unsigned long long last=pt_u64(e+40);
        if(v.first_sector<h->first||last>h->last||last<v.first_sector||pt_zero(e+16,16))return STORAGE_INVALID;
        v.sectors=last-v.first_sector+1;pt_copy(v.table,"GPT",sizeof(v.table));guid(v.type,e);guid(v.uuid,e+16);
        if(pt_u64(e+48)&(1ULL<<60))v.flags|=STORAGE_READ_ONLY;
        for(u32 j=0;j<36;j++){u32 c=e[56+j*2]|(u32)e[57+j*2]<<8;if(!c)break;v.label[j]=(char)(c>=32&&c<127?c:'_');}
        for(u32 j=0;j<out->count;j++){u32 k=0;while(v.uuid[k]&&v.uuid[k]==out->entries[j].uuid[k])k++;if(!v.uuid[k])return STORAGE_INVALID;}
        int rc=pt_add(out,&v);if(rc)return rc;
    }
    return 0;
}
const struct PartitionDriver* partition_driver(void){static const struct PartitionDriver d={PARTITION_DRIVER_ABI,"GPT",probe};return &d;}
