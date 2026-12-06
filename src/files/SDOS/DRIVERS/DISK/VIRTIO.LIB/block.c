#include "disk_driver.h"
#include "virtio_mmio.h"

struct BlockDevice {
    struct VirtQueue queue;
    struct {u32 type,reserved,sector,high;} request;
    u8 buffer[DISK_BATCH_SECTORS*512] __attribute__((aligned(16)));
    volatile u8 status;
    u32 base,capacity;
    u32 transfers,timeouts,resets,errors;
    int ready,busy;
};
static struct BlockDevice devices[4];
static u32 device_count;

static int initialize(struct BlockDevice* d) {
    d->ready=0;
    /* Reset must complete before touching a queue/buffer possibly owned by DMA. */
    if(virt_begin(d->base,2)||virt_queue(&d->queue,d->base,0))return 0;
    volatile u32* r=d->queue.regs;
    u32 capacity=r[0x100/4];
    if(r[0x104/4]||!capacity||(d->capacity&&d->capacity!=capacity))return 0;
    d->capacity=capacity;
    d->request.reserved=d->request.high=0;
    virt_barrier();r[0x70/4]=15;virt_barrier();d->ready=1;d->resets++;
    return 1;
}
static int transfer(struct BlockDevice* d,u32 lba,u32 count,void* data,int write) {
    if(!d||!data||d->busy||!count||count>DISK_BATCH_SECTORS||
       lba>=d->capacity||count>d->capacity-lba)return 0;
    d->busy=1;int ok=0;u32 bytes=count*512;
    for(u32 attempt=0;attempt<2;attempt++) {
        if(!d->ready&&!initialize(d))break;
        if(write)for(u32 i=0;i<bytes;i++)d->buffer[i]=((const u8*)data)[i];
        d->request.type=write?1:0;d->request.sector=lba;d->status=255;
        virt_desc(&d->queue,0,&d->request,sizeof(d->request),1,1);
        virt_desc(&d->queue,1,d->buffer,bytes,write?1:3,2);
        virt_desc(&d->queue,2,(const void*)&d->status,1,2,0);
        virt_offer(&d->queue,0);virt_notify(&d->queue);
        u32 start=virt_ticks(),frequency=virt_frequency(),seconds=0,id=0,used=0;
        int complete=0;
        /* Count short unsigned intervals so both the counter and a long
           timeout remain safe across wraparound. No shared VirtIO reset. */
        while(seconds<10) {
            if((d->queue.regs[0x70/4]&0xcfU)!=15U)break;
            int result=virt_pop(&d->queue,&id,&used);
            if(result>0){complete=1;break;}
            if(result<0)break;
            u32 now=virt_ticks();
            if((u32)(now-start)>=frequency){start+=frequency;seconds++;}
        }
        if(complete&&id==0&&d->status==0&&used==(write?1:bytes+1)) {
            if(!write)for(u32 i=0;i<bytes;i++)((u8*)data)[i]=d->buffer[i];
            d->transfers++;ok=1;break;
        }
        d->errors++;
        if(complete&&id==0&&d->status!=255)break; /* Device reported an I/O error. */
        d->timeouts++;d->ready=0;
        /* initialize resets only this block device before retrying the same
           LBA/data. Never release its persistent DMA memory after a timeout. */
    }
    d->busy=0;return ok;
}
static int read_many(void* c,u32 lba,u32 n,void* p){return transfer(c,lba,n,p,0);}
static int write_many(void* c,u32 lba,u32 n,const void* p){return transfer(c,lba,n,(void*)p,1);}
static int read_one(void* c,u32 lba,void* p){return read_many(c,lba,1,p);}
static int write_one(void* c,u32 lba,const void* p){return write_many(c,lba,1,p);}
static int attach(const struct DiskBinding* b,struct DiskOps* out) {
    if(!b||!out||b->bus!=DISK_BUS_VIRTIO||device_count>=4)return -1;
    struct BlockDevice* d=&devices[device_count++];d->base=b->location;
    if(!initialize(d))return -1;
    *out=(struct DiskOps){read_one,write_one,read_many,write_many,d};return 0;
}
#ifdef SDOS_DISK_MODULE
const struct DiskDriver* disk_driver(void) {
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_VIRTIO,"VIRTIO.LIB",attach};
    return &driver;
}
#else
int arm_block_init(u32 base) {
    struct DiskBinding b={0,DISK_BUS_VIRTIO,base,{0}};struct DiskOps ops;
    if(attach(&b,&ops))return -1;
    u32 id=disk_register("VIRTIO-BLK",ops.read,ops.write,ops.context);
    if(id==DISK_ID_INVALID)return -1;
    disk_set_bulk(id,ops.read_many,ops.write_many);disk_set_identity(id,DISK_BUS_VIRTIO,base);return 0;
}
#endif
