#ifndef SDOS_PARTITION_UTIL_H
#define SDOS_PARTITION_UTIL_H
#include "partition_driver.h"
static u32 pt_u32(const u8* p){return (u32)p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24;}
static inline unsigned long long pt_u64(const u8* p){return pt_u32(p)|((unsigned long long)pt_u32(p+4)<<32);}
static void pt_copy(char* d,const char* s,usize n){usize i=0;while(s[i]&&i+1<n){d[i]=s[i];i++;}d[i]=0;}
static void pt_hex(char* d,u32 n,int digits){for(int i=0;i<digits;i++)d[i]="0123456789abcdef"[(n>>((digits-i-1)*4))&15];d[digits]=0;}
static int pt_zero(const u8* p,usize n){while(n--)if(*p++)return 0;return 1;}
static int pt_overlap(unsigned long long a,unsigned long long n,unsigned long long b,unsigned long long m){return a<b+m&&b<a+n;}
static int pt_add(struct PartitionResult* out,const struct StoragePartitionInfo* e){
    if(out->count>=PARTITION_MAX_ENTRIES)return STORAGE_LIMIT;
    for(u32 i=0;i<out->count;i++)if(pt_overlap(e->first_sector,e->sectors,out->entries[i].first_sector,out->entries[i].sectors))return STORAGE_INVALID;
    out->entries[out->count++]=*e;return 0;
}
#endif
