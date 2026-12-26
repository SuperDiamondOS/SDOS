#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/kernel/core/library/library.c"

static const char* fixture;
static const char* actual;
static int allocations;
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
void* kernel_api_mem_alloc(usize size) {
    u32* p=mmap(0,size+16,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(p==MAP_FAILED)return 0;
    p[0]=size+16;p[1]=0x51a11ac;allocations++;return p+2;
}
void kernel_api_mem_free(void* p) {
    if(!p)return;
    u32* b=(u32*)p-2;CHECK(b[1]==0x51a11ac);allocations--;munmap(b,b[0]);
}
static int user_allocations;
void* kernel_api_image_alloc(usize size){user_allocations++;return kernel_api_mem_alloc(size);}
int fat32_is_file(const char* path){return path&&*path;}
static const char* source(const char* path) {return equal_path(path,"/ACTUAL.LIB")?actual:fixture;}
int fat32_get_file_size(const char* path,usize* size) {
    if(equal(path,"/MISSING.LIB"))return -1;
    FILE* f=fopen(source(path),"rb");if(!f)return -1;
    fseek(f,0,SEEK_END);*size=(usize)ftell(f);fclose(f);return 0;
}
int fat32_read_file(const char* path,void* buffer,usize capacity,usize* size) {
    FILE* f=fopen(source(path),"rb");if(!f)return -1;
    *size=fread(buffer,1,capacity,f);fclose(f);
    if(equal(path,"/BAD.LIB"))((u8*)buffer)[4]=2;
    return 0;
}
int main(int argc,char** argv) {
    CHECK(argc>=2);fixture=argv[1];
    CHECK(kernel_api_lib_open("/MISSING.LIB")==-2);
    CHECK(kernel_api_lib_open("/BAD.LIB")==-5);
    CHECK(allocations==0);
    int a=kernel_api_lib_open("/Driver.LIB");CHECK(a>0);
    int duplicate=kernel_api_lib_open("//sub/../DRIVER.lib");CHECK(duplicate==a);
    int (*magic)(void)=kernel_api_lib_get_export(a,"get_magic");CHECK(magic && magic()==1337);
    const u32* (*pointer)(void)=kernel_api_lib_get_export(a,"get_pointer");
    CHECK(pointer && *pointer()==99123);
    CHECK(((usize)lookup(a)->base&4095)==0);
    CHECK(kernel_api_lib_close(duplicate)==0);
    int b=kernel_api_lib_open("/Decoder.LIB");CHECK(b>0 && b!=a);
    CHECK(kernel_api_lib_get_export(a,"get_magic")==magic && magic()==1337);
    CHECK(kernel_api_lib_close(a)==0);
    CHECK(kernel_api_lib_get_export(a,"get_magic")==0);
    int reused=kernel_api_lib_open("/Another.LIB");CHECK(reused>0 && reused!=a);
    CHECK(kernel_api_lib_close(a)==-1);
    CHECK(kernel_api_lib_get_export(reused,"get_magic")!=0);
    CHECK(kernel_api_lib_close(b)==0 && kernel_api_lib_close(reused)==0);
    int kernel=kernel_api_lib_open("/Private.LIB");
    a=kernel_api_lib_open_owned("/Private.LIB",1);
    b=kernel_api_lib_open_owned("/Private.LIB",2);
    CHECK(a>0 && b>0 && kernel>0 && a!=b && a!=kernel);
    CHECK(lookup(a)->base!=lookup(b)->base);
    CHECK(kernel_api_lib_open_owned("/Private.LIB",1)==a);
    kernel_api_lib_release_owner(1);
    CHECK(kernel_api_lib_close(a)==-1 && kernel_api_lib_close(b)==0);
    CHECK(kernel_api_lib_close(kernel)==0 && allocations==0);
    /* Kernel modules: never in the heap ring 3 can write, never shared with
       or released together with a task's copy. */
    user_allocations=0;int module=kernel_api_lib_open_owned("/Private.LIB",-1);
    CHECK(module>0&&!user_allocations);
    a=kernel_api_lib_open_owned("/Private.LIB",1);CHECK(a>0&&a!=module&&user_allocations==1);
    kernel_api_lib_release_owner(1);kernel_api_lib_release_owner(-1);kernel_api_lib_release_owner(0);
    CHECK(kernel_api_lib_get_export(module,"get_magic")&&!kernel_api_lib_get_export(a,"get_magic"));
    CHECK(kernel_api_lib_close(module)==0&&allocations==0);
    int handles[64];
    for(int i=0;i<64;i++){char name[32];snprintf(name,sizeof(name),"/F%d.LIB",i);handles[i]=kernel_api_lib_open(name);CHECK(handles[i]>0);}
    CHECK(kernel_api_lib_open("/overflow.lib")==-3);
    for(int i=0;i<64;i++)CHECK(kernel_api_lib_close(handles[i])==0);
    CHECK(allocations==0);
    for(int i=2;i<argc;i++) {
        actual=argv[i];int handle=kernel_api_lib_open("/actual.lib");
        if(handle<=0)fprintf(stderr,"Could not validate %s (code %d)\n",actual,handle);
        CHECK(handle>0);CHECK(kernel_api_lib_close(handle)==0);
    }
    CHECK(allocations==0);
    puts("PASS: references, stale handles, relocations, alignment, 64 concurrent libraries, real libraries, and cleanup");
    return 0;
}
