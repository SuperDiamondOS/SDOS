#include "disk_driver.h"
#include "kernel_api.h"
#include "fat32.h"
#include "../../../files/SDOS/DRIVERS/USB/USBSTACK.LIB/usb_device_host.h"
#include "../../../files/SDOS/LIBS/KERNEL.LIB/usb_api.h"
#include "task.h"

/* Drivers are kernel-owned and pinned: an app exiting must not release DMA
   buffers or function pointers still used by mounted filesystems. */
static int handles[16];
static usize handle_count;
static const struct UsbDeviceHost* usb_hosts[DISK_USB_HOST_MAX];
static usize usb_host_count;
static int drivers_started;
/* Drivers that may find more devices after boot (disk_hotplug). */
struct Rescan {
    const struct DiskDriver* driver;disk_hotplug_fn hotplug;disk_enumerate_fn enumerate;disk_media_fn media;
    disk_media_state_fn state;disk_media_present_fn present;disk_flush_fn flush;
    disk_reader_info_fn reader_info;
};
static struct Rescan rescans[4];
static u32 rescan_count;
extern void task_storage_enter(void) __attribute__((weak));

int disk_usb_host_bind(const struct UsbDeviceHost* host) {
    if(!host||host->version!=USB_DEVICE_HOST_VERSION||host->size<USB_DEVICE_HOST_V1_SIZE||
       !host->open||!host->control||!host->bulk||!host->present||!host->delay_ms)return -1;
    for(usize i=0;i<usb_host_count;i++)if(usb_hosts[i]==host)return 0;
    if(drivers_started||usb_host_count>=DISK_USB_HOST_MAX)return -1;
    usb_hosts[usb_host_count++]=host;
    return 0;
}
/* KernelApi.usb_control (LIBS/KERNEL.LIB/usb_api.h): raw access to devices
   on unclaimed root ports through hosts that export the appended calls.
   Handles are (host+1)<<16 | host handle and belong to the opening task. */
#define USB_API_OWNED 16U
static struct {u32 handle;int task;} usb_owned[USB_API_OWNED];
static const struct UsbDeviceHost* usb_api_host(u32 host) {
    const struct UsbDeviceHost* h=host<usb_host_count?usb_hosts[host]:0;
    return h&&h->ports&&h->open_port&&h->bulk_poll&&h->close?h:0;
}
static int usb_api_owned(u32 handle) {
    for(u32 i=0;i<USB_API_OWNED;i++)if(usb_owned[i].handle==handle&&usb_owned[i].task==task_current())return (int)i;
    return -1;
}
static void usb_api_drop(u32 slot) {
    u32 handle=usb_owned[slot].handle;
    const struct UsbDeviceHost* h=usb_api_host((handle>>16)-1U);
    usb_owned[slot].handle=0;usb_owned[slot].task=0;
    if(!h)return;
    /* Another task may share the same device handle (same port). */
    for(u32 i=0;i<USB_API_OWNED;i++)if(usb_owned[i].handle==handle)return;
    h->close(handle&0xffffU);
}
int usb_api_control(u32 operation,void* request,usize size) {
    if(!request)return -1;
    if(operation==USB_OP_PORTS) {
        struct UsbPortsRequest* r=request;
        if(size<sizeof(*r)||!r->ports)return -1;
        u32 total=0;
        for(u32 host=0;host<usb_host_count&&total<r->max;host++) {
            const struct UsbDeviceHost* h=usb_api_host(host);
            if(!h)continue;
            int n=h->ports(r->ports+total,r->max-total);
            for(int i=0;i<n;i++) {
                r->ports[total+(u32)i].host=host;
                if(r->ports[total+(u32)i].handle)r->ports[total+(u32)i].handle|=(host+1U)<<16;
            }
            if(n>0)total+=(u32)n;
        }
        return (int)total;
    }
    if(operation==USB_OP_OPEN) {
        struct UsbOpenRequest* r=request;
        const struct UsbDeviceHost* h=size>=sizeof(*r)?usb_api_host(r->host):0;
        if(!h)return -1;
        u32 slot=USB_API_OWNED;
        for(u32 i=0;i<USB_API_OWNED;i++)if(!usb_owned[i].handle){slot=i;break;}
        if(slot==USB_API_OWNED)return -2;
        struct UsbDeviceInfo info;
        int rc=h->open_port(r->port,&info);
        if(rc!=1||!info.handle||info.handle>0xffffU)return rc<0?rc:-3;
        info.handle|=(r->host+1U)<<16;
        r->info=info;
        if(usb_api_owned(info.handle)<0){usb_owned[slot].handle=info.handle;usb_owned[slot].task=task_current();}
        return 0;
    }
    if(operation==USB_OP_CONTROL) {
        struct UsbControlRequest* r=request;
        if(size<sizeof(*r)||usb_api_owned(r->handle)<0||r->length>4096U||(r->length&&!r->data))return -1;
        const struct UsbDeviceHost* h=usb_api_host((r->handle>>16)-1U);
        return h?h->control(r->handle&0xffffU,r->type,r->request,r->value,r->index,r->data,r->length):-1;
    }
    if(operation==USB_OP_BULK) {
        struct UsbBulkRequest* r=request;
        if(size<sizeof(*r)||usb_api_owned(r->handle)<0||!r->data||!r->length||r->length>4096U||r->endpoint>255U)return -1;
        const struct UsbDeviceHost* h=usb_api_host((r->handle>>16)-1U);
        return h?h->bulk_poll(r->handle&0xffffU,(u8)r->endpoint,r->data,r->length,r->wait_ms):-1;
    }
    if(operation==USB_OP_CLOSE) {
        struct UsbCloseRequest* r=request;
        int slot=size>=sizeof(*r)?usb_api_owned(r->handle):-1;
        if(slot<0)return -1;
        usb_api_drop((u32)slot);return 0;
    }
    return -1;
}
void usb_api_release_owner(int task) {
    for(u32 i=0;i<USB_API_OWNED;i++)if(usb_owned[i].handle&&usb_owned[i].task==task)usb_api_drop(i);
}
static void report(void (*print)(const char*),const char* message,const char* path){
    if(print){print(message);print(path);print("\n");}
}
static int valid_name(const char* name,usize capacity){
    if(!name||!*name)return 0;
    for(usize i=0;i<capacity;i++){
        if(!name[i])return 1;
        if((u8)name[i]<32U||(u8)name[i]>126U)return 0;
    }
    return 0;
}
static int valid_candidate(const struct DiskBinding* c,const struct DiskMedia* m,
                           const char name[DISK_NAME_MAX],u32 bus){
    if(c->id!=DISK_ID_INVALID||c->bus!=bus||
       !valid_name(name,DISK_NAME_MAX)||!c->ops.read)return 0;
    if(m->disk_class!=STORAGE_BLOCK&&m->disk_class!=STORAGE_REMOVABLE)return 0;
    if(m->medium>STORAGE_MEDIUM_USB||
       (m->flags&~(STORAGE_READ_ONLY|STORAGE_NO_MEDIA|STORAGE_CAPACITY_KNOWN))||
       m->native_sector_bytes<512U||m->native_sector_bytes>65536U||
       (m->native_sector_bytes&(m->native_sector_bytes-1U))||
       ((m->flags&STORAGE_CAPACITY_KNOWN)&&!m->sectors))return 0;
    return 1;
}
static int registered(u32 bus,u32 location){
    for(u32 id=0;id<disk_get_count();id++){
        struct DiskBinding binding;
        if(disk_get_binding(id,&binding)&&binding.bus==bus&&binding.location==location)return 1;
    }
    return 0;
}
/* SATA and NVMe disks are built into the computer and usually hold another system: programs
   can only read them until KERNEL.INI says INTERNAL_DISKS=write. */
static int internal_writable,installer;
int disk_installer(void){return installer;}
static char boot_drivers[2][64];   /* loaded by disk_drivers_boot */
static u32 boot_driver_count;
/* Whether one line of text is "key", without regard to case and spaces. */
static int setting(const char* text,const char* key){
    usize length=0;
    while(key[length])length++;
    for(const char* p=text;*p;){
        usize n=0;
        for(;*p&&*p!='\n'&&*p!='\r';p++){
            char c=*p;
            if(c==' '||c=='\t')continue;
            if(c>='A'&&c<='Z')c=(char)(c+32);
            n=n<length&&c==key[n]?n+1U:length+1U;
        }
        if(n==length)return 1;
        while(*p=='\n'||*p=='\r')p++;
    }
    return 0;
}
static void internal_setting(void){
    char text[4096];usize size=0;
    if(fat32_read_file("/SDOS/CONFIG/KERNEL.INI",text,sizeof(text)-1U,&size)||size>=sizeof(text))return;
    text[size]=0;
    internal_writable=setting(text,"internal_disks=write");
    installer=setting(text,"installer=1");
}
static void discover_driver(const struct DiskDriver* driver,disk_enumerate_fn enumerate,
                            disk_media_fn media,disk_media_state_fn state,disk_media_present_fn present,
                            disk_flush_fn flush,disk_reader_info_fn reader_info,
                            const char* path,void (*print)(const char*)){
    if(!enumerate)return;
    for(u32 index=0;index<DISK_ENUM_MAX_CANDIDATES;index++){
        if(disk_get_count()>=DISK_MAX_DEVICES){report(print,"DISK: registry full: ",path);return;}
        struct DiskBinding c={0};c.id=DISK_ID_INVALID;
        struct DiskMedia candidate_media={0};char name[DISK_NAME_MAX]={0};
        int rc=enumerate(index,&c,&candidate_media,name);
        if(!rc)return;
        if(rc!=1){report(print,"DISK: enumeration failed: ",path);return;}
        if(!valid_candidate(&c,&candidate_media,name,driver->bus)){report(print,"DISK: invalid discovered device: ",path);continue;}
        if(registered(driver->bus,c.location))continue;
        if((driver->bus==DISK_BUS_AHCI||driver->bus==DISK_BUS_NVME)&&!internal_writable){
            c.ops.write=0;c.ops.write_many=0;candidate_media.flags|=STORAGE_READ_ONLY;
        }
        u32 id=disk_register(name,c.ops.read,c.ops.write,c.ops.context);
        if(id==DISK_ID_INVALID){report(print,"DISK: registration failed: ",path);return;}
        disk_set_identity(id,driver->bus,c.location);
        /* Validation above mirrors disk_set_media, before publishing a slot. */
        (void)disk_set_media(id,&candidate_media);
        (void)disk_replace(id,&c.ops,driver->name);
        (void)disk_set_reader_info(id,reader_info);
        if(media)(void)disk_set_media_refresh(id,media);
        if(present)(void)disk_set_media_present(id,present);
        if(state){(void)disk_set_media_state(id,state);(void)disk_check_media(id);}
        if(flush)(void)disk_set_flush(id,flush);
        if(print){print("DISK: discovered ");print(name);print(" -> ");print(path);print("\n");}
    }
    report(print,"DISK: enumeration candidate limit reached: ",path);
}
int disk_hotplug_pending(void) {
    if(rescan_count&&task_storage_enter)task_storage_enter();
    for(u32 i=0;i<rescan_count;i++)if(rescans[i].hotplug()==1)return 1;
    return 0;
}
void disk_drivers_rescan(void) {
    if(rescan_count&&task_storage_enter)task_storage_enter();
    for(u32 i=0;i<rescan_count;i++) {
        const struct Rescan* r=&rescans[i];
        discover_driver(r->driver,r->enumerate,r->media,r->state,r->present,r->flush,r->reader_info,"",0);
    }
}
static void load_driver(const char* path,void (*print)(const char*)) {
    int handle=kernel_api_lib_open(path);
    if(handle<=0)return;
    const struct DiskDriver* (*get)(void)=kernel_api_lib_get_export(handle,"disk_driver");
    const struct DiskDriver* driver=get?get():0;
    disk_media_fn media=kernel_api_lib_get_export(handle,"disk_media");
    disk_media_state_fn state=kernel_api_lib_get_export(handle,"disk_media_state");
    disk_media_present_fn present=kernel_api_lib_get_export(handle,"disk_media_present");
    disk_flush_fn flush=kernel_api_lib_get_export(handle,"disk_flush");
    disk_reader_info_fn reader_info=kernel_api_lib_get_export(handle,"rtsx_info");
    disk_wraps_transport_fn wraps=kernel_api_lib_get_export(handle,"disk_wraps_transport");
    disk_enumerate_fn enumerate=kernel_api_lib_get_export(handle,"disk_enumerate");
    disk_hotplug_fn hotplug=kernel_api_lib_get_export(handle,"disk_hotplug");
    disk_usb_bind_fn usb_bind=kernel_api_lib_get_export(handle,"disk_usb_bind");
    if(!driver||driver->version!=DISK_DRIVER_ABI||!driver->bus||
       !valid_name(driver->name,32)||(!driver->attach&&!enumerate)||
       (usb_bind&&driver->bus!=DISK_BUS_USB)) {
        if(handle>0)kernel_api_lib_close(handle);
        return;
    }
    /* Pin before attach: a failed initialization may still own DMA. */
    handles[handle_count++]=handle;
    if(usb_bind) {
        int accepted=0;
        for(usize host=0;host<usb_host_count;host++)
            if(usb_bind(usb_hosts[host])==1)accepted=1;
        if(!accepted){report(print,"DISK: no compatible live USB host: ",path);return;}
    }
    for(u32 id=0;driver->attach&&id<disk_get_count();id++) {
        struct DiskBinding binding;struct DiskOps ops={0};
        if(!disk_get_binding(id,&binding)||binding.bus!=driver->bus)continue;
        u32 generation=disk_media_generation(id);
        int attached=driver->attach(&binding,&ops)==0;
        if(attached) {
            attached=!flush&&wraps&&wraps(&binding,&ops)==1?
                disk_replace_wrapped(&binding,generation,&ops,driver->name):
                disk_replace(id,&ops,driver->name);
        }
        if(attached) {
            /* Keep a validated wrapper's pinned leaf when it has no own export. */
            if(reader_info)(void)disk_set_reader_info(id,reader_info);
            if(media){disk_set_media_refresh(id,media);(void)disk_refresh_media(id);}
            if(present)(void)disk_set_media_present(id,present);
            if(state){(void)disk_set_media_state(id,state);(void)disk_check_media(id);}
            if(flush)(void)disk_set_flush(id,flush);
            if(print){print("DISK: ");print(disk_get_name(id));print(" -> ");print(path);print("\n");}
        } else {report(print,"DISK: driver attach failed: ",path);}
    }
    discover_driver(driver,enumerate,media,state,present,flush,reader_info,path,print);
    if(hotplug&&enumerate&&rescan_count<sizeof(rescans)/sizeof(*rescans))
        rescans[rescan_count++]=(struct Rescan){driver,hotplug,enumerate,media,state,present,flush,reader_info};
}
static int same_path(const char* a,const char* b) {
    for(;;a++,b++) {
        char x=*a,y=*b;
        if(x>='a'&&x<='z')x=(char)(x-32);
        if(y>='a'&&y<='z')y=(char)(y-32);
        if(x!=y)return 0;
        if(!x)return 1;
    }
}
void disk_drivers_boot(const char* path,void (*print)(const char*)) {
    if(drivers_started)return;
    internal_writable=1;                /* the system writes to the disk it runs from; the others: see below */
    usize before=handle_count;
    load_driver(path,print);
    internal_writable=0;
    if(handle_count==before||boot_driver_count==2U)return;
    for(usize i=0;path[i]&&i+1<sizeof(boot_drivers[0]);i++)boot_drivers[boot_driver_count][i]=path[i];
    boot_driver_count++;
}
void disk_drivers_load(void (*print)(const char*)) {
    struct FsDirEntry entry;
    if(drivers_started)return;
    drivers_started=1;
    internal_setting();
    if(boot_driver_count&&!internal_writable) {
        struct FsMountInfo root;struct DiskBinding binding;
        int known=fat32_get_mount_info(0,&root);
        for(u32 id=0;id<disk_get_count();id++)
            if(disk_get_binding(id,&binding)&&(binding.bus==DISK_BUS_AHCI||binding.bus==DISK_BUS_NVME)&&
               !(known&&root.disk_id==id))disk_forbid_writes(id);
    }
    for(usize index=0;handle_count<16 &&
        fat32_list_dir("/SDOS/DRIVERS/DISK",index,&entry)>0;index++) {
        if(entry.is_directory)continue;
        char path[256]="/SDOS/DRIVERS/DISK/";usize n=19,i=0;
        while(entry.name[i]&&n+1<sizeof(path))path[n++]=entry.name[i++];
        path[n]=0;if(entry.name[i])continue;
        if(!same_path(path,boot_drivers[0])&&!same_path(path,boot_drivers[1]))load_driver(path,print);
    }
}
