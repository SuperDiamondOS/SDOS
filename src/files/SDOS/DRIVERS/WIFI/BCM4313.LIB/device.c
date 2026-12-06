/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wifi_driver.h"
#include "driver_pci.h"
#include "ucode.h"

static void clear(void* p,usize n) {u8* b=p;while(n--)*b++=0;}
static int stage(struct WifiInfo* i,const char* message,int result) {
    usize n=0;while(message[n] && n+1<sizeof(i->stage)){i->stage[n]=message[n];n++;}i->stage[n]=0;return result;
}
static u32 mmio32(u32 base,u32 offset) {return *(volatile u32*)(usize)(base+offset);}
static int select_window(const struct DriverPci* pci,u32 address) {
    drv_pci_write(pci,0x80,address);
    return drv_pci_read(pci,0x80)==address;
}

u32 bcm4313_api(void) {return WIFI_DRIVER_ABI;}
int bcm4313_probe(struct WifiInfo* info,usize size) {
    struct DriverPci pci={0};int found=0,result=-1;
    if(!info || size<sizeof(*info))return -1;
    clear(info,sizeof(*info));info->size=sizeof(*info);
    info->capabilities=WIFI_CAP_DIAGNOSTICS|WIFI_CAP_FIRMWARE_CHECK|WIFI_CAP_FIRMWARE_TEST|WIFI_CAP_SCAN|WIFI_CAP_CONNECT;
    for(u32 bus=0;bus<256 && !found;bus++)for(u32 slot=0;slot<32 && !found;slot++) {
        pci.bus=(u8)bus;pci.slot=(u8)slot;pci.function=0;
        if((drv_pci_read(&pci,0)&0xffff)==0xffff)continue;
        u32 functions=(drv_pci_read(&pci,0x0c)&0x800000U)?8:1;
        for(u32 f=0;f<functions;f++) {
            pci.function=(u8)f;
            if(drv_pci_read(&pci,0)==0x472714e4U){found=1;break;}
        }
    }
    if(!found)return stage(info,"BCM4313 PCI 14e4:4727 not found",0);
    info->detected=1;info->bus=pci.bus;info->slot=pci.slot;info->function=pci.function;
    info->revision=drv_pci_read(&pci,8)&0xff;info->subsystem=drv_pci_read(&pci,0x2c);
    info->bar=drv_pci_bar(&pci,0x10);
    u8 pm=drv_pci_cap(&pci,1);
    info->power_state=pm?(drv_pci_read(&pci,(u8)(pm+4))&3):0;
    if(info->power_state)return stage(info,"Controller is not in D0; read-only probe did not change power state",-2);
    if(info->bar<0x100000U || info->bar>0xffffbfffU)return stage(info,"Missing or unsupported PCI BAR0",-3);
    u16 command=(u16)drv_pci_read(&pci,4);
    u32 saved_window=drv_pci_read(&pci,0x80);
    /* Only enable memory decoding temporarily. Do not enable DMA, reset the
       radio, transmit, change regulatory data, or disturb another driver. */
    drv_pci_write16(&pci,4,(u16)(command|2));
    if(!select_window(&pci,0x18000000U)) {stage(info,"BCMA window selection failed",-4);goto restore;}
    info->chip_id=mmio32(info->bar,0);
    info->chip_status=mmio32(info->bar,0x2c);
    info->erom=mmio32(info->bar,0xfc);
    if((info->chip_id&0xffff)!=0x4313 || info->erom<0x18000000U || info->erom>=0x19000000U || (info->erom&0xfff)) {
        stage(info,"Invalid BCM4313 ChipCommon / EROM response",-5);goto restore;
    }
    if(!select_window(&pci,info->erom)){stage(info,"Cannot map BCMA enumeration ROM",-4);goto restore;}
    u32 erom[1024];for(u32 i=0;i<1024;i++)erom[i]=mmio32(info->bar,i*4);
    int count=wifi_erom_parse(erom,1024,info->cores,WIFI_MAX_CORES);
    if(count<0){stage(info,"Malformed or oversized BCMA enumeration ROM",-6);goto restore;}
    info->core_count=(u32)count;
    struct WifiCore* d11=0;
    for(u32 i=0;i<info->core_count;i++)if(info->cores[i].id==0x812)d11=&info->cores[i];
    if(!d11){stage(info,"BCMA bus found but D11 wireless core missing",-7);goto restore;}
    info->d11_revision=d11->revision;
    if(d11->wrapper>=0x18000000U && d11->wrapper<0x19000000U && select_window(&pci,d11->wrapper)) {
        info->d11_reset=mmio32(info->bar,0x800);info->d11_ioctl=mmio32(info->bar,0x408);
    }
    info->nvm_status=0;
    if(select_window(&pci,0x18000000U)) {
        info->cc_capabilities=mmio32(info->bar,4);
        info->otp_status=mmio32(info->bar,0x10);
        info->otp_layout=mmio32(info->bar,0x1c);
        info->nvm_offset=wifi_nvm_offset(info->chip_status,info->cc_capabilities,
                                       info->otp_status,info->otp_layout);
        info->nvm_source=info->nvm_offset?((info->chip_status&1)?1:2):0;
        if(info->nvm_offset) {
        u8 nvm[440];
        for(u32 i=0;i<sizeof(nvm);i+=2) {
            u16 word=*(volatile u16*)(usize)(info->bar+info->nvm_offset+i);
            nvm[i]=(u8)word;nvm[i+1]=(u8)(word>>8);
        }
        info->nvm_status=wifi_sprom_parse(nvm,sizeof(nvm),info->mac,&info->nvm_revision)==0?1:2;
        if(info->nvm_status==1) {
            for(u32 i=0;i<440;i++)info->calibration[i]=nvm[i];
            info->board_revision=(u32)nvm[0x82]|((u32)nvm[0x83]<<8);
            for(u32 i=0;i<4;i++) {
                info->board_flags|=(u32)nvm[0x84+i]<<(8*i);
                info->board_flags2|=(u32)nvm[0x88+i]<<(8*i);
            }
            info->country[0]=(char)nvm[0x93];info->country[1]=(char)nvm[0x92];
        }
        }
    }
    result=stage(info,"BCMA/D11 detected; passive LCN hardware scan available",1);
restore:
    drv_pci_write(&pci,0x80,saved_window);drv_pci_write16(&pci,4,command);
    return result;
}

int bcm4313_firmware(const struct KernelApi* api,struct WifiFirmwareInfo* info) {
    usize data_size=0,header_size=0,received=0;int result=-1;
    if(!api || !info || !api->mem_alloc || !api->mem_free || !api->fs_get_file_size || !api->fs_read_file)return -1;
    clear(info,sizeof(*info));
    const char* fw=WIFI_FIRMWARE_DIR "BCM43XX-0.FW";
    const char* hdr=WIFI_FIRMWARE_DIR "BCM43XX_HDR-0.FW";
    if(api->fs_get_file_size(fw,&data_size)!=0 || api->fs_get_file_size(hdr,&header_size)!=0)return -2;
    if(!data_size || data_size>1024*1024 || !header_size || header_size>4096)return -3;
    u8* data=api->mem_alloc(data_size);u8* header=api->mem_alloc(header_size);
    if(!data || !header){result=-4;goto done;}
    if(api->fs_read_file(fw,data,data_size,&received)!=0 || received!=data_size ||
       api->fs_read_file(hdr,header,header_size,&received)!=0 || received!=header_size){result=-2;goto done;}
    result=wifi_firmware_parse(header,header_size,data,data_size,info);
done:
    if(data)api->mem_free(data);
    if(header)api->mem_free(header);
    return result;
}

struct TestBus { struct DriverPci pci; u32 bar; };
static int test_map(void* ctx,u32 address) {return select_window(&((struct TestBus*)ctx)->pci,address);}
static u32 test_read(void* ctx,u32 reg) {return mmio32(((struct TestBus*)ctx)->bar,reg);}
static void test_write(void* ctx,u32 reg,u32 value) {
    *(volatile u32*)(usize)(((struct TestBus*)ctx)->bar+reg)=value;
}
static void test_delay(void* ctx,u32 us) {(void)ctx;drv_delay_us(us);}
int bcm4313_firmware_test(const struct KernelApi* api,struct WifiFirmwareTest* test,usize size) {
    if(!test || size<sizeof(*test))return -1;
    clear(test,sizeof(*test));
    struct WifiInfo info;struct WifiFirmwareInfo fw;usize received=0;
    int result=bcm4313_probe(&info,sizeof(info));
    if(result<=0 || !info.detected || info.nvm_status!=1U) {
        const char* message="Test requires detected BCM4313 with verified OTP calibration";
        for(usize i=0;message[i];i++)test->stage[i]=message[i];
        return -2;
    }
    result=bcm4313_firmware(api,&fw);if(result)return result;
    u8* data=api->mem_alloc(fw.bytes);if(!data)return -4;
    if(api->fs_read_file(WIFI_FIRMWARE_DIR "BCM43XX-0.FW",data,fw.bytes,&received)!=0 || received!=fw.bytes) {
        api->mem_free(data);return -3;
    }
    struct TestBus bus={{(u8)info.bus,(u8)info.slot,(u8)info.function,0U,0U},info.bar};
    u16 command=(u16)drv_pci_read(&bus.pci,4);
    if(info.d11_reset!=1U) {
        const char* message="D11 is active; refusing to disturb another driver";
        for(usize i=0;message[i];i++)test->stage[i]=message[i];
        api->mem_free(data);return -4;
    }
    u32 window=drv_pci_read(&bus.pci,0x80);
    /* Firmware may leave PCI bus mastering set even with D11 held in reset.
       Disable DMA for the SRAM test; restore the original command afterwards. */
    drv_pci_write16(&bus.pci,4,(u16)((command|0x402U)&~4U));
    if(drv_pci_read(&bus.pci,4)&4U) {
        const char* message="Could not disable PCI bus mastering for firmware test";
        for(usize i=0;message[i];i++)test->stage[i]=message[i];
        drv_pci_write16(&bus.pci,4,command);api->mem_free(data);return -4;
    }
    struct WifiCoreIo io={&bus,test_map,test_read,test_write,test_delay};
    result=wifi_ucode_test(&io,&info,data+fw.lcn_offset,fw.lcn_bytes,test);
    drv_pci_write(&bus.pci,0x80,window);drv_pci_write16(&bus.pci,4,command);
    api->mem_free(data);return result;
}
