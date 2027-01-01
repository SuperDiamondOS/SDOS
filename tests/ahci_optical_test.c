#include <assert.h>
#include <stdio.h>
#include <string.h>
#define SDOS_OPTICAL_TEST
#define SDOS_AHCI_TEST
#define SDOS_DISK_MODULE
#include "../src/files/SDOS/DRIVERS/DISK/ATAPI.LIB/atapi.c"

static u32 hba[2048] __attribute__((aligned(4096)));
static u32 config[64],pci_address,writes_to_disk,packets;
static int no_media,stuck,broken_dma,overflow,stuck_cr;
static u8 opt_inb(u16 port) { (void)port;return 255; }
static u16 opt_inw(u16 port) { (void)port;return 65535; }
static u32 opt_inl(u16 port) { assert(port==0xcfc);return config[(pci_address&255)/4]; }
static void opt_outb(u16 port,u8 value) { (void)port;(void)value;assert(!"PIO used for SATA"); }
static void opt_outw(u16 port,u16 value) { assert(port==0xcfc&&(pci_address&255)==4);config[1]=(config[1]&0xffff0000U)|value; }
static void opt_outl(u16 port,u32 value) { assert(port==0xcf8);pci_address=value; }
static u32 oa_read(volatile u32* base,u32 reg) { return base[reg/4]; }
static void command_run(volatile u32* port) {
    assert(config[1]&4);
    struct OpticalAhciDma* dma=&optical_ahci_dma[0];
    assert(port[0]==(u32)(usize)dma->commands&&port[1]==0&&port[2]==(u32)(usize)dma->received);
    assert(dma->commands[2]==(u32)(usize)dma->table&&dma->commands[3]==0);
    assert((dma->commands[0]&31)==5&&!(dma->commands[0]&64));
    assert(dma->table[0]==0x27&&dma->table[1]==0x80);packets++;
    if(stuck)return;
    if(broken_dma) { port[0x10/4]|=1U<<29;return; }
    u32 size=0;
    port[0x20/4]=0x40;
    if(dma->table[2]==0xa1) {
        assert(!(dma->commands[0]&32));
        u16* words=(u16*)(void*)dma->data; words[0]=0x8580; size=512;
    } else {
        assert(dma->table[2]==0xa0&&(dma->commands[0]&32));
        const u8* cdb=dma->table+64;
        switch(cdb[0]) {
        case 0:
            if(no_media) { port[0x10/4]|=1U<<30;port[0x20/4]=0x41;return; }
            break;
        case 3: size=18;dma->data[0]=0x70;dma->data[2]=2;dma->data[12]=0x3a;break;
        case 0x25: size=8;dma->data[3]=63;dma->data[6]=8;break;
        case 0x46: size=8;dma->data[7]=0x10;break;
        case 0x28: {
            size=2048;u32 lba=opt_be32(cdb+2);assert(lba<64&&cdb[8]==1);
            for(u32 i=0;i<size;i++)dma->data[i]=(u8)((lba*2048+i)*17+3);
            break;
        }
        default:assert(!"unapproved SATA packet command");
        }
    }
    if(size) {
        u32* prd=(u32*)(void*)(dma->table+128);
        assert((dma->commands[0]>>16)==1&&prd[0]==(u32)(usize)dma->data&&prd[1]==0&&prd[2]==0);
        assert(prd[3]+1>=size&&prd[3]<2048);
    }
    dma->commands[1]=overflow?4096:size;
    port[0x38/4]=0;
}
static void oa_write(volatile u32* base,u32 reg,u32 value) {
    if(base==hba) { base[reg/4]=value;return; }
    if(base==hba+64+32)writes_to_disk++;
    if(reg==0x10||reg==0x30) { base[reg/4]&=~value;return; }
    if(reg==0x18) {
        assert(!(value&1)||(config[1]&4)||stuck_cr);   /* a port starts only with PCI DMA on */
        base[reg/4]=value;
        if(!(value&1)&&!stuck_cr) { base[reg/4]&=~(1U<<15);base[0x38/4]=0; }
        if(!(value&16))base[reg/4]&=~(1U<<14);
        return;
    }
    base[reg/4]=value;
    if(reg==0x38&&value)command_run(base);
}
static void setup(void) {
    memset(hba,0,sizeof(hba));memset(config,0,sizeof(config));
    memset(optical_devices,0,sizeof(optical_devices));optical_count=0;
    no_media=stuck=broken_dma=overflow=stuck_cr=0;writes_to_disk=0;
    config[9]=(u32)(usize)hba;hba[0]=5;hba[0x10/4]=0x10300;hba[12/4]=3;
    hba[64+0x24/4]=0xeb140101;hba[64+0x28/4]=0x103;
    hba[96+0x24/4]=0x00000101;hba[96+0x28/4]=0x103;
}
static struct OpticalDevice* ready(void) {
    setup();opt_ahci_probe(0,5,0);assert(optical_count==1&&!writes_to_disk);
    struct OpticalDevice* d=&optical_devices[0];assert(opt_identify(d)&&opt_capacity(d));
    assert(d->info.media_present&&d->info.sector_count==256&&d->info.medium==STORAGE_MEDIUM_DVD);
    return d;
}
int main(void) {
    struct OpticalDevice* d=ready();u8 out[2050];memset(out,0xcc,sizeof(out));
    assert(opt_read_many(d,3,4,out+1));assert(out[0]==0xcc&&out[2049]==0xcc);
    for(u32 i=0;i<2048;i++)assert(out[i+1]==(u8)((1536+i)*17+3));
    no_media=1;assert(!opt_capacity(d)&&!d->info.media_present&&d->info.asc==0x3a&&!d->ahci_failed);
    no_media=0;assert(opt_capacity(d));
    d=ready();stuck=1;assert(!opt_read(d,0,out)&&d->ahci_failed);u32 calls=packets;
    assert(!opt_read(d,0,out)&&packets==calls);
    d=ready();broken_dma=1;assert(!opt_read(d,0,out)&&d->ahci_failed);
    d=ready();overflow=1;assert(!opt_read(d,0,out)&&d->ahci_failed);
    setup();hba[64+0x38/4]=1;opt_ahci_probe(0,5,0);assert(!optical_count&&hba[64+0x38/4]==1);
    setup();hba[0x24/4]=1;hba[0x28/4]=17;opt_ahci_probe(0,5,0);assert(!optical_count&&!writes_to_disk);
    setup();hba[1]=1;opt_ahci_probe(0,5,0);assert(!optical_count&&hba[1]==1&&!writes_to_disk);
    setup();hba[96+0x18/4]=17;opt_ahci_probe(0,5,0);
    assert(!optical_count&&!(config[1]&4)&&!writes_to_disk);
    setup();stuck_cr=1;hba[64+0x18/4]=(1U<<15)|1;opt_ahci_probe(0,5,0);
    assert(optical_count==1&&optical_devices[0].ahci_failed&&!opt_identify(&optical_devices[0]));
    assert(!writes_to_disk);
    puts("PASS AHCI packets/DMA bounds, media/sense, timeout quarantine, BIOS ownership, busy engine, ATA port untouched");
}
