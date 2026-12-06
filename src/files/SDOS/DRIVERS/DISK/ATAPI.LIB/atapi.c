#include "disk.h"
#include "disk_driver.h"
#include "optical.h"

#define OPT_MAX 8U
#define OPT_POLLS 500000U
#define OPT_BSY 0x80U
#define OPT_DRQ 8U
#define OPT_ERR 1U
#define OPT_DF 0x20U

struct OpticalDevice {
    u16 io, control;
    u8 slave, present, packet_size;
    u32 cached_lba, cache_valid;
    volatile u32* ahci;
    u32 ahci_failed;
    struct OpticalInfo info;
    u8 block[OPTICAL_NATIVE_SECTOR] __attribute__((aligned(16)));
};
static struct OpticalDevice optical_devices[OPT_MAX];
static u32 optical_count;
static int optical_scanned;
static int opt_ahci_identify(struct OpticalDevice*,u16 words[256]);
static int opt_ahci_packet(struct OpticalDevice*,const u8 cdb[16],void*,u32,u32*);

#ifdef SDOS_OPTICAL_TEST
#include "optical_io_mock.h"
#else
static u8 opt_inb(u16 port) { u8 v; __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port)); return v; }
static u16 opt_inw(u16 port) { u16 v; __asm__ volatile("inw %1,%0":"=a"(v):"Nd"(port)); return v; }
static u32 opt_inl(u16 port) { u32 v; __asm__ volatile("inl %1,%0":"=a"(v):"Nd"(port)); return v; }
static void opt_outb(u16 port,u8 v) { __asm__ volatile("outb %0,%1"::"a"(v),"Nd"(port)); }
static void opt_outw(u16 port,u16 v) { __asm__ volatile("outw %0,%1"::"a"(v),"Nd"(port)); }
static void opt_outl(u16 port,u32 v) { __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(port)); }
#endif
static void opt_zero(void* p, u32 n) { u8* b=p; while(n--) *b++=0; }
static void opt_copy(void* d,const void* s,u32 n) { u8* a=d; const u8* b=s; while(n--) *a++=*b++; }
static u32 opt_be32(const u8* b) { return ((u32)b[0]<<24)|((u32)b[1]<<16)|((u32)b[2]<<8)|b[3]; }
static void opt_delay(struct OpticalDevice* d) { for(u32 i=0;i<4;i++) (void)opt_inb(d->control); }
static int opt_idle(struct OpticalDevice* d,u8* result) {
    for(u32 i=0;i<OPT_POLLS;i++) {
        u8 s=opt_inb(d->io+7);
        /* ATAPI need not assert DRDY: status zero alone is not absence.
           IDENTIFY/PACKET DRQ and reason checks distinguish missing hardware. */
        if(s==255) return 0;
        if(!(s&OPT_BSY)) { *result=s; return 1; }
    }
    return 0;
}
static int opt_select(struct OpticalDevice* d) {
    u8 s;
    opt_outb(d->io+6,(u8)(0xA0|d->slave)); opt_delay(d);
    return opt_idle(d,&s)&&!(s&OPT_DRQ);
}
static int opt_identify(struct OpticalDevice* d) {
    u16 words[256]; u8 s;
    if(d->ahci) {
        if(!opt_ahci_identify(d,words))return 0;
    } else {
    if(!opt_select(d)) return 0;
    opt_outb(d->control,2); /* Native polled transport: no unhandled IDE IRQs. */
    /* A1 aborts on ATA disks and leaves ERR sticky for their existing driver.
       EC succeeds on ATA: drain its response and leave the disk idle. Only
       a fresh ATAPI abort signature permits IDENTIFY PACKET below. */
    for(u32 i=2;i<=5;i++) opt_outb(d->io+i,0);
    opt_outb(d->io+7,0xEC); opt_delay(d);
    if(!opt_idle(d,&s)||(s&OPT_DF))return 0;
    if(!(s&OPT_ERR)) {
        if(s&OPT_DRQ) {
            for(u32 i=0;i<256;i++)(void)opt_inw(d->io);
            opt_delay(d);
            (void)opt_idle(d,&s);
        }
        return 0;
    }
    if(s&OPT_DRQ)return 0;
    u8 mid=opt_inb(d->io+4),high=opt_inb(d->io+5);
    if(!((mid==0x14&&high==0xeb)||(mid==0x69&&high==0x96)))return 0;
    opt_outb(d->io+7,0xA1); opt_delay(d);
    if(!opt_idle(d,&s)||(s&(OPT_ERR|OPT_DF))||!(s&OPT_DRQ)) return 0;
    for(u32 i=0;i<256;i++) words[i]=opt_inw(d->io);
    opt_delay(d);
    if(!opt_idle(d,&s)||(s&(OPT_DRQ|OPT_ERR|OPT_DF))) return 0;
    }
    if((words[0]&0xc000)!=0x8000||((words[0]>>8)&31)!=5||(words[0]&3)>1) return 0;
    d->packet_size=(words[0]&3)?16:12;
    for(u32 i=0;i<20;i++) {
        d->info.model[i*2]=(char)(words[27+i]>>8);
        d->info.model[i*2+1]=(char)words[27+i];
    }
    d->info.model[40]=0;
    for(u32 i=40;i&&d->info.model[i-1]==' ';i--) d->info.model[i-1]=0;
    d->present=1; d->info.size=sizeof(d->info);
    d->info.read_only=1; d->info.native_sector_size=OPTICAL_NATIVE_SECTOR;
    return 1;
}
/* Only device-to-host packet commands. A bounded global phase/byte budget
   prevents a broken device from trapping boot in endless DRQ phases. */
static int opt_packet(struct OpticalDevice* d,const u8 cdb[16],void* out,u32 capacity,u32* actual) {
    u8 s; u32 used=0; u8* bytes=out;
    *actual=0;
    if(!d->present||capacity>OPTICAL_NATIVE_SECTOR||(!out&&capacity)) return 0;
    if(d->ahci)return opt_ahci_packet(d,cdb,out,capacity,actual);
    if(!opt_select(d))return 0;
    opt_outb(d->io+1,0); opt_outb(d->io+2,0);
    opt_outb(d->io+4,0); opt_outb(d->io+5,8);
    opt_outb(d->io+7,0xA0); opt_delay(d);
    if(!opt_idle(d,&s)||(s&(OPT_ERR|OPT_DF))||!(s&OPT_DRQ)||(opt_inb(d->io+2)&3)!=1) return 0;
    for(u32 i=0;i<d->packet_size;i+=2) opt_outw(d->io,(u16)(cdb[i]|((u16)cdb[i+1]<<8)));
    for(u32 phase=0;phase<32;phase++) {
        opt_delay(d);
        if(!opt_idle(d,&s)||(s&(OPT_ERR|OPT_DF))) return 0;
        u8 reason=opt_inb(d->io+2)&3;
        if(!(s&OPT_DRQ)) { *actual=used; return reason==3; }
        if(reason!=2) return 0;
        u32 n=opt_inb(d->io+4)|((u32)opt_inb(d->io+5)<<8);
        if(!n||n>OPTICAL_NATIVE_SECTOR||n>capacity-used) return 0;
        for(u32 i=0;i<n;i+=2) {
            u16 w=opt_inw(d->io); bytes[used+i]=(u8)w;
            if(i+1<n) bytes[used+i+1]=(u8)(w>>8);
        }
        used+=n;
    }
    return 0;
}
static void opt_sense(struct OpticalDevice* d) {
    u8 cdb[16]={3,0,0,0,18},sense[18]; u32 n=0;
    d->info.sense_key=0xffffffffU; d->info.asc=d->info.ascq=0;
    d->cache_valid=0;
    if(opt_packet(d,cdb,sense,sizeof(sense),&n)&&n>=14&&(sense[0]&0x7e)==0x70) {
        d->info.sense_key=sense[2]&15; d->info.asc=sense[12]; d->info.ascq=sense[13];
    }
    d->info.media_present=0; d->info.sector_count=0;
}
static int opt_ready(struct OpticalDevice* d) {
    u8 cdb[16]={0}; u32 n;
    for(u32 retry=0;retry<2;retry++) {
        if(opt_packet(d,cdb,0,0,&n)) return 1;
        opt_sense(d);
        if(d->info.sense_key!=6) break; /* Retry one unit-attention, never spin for media. */
    }
    return 0;
}
static int opt_capacity(struct OpticalDevice* d) {
    u8 cdb[16]={0x25},data[8]; u32 n;
    if(!opt_ready(d)) return 0;
    if(!opt_packet(d,cdb,data,8,&n)||n!=8) { opt_sense(d); return 0; }
    u32 last=opt_be32(data),size=opt_be32(data+4);
    if(size!=OPTICAL_NATIVE_SECTOR||last>=0x3fffffffU) return 0;
    d->info.native_sector_size=size; d->info.sector_count=(last+1)*4;
    d->info.media_present=1; d->info.sense_key=d->info.asc=d->info.ascq=0;
    d->cache_valid=0;
    /* MMC GET CONFIGURATION current profile distinguishes loaded CD/DVD/BD.
       Older drives may reject this optional query; capacity remains valid. */
    u8 profile_cmd[16]={0x46,0,0,0,0,0,0,0,8};
    d->info.profile=0; d->info.medium=STORAGE_MEDIUM_UNKNOWN;
    if(opt_packet(d,profile_cmd,data,8,&n)&&n==8) {
        u32 profile=((u32)data[6]<<8)|data[7]; d->info.profile=profile;
        if(profile>=8&&profile<=0x0a)d->info.medium=STORAGE_MEDIUM_CDROM;
        else if((profile>=0x10&&profile<=0x1b)||profile==0x2a||profile==0x2b)d->info.medium=STORAGE_MEDIUM_DVD;
        else if(profile>=0x40&&profile<=0x43)d->info.medium=STORAGE_MEDIUM_BLURAY;
    }
    return 1;
}
static int opt_read_many(void* context,u32 lba,u32 count,void* out) {
    struct OpticalDevice* d=context; u8* p=out;
    if(!d||!out||!count||count>DISK_BATCH_SECTORS) return 0;
    if(!opt_ready(d)||(!d->info.media_present&&!opt_capacity(d))) return 0;
    if(lba>=d->info.sector_count||count>d->info.sector_count-lba) return 0;
    while(count) {
        u32 native=lba/4,skip=lba%4,n=4-skip,actual;
        u8 cdb[16]={0x28};
        cdb[2]=(u8)(native>>24); cdb[3]=(u8)(native>>16);
        cdb[4]=(u8)(native>>8); cdb[5]=(u8)native; cdb[8]=1;
        if(!d->cache_valid||d->cached_lba!=native) {
            d->cache_valid=0;
            if(!opt_packet(d,cdb,d->block,sizeof(d->block),&actual)||actual!=sizeof(d->block)) {
                opt_sense(d); return 0;
            }
            d->cached_lba=native; d->cache_valid=1;
        }
        if(n>count)n=count;
        opt_copy(p,d->block+skip*512,n*512); p+=n*512; lba+=n; count-=n;
    }
    return 1;
}
static int opt_read(void* d,u32 lba,void* out) { return opt_read_many(d,lba,1,out); }
static u32 opt_pci(u32 b,u32 s,u32 f,u32 reg) {
    opt_outl(0xcf8,0x80000000U|(b<<16)|(s<<11)|(f<<8)|(reg&252)); return opt_inl(0xcfc);
}
#include "ahci.inc"
static void opt_channel(u16 io,u16 control) {
    if(!io||!control||optical_count+2>OPT_MAX)return;
    for(u32 i=0;i<optical_count;i++) if(optical_devices[i].io==io)return;
    for(u32 s=0;s<2;s++) {
        struct OpticalDevice* d=&optical_devices[optical_count++];
        opt_zero(d,sizeof(*d)); d->io=io; d->control=control; d->slave=(u8)(s<<4);
    }
}
static void opt_scan(void) {
    if(optical_scanned)return;
    optical_scanned=1;
    opt_channel(0x1f0,0x3f6); opt_channel(0x170,0x376);
    for(u32 b=0;b<256;b++)for(u32 s=0;s<32;s++) {
        if((opt_pci(b,s,0,0)&65535)==65535)continue;
        u32 functions=(opt_pci(b,s,0,12)&0x800000)?8:1;
        for(u32 f=0;f<functions;f++) {
            u32 cls=opt_pci(b,s,f,8);
            if((cls>>8)==0x010601U) { opt_ahci_probe(b,s,f); continue; }
            if((cls>>16)!=0x0101||(opt_pci(b,s,f,4)&1)==0)continue;
            u32 pi=(cls>>8)&255;
            for(u32 ch=0;ch<2;ch++) if(pi&(1U<<(ch*2))) {
                u32 a=opt_pci(b,s,f,16+ch*8),c=opt_pci(b,s,f,20+ch*8);
                if((a&1)&&(c&1)&&(a&0xffff0000U)==0&&(c&0xffff0000U)==0)
                    opt_channel((u16)(a&0xfffc),(u16)((c&0xfffc)+2));
            }
        }
    }
    for(u32 i=0;i<optical_count;i++) if(opt_identify(&optical_devices[i])) (void)opt_capacity(&optical_devices[i]);
}
int optical_info(u32 location,struct OpticalInfo* out) {
    opt_scan();
    if(!out||out->size<sizeof(*out)||location>=optical_count||!optical_devices[location].present)return 0;
    struct OpticalDevice* d=&optical_devices[location];
    (void)opt_capacity(d); *out=d->info; return 1;
}
int disk_media(u32 location,struct DiskMedia* out) {
    struct OpticalInfo info={.size=sizeof(info)};
    if(!out||!optical_info(location,&info))return 0;
    *out=(struct DiskMedia){STORAGE_REMOVABLE,info.medium,
        STORAGE_READ_ONLY|(info.media_present?STORAGE_CAPACITY_KNOWN:STORAGE_NO_MEDIA),
        OPTICAL_NATIVE_SECTOR,info.sector_count};
    return 1;
}
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]) {
    if(!out||!media||!name)return -1;
    opt_scan();
    for(u32 i=0;i<optical_count;i++) if(optical_devices[i].present) {
        if(index) { index--;continue; }
        *out=(struct DiskBinding){DISK_ID_INVALID,OPTICAL_BUS_ATAPI,i,
            {opt_read,0,opt_read_many,0,&optical_devices[i]}};
        struct OpticalInfo* info=&optical_devices[i].info;
        *media=(struct DiskMedia){STORAGE_REMOVABLE,info->medium,
            STORAGE_READ_ONLY|(info->media_present?STORAGE_CAPACITY_KNOWN:STORAGE_NO_MEDIA),
            OPTICAL_NATIVE_SECTOR,info->sector_count};
        opt_zero(name,DISK_NAME_MAX);opt_copy(name,"ATAPI",5);name[5]=(char)('0'+i);
        return 1;
    }
    return 0;
}
static int optical_attach(const struct DiskBinding* b,struct DiskOps* out) {
    if(!b||!out||b->bus!=OPTICAL_BUS_ATAPI)return -1;
    opt_scan();
    if(b->location>=optical_count||!optical_devices[b->location].present)return -1;
    *out=(struct DiskOps){opt_read,0,opt_read_many,0,&optical_devices[b->location]}; return 0;
}
const struct DiskDriver* disk_driver(void) {
    static const struct DiskDriver driver={DISK_DRIVER_ABI,OPTICAL_BUS_ATAPI,"ATAPI.LIB",optical_attach};
    return &driver;
}
