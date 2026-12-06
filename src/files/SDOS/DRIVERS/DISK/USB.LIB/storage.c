#include "disk_driver.h"

/* The USB host/BOT transport remains in DRIVERS/USB. This disk-class adapter
   keeps that already initialized transport alive, without rerouting ports or
   resetting a controller from which the filesystem is currently mounted. */
static struct DiskBinding transports[DISK_MAX_DEVICES];
static u32 transport_count;
static int read_many(void* context,u32 lba,u32 count,void* data) {
    struct DiskOps* t=context;
    if(!data||!count||count>DISK_BATCH_SECTORS||count-1>0xffffffffU-lba)return 0;
    if(t->read_many)return t->read_many(t->context,lba,count,data);
    for(u32 i=0;i<count;i++)if(!t->read(t->context,lba+i,(u8*)data+i*512U))return 0;
    return 1;
}
static int write_many(void* context,u32 lba,u32 count,const void* data) {
    struct DiskOps* t=context;
    if(!data||!count||count>DISK_BATCH_SECTORS||count-1>0xffffffffU-lba)return 0;
    if(t->write_many)return t->write_many(t->context,lba,count,data);
    if(!t->write)return 0;
    for(u32 i=0;i<count;i++)if(!t->write(t->context,lba+i,(const u8*)data+i*512U))return 0;
    return 1;
}
static int read_one(void* c,u32 lba,void* p){return read_many(c,lba,1,p);}
static int write_one(void* c,u32 lba,const void* p){return write_many(c,lba,1,p);}
static int attach(const struct DiskBinding* b,struct DiskOps* out) {
    if(!b||!out||b->bus!=DISK_BUS_USB||!b->ops.read||transport_count>=DISK_MAX_DEVICES)return -1;
    /* Do not wrap this instance again or capture its own dispatch functions. */
    if(b->ops.read==read_one||b->ops.write==write_one||
       b->ops.read_many==read_many||b->ops.write_many==write_many)return -1;
    struct DiskBinding* saved=&transports[transport_count++];*saved=*b;
    struct DiskOps* t=&saved->ops;
    *out=(struct DiskOps){read_one,t->write||t->write_many?write_one:0,
        read_many,t->write||t->write_many?write_many:0,t};return 0;
}
int usb_disk_wraps_transport(const struct DiskBinding* previous,const struct DiskOps* out) {
    if(!previous||!out||previous->bus!=DISK_BUS_USB)return 0;
    for(u32 i=0;i<transport_count;i++) {
        const struct DiskBinding* saved=&transports[i];
        const struct DiskOps* old=&saved->ops;
        if(out->context!=old)continue;
        int writable=old->write||old->write_many;
        return saved->id==previous->id&&saved->bus==previous->bus&&
            saved->location==previous->location&&old->read==previous->ops.read&&
            old->write==previous->ops.write&&old->read_many==previous->ops.read_many&&
            old->write_many==previous->ops.write_many&&old->context==previous->ops.context&&
            out->read==read_one&&out->read_many==read_many&&
            out->write==(writable?write_one:0)&&out->write_many==(writable?write_many:0);
    }
    return 0;
}
const struct DiskDriver* disk_driver(void) {
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_USB,"USB.LIB",attach};
    return &driver;
}
