#include "platform64.h"
#include "disk.h"
#include "disk_driver.h"
#include "usb_input.h"
#include "disk_recovery.h"
#include "task.h"

/* BOOT2 is i686: these are physical addresses and fixed-width records, not
   native pointers or function pointers. Only ELF64 module bytes cross modes. */
struct BootModule32 {u32 path,address,size;};
struct BootApi32 {u32 functions[7],modules,count;};
struct Host64 {
    struct Image64 image;
    int (*read)(u32,void*);
    int (*write)(u32,const void*);
    int (*read_many)(u32,u32,void*);
    int (*write_many)(u32,u32,const void*);
    int (*flush)(void);
    u32 (*debug)(u32);
};
static struct Host64 hosts[3];
static int flush_disk(u32 location) {
    if(location>=3U||!hosts[location].flush)return 0;
    struct Host64* h=&hosts[location];
    int result=h->flush();
    if(!result&&h->debug&&h->debug(16)){
        print64("USB flush failure: command=");hex64(h->debug(17));
        print64(" phase=");hex64(h->debug(16));
        print64(" CC=");hex64(h->debug(18));
        print64(" residual=");hex64(h->debug(19));put64('\n');
    }
    return result;
}
static int read_sector(void* ctx,u32 lba,void* data){return ((struct Host64*)ctx)->read(lba,data);}
static int write_sector(void* ctx,u32 lba,const void* data){return ((struct Host64*)ctx)->write(lba,data);}
static int read_many(void* ctx,u32 lba,u32 count,void* data) {
    struct Host64* h=ctx;
    if(h->read_many)return h->read_many(lba,count,data);
    for(u32 i=0;i<count;i++)if(!h->read(lba+i,(u8*)data+i*512))return 0;
    return 1;
}
static int write_many(void* ctx,u32 lba,u32 count,const void* data) {
    struct Host64* h=ctx;
    if(h->write_many)return h->write_many(lba,count,data);
    for(u32 i=0;i<count;i++)if(!h->write(lba+i,(const u8*)data+i*512))return 0;
    return 1;
}
void usb_disks_init64(void) {
    const struct UsbHidHost* input=0;
    const u32 p=*(const volatile u32*)0x7400;
    if(p<0x10000 || p>0x100000-sizeof(struct BootApi32)) {
        print64("USB64: BOOT2 module descriptor unavailable\n");return;
    }
    const struct BootApi32* boot=(const void*)(usize)p;
    if(boot->count<3 || boot->count>8 || boot->modules<0x10000 || boot->modules>0x100000-3*sizeof(struct BootModule32)) {
        print64("USB64: invalid boot module table\n");return;
    }
    const struct BootModule32* modules=(const void*)(usize)boot->modules;
    static const char* names[]={"USB64-XHCI","USB64-EHCI","USB64-UHCI"};
    for(unsigned i=0;i<3;i++) {
        struct Host64* h=&hosts[i];const struct BootModule32* m=&modules[i];
        print64(names[i]);print64(": ");
        if(m->address<0xa00000U || !m->size || m->address>0x2000000U || m->size>0x2000000U-m->address ||
           image_from_memory64((const void*)(usize)m->address,m->size,&h->image,2)) {
            print64("missing or invalid ELF64 driver\n");continue;
        }
        int (*probe)(void)=image_export64(&h->image,"host_probe");
        int (*init)(void)=image_export64(&h->image,"host_init");
        const char* (*error)(void)=image_export64(&h->image,"host_error");
        h->read=image_export64(&h->image,"host_read_sector");
        h->write=image_export64(&h->image,"host_write_sector");
        h->read_many=image_export64(&h->image,"host_read_sectors");
        h->write_many=image_export64(&h->image,"host_write_sectors");
        h->flush=image_export64(&h->image,"host_flush");
        h->debug=image_export64(&h->image,"host_debug");
        if(!probe || !init || !h->read || !h->write || !error) {
            print64("incomplete driver exports\n");free64(h->image.allocation);continue;
        }
        if(!probe()){print64("not detected\n");free64(h->image.allocation);continue;}
        int status=init();
        /* Controller readiness is independent of finding a mass-storage disk.
           Keep the same pinned image for all native USB class-driver calls. */
        const struct UsbDeviceHost* (*device_host)(void)=
            image_export64(&h->image,"usb_device_host");
        if(device_host)(void)disk_usb_host_bind(device_host());
        const struct UsbHidHost* (*hid)(void)=image_export64(&h->image,"usb_hid_host");
        if(hid)input=hid();
        if(status) {
            print64(error());put64('\n');
            /* Retain driver buffers: a failed controller may still own DMA. */
            continue;
        }
        void (*set_pause)(u32 (*)(void))=image_export64(&h->image,"host_set_pause");
        if(set_pause)set_pause(task_storage_pause);
        u32 disk=disk_register(names[i],read_sector,write_sector,h);
        if(disk==DISK_ID_INVALID){print64("disk registry full\n");return;}
        disk_set_bulk(disk,read_many,write_many);
        disk_set_identity(disk,DISK_BUS_USB,i);
        if(h->flush)(void)disk_set_flush(disk,flush_disk);
        const struct DiskRecoveryOps* (*recovery)(void)=
            image_export64(&h->image,"host_disk_recovery");
        if(!recovery||!disk_set_recovery(disk,recovery()))
            print64("native USB reconnect unsupported; removal remains blocked\n");
        print64("native 64-bit USB mass storage ready\n");
        usb_input_bind(input,0);
        /* Do not reroute a working controller's ports to a companion. */
        return;
    }
    /* Finish controller/companion routing before arming interrupt DMA. */
    usb_input_bind(input,1);
}
