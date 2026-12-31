#include "disk_driver.h"
#include "../../USB/USBSTACK.LIB/usb_device_host.h"
#include "../../USB/XHCI.LIB/scsi_cache.h"

/* USB sticks, hard disks and card readers besides the boot disk: SCSI over the
   bulk-only transport (USB class 08/06/50), on devices of a USB host that can
   open them (UsbDeviceHost.open_storage). The boot disk stays with the host
   driver. Every port that ever had a disk keeps its place in the list of disks:
   taking a stick out makes it a disk without a medium, and the next one in the
   same port is a new medium of it. Only the first unit of a device is used, and
   only sectors of 512 bytes up to 2 TiB. */
#define DISKS 8U
#define HOSTS 2U
#define PORTS 256U
#define LOCATION_BASE 0x20000U
#define BULK_BYTES 4096U            /* the most that one transfer of the host takes */
#define READY_TRIES 50U             /* 100 ms each: a hard disk has to spin up */

enum { OK=0, REFUSED=1, LOST=-1 };  /* REFUSED: the device answered "no", see sense() */

struct Disk {
    int used, open, ready, read_only, removable;
    const struct UsbDeviceHost* host;
    struct UsbDeviceInfo usb;
    u32 host_index, port, epoch, sectors, tag;
    u8 flush_method;                /* 0 unknown, 1 command, 2 writes go through */
};
static struct Disk disks[DISKS];
static const struct UsbDeviceHost* hosts[HOSTS];
static u32 host_count;
static u8 known[HOSTS][PORTS];      /* what is connected there has been looked at */
static u8 scratch[256];

static void zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
static void copy(void* to,const void* from,usize n){u8* a=to;const u8* b=from;while(n--)*a++=*b++;}
static u32 be32(const u8* p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static u32 le32(const u8* p){return (u32)p[3]<<24|(u32)p[2]<<16|(u32)p[1]<<8|p[0];}
static void put_le32(u8* p,u32 v){for(u32 i=0;i<4;i++)p[i]=(u8)(v>>(8*i));}
static void put_be32(u8* p,u32 v){for(u32 i=0;i<4;i++)p[i]=(u8)(v>>(24-8*i));}

static void offline(struct Disk* d){
    if(d->ready&&!++d->epoch)d->epoch=1;
    d->ready=0;d->sectors=0;d->flush_method=0;
}
/* Nothing is known about the device any more: the next look at it starts with a reset of its port. */
static int lost(struct Disk* d){
    offline(d);
    if(d->open)d->host->close(d->usb.handle);
    d->open=0;known[d->host_index][d->port]=0;return LOST;
}
static int alive(struct Disk* d){
    if(!d->open)return 0;
    if(d->host->present(d->usb.handle)==1)return 1;
    (void)lost(d);return 0;
}
static int status_block(const struct Disk* d,const u8* csw,int n){
    return n==13&&le32(csw)==0x53425355U&&le32(csw+4)==d->tag;
}
/* One command. *moved: how many bytes of data count. */
static int command(struct Disk* d,const u8* scsi,u32 length,void* data,u32 bytes,int in,u32* moved){
    u8 block[31],csw[13];u32 done=0;int early=0;
    *moved=0;
    zero(block,sizeof(block));
    put_le32(block,0x43425355U);put_le32(block+4,++d->tag);put_le32(block+8,bytes);
    block[12]=in?0x80:0;block[14]=(u8)length;copy(block+15,scsi,length);
    if(d->host->bulk(d->usb.handle,d->usb.bulk_out,block,sizeof(block))!=(int)sizeof(block))return lost(d);
    while(done<bytes){
        u32 n=bytes-done>BULK_BYTES?BULK_BYTES:bytes-done;
        int rc=d->host->bulk(d->usb.handle,in?d->usb.bulk_in:d->usb.bulk_out,(u8*)data+done,n);
        if(rc==USB_BULK_STALL)break;                    /* the status says why */
        if(rc<0||(u32)rc>n)return lost(d);
        /* Some devices send the status at once when they have no data. */
        if(in&&!done&&bytes!=13&&status_block(d,data,rc)){copy(csw,data,13);early=1;break;}
        done+=(u32)rc;
        if((u32)rc<n)break;
    }
    for(int tries=0;!early;tries++){
        int rc=d->host->bulk(d->usb.handle,d->usb.bulk_in,csw,sizeof(csw));
        if(status_block(d,csw,rc))break;
        if(tries||(rc!=USB_BULK_STALL&&rc!=0))return lost(d);
    }
    u32 residue=le32(csw+8);
    if(csw[12]>1||residue>bytes)return lost(d);
    if(done>bytes-residue)done=bytes-residue;
    *moved=done;
    return csw[12]?REFUSED:OK;
}
/* Why the last command was refused: key, ASC and ASCQ as 0xKKAAQQ, or 0. */
static u32 sense(struct Disk* d){
    static const u8 request[6]={0x03,0,0,0,18,0};
    u32 got;zero(scratch,18);
    if(command(d,request,6,scratch,18,1,&got)!=OK||got<8)return 0;
    if((scratch[0]&0x7e)==0x70)return (u32)(scratch[2]&15)<<16|(got>=14?(u32)scratch[12]<<8|scratch[13]:0);
    if((scratch[0]&0x7e)==0x72)return (u32)(scratch[1]&15)<<16|(u32)scratch[2]<<8|scratch[3];
    return 0;
}
static int unsupported(u32 why){return why==0x052000U||why==0x052400U;}
static int no_medium(u32 why){return (why>>8)==0x023aU;}

/* Everything about the medium anew. The device is open. */
static int prepare(struct Disk* d){
    static const u8 inquiry[6]={0x12,0,0,0,36,0},ready[6]={0},capacity[10]={0x25},mode[6]={0x1a,0,0x3f,0,192,0};
    u32 got,tries;
    offline(d);
    zero(scratch,36);
    int rc=command(d,inquiry,6,scratch,36,1,&got);
    if(rc==LOST)return 0;
    if(rc==OK&&got){
        u8 kind=scratch[0]&31;
        if(kind!=0&&kind!=14)return 0;                  /* an optical drive, a tape, ... */
        d->removable=got>1&&(scratch[1]&0x80)!=0;
    }
    for(tries=0;tries<READY_TRIES;tries++){
        rc=command(d,ready,6,0,0,1,&got);
        if(rc==OK)break;
        if(rc==LOST)return 0;
        u32 why=sense(d);
        if(!d->open||no_medium(why))return 0;           /* a card reader without a card */
        if((why>>16)==2&&(why&0xffff)==0x0402){         /* wants to be started */
            static const u8 start[6]={0x1b,0,0,0,1,0};
            if(command(d,start,6,0,0,1,&got)==LOST)return 0;
        }
        d->host->delay_ms((why>>16)==6?1:100);
    }
    if(tries==READY_TRIES)return 0;
    if(command(d,capacity,10,scratch,8,1,&got)!=OK||got!=8)return 0;
    u32 last=be32(scratch);
    if(last==0xffffffffU||!last||be32(scratch+4)!=512)return 0;
    d->read_only=0;
    zero(scratch,192);
    rc=command(d,mode,6,scratch,192,1,&got);
    if(rc==LOST)return 0;
    if(rc==OK&&got>=4)d->read_only=(scratch[2]&0x80)!=0;
    else if(rc==REFUSED){(void)sense(d);if(!d->open)return 0;}
    d->sectors=last+1;d->ready=1;
    if(!++d->epoch)d->epoch=1;
    return 1;
}
/* Only for a scan that was asked for: it may reset the port and take seconds. */
static void activate(struct Disk* d){
    known[d->host_index][d->port]=1;
    if(!alive(d)){
        known[d->host_index][d->port]=1;
        struct UsbDeviceInfo info;
        if(d->host->open_storage(d->port,&info)!=1)return;
        d->usb=info;d->open=1;
    }else if(d->ready){
        static const u8 ready[6]={0};u32 got;
        if(command(d,ready,6,0,0,1,&got)==OK)return;    /* still the same medium */
        if(!d->open)return;
        (void)sense(d);if(!d->open)return;
    }
    (void)prepare(d);
}

static int transfer(void* context,u32 lba,u32 count,void* data,int in){
    struct Disk* d=context;u8 scsi[10]={0};u32 got;
    if(!d||!data||!count||count>DISK_BATCH_SECTORS||!alive(d)||!d->ready||
       lba>=d->sectors||count>d->sectors-lba||(!in&&d->read_only))return 0;
    scsi[0]=in?0x28:0x2a;put_be32(scsi+2,lba);scsi[8]=(u8)count;
    int rc=command(d,scsi,10,data,count*512U,in,&got);
    if(rc==OK)return got==count*512U;
    if(rc==REFUSED){
        u32 why=sense(d),key=why>>16;
        if(key==2||key==6)offline(d);                   /* the medium is gone, or another one */
        else if(key==7)d->read_only=1;
    }
    return 0;
}
static int read_one(void* d,u32 lba,void* out){return transfer(d,lba,1,out,1);}
static int write_one(void* d,u32 lba,const void* in){return transfer(d,lba,1,(void*)in,0);}
static int read_many(void* d,u32 lba,u32 n,void* out){return transfer(d,lba,n,out,1);}
static int write_many(void* d,u32 lba,u32 n,const void* in){return transfer(d,lba,n,(void*)in,0);}

static struct Disk* find(u32 location){
    for(u32 i=0;i<DISKS;i++)
        if(disks[i].used&&location==(LOCATION_BASE|disks[i].host_index<<8|disks[i].port))return &disks[i];
    return 0;
}
static void media_info(const struct Disk* d,struct DiskMedia* out){
    zero(out,sizeof(*out));
    out->disk_class=STORAGE_REMOVABLE;out->medium=STORAGE_MEDIUM_USB;out->native_sector_bytes=512;
    out->flags=d->ready?STORAGE_CAPACITY_KNOWN|(d->read_only?STORAGE_READ_ONLY:0):STORAGE_NO_MEDIA;
    out->sectors=d->sectors;
}
int disk_media_state(u32 location,struct DiskMediaState* out,int rescan){
    struct Disk* d=find(location);
    if(!d||!out||out->size!=sizeof(*out))return 0;
    if(rescan)activate(d);
    else (void)alive(d);
    out->epoch=d->epoch;media_info(d,&out->media);return 1;
}
int disk_media_present(u32 location){
    struct Disk* d=find(location);
    if(!d)return -1;
    return d->ready&&d->open&&d->host->present(d->usb.handle)==1;
}
/* 1 done, 0 failed, DISK_FLUSH_UNSUPPORTED: the drive has no way to say so. */
int disk_flush(u32 location){
    static const u8 synchronize[10]={0x35},cache[6]={0x1a,0,8,0,64,0};
    struct Disk* d=find(location);u32 got;int rc;
    if(!d||!alive(d)||!d->ready)return 0;
    if(d->flush_method!=2){
        rc=command(d,synchronize,10,0,0,0,&got);
        if(rc==OK){d->flush_method=1;return 1;}
        if(rc==LOST||!unsupported(sense(d))||!d->open||d->flush_method)return 0;
    }
    zero(scratch,64);
    rc=command(d,cache,6,scratch,64,1,&got);
    if(rc==LOST)return 0;
    if(rc==OK&&scsi_cache_write_through(scratch,got,0)){d->flush_method=2;return 1;}
    if(rc==REFUSED){(void)sense(d);if(!d->open)return 0;}
    return DISK_FLUSH_UNSUPPORTED;
}
const struct DiskDriver* disk_driver(void){
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_USB,"USBDISK.LIB",0};
    return &driver;
}
int disk_usb_bind(const struct UsbDeviceHost* host){
    if(!host||host->version!=USB_DEVICE_HOST_VERSION||host->size<sizeof(*host)||
       !host->bulk||!host->present||!host->delay_ms||!host->close||!host->open_storage||!host->connected)return 0;
    for(u32 i=0;i<host_count;i++)if(hosts[i]==host)return 1;
    if(host_count==HOSTS)return 0;
    hosts[host_count++]=host;return 1;
}
int disk_hotplug(void){
    int found=0;
    for(u32 h=0;h<host_count;h++)for(u32 port=1;port<PORTS;port++){
        int connected=hosts[h]->connected(port);
        if(connected<0)break;
        if(!connected)known[h][port]=0;
        else if(!known[h][port])found=1;
    }
    for(u32 i=0;i<DISKS;i++)if(disks[i].used&&disks[i].open&&!alive(&disks[i])&&
        hosts[disks[i].host_index]->connected(disks[i].port)==1)found=1;
    return found;
}
static void scan(void){
    for(u32 h=0;h<host_count;h++)for(u32 port=1;port<PORTS;port++){
        int connected=hosts[h]->connected(port);
        if(connected<0)break;
        if(!connected){known[h][port]=0;continue;}
        /* Disks with a place already: disk_media_state looks at them. */
        if(find(LOCATION_BASE|h<<8|port))continue;
        known[h][port]=1;
        struct Disk* d=0;
        for(u32 i=0;i<DISKS&&!d;i++)if(!disks[i].used)d=&disks[i];
        if(!d)return;
        struct UsbDeviceInfo info;
        if(hosts[h]->open_storage(port,&info)!=1)continue;
        zero(d,sizeof(*d));
        d->host=hosts[h];d->host_index=h;d->port=port;d->usb=info;d->epoch=1;d->open=d->used=1;
        (void)prepare(d);
    }
}
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]){
    if(!out||!media||!name)return -1;
    if(!index)scan();
    if(index>=DISKS||!disks[index].used)return 0;
    struct Disk* d=&disks[index];
    zero(out,sizeof(*out));
    out->id=DISK_ID_INVALID;out->bus=DISK_BUS_USB;out->location=LOCATION_BASE|d->host_index<<8|d->port;
    out->ops.read=read_one;out->ops.write=write_one;out->ops.read_many=read_many;out->ops.write_many=write_many;
    out->ops.context=d;
    media_info(d,media);
    zero(name,DISK_NAME_MAX);copy(name,"USB disk, port ",15);
    u32 at=15;
    if(d->port>=100)name[at++]=(char)('0'+d->port/100);
    if(d->port>=10)name[at++]=(char)('0'+d->port/10%10);
    name[at]=(char)('0'+d->port%10);
    return 1;
}
