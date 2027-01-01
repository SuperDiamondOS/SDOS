#include "disk_driver.h"
#include "driver_pci.h"

/* SATA hard disks and SSDs behind an AHCI controller (AHCI 1.3.1). One command at a time in
   slot 0, without interrupts. CD and DVD drives on the same controller belong to ATAPI.LIB,
   so this driver never resets the controller and only touches ports with a hard disk.
   Sectors of 512 bytes, up to 2 TiB. Whether programs may write is decided by the kernel
   (KERNEL.INI, INTERNAL_DISKS). */
#define CONTROLLERS 4U
#define DISKS 8U

/* Registers of the controller and of a port, in bytes. */
enum { H_CAP=0, H_GHC=4, H_PI=12, H_VS=16, H_CAP2=0x24, H_BOHC=0x28 };
enum { P_CLB=0, P_CLBU=4, P_FB=8, P_FBU=12, P_IS=16, P_IE=20, P_CMD=24, P_TFD=32, P_SIG=36,
       P_SSTS=40, P_SCTL=44, P_SERR=48, P_SACT=52, P_CI=56 };
#define CMD_START 1U
#define CMD_SPIN_UP 2U
#define CMD_POWER 4U
#define CMD_RECEIVE 16U
#define CMD_RECEIVING (1U<<14)
#define CMD_RUNNING (1U<<15)
#define IS_ERRORS ((1U<<30)|(1U<<29)|(1U<<28)|(1U<<27)|(1U<<26)|(1U<<24)|(1U<<23))
#define TFD_BUSY 0x88U
#define TFD_ERROR 0x21U
#define SIGNATURE_DISK 0x00000101U

#define WAIT_COMMAND 15000U         /* ms: a sleeping disk has to spin up */
#define WAIT_FLUSH 30000U

struct Dma {
    u32 commands[256];
    u8 received[256];
    u8 table[256];
    u8 data[512];
} __attribute__((aligned(4096)));
struct Disk {
    int used, failed, lba48, flush;
    volatile u32* port;
    struct Dma* dma;
    u32 location, sectors;              /* sectors: those that can be used, size: all */
    unsigned long long size;
    char name[DISK_NAME_MAX];
};
static struct Dma dma_memory[DISKS];
static struct Disk disks[DISKS];
static u32 disk_count;
static int scanned;

static void zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
static u32 get(volatile u32* base,u32 reg){return base[reg/4U];}
static void set(volatile u32* base,u32 reg,u32 value){base[reg/4U]=value;(void)base[reg/4U];}

/* Waits until the bits of mask have this value. Quick looks first: most commands end soon. */
static int wait(volatile u32* base,u32 reg,u32 mask,u32 value,u32 ms){
    for(u32 i=0;i<20000U;i++){if((get(base,reg)&mask)==value)return 1;__asm__ volatile("pause");}
    for(u32 i=0;i<ms*10U;i++){if((get(base,reg)&mask)==value)return 1;drv_delay_us(100);}
    return 0;
}
static int stop(volatile u32* p){
    set(p,P_CMD,get(p,P_CMD)&~CMD_START);
    if(!wait(p,P_CMD,CMD_RUNNING,0,500))return 0;
    set(p,P_CMD,get(p,P_CMD)&~CMD_RECEIVE);
    return wait(p,P_CMD,CMD_RECEIVING,0,500);
}
static int start(volatile u32* p){
    set(p,P_SERR,0xffffffffU);set(p,P_IS,0xffffffffU);
    set(p,P_CMD,get(p,P_CMD)|CMD_RECEIVE);
    if(!wait(p,P_TFD,TFD_BUSY,0,WAIT_COMMAND))return 0;
    set(p,P_CMD,get(p,P_CMD)|CMD_START);
    return 1;
}
/* After an error: the engine off and on, and a new connection if the disk still hangs. */
static int recover(struct Disk* d){
    volatile u32* p=d->port;
    if(!stop(p)){d->failed=1;return 0;}             /* it may still write to our memory */
    if((get(p,P_TFD)&TFD_BUSY)||(get(p,P_SSTS)&15U)!=3U){
        set(p,P_SCTL,(get(p,P_SCTL)&~15U)|1U);drv_delay_us(2000);
        set(p,P_SCTL,get(p,P_SCTL)&~15U);
        if(!wait(p,P_SSTS,15U,3U,1000)){d->failed=1;return 0;}
    }
    if(!start(p)){(void)stop(p);d->failed=1;return 0;}
    return 1;
}
/* One ATA command. bytes of data at address, which the controller reads or writes itself. */
static int command(struct Disk* d,u8 code,u32 lba,u32 count,u32 address,u32 bytes,int write,u32 ms){
    volatile u32* p=d->port;struct Dma* m=d->dma;
    if(d->failed||(get(p,P_SSTS)&15U)!=3U||get(p,P_CI)||get(p,P_SACT))return 0;
    if(!wait(p,P_TFD,TFD_BUSY,0,ms)){(void)recover(d);return 0;}
    zero(m->commands,32);zero(m->table,sizeof(m->table));
    m->commands[0]=5U|(write?64U:0U)|(bytes?1U<<16:0U);
    m->commands[2]=(u32)(usize)m->table;
    u8* f=m->table;
    f[0]=0x27;f[1]=0x80;f[2]=code;
    f[4]=(u8)lba;f[5]=(u8)(lba>>8);f[6]=(u8)(lba>>16);
    f[7]=(u8)(0x40U|(d->lba48?0U:lba>>24&15U));
    if(d->lba48)f[8]=(u8)(lba>>24);
    f[12]=(u8)count;if(d->lba48)f[13]=(u8)(count>>8);
    if(bytes){u32* piece=(u32*)(void*)(m->table+128);piece[0]=address;piece[3]=bytes-1U;}
    set(p,P_IS,0xffffffffU);set(p,P_SERR,0xffffffffU);
    __sync_synchronize();
    set(p,P_CI,1);
    for(u32 i=0;;i++){
        if(get(p,P_IS)&IS_ERRORS)break;
        if(!(get(p,P_CI)&1U)){
            __sync_synchronize();
            if((get(p,P_TFD)&TFD_ERROR)||(get(p,P_IS)&IS_ERRORS))break;
            return !bytes||((volatile u32*)m->commands)[1]==bytes;
        }
        if(i>=20000U+ms*10U)break;
        if(i<20000U)__asm__ volatile("pause");else drv_delay_us(100);
    }
    (void)recover(d);return 0;
}
static int transfer(void* context,u32 lba,u32 count,void* data,int write){
    struct Disk* d=context;usize address=(usize)data;u32 bytes=count*512U;
    /* The disk layer gives its own buffer, which is where the controller sees it. */
    if(!d||!data||!count||count>DISK_BATCH_SECTORS||lba>=d->sectors||count>d->sectors-lba||
       (address&1U)||address>0xffffffffU-bytes)return 0;
    u8 code=d->lba48?(write?0x35:0x25):(write?0xca:0xc8);
    return command(d,code,lba,count,(u32)address,bytes,write,WAIT_COMMAND);
}
static int read_one(void* d,u32 lba,void* out){return transfer(d,lba,1,out,0);}
static int write_one(void* d,u32 lba,const void* in){return transfer(d,lba,1,(void*)in,1);}
static int read_many(void* d,u32 lba,u32 n,void* out){return transfer(d,lba,n,out,0);}
static int write_many(void* d,u32 lba,u32 n,const void* in){return transfer(d,lba,n,(void*)in,1);}

static int identify(struct Disk* d){
    const u16* w=(const u16*)(const void*)d->dma->data;
    zero(d->dma->data,512);
    if(!command(d,0xec,0,0,(u32)(usize)d->dma->data,512,0,WAIT_COMMAND))return 0;
    if((w[0]&0x8000U)||!(w[49]&0x200U))return 0;                                /* not a disk, or no LBA */
    if((w[106]&0xd000U)==0x5000U&&((u32)w[118]<<16|w[117])>256U)return 0;       /* larger sectors */
    u32 sectors=(u32)w[61]<<16|w[60];
    d->lba48=(w[83]&0xc400U)==0x4400U;
    if(d->lba48)sectors=w[102]||w[103]?0xffffffffU:(u32)w[101]<<16|w[100];
    d->flush=d->lba48&&(w[83]&0x2000U)?0xea:0xe7;
    d->sectors=sectors;
    d->size=d->lba48?(unsigned long long)((u32)w[103]<<16|w[102])<<32|((u32)w[101]<<16|w[100]):sectors;
    u32 n=0;                                                                    /* the model, as far as it fits */
    for(u32 i=0;i<40U&&n+1U<DISK_NAME_MAX;i++){
        char c=(char)(i&1U?w[27U+i/2U]:w[27U+i/2U]>>8);
        if(c<' '||c>'~'||(c==' '&&(!n||d->name[n-1U]==' ')))continue;
        d->name[n++]=c;
    }
    while(n&&d->name[n-1U]==' ')n--;
    if(!n)for(const char* s="SATA disk";*s;)d->name[n++]=*s++;
    d->name[n]=0;
    return sectors!=0;
}
static void port(volatile u32* p,u32 location){
    if((get(p,P_SSTS)&15U)!=3U){                    /* asleep, or nothing there */
        if((get(p,P_CMD)&(CMD_SPIN_UP|CMD_POWER))==(CMD_SPIN_UP|CMD_POWER))return;
        set(p,P_CMD,get(p,P_CMD)|CMD_SPIN_UP|CMD_POWER);
        if(!wait(p,P_SSTS,15U,3U,30))return;
        (void)wait(p,P_TFD,TFD_BUSY,0,WAIT_COMMAND);
    }
    if(get(p,P_SIG)!=SIGNATURE_DISK||disk_count==DISKS||get(p,P_CI)||get(p,P_SACT))return;
    struct Disk* d=&disks[disk_count];
    zero(d,sizeof(*d));
    d->port=p;d->dma=&dma_memory[disk_count];d->location=location;
    if((usize)d->dma>0xffffe000U||!stop(p))return;
    disk_count++;                                   /* the controller knows our memory from now on */
    zero(d->dma,sizeof(*d->dma));
    set(p,P_IE,0);
    set(p,P_CLB,(u32)(usize)d->dma->commands);set(p,P_CLBU,0);
    set(p,P_FB,(u32)(usize)d->dma->received);set(p,P_FBU,0);
    if(!start(p)){(void)stop(p);d->failed=1;return;}
    d->used=identify(d);
}
static void controller(const struct DriverPci* pci,u32 index){
    u32 bar=drv_pci_bar(pci,0x24),before=drv_pci_read(pci,4);
    if(bar<0x100000U||bar>0xffffe000U)return;
    drv_pci_write16(pci,4,(u16)(before|2U));
    volatile u32* h=(volatile u32*)(usize)bar;
    u32 version=get(h,H_VS);
    if(version<0x905U||version==0xffffffffU||(get(h,H_GHC)&1U))return;
    if(version>=0x10200U&&(get(h,H_CAP2)&1U)){      /* the firmware hands it over */
        set(h,H_BOHC,(get(h,H_BOHC)&~8U)|2U);
        if(!wait(h,H_BOHC,17U,0,2000))return;
    }
    set(h,H_GHC,(get(h,H_GHC)|1U<<31)&~2U);         /* AHCI mode, no interrupts */
    u32 have=get(h,H_PI),ports=(get(h,H_CAP)&31U)+1U;
    if(!(before&4U)){
        /* Nobody used the controller since it was switched on: no engine may run on old addresses. */
        for(u32 n=0;n<ports;n++)if((have&1U<<n)&&(get(h+64U+n*32U,P_CMD)&(CMD_START|CMD_RECEIVE))&&!stop(h+64U+n*32U))return;
    }
    drv_pci_enable(pci);
    for(u32 n=0;n<ports;n++)if(have&1U<<n)port(h+64U+n*32U,index<<8|n);
}
static void scan(void){
    u32 found=0;
    for(u32 bus=0;bus<256U;bus++)for(u32 slot=0;slot<32U;slot++)for(u32 f=0;f<8U;f++){
        struct DriverPci pci={(u8)bus,(u8)slot,(u8)f,0,0};
        if((drv_pci_read(&pci,0)&0xffffU)==0xffffU){if(!f)break;continue;}
        if(drv_pci_read(&pci,8)>>8==0x010601U&&found<CONTROLLERS)controller(&pci,found++);
        if(!f&&!(drv_pci_read(&pci,12)&0x800000U))break;
    }
}
static struct Disk* find(u32 location){
    for(u32 i=0;i<disk_count;i++)if(disks[i].used&&disks[i].location==location)return &disks[i];
    return 0;
}
/* 1: everything written before is on the disk for good. */
int disk_flush(u32 location){
    struct Disk* d=find(location);
    return d&&command(d,(u8)d->flush,0,0,0,0,0,WAIT_FLUSH);
}
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]){
    if(!out||!media||!name)return -1;
    if(!scanned){scanned=1;scan();}
    for(u32 i=0;i<disk_count;i++){
        struct Disk* d=&disks[i];
        if(!d->used||index--)continue;
        zero(out,sizeof(*out));zero(media,sizeof(*media));
        out->id=DISK_ID_INVALID;out->bus=DISK_BUS_AHCI;out->location=d->location;
        out->ops=(struct DiskOps){read_one,write_one,read_many,write_many,d};
        media->disk_class=STORAGE_BLOCK;media->medium=STORAGE_MEDIUM_UNKNOWN;
        media->flags=STORAGE_CAPACITY_KNOWN;media->native_sector_bytes=512;media->sectors=d->size;
        for(u32 c=0;c<DISK_NAME_MAX;c++)name[c]=d->name[c];
        return 1;
    }
    return 0;
}
const struct DiskDriver* disk_driver(void){
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_AHCI,"AHCI.LIB",0};
    return &driver;
}
