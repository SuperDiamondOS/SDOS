/* SPDX-License-Identifier: GPL-2.0-only */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/files/SDOS/DRIVERS/DISK/RTS5129.LIB/rtsx.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#include "kernel_api.h"
#else
#include "../src/kernel/core/library/library.c"
#endif
static const char* module_file;
static unsigned live,calls,pending_status;
static void* allocate(usize bytes) {
    usize* p=mmap(0,bytes+16,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS
#ifdef SDOS_X86_64
        |MAP_32BIT
#endif
        ,-1,0);
    if(p==MAP_FAILED) return 0;
    *p=bytes+16; live++; return (u8*)p+16;
}
static void release(void* memory) {
    if(memory) { usize* p=(usize*)((u8*)memory-16); live--; munmap(p,*p); }
}
#ifdef SDOS_X86_64
void* alloc64(usize bytes) { return allocate(bytes); }
void* kernel_api_user_mem_alloc(usize bytes) { return allocate(bytes); }
void terminal_print(const char* s) { (void)s; }
void free64(void* p) { release(p); }
#else
void* kernel_api_mem_alloc(usize bytes) { return allocate(bytes); }
void* kernel_api_image_alloc(usize bytes) { return allocate(bytes); }
void* kernel_api_user_mem_alloc(usize bytes) { return allocate(bytes); }
void kernel_api_mem_free(void* p) { release(p); }
#endif
int fat32_is_file(const char* path) { return !strcmp(path,"/RTS5129.LIB"); }
int fat32_get_file_size(const char* path,usize* size) {
    assert(fat32_is_file(path)); FILE* f=fopen(module_file,"rb"); if(!f) return -1;
    fseek(f,0,SEEK_END); *size=(usize)ftell(f); fclose(f); return 0;
}
int fat32_read_file(const char* path,void* out,usize cap,usize* size) {
    assert(fat32_is_file(path)); FILE* f=fopen(module_file,"rb"); if(!f) return -1;
    *size=fread(out,1,cap,f); fclose(f); return 0;
}
static int host_open(u16 vid,u16 pid,u32 index,struct UsbDeviceInfo* out) {
    assert(vid==0x0bda&&pid==0x0129); calls++;
    if(index) return 0;
    *out=(struct UsbDeviceInfo){0}; out->handle=5; out->location=2;
    out->vendor=vid; out->product=pid; out->bulk_in=0x82; out->bulk_out=1;
    return 1;
}
static int host_control(u32 handle,u8 type,u8 request,u16 value,u16 index,void* data,u16 bytes) {
    assert(handle==5&&request==0); (void)value; (void)index; calls++;
    if(type==0x40) { assert(bytes==0&&!data); return 0; }
    assert(!"EP0 register reads do not work on real hardware"); return 0;
}
static int host_bulk(u32 handle,u8 endpoint,void* data,u32 bytes) {
    assert(handle==5&&bytes<=4096&&((usize)data&15)==0);calls++;
    if(endpoint==0x82){assert(bytes==4&&pending_status);memset(data,0,4);pending_status=0;return 4;}
    assert(endpoint==1&&!pending_status);
    u8* p=data; assert(!memcmp(p,"RTCR",4)&&p[4]==0);
    if(p[7]){assert(p[7]==1&&p[5]==0&&(p[6]==3||p[6]==1));pending_status=1;}
    return (int)bytes;
}
static int host_present(u32 handle) { assert(handle==5); return 1; }
static void host_delay(u32 ms) { assert(ms<=20); }
int main(int argc,char** argv) {
    assert(argc==2); module_file=argv[1];
    static const struct UsbDeviceHost host={1,sizeof(host),host_open,host_control,host_bulk,host_present,host_delay,0,0,0,0};
    for(unsigned cycle=0;cycle<3;cycle++) {
        int lib=kernel_api_lib_open("/RTS5129.LIB"); assert(lib>0);
        const struct DiskDriver* (*driver)(void)=kernel_api_lib_get_export(lib,"disk_driver");
        int (*bind)(const struct UsbDeviceHost*)=kernel_api_lib_get_export(lib,"disk_usb_bind");
        disk_enumerate_fn enumerate=kernel_api_lib_get_export(lib,"disk_enumerate");
        disk_media_fn media=kernel_api_lib_get_export(lib,"disk_media");
        disk_media_state_fn state=kernel_api_lib_get_export(lib,"disk_media_state");
        int (*present_cached)(u32)=kernel_api_lib_get_export(lib,"disk_media_present");
        int (*info)(u32,struct RtsxInfo*)=kernel_api_lib_get_export(lib,"rtsx_info");
        assert(driver&&bind&&enumerate&&media&&info&&state&&present_cached);
        assert(driver()->version==DISK_DRIVER_ABI&&driver()->bus==DISK_BUS_USB&&!driver()->attach);
        assert(!strcmp(driver()->name,"RTS5129"));
        unsigned before=calls; assert(bind(&host)&&calls==before);
        struct DiskBinding binding; struct DiskMedia dm; char name[DISK_NAME_MAX];
        assert(enumerate(0,&binding,&dm,name)==1);
        assert(binding.location==0x10002&&dm.flags==STORAGE_NO_MEDIA&&!dm.sectors);
        assert(!strcmp(name,"RTS5129 SD"));
        u8 data[512]; before=calls; assert(!binding.ops.read(binding.ops.context,0,data)&&calls==before);
        assert(media(binding.location,&dm)&&dm.flags==STORAGE_NO_MEDIA);
        struct DiskMediaState ms={.size=sizeof(ms)};
        assert(state(binding.location,&ms,0)==1&&ms.epoch&&(ms.media.flags&STORAGE_NO_MEDIA));
        before=calls;assert(present_cached(binding.location)==0&&calls==before);
        struct RtsxInfo ri={.size=sizeof(ri)};
        before=calls; assert(info(binding.location,&ri)&&ri.version==RTSX_INFO_VERSION&&!ri.flags&&calls==before);
        assert(ri.size==sizeof(ri)&&ri.response_required==3&&ri.response_requested==4&&ri.response_actual==4);
        union {struct RtsxInfo aligned;u8 bytes[sizeof(struct RtsxInfo)+16];} legacy;
        memset(&legacy,0xa5,sizeof(legacy));legacy.aligned.size=64;
        assert(info(binding.location,&legacy.aligned)&&legacy.aligned.size==64&&calls==before);
        for(unsigned i=64;i<sizeof(legacy.bytes);i++)assert(legacy.bytes[i]==0xa5);
        assert(!kernel_api_lib_close(lib)); assert(!live);
    }
    puts("PASS RTS5129 production ELF loader: seven exports, media epochs, cached presence, legacy/new diagnostics, relocated callbacks, unload/reload");
}
