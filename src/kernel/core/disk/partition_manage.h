#ifndef SDOS_PARTITION_MANAGE_H
#define SDOS_PARTITION_MANAGE_H
#include "disk.h"

/* Kernel caller must serialize storage management and enforce authorization,
   confirmation and mounted/protected-partition exclusions before calling. */
/* Header-local implementation keeps the fixed kernel source manifests and
   standalone dispatch test links unchanged. */
static inline u32 pm_get32(const u8* p){return (u32)p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24;}
static inline void pm_put32(u8* p,u32 v){for(u32 i=0;i<4;i++)p[i]=(u8)(v>>(i*8));}
static inline int pm_zero(const u8* p,u32 n){while(n--)if(*p++)return 0;return 1;}
static inline int pm_same(const u8* a,const u8* b,u32 n){while(n--)if(*a++!=*b++)return 0;return 1;}
static inline int pm_gpt(const u8* p){return pm_same(p,(const u8*)"EFI PART",8);}

#define PM_SDFS 0x7f /* SDOS_DATA, see sdfs_mount.c */
/* Reject media/table changes between validation and the single-sector update.
   Never roll back onto potentially replaced removable media. */
static int pm_commit(u32 disk,u32 generation,const u8* before,const u8* after){
    u8 check[512];
    if(!disk_read_sector(disk,0,check))return STORAGE_IO;
    if(!pm_same(before,check,512)||generation!=disk_media_generation(disk))return STORAGE_BUSY;
    if(!disk_write_sector(disk,0,after)||!disk_read_sector(disk,0,check)||
       generation!=disk_media_generation(disk)||!pm_same(after,check,512)){
        disk_quarantine_media(disk);return STORAGE_IO;
    }
    return STORAGE_OK;
}
/* The primary entry "number" must still be the partition the caller means, and
   be neither bootable nor SDFS data: those stay, mounted or not, unless "every" says otherwise. */
static int partition_check_mbr(u32 disk,u32 generation,u32 number,unsigned long long first,
                               unsigned long long count,u8 before[512],int every){
    struct DiskMedia media;
    if(!disk_check_media(disk)||!disk_get_media(disk,&media)||(media.flags&STORAGE_NO_MEDIA))return STORAGE_IO;
    if(generation!=disk_media_generation(disk))return STORAGE_BUSY;
    if(media.flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(media.native_sector_bytes!=512||!number||number>4)return STORAGE_UNSUPPORTED;
    if(!disk_read_sector(disk,1,before))return STORAGE_IO;
    if(pm_gpt(before))return STORAGE_UNSUPPORTED;
    if(!disk_read_sector(disk,0,before))return STORAGE_IO;
    if(before[510]!=0x55||before[511]!=0xaa)return STORAGE_UNSUPPORTED;
    const u8* e=before+446+(number-1)*16;
    if(!e[4]||pm_get32(e+8)!=first||pm_get32(e+12)!=count)return STORAGE_BUSY;
    return !every&&(e[0]||e[4]==PM_SDFS)?STORAGE_DENIED:STORAGE_OK;
}
static int partition_delete_mbr(u32 disk,u32 generation,u32 number,unsigned long long first,unsigned long long count,int every){
    u8 before[512],after[512];
    int rc=partition_check_mbr(disk,generation,number,first,count,before,every);if(rc)return rc;
    for(u32 i=0;i<512;i++)after[i]=before[i];
    for(u32 i=0;i<16;i++)after[446+(number-1)*16+i]=0;
    return pm_commit(disk,generation,before,after);
}
static int partition_create_mbr(u32 disk,u32 generation,unsigned long long first,
                                unsigned long long count,u32* number){
    struct DiskMedia media;
    if(!disk_check_media(disk)||!disk_get_media(disk,&media))return STORAGE_IO;
    if(generation!=disk_media_generation(disk))return STORAGE_BUSY;
    if(media.flags&STORAGE_NO_MEDIA)return STORAGE_IO;
    if(media.flags&STORAGE_PROTECTED)return STORAGE_DENIED;
    if(media.flags&STORAGE_READ_ONLY)return STORAGE_MEDIA_READ_ONLY;
    if(!(media.flags&STORAGE_CAPACITY_KNOWN)||media.native_sector_bytes!=512||
       media.sectors>0x100000000ULL||media.sectors<3)return STORAGE_UNSUPPORTED;
    if(!first||!count||first>0xffffffffULL||count>0xffffffffULL||
       first>=media.sectors||count>media.sectors-first)return STORAGE_INVALID;
    u8 before[512],after[512],check[512];
    if(!disk_read_sector(disk,0,before)||!disk_read_sector(disk,1,check))return STORAGE_IO;
    if(pm_gpt(check))return STORAGE_UNSUPPORTED;
    if(!disk_read_sector(disk,(u32)(media.sectors-1),check))return STORAGE_IO;
    if(pm_gpt(check))return STORAGE_UNSUPPORTED;
    int empty=pm_zero(before,512),slot=-1;
    if(!empty){
        if(before[510]!=0x55||before[511]!=0xaa)return STORAGE_UNSUPPORTED;
        /* Never reinterpret a filesystem VBR or unknown empty boot record as
           an MBR. Valid DOS BPBs have a jump instruction and sector size. */
        if((before[0]==0xeb||before[0]==0xe9)&&before[11]==0&&
           (before[12]==2||before[12]==4||before[12]==8||before[12]==16))return STORAGE_UNSUPPORTED;
        if(pm_zero(before+446,64)&&!pm_zero(before,440))return STORAGE_UNSUPPORTED;
    }
    unsigned long long starts[4]={0},counts[4]={0};
    for(u32 i=0;i<4;i++){
        const u8* e=before+446+i*16;
        if(pm_zero(e,16)){if(slot<0)slot=(int)i;continue;}
        if(!e[4]||(e[0]!=0&&e[0]!=0x80))return STORAGE_INVALID;
        if(e[4]==0xee||e[4]==0xef||e[4]==5||e[4]==15||e[4]==0x85)return STORAGE_UNSUPPORTED;
        starts[i]=pm_get32(e+8);counts[i]=pm_get32(e+12);
        if(!starts[i]||!counts[i]||starts[i]>=media.sectors||counts[i]>media.sectors-starts[i])return STORAGE_INVALID;
        for(u32 j=0;j<i;j++)if(counts[j]&&starts[i]<starts[j]+counts[j]&&starts[j]<starts[i]+counts[i])return STORAGE_INVALID;
        if(first<starts[i]+counts[i]&&starts[i]<first+count)return STORAGE_INVALID;
    }
    if(slot<0)return STORAGE_LIMIT;
    for(u32 i=0;i<512;i++)after[i]=before[i];
    u8* e=after+446+(u32)slot*16;
    /* LBA-only, non-bootable FAT32 type. The extent is NOT formatted. */
    e[1]=e[5]=0xfe;e[2]=e[3]=e[6]=e[7]=0xff;e[4]=0x0c;
    pm_put32(e+8,(u32)first);pm_put32(e+12,(u32)count);
    after[510]=0x55;after[511]=0xaa;
    int rc=pm_commit(disk,generation,before,after);if(rc)return rc;
    if(number)*number=(u32)slot+1;
    return STORAGE_OK;
}
#endif
