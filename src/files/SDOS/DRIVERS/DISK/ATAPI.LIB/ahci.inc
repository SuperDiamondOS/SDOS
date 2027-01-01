/* AHCI 1.3.1: one polled, read-only slot on an ATAPI-signature port. Other
   ports, controller reset, link reset, NCQ and port multipliers are untouched. */
#define OA_POLLS 1000000U
#define OA_FATAL ((1U<<29)|(1U<<28)|(1U<<27)|(1U<<24))
#define OA_TFES (1U<<30)
struct OpticalAhciDma {
    u32 commands[256];
    u8 received[256];
    u8 table[256];
    u8 data[2048];
} __attribute__((aligned(4096)));
static struct OpticalAhciDma optical_ahci_dma[OPT_MAX];

#ifdef SDOS_AHCI_TEST
static u32 oa_read(volatile u32* base,u32 reg);
static void oa_write(volatile u32* base,u32 reg,u32 value);
#else
static u32 oa_read(volatile u32* base,u32 reg) { return base[reg/4]; }
static void oa_write(volatile u32* base,u32 reg,u32 value) { base[reg/4]=value; (void)base[reg/4]; }
#endif
static int oa_wait_clear(volatile u32* base,u32 reg,u32 mask) {
    for(u32 i=0;i<OA_POLLS;i++)if(!(oa_read(base,reg)&mask))return 1;
    return 0;
}
static int oa_stop(struct OpticalDevice* d) {
    volatile u32* p=d->ahci;
    oa_write(p,0x18,oa_read(p,0x18)&~1U);
    if(!oa_wait_clear(p,0x18,1U<<15))return 0;
    oa_write(p,0x18,oa_read(p,0x18)&~16U);
    return oa_wait_clear(p,0x18,1U<<14);
}
static void oa_start(struct OpticalDevice* d) {
    oa_write(d->ahci,0x18,oa_read(d->ahci,0x18)|16U|(1U<<24));
    oa_write(d->ahci,0x18,oa_read(d->ahci,0x18)|1U);
}
static int oa_fail(struct OpticalDevice* d,int fatal) {
    /* Even on timeout, the pinned buffers remain allocated. Never hand a DMA
       target to another owner until CR/FR are both observed stopped. */
    if(!oa_stop(d)||fatal) { d->ahci_failed=1; return 0; }
    oa_write(d->ahci,0x10,0xffffffffU);
    oa_write(d->ahci,0x30,0xffffffffU);
    if(oa_read(d->ahci,0x38)||oa_read(d->ahci,0x34)) { d->ahci_failed=1; return 0; }
    oa_start(d); return 0;
}
static int oa_command(struct OpticalDevice* d,u8 command,const u8* cdb,void* out,u32 capacity,u32* actual) {
    *actual=0;
    if(!d->ahci||d->ahci_failed||capacity>2048||(!out&&capacity))return 0;
    volatile u32* p=d->ahci;
    if((oa_read(p,0x28)&15)!=3||oa_read(p,0x38)||oa_read(p,0x34))return 0;
    if(!oa_wait_clear(p,0x20,OPT_BSY|OPT_DRQ))return oa_fail(d,1);
    struct OpticalAhciDma* dma=&optical_ahci_dma[d-optical_devices];
    opt_zero(dma->commands,32); opt_zero(dma->table,sizeof(dma->table));
    opt_zero(dma->data,sizeof(dma->data));
    dma->commands[0]=5U|(cdb?32U:0U)|(capacity?1U<<16:0U);
    dma->commands[2]=(u32)(usize)dma->table;
    dma->table[0]=0x27; dma->table[1]=0x80; dma->table[2]=command;
    dma->table[5]=(u8)capacity; dma->table[6]=(u8)(capacity>>8);
    if(cdb)opt_copy(dma->table+64,cdb,16);
    if(capacity) {
        u32* prd=(u32*)(void*)(dma->table+128);
        prd[0]=(u32)(usize)dma->data; prd[3]=capacity-1;
    }
    oa_write(p,0x10,0xffffffffU); oa_write(p,0x30,0xffffffffU);
    __sync_synchronize(); oa_write(p,0x38,1);
    for(u32 i=0;i<OA_POLLS;i++) {
        u32 status=oa_read(p,0x10);
        if(status&(OA_FATAL|OA_TFES))return oa_fail(d,(status&OA_FATAL)!=0);
        if(!(oa_read(p,0x38)&1)) {
            __sync_synchronize();
            if(oa_read(p,0x20)&(OPT_ERR|OPT_DF))return oa_fail(d,0);
            u32 received=((volatile u32*)dma->commands)[1];
            if(received>capacity)return oa_fail(d,1);
            if(received)opt_copy(out,dma->data,received);
            *actual=received; return 1;
        }
    }
    return oa_fail(d,1);
}
static int opt_ahci_identify(struct OpticalDevice* d,u16 words[256]) {
    u32 actual;
    return oa_command(d,0xa1,0,words,512,&actual)&&actual==512;
}
static int opt_ahci_packet(struct OpticalDevice* d,const u8 cdb[16],void* out,u32 capacity,u32* actual) {
    return oa_command(d,0xa0,cdb,out,capacity,actual);
}
static int oa_port(struct OpticalDevice* d,volatile u32* port) {
    struct OpticalAhciDma* dma=&optical_ahci_dma[d-optical_devices];
    usize address=(usize)dma;
    /* Both x86 kernels identity-map this range. Reject, never truncate, a
       library allocation outside the currently supported low physical DMA. */
    if(address>0xfffff000U||(address&4095U))return 0;
    if(oa_read(port,0x38)||oa_read(port,0x34))return 0;
    d->ahci=port;
    if(!oa_stop(d)) { d->ahci_failed=1; return 0; }
    opt_zero(dma,sizeof(*dma));
    oa_write(port,0x14,0);
    oa_write(port,0, (u32)(usize)dma->commands); oa_write(port,4,0);
    oa_write(port,8, (u32)(usize)dma->received); oa_write(port,12,0);
    oa_write(port,0x10,0xffffffffU); oa_write(port,0x30,0xffffffffU);
    __sync_synchronize(); oa_start(d);
    return 1;
}
static void opt_ahci_probe(u32 bus,u32 slot,u32 function) {
    u32 bar=opt_pci(bus,slot,function,0x24);
    /* AHCI ABAR is a 32-bit memory BAR. Do not infer MMIO from arbitrary BARs. */
    if(!bar||bar==0xffffffffU||(bar&15U)||bar<0x100000U||bar>0xffffe000U||(bar&1023U))return;
    u32 command=opt_pci(bus,slot,function,4);
    opt_outl(0xcf8,0x80000004U|(bus<<16)|(slot<<11)|(function<<8));
    opt_outw(0xcfc,(u16)(command|2U));
    volatile u32* hba=(volatile u32*)(usize)bar;
    u32 version=oa_read(hba,0x10),cap=oa_read(hba,0);
    if(version<0x10000U||version>0x10301U||cap==0xffffffffU)return;
    if(version>=0x10200U&&(oa_read(hba,0x24)&1)) {
        oa_write(hba,0x28,(oa_read(hba,0x28)&~8U)|2U);
        /* Firmware may still own the controller. Never force BOS/BB clear. */
        u32 i;
        for(i=0;i<OA_POLLS;i++) {
            if(!(oa_read(hba,0x28)&17U))break;
            (void)opt_inb(0x80);
        }
        if(i==OA_POLLS)return;
    }
    u32 control=oa_read(hba,4);
    if(control&1U)return; /* Never write back firmware's in-progress HBA reset. */
    u32 implemented=oa_read(hba,12),ports=(cap&31)+1;
    if(!(command&4U)) {
        /* Enabling PCI DMA is controller-wide. Do not wake an unowned ATA
           engine or an unfinished firmware command on any port. It has to be on
           before a port starts: after SEMIREBOOT it is off, and the start fails. */
        int idle=1;
        for(u32 n=0;n<ports;n++)if(implemented&(1U<<n)) {
            volatile u32* p=hba+64+n*32;
            if(oa_read(p,0x38)||oa_read(p,0x34))return;
            if(!(oa_read(p,0x18)&17U))continue;
            if(oa_read(p,0x24)!=0xeb140101U)return;
            struct OpticalDevice old={.ahci=p};
            if(!oa_stop(&old))idle=0;
        }
        if(idle) {
            opt_outl(0xcf8,0x80000004U|(bus<<16)|(slot<<11)|(function<<8));
            opt_outw(0xcfc,(u16)(command|6U));
        }
    }
    oa_write(hba,4,control|(1U<<31));
    for(u32 n=0;n<ports&&optical_count<OPT_MAX;n++) {
        if(!(implemented&(1U<<n)))continue;
        volatile u32* p=hba+64+n*32;
        if((oa_read(p,0x28)&15)!=3||oa_read(p,0x24)!=0xeb140101U)continue;
        struct OpticalDevice* d=&optical_devices[optical_count];
        opt_zero(d,sizeof(*d));
        /* Keep an initialized/quarantined slot reserved even if a later command
           fails, since its DMA memory may still be referenced by hardware. */
        if(oa_port(d,p)||d->ahci) optical_count++;
    }
}
