#ifndef SDOS_FAT32_FORMAT_H
#define SDOS_FAT32_FORMAT_H
#include "disk.h"

/* Writes an empty FAT32 filesystem into sectors [first,first+count). The caller
   has checked that nothing in it is mounted or protected. "work" is a buffer of
   DISK_BATCH_SECTORS sectors. The boot sector is erased first and written last:
   a format that stops half way leaves no filesystem instead of a broken one. */
static inline void ff_put(u8* p,u32 v,u32 bytes){for(u32 i=0;i<bytes;i++)p[i]=(u8)(v>>(8*i));}
static int fat32_format_extent(u32 disk,u32 generation,u32 first,u32 count,const char* label,u8* work){
    u32 cluster=count<=532480U?1:count<=16777216U?8:count<=33554432U?16:count<=67108864U?32:64;
    const u32 reserved=32;
    if(count<reserved+2)return STORAGE_NO_SPACE;
    /* Sectors of one FAT, rounded up: each holds the entries of 128 clusters. */
    u32 per=128U*cluster+1U,fat=(count-reserved-1U)/per+1U;fat+=2U/per+1U;
    if(count<=reserved+2U*fat)return STORAGE_NO_SPACE;
    u32 clusters=(count-reserved-2U*fat)/cluster;
    if(clusters<65525U)return STORAGE_NO_SPACE; /* Fewer clusters would be FAT16. */
    if(clusters>0x0ffffff4U||clusters+2U>fat*128U)return STORAGE_UNSUPPORTED;
    char name[11];u32 n=0;
    while(n<11&&label&&label[n]){char c=label[n];name[n++]=(char)(c>='a'&&c<='z'?c-32:c);}
    while(n<11)name[n++]=' ';
#define FF_WRITE(at,sectors,data) do{if(generation!=disk_media_generation(disk)||\
        !disk_write_sectors(disk,(at),(sectors),(data)))return STORAGE_IO;}while(0)
    for(u32 i=0;i<DISK_BATCH_SECTORS*512U;i++)work[i]=0;
    /* Reserved area, both FATs and the root folder's cluster. */
    for(u32 at=0,end=reserved+2U*fat+cluster;at<end;){
        u32 part=end-at>DISK_BATCH_SECTORS?DISK_BATCH_SECTORS:end-at;
        FF_WRITE(first+at,part,work);at+=part;
    }
    ff_put(work,0x0ffffff8U,4);ff_put(work+4,0x0fffffffU,4);ff_put(work+8,0x0fffffffU,4);
    FF_WRITE(first+reserved,1,work);FF_WRITE(first+reserved+fat,1,work);
    for(u32 i=0;i<12;i++)work[i]=0;
    for(u32 i=0;i<11;i++)work[i]=(u8)name[i];
    work[11]=8; /* Volume label entry. */
    FF_WRITE(first+reserved+2U*fat,1,work);
    for(u32 i=0;i<12;i++)work[i]=0;
    ff_put(work,0x41615252U,4);ff_put(work+484,0x61417272U,4);
    ff_put(work+488,clusters-1U,4);ff_put(work+492,3,4);ff_put(work+508,0xaa550000U,4);
    FF_WRITE(first+1,1,work);FF_WRITE(first+7,1,work);
    for(u32 i=0;i<512;i++)work[i]=0;
    work[0]=0xeb;work[1]=0x58;work[2]=0x90;
    for(u32 i=0;i<8;i++)work[3+i]=(u8)"SDOS    "[i];
    ff_put(work+11,512,2);work[13]=(u8)cluster;ff_put(work+14,reserved,2);work[16]=2;work[21]=0xf8;
    ff_put(work+24,63,2);ff_put(work+26,255,2);ff_put(work+28,first,4);ff_put(work+32,count,4);
    ff_put(work+36,fat,4);ff_put(work+44,2,4);ff_put(work+48,1,2);ff_put(work+50,6,2);
    work[64]=0x80;work[66]=0x29;
    u32 id=first*2654435761U^count^generation;
#if defined(__i386__)||defined(__x86_64__)
    u32 low,high;__asm__ volatile("rdtsc":"=a"(low),"=d"(high));id^=low^high<<16;
#endif
    ff_put(work+67,id,4);
    for(u32 i=0;i<11;i++)work[71+i]=(u8)name[i];
    for(u32 i=0;i<8;i++)work[82+i]=(u8)"FAT32   "[i];
    work[510]=0x55;work[511]=0xaa;
    FF_WRITE(first+6,1,work);FF_WRITE(first,1,work);
    if(!disk_read_sectors(disk,first,1,work+512)||generation!=disk_media_generation(disk))return STORAGE_IO;
    for(u32 i=0;i<512;i++)if(work[i]!=work[512+i])return STORAGE_IO;
#undef FF_WRITE
    return STORAGE_OK;
}
#endif
