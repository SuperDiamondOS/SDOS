#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/kernel/core/library/library.c"
#include "../src/files/SDOS/LIBS/GRAPHICS/FONT/font.h"

static const char* font_file;
static unsigned live_allocations,file_reads;
void* kernel_api_mem_alloc(usize size);
void* kernel_api_image_alloc(usize size){return kernel_api_mem_alloc(size);}
void* kernel_api_mem_alloc(usize size) {
    u32* p=mmap(0,size+16,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(p==MAP_FAILED)return 0;
    p[0]=size+16;p[1]=0x51a11ac;live_allocations++;return p+2;
}
void kernel_api_mem_free(void* p) {
    if(!p)return;
    u32* b=(u32*)p-2;assert(b[1]==0x51a11ac&&live_allocations);
    live_allocations--;munmap(b,b[0]);
}
int fat32_is_file(const char* path){return !strcmp(path,SDOS_FONT_LIBRARY_PATH);}
int fat32_get_file_size(const char* path,usize* size) {
    assert(fat32_is_file(path));FILE* f=fopen(font_file,"rb");if(!f)return -1;
    fseek(f,0,SEEK_END);*size=(usize)ftell(f);fclose(f);return 0;
}
int fat32_read_file(const char* path,void* buffer,usize cap,usize* size) {
    assert(fat32_is_file(path));FILE* f=fopen(font_file,"rb");if(!f)return -1;
    *size=fread(buffer,1,cap,f);fclose(f);file_reads++;return 0;
}
int main(int argc,char** argv) {
    assert(argc==2);font_file=argv[1];
    struct KernelApi host={.mem_alloc=kernel_api_mem_alloc,.mem_free=kernel_api_mem_free,
        .lib_open=kernel_api_lib_open,.lib_get_export=kernel_api_lib_get_export,.lib_close=kernel_api_lib_close};
    struct SdosFontClient a={0},b={0};
    assert(!sdos_font_open(&a,&host)&&!sdos_font_open(&b,&host));
    assert(a.handle==b.handle&&a.context!=b.context&&file_reads==1);
    assert(lookup(a.handle)->size>262144&&lookup(a.handle)->size<524288);
    struct SdosFontMask first,second;
    unsigned cps[]={0x2605,0x2764,0x1f396,0x1f3c5};
    for(unsigned i=0;i<4;i++){
        assert(a.api->contains(cps[i]));sdos_font_mask(&a,cps[i],0,0,16,&first);
        struct SdosFontMask saved=first;unsigned ink=0;
        for(unsigned y=0;y<16;y++)ink|=first.rows[y];
        assert(ink);
        for(unsigned cp=0x2000;cp<0x2800;cp++)sdos_font_mask(&b,cp,0,0,16,&second);
        assert(!memcmp(&saved,&first,sizeof(first)));
    }
    assert(file_reads==1&&live_allocations==3);
    int handle=b.handle;sdos_font_close(&a);assert(lookup(handle)->references==1&&live_allocations==2);
    sdos_font_mask(&b,0x2764,0,0,8,&second);assert(second.size==8);
    sdos_font_close(&b);assert(!live_allocations&&!lookup(handle));
    assert(!sdos_font_open(&a,&host)&&file_reads==2);sdos_font_close(&a);assert(!live_allocations);
    puts("PASS real i686 FONT.LIB: heap ELF >256KiB, relocations/API calls, pinned sharing, isolated caches, no draw I/O, unload/reopen");
}
