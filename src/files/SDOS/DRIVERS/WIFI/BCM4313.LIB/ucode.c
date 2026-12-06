/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ucode.h"

#define IOCTL 0x408U
#define RESET_CTL 0x800U
#define RESET_ST 0x804U
#define PHY_RESET 8U
#define MACCONTROL 0x120U
#define MACINTMASK 0x12cU
#define OBJADDR 0x160U
#define OBJDATA 0x164U
#define AUTO_INCREMENT 0x03000000U

static int report(struct WifiFirmwareTest* t,const char* message,int result) {
    usize n=0;
    while(message[n] && n+1U<sizeof(t->stage)){t->stage[n]=message[n];n++;}
    t->stage[n]=0;return result;
}
static u32 word(const u8* p) {
    return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
}
int wifi_ucode_test(const struct WifiCoreIo* io,const struct WifiInfo* device,
                    const u8* microcode,usize bytes,struct WifiFirmwareTest* t) {
    if(!t)return -1;
    for(usize i=0;i<sizeof(*t);i++)((u8*)t)[i]=0;
    if(!io || !io->map || !io->read || !io->write || !io->delay || !device ||
       !microcode || !bytes || (bytes&3U) || bytes>64U*1024U)
        return report(t,"Invalid firmware test arguments",-1);
    if(!device->detected || (device->chip_id&0xffffU)!=0x4313U ||
       device->d11_revision!=24U || device->nvm_status!=1U)
        return report(t,"Requires BCM4313 D11 rev 24 and verified board calibration",-2);
    const struct WifiCore* core=0;
    for(u32 i=0;i<device->core_count && i<WIFI_MAX_CORES;i++)
        if(device->cores[i].id==0x812U)core=&device->cores[i];
    if(!core || core->address!=0x18001000U || core->wrapper!=0x18101000U)
        return report(t,"Unexpected BCM4313 D11 core layout",-2);
    void* ctx=io->context;
    if(!io->map(ctx,core->wrapper))return report(t,"Cannot map D11 wrapper",-3);
    u32 original_reset=io->read(ctx,RESET_CTL),original_ioctl=io->read(ctx,IOCTL);
    if(original_reset!=1U || original_ioctl==0xffffffffU)
        return report(t,"D11 is already active; refusing to disturb another driver",-4);
    u32 poll;
    for(poll=0;poll<1000U && io->read(ctx,RESET_ST);poll++)io->delay(ctx,10U);
    if(poll==1000U)return report(t,"D11 reset-status timeout (no changes made)",-5);

    /* BCMA core-enable sequence, with the PHY held in reset throughout.
       The PSM, MAC, interrupts and PCI bus mastering are never enabled. */
    io->write(ctx,IOCTL,PHY_RESET|3U);(void)io->read(ctx,IOCTL);
    io->write(ctx,RESET_CTL,0U);(void)io->read(ctx,RESET_CTL);io->delay(ctx,1U);
    io->write(ctx,IOCTL,PHY_RESET|1U);(void)io->read(ctx,IOCTL);io->delay(ctx,10U);
    t->reset=io->read(ctx,RESET_CTL);t->ioctl=io->read(ctx,IOCTL);
    int result=-6;
    if(t->reset || t->ioctl!=(PHY_RESET|1U)) {
        report(t,"D11 clock/reset enable failed",result);goto restore;
    }
    if(!io->map(ctx,core->address)) {
        result=report(t,"Cannot map D11 registers",-3);goto restore;
    }
    io->write(ctx,MACINTMASK,0U);
    io->write(ctx,MACCONTROL,0x04000404U); /* WAKE | IHR_EN | PSM_JMP_0. */
    if(io->read(ctx,MACCONTROL)!=0x04000404U) {
        result=report(t,"D11 PSM reset register read-back failed",-6);goto restore;
    }
    io->write(ctx,OBJADDR,AUTO_INCREMENT);(void)io->read(ctx,OBJADDR);
    for(usize i=0;i<bytes;i+=4U)io->write(ctx,OBJDATA,word(microcode+i));
    io->write(ctx,OBJADDR,AUTO_INCREMENT);(void)io->read(ctx,OBJADDR);
    for(usize i=0;i<bytes;i+=4U) {
        u32 actual=io->read(ctx,OBJDATA),expected=word(microcode+i);
        if(actual!=expected) {
            t->failed_offset=i;t->expected=expected;t->actual=actual;
            result=report(t,"D11 microcode SRAM read-back mismatch",-7);goto restore;
        }
        t->verified_bytes+=4U;
    }
    result=report(t,"Firmware uploaded and verified; PHY/PSM/TX/DMA stayed disabled",0);
restore:
    if(io->map(ctx,core->wrapper)) {
        io->write(ctx,RESET_CTL,original_reset);(void)io->read(ctx,RESET_CTL);io->delay(ctx,1U);
        io->write(ctx,IOCTL,original_ioctl);(void)io->read(ctx,IOCTL);io->delay(ctx,10U);
        t->restored=io->read(ctx,RESET_CTL)==original_reset && io->read(ctx,IOCTL)==original_ioctl;
    }
    if(!t->restored)return report(t,"Could not restore D11 reset state; reboot before further Wi-Fi tests",-8);
    return result;
}
