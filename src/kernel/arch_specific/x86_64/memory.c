#include "platform64.h"
#include "kernel_api.h"
/* Native executable loader uses the same allocator as every kernel service. */
void* alloc64(usize size){return kernel_api_mem_alloc(size);}
void free64(void* p){kernel_api_mem_free(p);}
void* realloc64(void* p,usize size){return kernel_api_mem_realloc(p,size);}
void* memcpy(void* d,const void* s,usize n){for(usize i=0;i<n;i++)((char*)d)[i]=((const char*)s)[i];return d;}
void* memset(void* d,int c,usize n){for(usize i=0;i<n;i++)((char*)d)[i]=(char)c;return d;}
void* memmove(void* d,const void* s,usize n){if((u64)d<(u64)s)return memcpy(d,s,n);while(n){n--;((char*)d)[n]=((const char*)s)[n];}return d;}
int memcmp(const void* a,const void* b,usize n){for(usize i=0;i<n;i++)if(((const u8*)a)[i]!=((const u8*)b)[i])return ((const u8*)a)[i]-((const u8*)b)[i];return 0;}
