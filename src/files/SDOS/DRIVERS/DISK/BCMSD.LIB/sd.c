#include "disk_driver.h"
#include "bcm2835.h"
#define SD 0x20300000U
#define R(offset) bcm_read(SD+(offset))
#define W(offset,value) bcm_write(SD+(offset),(value))
static u32 capacity,rca,high_capacity;
static int ready,busy;
volatile u32 bcm_sd_stage,bcm_sd_error;
static int wait_bits(u32 reg,u32 mask,u32 value,u32 timeout) {
    u32 start=bcm_time();
    do {if((R(reg)&mask)==value)return 0;}while((u32)(bcm_time()-start)<timeout);
    bcm_sd_error=R(reg);return -1;
}
static int interrupt(u32 wanted) {
    u32 start=bcm_time();
    do {
        u32 status=R(0x30);
        if(status&0xffff8000U){bcm_sd_error=status;W(0x30,status);return -1;}
        if(status&wanted){W(0x30,wanted);return 0;}
    }while((u32)(bcm_time()-start)<2000000);
    bcm_sd_error=0xffffffff;return -1;
}
/* Response flags: R1/R6/R7 = 0x1a, R2 = 9, R3 = 2, R1b = 0x1b. */
static int command(u32 index,u32 argument,u32 flags,u32 transfer) {
    bcm_sd_stage=index;
    if(wait_bits(0x24,(flags&0x20)?3:1,0,1000000))return -1;
    W(0x30,0xffffffff);W(0x08,argument);W(0x0c,(index<<24)|(flags<<16)|transfer);
    return interrupt(1);
}
static int clock_set(u32 rate) {
    u32 source=bcm_clock(1);if(!source)return -1;
    u32 divisor=2;while(divisor<1024&&source/divisor>rate)divisor*=2;
    if(source/divisor>rate)return -1;
    u32 encoded=divisor/2;
    W(0x2c,(R(0x2c)&~4U));bcm_delay(10);
    W(0x2c,(14U<<16)|1|((encoded&255)<<8)|((encoded&0x300)>>2));
    if(wait_bits(0x2c,2,2,1000000))return -1;
    W(0x2c,R(0x2c)|4);bcm_delay(1000);return 0;
}
static int initialize(void) {
    ready=0;bcm_sd_stage=0x100;
    /* Disconnect SDHOST first, then select the EMMC/SDHCI ALT3 function. */
    for(u32 pin=48;pin<=53;pin++) {
        u32 reg=0x20200000+(pin/10)*4,shift=(pin%10)*3;
        bcm_write(reg,bcm_read(reg)&~(7U<<shift));
    }
    for(u32 pin=48;pin<=53;pin++) {
        u32 reg=0x20200000+(pin/10)*4,shift=(pin%10)*3;
        bcm_write(reg,bcm_read(reg)|(7U<<shift));
    }
    bcm_write(0x20200094,2);bcm_delay(5);bcm_write(0x2020009c,0x003e0000);
    bcm_delay(5);bcm_write(0x20200094,0);bcm_write(0x2020009c,0);
    W(0x2c,1U<<24);if(wait_bits(0x2c,7U<<24,0,1000000))return -1;
    W(0x28,0x0f00);W(0x38,0);W(0x34,0xffffffff);W(0x30,0xffffffff);
    if(clock_set(400000)||command(0,0,0,0))return -1;
    bcm_delay(2000);
    int version2=command(8,0x1aa,0x1a,0)==0;
    if(version2&&(R(0x10)&0xfff)!=0x1aa)return -1;
    if(!version2) {
        if(!(bcm_sd_error&0x10000))return -1;
        W(0x2c,R(0x2c)|(1U<<25));if(wait_bits(0x2c,1U<<25,0,1000000))return -1;
        W(0x30,0xffffffff);
    }
    u32 start=bcm_time(),ocr=0;
    do {
        if(command(55,0,0x1a,0)||command(41,0x00ff8000|(version2?1U<<30:0),2,0))return -1;
        ocr=R(0x10);if(ocr&0x80000000U)break;bcm_delay(10000);
    }while((u32)(bcm_time()-start)<3000000);
    if(!(ocr&0x80000000U))return -1;high_capacity=(ocr>>30)&1;
    if(command(2,0,9,0)||command(3,0,0x1a,0))return -1;
    rca=R(0x10)&0xffff0000U;if(!rca||(R(0x10)&0xe000))return -1;
    if(command(9,rca,9,0))return -1;
    u32 r1=R(0x14),r2=R(0x18),r3=R(0x1c);
    if(((r3>>22)&3)==1) {
        u32 size=(r1>>8)&0x3fffff;if(size==0x3fffff)return -1;
        capacity=(size+1)*1024;
    } else if(((r3>>22)&3)==0) {
        u32 size=((r2&3)<<10)|(r1>>22),mult=(r1>>7)&7,block=(r2>>8)&15;
        unsigned long long bytes=((unsigned long long)size+1)<<(mult+2+block);
        if(!bytes||bytes/512>0xffffffffU)return -1;capacity=(u32)(bytes/512);
    } else return -1;
    if(command(7,rca,0x1b,0)||interrupt(2))return -1;
    if(!high_capacity&&command(16,512,0x1a,0))return -1;
    if(clock_set(25000000))return -1;
    ready=1;bcm_sd_stage=0x200;return 0;
}
static int transfer(u32 lba,void* data,int write) {
    if(!ready||!data||busy||lba>=capacity)return 0;
    busy=1;int ok=0;
    if(wait_bits(0x24,3,0,2000000))goto end;
    W(0x04,(1U<<16)|512);
    if(command(write?24:17,high_capacity?lba:lba*512,0x3a,write?0:16))goto end;
    if(R(0x10)&0xfdffe008U)goto end;
    if(interrupt(write?16:32))goto end;
    for(u32 i=0;i<512;i+=4) {
        u8* p=(u8*)data+i;
        if(write)W(0x20,(u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24));
        else {u32 value=R(0x20);p[0]=value;p[1]=value>>8;p[2]=value>>16;p[3]=value>>24;}
    }
    if(interrupt(2))goto end;
    if(write) {
        u32 start=bcm_time();
        do {
            if(command(13,rca,0x1a,0))goto end;
            u32 status=R(0x10);if(status&0xfdffe008U)goto end;
            if((status&0x1f00)==0x900){ok=1;break;}
        }while((u32)(bcm_time()-start)<2000000);
    }else ok=1;
end:
    if(!ok) {
        W(0x2c,R(0x2c)|(3U<<25));
        if(wait_bits(0x2c,3U<<25,0,1000000))ready=0;
        W(0x30,0xffffffff);
    }
    busy=0;return ok;
}
static int read_one(void* c,u32 lba,void* p){(void)c;return transfer(lba,p,0);}
static int write_one(void* c,u32 lba,const void* p){(void)c;return transfer(lba,(void*)p,1);}
static int attach(const struct DiskBinding* b,struct DiskOps* out) {
    if(!b||!out||b->bus!=DISK_BUS_BCM2835_SD||b->location!=SD||initialize())return -1;
    *out=(struct DiskOps){read_one,write_one,0,0,0};return 0;
}
#ifdef SDOS_DISK_MODULE
const struct DiskDriver* disk_driver(void) {
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_BCM2835_SD,"BCMSD.LIB",attach};return &driver;
}
#else
int arm_block_init(u32 base) {
    struct DiskBinding b={0,DISK_BUS_BCM2835_SD,base,{0}};struct DiskOps ops;
    if(attach(&b,&ops))return -1;
    u32 id=disk_register("BCM2835-SD",ops.read,ops.write,ops.context);
    if(id==DISK_ID_INVALID)return -1;
    disk_set_identity(id,DISK_BUS_BCM2835_SD,base);return 0;
}
#endif
