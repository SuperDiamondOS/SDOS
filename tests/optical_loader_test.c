#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "disk_driver.h"
#include "fs_driver.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#include "kernel_api.h"
#else
#include "../src/kernel/core/library/library.c"
#endif
static const char* atapi_file;
static const char* iso_file;
static u8 fixture[64*2048];
static unsigned live;
static void* allocation(usize n) {
    usize* p=mmap(0,n+16,PROT_READ|PROT_WRITE|PROT_EXEC,
        MAP_PRIVATE|MAP_ANONYMOUS
#ifdef SDOS_X86_64
        |MAP_32BIT
#endif
        ,-1,0);
    if(p==MAP_FAILED)return 0;
    p[0]=n+16; live++; return (u8*)p+16;
}
static void release(void* p) { if(p) { usize* start=(usize*)((u8*)p-16); live--; munmap(start,*start); } }
#ifdef SDOS_X86_64
void* alloc64(usize n) { return allocation(n); }
void free64(void* p) { release(p); }
#else
void* kernel_api_mem_alloc(usize n) { return allocation(n); }
void* kernel_api_image_alloc(usize n) { return allocation(n); }
void kernel_api_mem_free(void* p) { release(p); }
#endif
static const char* resolve(const char* path) { return strstr(path,"ATAPI")?atapi_file:iso_file; }
int fat32_is_file(const char* path) { return strstr(path,"ATAPI")||strstr(path,"ISO9660"); }
int fat32_get_file_size(const char* path,usize* size) {
    FILE* f=fopen(resolve(path),"rb"); if(!f)return -1;
    fseek(f,0,SEEK_END); *size=(usize)ftell(f); fclose(f); return 0;
}
int fat32_read_file(const char* path,void* out,usize cap,usize* size) {
    FILE* f=fopen(resolve(path),"rb"); if(!f)return -1;
    *size=fread(out,1,cap,f); fclose(f); return 0;
}
static int sector(u32 id,u32 lba,void* out) {
    if(id!=23||lba>=sizeof(fixture)/512)return 0;
    memcpy(out,fixture+lba*512,512); return 1;
}
int main(int argc,char** argv) {
    assert(argc==4); atapi_file=argv[1]; iso_file=argv[2];
    FILE* f=fopen(argv[3],"rb"); assert(f); assert(fread(fixture,1,sizeof(fixture),f)==sizeof(fixture)); fclose(f);
    for(unsigned cycle=0;cycle<3;cycle++) {
        int optical=kernel_api_lib_open("/ATAPI.LIB"),iso=kernel_api_lib_open("/ISO9660.LIB");
        assert(optical>0&&iso>0);
        const struct DiskDriver* (*get_disk)(void)=kernel_api_lib_get_export(optical,"disk_driver");
        assert(get_disk&&get_disk()->version==DISK_DRIVER_ABI&&get_disk()->bus==5&&get_disk()->attach);
        assert(kernel_api_lib_get_export(optical,"optical_info"));
        assert(kernel_api_lib_get_export(optical,"disk_media"));
        disk_enumerate_fn enumerate=kernel_api_lib_get_export(optical,"disk_enumerate");
        assert(enumerate&&enumerate(0,0,0,0)==-1); /* ABI validation must precede privileged I/O. */
        const struct StorageFsDriver* (*get_fs)(void)=kernel_api_lib_get_export(iso,"storage_fs_driver");
        assert(get_fs); const struct StorageFsDriver* fs=get_fs();
        assert(fs->version==STORAGE_FS_ABI&&!strcmp(fs->name,"ISO9660"));
        struct PartitionProbe p={sizeof(p),23,256,sector}; struct StorageFsVolume volume;
        assert(!fs->probe(&p,0,256,&volume)); assert(!strcmp(volume.label,"SDOS_OPTICAL"));
        u8 bytes[4096]; usize got;
        assert(!fs->read(volume.context,"/long.bin",1999,bytes,sizeof(bytes),&got)&&got==3001);
        for(usize i=0;i<got;i++)assert(bytes[i]==(u8)((1999+i)*17+3));
        struct FsDirEntry e; assert(fs->list(volume.context,"/subdir",0,&e)==1&&!strcmp(e.name,"CHILD.TXT"));
        fs->close(volume.context);
        assert(!kernel_api_lib_close(iso)&&!kernel_api_lib_close(optical)); assert(!live);
    }
    puts("PASS production ELF loader: ATAPI exports, ISO9660 relocations/probe/list/read, unload/reload");
}
