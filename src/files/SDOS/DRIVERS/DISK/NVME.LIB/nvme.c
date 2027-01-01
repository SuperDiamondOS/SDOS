#include "disk_driver.h"
#include "driver_pci.h"

/* NVMe SSDs (NVM Express 1.0 and later). One queue for commands to the controller, one for
   reading and writing, one command at a time and no interrupts. Namespaces with sectors of
   512 bytes, up to 2 TiB. Whether programs may write is decided by the kernel (KERNEL.INI,
   INTERNAL_DISKS). */
#define CONTROLLERS 4U
#define DISKS 8U
#define NAMESPACES 16U
#define DEPTH 8U                    /* entries of every queue */
#define PAGE 4096U

enum { R_CAP=0, R_CAP_HIGH=4, R_VS=8, R_INTMS=12, R_CC=20, R_CSTS=28, R_AQA=36, R_ASQ=40, R_ACQ=48, R_DOORBELL=0x1000 };
#define CC_ENABLE 1U
#define CC_ENTRIES ((6U<<16)|(4U<<20))      /* 64 bytes for a command, 16 for an answer */
#define CSTS_READY 1U
#define CSTS_FATAL 2U
#define WAIT_COMMAND 30000U                 /* ms */

enum { ADMIN_NEW_SQ=1, ADMIN_NEW_CQ=5, ADMIN_IDENTIFY=6, ADMIN_FEATURES=9 };
enum { NVM_FLUSH=0, NVM_WRITE=1, NVM_READ=2 };

/* What the controller reads and writes: one page each. */
struct Dma {
    u32 commands[2][PAGE/4U];
    u32 answers[2][PAGE/4U];
    u32 pages[PAGE/4U];                     /* addresses of the further pages of a transfer */
    u8 data[PAGE];
} __attribute__((aligned(4096)));
struct Controller {
    volatile u32* regs;
    struct Dma* dma;
    u32 stride, most, head[2], tail[2], phase[2], id;
    int failed, cache;
};
struct Disk { struct Controller* controller; u32 space, location, sectors; unsigned long long size; char name[DISK_NAME_MAX]; };
static struct Dma dma_memory[CONTROLLERS];
static struct Controller controllers[CONTROLLERS];
static struct Disk disks[DISKS];
static u32 controller_count, disk_count;
static int scanned;

static void zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
static u32 get(const struct Controller* c,u32 reg){return c->regs[reg/4U];}
static void set(const struct Controller* c,u32 reg,u32 value){c->regs[reg/4U]=value;}
static u32 low(const void* p){return (u32)(usize)p;}        /* the memory of a driver is below 4 GiB */

static int ready(const struct Controller* c,u32 wanted,u32 ms){
    for(u32 i=0;i<=ms;i++){
        u32 status=get(c,R_CSTS);
        if(status==0xffffffffU||(wanted&&(status&CSTS_FATAL)))return 0;
        if((status&CSTS_READY)==wanted)return 1;
        drv_delay_us(1000);
    }
    return 0;
}
static int switch_off(struct Controller* c,u32 ms){
    set(c,R_CC,get(c,R_CC)&~CC_ENABLE);
    return ready(c,0,ms);
}
/* One command on queue q (0: to the controller itself). Returns 1 when it was carried out. */
static int command(struct Controller* c,u32 q,const u32 words[16]){
    if(c->failed)return 0;
    u32* slot=c->dma->commands[q]+c->tail[q]*16U;
    for(u32 i=0;i<16U;i++)slot[i]=words[i];
    u32 id=++c->id&0xffffU;
    slot[0]=(words[0]&0xffffU)|id<<16;
    c->tail[q]=(c->tail[q]+1U)%DEPTH;
    __sync_synchronize();
    set(c,R_DOORBELL+2U*q*c->stride,c->tail[q]);
    volatile u32* answer=c->dma->answers[q]+c->head[q]*4U;
    for(u32 i=0;i<20000U+WAIT_COMMAND*10U;i++){
        u32 status=answer[3];
        if((status>>16&1U)==c->phase[q]){
            __sync_synchronize();
            c->head[q]=(c->head[q]+1U)%DEPTH;
            if(!c->head[q])c->phase[q]^=1U;
            set(c,R_DOORBELL+(2U*q+1U)*c->stride,c->head[q]);
            if((status&0xffffU)!=id)break;              /* an answer to something else */
            return !(status>>17);
        }
        if(i<20000U)__asm__ volatile("pause");
        else {
            if(get(c,R_CSTS)&CSTS_FATAL)break;          /* also when it is gone: all bits are 1 */
            drv_delay_us(100);
        }
    }
    /* It must not write to our memory later. */
    c->failed=1;(void)switch_off(c,1000);
    return 0;
}
static int identify(struct Controller* c,u32 space,u32 what){
    u32 w[16]={ADMIN_IDENTIFY,space};
    zero(c->dma->data,PAGE);
    w[6]=low(c->dma->data);w[10]=what;
    return command(c,0,w);
}
static int transfer(void* context,u32 lba,u32 count,void* data,int write){
    struct Disk* d=context;usize address=(usize)data;
    /* The disk layer gives its own buffer, which is where the controller sees it. */
    if(!d||!data||!count||count>DISK_BATCH_SECTORS||lba>=d->sectors||count>d->sectors-lba||
       (address&3U)||address>0xffffffffU-count*512U)return 0;
    struct Controller* c=d->controller;u32 at=(u32)address;
    while(count){
        u32 n=count<c->most?count:c->most,end=at+n*512U,next=(at&~(PAGE-1U))+PAGE,pages=0;
        u32 w[16]={write?NVM_WRITE:NVM_READ,d->space};
        w[6]=at;w[10]=lba;w[12]=n-1U;
        for(u32 p=next;p<end;p+=PAGE){c->dma->pages[pages*2U]=p;c->dma->pages[pages*2U+1U]=0;pages++;}
        if(pages)w[8]=pages==1U?next:low(c->dma->pages);
        if(!command(c,1,w))return 0;
        at=end;lba+=n;count-=n;
    }
    return 1;
}
static int read_one(void* d,u32 lba,void* out){return transfer(d,lba,1,out,0);}
static int write_one(void* d,u32 lba,const void* in){return transfer(d,lba,1,(void*)in,1);}
static int read_many(void* d,u32 lba,u32 n,void* out){return transfer(d,lba,n,out,0);}
static int write_many(void* d,u32 lba,u32 n,const void* in){return transfer(d,lba,n,(void*)in,1);}

static u32 le32(const u8* p){return (u32)p[3]<<24|(u32)p[2]<<16|(u32)p[1]<<8|p[0];}
static int begin(struct Controller* c){
    u32 cap=get(c,R_CAP),high=get(c,R_CAP_HIGH),ms=((cap>>24)+1U)*500U;
    if(cap==0xffffffffU||(cap&0xffffU)+1U<DEPTH||(high>>16&15U)||!(high>>5&1U))return 0;    /* pages of 4 KiB, NVM commands */
    c->stride=4U<<(high&15U);
    if(c->stride>512U||!switch_off(c,ms))return 0;
    zero(c->dma,sizeof(*c->dma));
    c->phase[0]=c->phase[1]=1;
    set(c,R_INTMS,0xffffffffU);
    set(c,R_AQA,(DEPTH-1U)<<16|(DEPTH-1U));
    set(c,R_ASQ,low(c->dma->commands[0]));set(c,R_ASQ+4U,0);
    set(c,R_ACQ,low(c->dma->answers[0]));set(c,R_ACQ+4U,0);
    set(c,R_CC,CC_ENTRIES|CC_ENABLE);
    return ready(c,1,ms);
}
static void disks_of(struct Controller* c,u32 index){
    if(!identify(c,0,1))return;
    const u8* d=c->dma->data;
    u32 spaces=le32(d+516),mdts=d[77];char model[DISK_NAME_MAX];u32 n=0;
    c->cache=d[525]&1;
    c->most=mdts&&mdts<3U?8U<<mdts:64U;
    for(u32 i=0;i<40U&&n+1U<DISK_NAME_MAX;i++){
        char ch=(char)d[24U+i];
        if(ch<' '||ch>'~'||(ch==' '&&(!n||model[n-1U]==' ')))continue;
        model[n++]=ch;
    }
    while(n&&model[n-1U]==' ')n--;
    if(!n)for(const char* s="NVMe disk";*s;)model[n++]=*s++;
    model[n]=0;
    u32 w[16]={ADMIN_FEATURES};w[10]=7;                 /* one queue in each direction; the answer does not matter */
    (void)command(c,0,w);
    u32 cq[16]={ADMIN_NEW_CQ};cq[6]=low(c->dma->answers[1]);cq[10]=(DEPTH-1U)<<16|1U;cq[11]=1;
    u32 sq[16]={ADMIN_NEW_SQ};sq[6]=low(c->dma->commands[1]);sq[10]=(DEPTH-1U)<<16|1U;sq[11]=1U<<16|1U;
    if(!command(c,0,cq)||!command(c,0,sq))return;
    for(u32 space=1;space<=spaces&&space<=NAMESPACES&&disk_count<DISKS;space++){
        if(!identify(c,space,0)){if(c->failed)return;continue;}
        u32 format=le32(d+128U+(d[26]&15U)*4U),sectors=le32(d+4)?0xffffffffU:le32(d);
        if(!sectors||(format>>16&255U)!=9U||(format&0xffffU))continue;      /* not in use, or other sectors */
        struct Disk* disk=&disks[disk_count++];
        disk->controller=c;disk->space=space;disk->location=index<<8|space;disk->sectors=sectors;disk->size=(unsigned long long)le32(d+4)<<32|le32(d);
        for(u32 i=0;i<DISK_NAME_MAX;i++)disk->name[i]=model[i];
    }
}
static void controller(const struct DriverPci* pci,u32 index){
    u32 bar=drv_pci_bar(pci,0x10);
    struct Controller* c=&controllers[index];
    c->dma=&dma_memory[index];
    if(bar<0x100000U||bar>0xffff0000U||(usize)c->dma>0xffff0000U)return;
    drv_pci_enable(pci);
    c->regs=(volatile u32*)(usize)bar;
    if(!begin(c)){c->failed=1;(void)switch_off(c,1000);return;}
    disks_of(c,index);
}
static void scan(void){
    for(u32 bus=0;bus<256U;bus++)for(u32 slot=0;slot<32U;slot++)for(u32 f=0;f<8U;f++){
        struct DriverPci pci={(u8)bus,(u8)slot,(u8)f,0,0};
        if((drv_pci_read(&pci,0)&0xffffU)==0xffffU){if(!f)break;continue;}
        if(drv_pci_read(&pci,8)>>8==0x010802U&&controller_count<CONTROLLERS)controller(&pci,controller_count++);
        if(!f&&!(drv_pci_read(&pci,12)&0x800000U))break;
    }
}
/* 1: everything written before is on the disk for good. */
int disk_flush(u32 location){
    for(u32 i=0;i<disk_count;i++)if(disks[i].location==location){
        struct Controller* c=disks[i].controller;
        u32 w[16]={NVM_FLUSH,disks[i].space};
        return c->cache?command(c,1,w):!c->failed;      /* without a cache it is there already */
    }
    return 0;
}
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]){
    if(!out||!media||!name)return -1;
    if(!scanned){scanned=1;scan();}
    if(index>=disk_count)return 0;
    struct Disk* d=&disks[index];
    zero(out,sizeof(*out));zero(media,sizeof(*media));
    out->id=DISK_ID_INVALID;out->bus=DISK_BUS_NVME;out->location=d->location;
    out->ops=(struct DiskOps){read_one,write_one,read_many,write_many,d};
    media->disk_class=STORAGE_BLOCK;media->medium=STORAGE_MEDIUM_UNKNOWN;
    media->flags=STORAGE_CAPACITY_KNOWN;media->native_sector_bytes=512;media->sectors=d->size;
    for(u32 c=0;c<DISK_NAME_MAX;c++)name[c]=d->name[c];
    return 1;
}
const struct DiskDriver* disk_driver(void){
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_NVME,"NVME.LIB",0};
    return &driver;
}
