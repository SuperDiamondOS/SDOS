/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "radio.h"
#include "selection.h"
#include "wpa2.h"
#include "tx_format.h"
#include "amsdu.h"
#include "net_device.h"
#include "wifi_hotspot.h"
#ifdef SDOS_WIFI_SCAN_TEST
#include "wifi_scan_mock.h"
#else
#include "driver_pci.h"
#endif

#define D11 0x18001000U
#define WRAPPER 0x18101000U
#define CC 0x18000000U
#define RING_COUNT 32U
#define TX_DATA_BACKLOG_COUNT 32U
#define TX_BACKLOG_COUNT (TX_DATA_BACKLOG_COUNT+4U)
#define TX_FRAME_BYTES 1600U
#define TX_STALL_MS 2000U
/* Sum of one primary plus one fallback exchange, not a wall-clock deadline. */
#define AP_TX_PREFILL_US 100000U
#define RX_BYTES 4096U
#define RX_REG 0x220U
#define MAC_SCAN 0xc5120402U /* GMODE, DISCARD_PMQ, WAKE, PROMISC, BCN, INFRA, IHR, PSM */
#define MAC_PHY_CLOCK 0x10U /* BCMA SICF_MPCLKE, brcms_b_macphyclk_set(ON) */
#define PHY_RF_DISABLED 0x10000U
struct RxDescriptor {u32 ctrl1,ctrl2,low,high;};
struct WifiAp;
struct ScanContext {
    struct DriverPci pci;
    u32 bar,window;
    const struct KernelApi* api;
    struct WifiScanResult* result;
    struct WifiHwIo io;
    struct WifiManagement management;
    struct RxDescriptor* ring;
    u8* buffers;
    u32 consumer,producer,pointer_base;
    void* dma_memory;
    void* tx_memory;
    struct RxDescriptor* tx_ring;
    u8* tx_buffers;
    u8 station_frame[RX_BYTES];
    usize amsdu_bytes,amsdu_offset;
    u32 last_rx_rate;
    u8 signal_bssid[WIFI_SCAN_MAX][6];
    int signal_dbm[WIFI_SCAN_MAX];u32 signal_count;
    u32 tx_producer,tx_consumer,tx_pointer_base,tx_progress_since;
    u32 tx_airtime[RING_COUNT];
    u32 tx_backlog_head,tx_backlog_count;
    int tx_error,tx_stopping;
    struct {usize size;u32 generation;u8 adaptive;u8 frame[TX_FRAME_BYTES];} tx_backlog[TX_BACKLOG_COUNT];
    u16 frame_id,data_sequence;
    struct WifiTxRates rates;
    struct {u32 generation;u16 id;u8 rate,valid,mac[6];} tx_feedback[RING_COUNT];
    struct WifiInfo info;
    struct WifiWpa wpa;
    struct WifiAp* ap;
    struct WifiConnectionStatus link;
    u32 saved_window,saved_pll[3],saved_pmu,saved_reg,saved_chip,saved_min,saved_max,saved_index[3],old_ioctl;
    u16 command,msi_ctl,msix_ctl;
    u8 msi,msix,secure;
};
static int busy;
static struct ScanContext* connected;
static int start_connection(struct ScanContext*,const struct WifiConnectRequest*);
static int start_hotspot(struct ScanContext*,const struct WifiHotspotConfig*);
static void release_hotspot(struct ScanContext*);
static void tx_collect(struct ScanContext*);
static int tx_service(struct ScanContext*);
static u32 ap_tx_generation(struct ScanContext*,const u8*);
static u8 ap_tx_rate(struct ScanContext*,const u8*,u32);
static u8 ap_tx_fallback(struct ScanContext*,const u8*,u32);
static void ap_tx_feedback(struct ScanContext*,const u8*,u32,u8,u16,u16);
extern int bcm4313_probe(struct WifiInfo*,usize);
extern int bcm4313_firmware(const struct KernelApi*,struct WifiFirmwareInfo*);
static void zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
static u16 le16(const u8* p){return (u16)(p[0]|((u16)p[1]<<8));}
static u32 le32(const u8* p){return le16(p)|((u32)le16(p+2)<<16);}
static int stage(struct ScanContext* c,const char* message,int error) {
    usize n=0;while(message[n] && n+1U<sizeof(c->result->stage)){c->result->stage[n]=message[n];n++;}
    c->result->stage[n]=0;c->result->error=error;return error;
}
static void progress(struct ScanContext* c,const char* message) {
    stage(c,message,0);c->api->print("WIFI: ");c->api->print(message);c->api->print("\n");
}
static int map(void* p,u32 address) {
    struct ScanContext* c=p;drv_pci_write(&c->pci,0x80,address);
    c->window=drv_pci_read(&c->pci,0x80);return c->window==address;
}
#ifdef SDOS_WIFI_SCAN_TEST
static u32 read32(void* p,u32 reg){(void)p;return mock_read32(reg);}
static void write32(void* p,u32 reg,u32 value){(void)p;mock_write32(reg,value);}
static u16 read16(void* p,u32 reg){(void)p;return mock_read16(reg);}
static void write16(void* p,u32 reg,u16 value){(void)p;mock_write16(reg,value);}
#else
static u32 read32(void* p,u32 reg){return *(volatile u32*)(usize)(((struct ScanContext*)p)->bar+reg);}
static void write32(void* p,u32 reg,u32 value){*(volatile u32*)(usize)(((struct ScanContext*)p)->bar+reg)=value;}
static u16 read16(void* p,u32 reg){return *(volatile u16*)(usize)(((struct ScanContext*)p)->bar+reg);}
static void write16(void* p,u32 reg,u16 value){*(volatile u16*)(usize)(((struct ScanContext*)p)->bar+reg)=value;}
#endif
static void delay(void* p,u32 us){(void)p;drv_delay_us(us);}
static void wr(struct ScanContext* c,u32 reg,u32 value){write32(c,reg,value);(void)read32(c,reg);}
static int wait_bits(struct ScanContext* c,u32 reg,u32 mask,u32 value,u32 polls) {
    while(polls--) {u32 v=read32(c,reg);if(v==0xffffffffU)return -1;if((v&mask)==value)return 0;delay(c,10U);}return -1;
}
static void shm(struct ScanContext* c,u32 offset,u16 value) {
    wr(c,0x160,0x10000U|(offset>>2));write16(c,0x164U+(offset&2U),value);
}
static u16 shm_read(struct ScanContext* c,u32 offset) {
    wr(c,0x160,0x10000U|(offset>>2));return read16(c,0x164U+(offset&2U));
}
static u16 phy_read(struct ScanContext* c,u16 address) {
    write16(c,0x3fc,address);(void)read16(c,0x3fc);return read16(c,0x3fe);
}
static void dma_base(struct ScanContext* c) {
    wr(c,RX_REG+8U,(u32)(usize)c->ring);wr(c,RX_REG+12U,0x80000000U);
}
static int dma_start(struct ScanContext* c,u16 pci_command) {
    /* Mirror brcmsmac dma_rxinit: some engines require the base AFTER RE,
       while engines supporting unaligned rings require it BEFORE RE. */
    wr(c,RX_REG,0);
    if(wait_bits(c,RX_REG+16U,0xf0000000U,0,10000U))
        return stage(c,"Receive DMA did not stop before initialization",-22);
    wr(c,RX_REG+8U,0xff0U);
    u32 probe=read32(c,RX_REG+8U);
    if(probe&~0xff0U)return stage(c,"Unexpected receive DMA alignment probe",-22);
    c->result->dma_align_required=probe==0;
    c->result->dma_expected_base=(u32)(usize)c->ring;
    c->pointer_base=probe?(u32)(usize)c->ring:0;
    wr(c,RX_REG+8U,0);wr(c,RX_REG+12U,0);wr(c,RX_REG+4U,0);
    /* DMA must not try to prefetch descriptors while PCI bus mastering is off. */
    drv_pci_write16(&c->pci,4,pci_command|0x406U);
    if(!(drv_pci_read(&c->pci,4)&4U))return stage(c,"PCI receive DMA enable failed",-8);
    __asm__ volatile("":::"memory");
    if(probe)dma_base(c);
    wr(c,RX_REG,0xc01U|(38U<<1));
    if(!probe)dma_base(c);
    c->producer=RING_COUNT-1U;
    wr(c,RX_REG+4U,c->pointer_base+c->producer*16U);
    /* Older engines may ignore the optional parity/overflow policy bits. */
    if((read32(c,RX_REG)&0x3ffU)!=(1U|(38U<<1)) ||
       read32(c,RX_REG+8U)!=(u32)(usize)c->ring || read32(c,RX_REG+12U)!=0x80000000U ||
       (read32(c,RX_REG+4U)&0x1fffU)!=((c->pointer_base+c->producer*16U)&0x1fffU))
        return stage(c,"Receive DMA control/base/pointer read-back mismatch",-23);
    /* Keep the CPU interrupt mask off; still configure per-frame DMA events. */
    wr(c,0x100,1U<<24);wr(c,0x20,0xffffffffU);wr(c,0x24,1U<<16);
    return 0;
}
static int initvals(struct ScanContext* c,const u8* header,usize header_bytes,const u8* data,u32 tag) {
    for(usize at=0;at<header_bytes;at+=12U)if(le32(header+at+8U)==tag) {
        const u8* values=data+le32(header+at);usize bytes=le32(header+at+4U);
        if(wifi_initvals_validate(values,bytes))return -1;
        for(usize i=0;i<bytes;i+=8U) {
            u16 offset=le16(values+i),size=le16(values+i+2U);u32 v=le32(values+i+4U);
            if(offset==0xffffU)return 0;
            if(size==2U)write16(c,offset,(u16)v);else write32(c,offset,v);
        }
    }
    return -1;
}
static int channel(void* p,u8 channel_number) {
    struct ScanContext* c=p;
    if(!map(c,D11))return stage(c,"D11 channel map failed",-30);
    wr(c,0x120,MAC_SCAN);
    if(wait_bits(c,0x128,1U,1U,100000U))return stage(c,"MAC suspend timeout during channel switch",-31);
    if(wifi_lcn_channel(channel_number))return stage(c,"LCN channel tune failed",-32);
    c->result->channel=channel_number;
    /* Firmware's channel word is NOT a brcmu chanspec: only channel plus
       optional 5 GHz/40 MHz flags. Both flags are zero for this receiver. */
    shm(c,0xa0,channel_number);
    wr(c,0x128,1U);wr(c,0x120,MAC_SCAN|1U);
    return 0;
}
static int no_transmit(void* p,const u8* frame,usize size){(void)p;(void)frame;(void)size;return WIFI_ERROR_SECURITY;}
static int receive(void* p,u8* out,usize capacity,usize* written) {
    struct ScanContext* c=p;*written=0;
    if(!map(c,D11))return stage(c,"D11 receive map failed",-30);
    if(c->tx_ring && tx_service(c))return c->tx_error;
    /* Reserve ownership of a possible reply before consuming its RX frame.
       A full TX queue applies backpressure, never a wait or a lost WPA reply. */
    if(c->tx_backlog_count==TX_BACKLOG_COUNT)return 0;
    u32 phydebug=read32(c,0x158);
    c->result->phydebug_seen|=phydebug;
    if(phydebug&PHY_RF_DISABLED)return stage(c,"Hardware radio-disable input asserted; check the wireless switch",-20);
    u32 status=read32(c,RX_REG+0x10U),error=read32(c,RX_REG+0x14U);
    c->result->dma_irq_status|=read32(c,0x20);
    c->result->rxstatus0=status;c->result->rxstatus1=error;
    if(error&0xf0000000U)return stage(c,"Receive DMA reported a bus/descriptor error",-33);
    u32 offset=((status&0x1fffU)-c->pointer_base)&0x1fffU,current=offset/16U;
    if((offset&15U) || current>=RING_COUNT)return stage(c,"Invalid receive DMA cursor",-34);
    if(current==c->consumer)return 0;
    __asm__ volatile("":::"memory");
    u8* buffer=c->buffers+c->consumer*RX_BYTES;
    /* The completed descriptor can precede its length write on PCIe. */
    for(u32 retry=0;retry<100U && !*(volatile u16*)buffer;retry++)delay(c,1U);
    const u8* frame;usize length;
    int valid=wifi_d11_frame(buffer,RX_BYTES,&frame,&length);
    c->last_rx_rate=valid?0:wifi_d11_rx_rate(buffer,RX_BYTES);
    if(!valid&&length>=24&&(frame[0]==0x80||frame[0]==0x50)){
        int dbm=wifi_d11_rssi(buffer,RX_BYTES);
        if(dbm!=-128){u32 i;
            for(i=0;i<c->signal_count;i++){int same=1;for(int j=0;j<6;j++)if(c->signal_bssid[i][j]!=frame[16+j])same=0;if(same)break;}
            if(i<WIFI_SCAN_MAX){if(i==c->signal_count)c->signal_count++;
                for(int j=0;j<6;j++)c->signal_bssid[i][j]=frame[16+j];
                c->signal_dbm[i]=dbm;}
        }
    }
    c->link.last_rx_status=(u32)le16(buffer+16)|((u32)le16(buffer+18)<<16);
    if(valid==-2)return stage(c,"Oversized DMA frame; stopping instead of parsing fragments",-35);
    c->result->received++;
    if(!valid && length<=capacity) {for(usize i=0;i<length;i++)out[i]=frame[i];*written=length;}
    else c->result->rejected++;
    c->link.rx_bad_frames=c->result->rejected;
    *(volatile u16*)buffer=0;
    c->consumer=(c->consumer+1U)%RING_COUNT;
    c->producer=(c->producer+1U)%RING_COUNT;
    __asm__ volatile("":::"memory");
    wr(c,RX_REG+4U,c->pointer_base+c->producer*16U);
    wr(c,0x20U,read32(c,0x20U));
    return *written?1:0;
}
static u32 cc_index_read(struct ScanContext* c,u32 port,u32 index) {
    wr(c,port,index);return read32(c,port+4U);
}
static void cc_index_write(struct ScanContext* c,u32 port,u32 index,u32 value) {
    wr(c,port,index);wr(c,port+4U,value);
}
static int radio_run(const struct KernelApi* api,struct WifiScanResult* result,usize size,
                     const struct WifiConnectRequest* request,struct WifiConnectionStatus* link,
                     const struct WifiHotspotConfig* hotspot) {
    if(!result || size<sizeof(*result))return -1;
    zero(result,sizeof(*result));
    if(!api || !api->mem_alloc || !api->mem_free || !api->fs_read_file ||
       !api->fs_get_file_size || !api->print)return -1;
    if(busy){result->error=-2;return -2;}busy=1;
    struct ScanContext* c=api->mem_alloc(sizeof(*c));
    if(!c){busy=0;return result->error=-3;}
    zero(c,sizeof(*c));c->api=api;c->result=result;
    struct WifiInfo info;struct WifiFirmwareInfo fw;
    u8 *firmware=0,*header=0,*dma=0;
    u32 saved_window=0,saved_pll[3]={0},saved_pmu=0,saved_reg=0,saved_chip=0;
    u32 saved_min=0,saved_max=0,saved_index[3]={0};
    u32 old_reset=0,old_ioctl=0;u16 command=0,msi_ctl=0,msix_ctl=0;u8 msi=0,msix=0;
    int changed=0,cc_saved=0,core_changed=0,receiver_ready=0,rc=-1;
    if(bcm4313_probe(&info,sizeof(info))<=0 || !info.detected) {stage(c,"BCM4313 not available",-4);goto done;}
    if(info.d11_revision!=24U || info.nvm_status!=1U || info.d11_reset!=1U) {
        stage(c,"Requires inactive D11 rev24 and CRC-verified board OTP",-5);goto done;
    }
    c->pci.bus=(u8)info.bus;c->pci.slot=(u8)info.slot;c->pci.function=(u8)info.function;c->bar=info.bar;
    c->info=info;
    c->io=(struct WifiHwIo){{c,map,read32,write32,delay},read16,write16};
    progress(c,"Loading receiver firmware and initialization tables...");
    if(bcm4313_firmware(api,&fw)) {stage(c,"Firmware validation failed",-6);goto done;}
    usize header_bytes=0,got=0;
    if(api->fs_get_file_size(WIFI_FIRMWARE_DIR "BCM43XX_HDR-0.FW",&header_bytes) || !header_bytes || header_bytes>4096U) {
        stage(c,"Firmware header unavailable",-6);goto done;
    }
    firmware=api->mem_alloc(fw.bytes);header=api->mem_alloc(header_bytes);
    /* Heap is identity-mapped in SDOS. Align dynamically, not via ELF sh_align
       (the library loader supports up to 4 KiB section alignment). */
    dma=api->mem_alloc(8192U+RING_COUNT*sizeof(struct RxDescriptor)+RING_COUNT*RX_BYTES);
    if(!firmware || !header || !dma){stage(c,"Not enough memory for Wi-Fi receive buffers",-3);goto done;}
    if(api->fs_read_file(WIFI_FIRMWARE_DIR "BCM43XX-0.FW",firmware,fw.bytes,&got) || got!=fw.bytes ||
       api->fs_read_file(WIFI_FIRMWARE_DIR "BCM43XX_HDR-0.FW",header,header_bytes,&got) || got!=header_bytes ||
       wifi_firmware_parse(header,header_bytes,firmware,fw.bytes,&fw)) {stage(c,"Firmware read/validation failed",-6);goto done;}
    c->ring=(struct RxDescriptor*)(((usize)dma+8191U)&~8191U);
    c->buffers=(u8*)(c->ring+RING_COUNT);
    if((usize)c->ring<0x400000U || (usize)c->buffers>0xffffffffU-RING_COUNT*RX_BYTES) {
        stage(c,"Receive buffers are not in identity-mapped DMA memory",-7);goto done;
    }
    zero(c->ring,RING_COUNT*sizeof(*c->ring)+RING_COUNT*RX_BYTES);
    for(u32 i=0;i<RING_COUNT;i++) {
        c->ring[i]=(struct RxDescriptor){i==RING_COUNT-1U?0x10000000U:0U,RX_BYTES,(u32)(usize)(c->buffers+i*RX_BYTES),0x80000000U};
    }
    command=(u16)drv_pci_read(&c->pci,4);saved_window=drv_pci_read(&c->pci,0x80);
    msi=drv_pci_cap(&c->pci,5);msix=drv_pci_cap(&c->pci,0x11);
    if(msi){msi_ctl=(u16)(drv_pci_read(&c->pci,msi)>>16);drv_pci_write16(&c->pci,msi+2U,msi_ctl&~1U);}
    if(msix){msix_ctl=(u16)(drv_pci_read(&c->pci,msix)>>16);drv_pci_write16(&c->pci,msix+2U,(msix_ctl&~0x8000U)|0x4000U);}
    drv_pci_write16(&c->pci,4,(command|0x402U)&~4U);changed=1;
    if(drv_pci_read(&c->pci,4)&4U){stage(c,"PCI bus mastering could not be disabled",-8);goto done;}
    if(!map(c,CC)){stage(c,"ChipCommon mapping failed",-9);goto done;}
    saved_pmu=read32(c,0x600);saved_min=read32(c,0x618);saved_max=read32(c,0x61c);
    saved_index[0]=read32(c,0x650);saved_index[1]=read32(c,0x658);saved_index[2]=read32(c,0x660);
    saved_reg=cc_index_read(c,0x658,0);saved_chip=cc_index_read(c,0x650,0);
    for(u32 i=0;i<3;i++)saved_pll[i]=cc_index_read(c,0x660,i+2U);
    cc_saved=1;
    /* Linux BCMA's BCM4313 resource initialization. Set MAX before MIN so
       enabling the PLL resource cannot request a disallowed dependency. */
    wr(c,0x61c,0xffffU);wr(c,0x618,0x200dU);wr(c,0x600,saved_pmu|0x200U);delay(c,2000U);
    if(!map(c,WRAPPER)){stage(c,"D11 wrapper mapping failed",-9);goto done;}
    old_reset=read32(c,0x800);old_ioctl=read32(c,0x408);
    result->reset_before=old_reset;result->ioctl_before=old_ioctl;
    result->reset_status_before=read32(c,0x804);
    if(old_reset!=1U || old_ioctl==0xffffffffU) {
        stage(c,"D11 is already active or its wrapper is inaccessible",-10);goto done;
    }
    /* BCMA core_enable skips reset-status polling when RESET is asserted.
       A clock-gated core need not clear RESET_ST until its clock is enabled;
       waiting here kept the Lenovo from ever reaching PHY initialization. */
    progress(c,"Enabling D11/PHY clocks...");core_changed=1;
    wr(c,0x408,0x200fU);wr(c,0x800,0U);delay(c,1);wr(c,0x408,0x200dU);delay(c,10);
    result->reset_after=read32(c,0x800);result->ioctl_after=read32(c,0x408);
    result->reset_status_after=read32(c,0x804);
    if(result->reset_after!=0U || result->ioctl_after!=0x200dU) {
        stage(c,"D11 clock/reset enable read-back failed",-10);goto done;
    }
    if(!map(c,D11)){stage(c,"D11 register mapping failed",-9);goto done;}
    wr(c,0x12c,0);for(u32 i=0;i<6;i++){wr(c,0x200U+i*0x40U,0);wr(c,0x220U+i*0x40U,0);}
    wr(c,0x120,0x84000404U);wr(c,0x1e0,read32(c,0x1e0)|0x312U);
    if(wait_bits(c,0x1e0,0x20000U,0x20000U,10000U)){stage(c,"D11/PHY PLL did not become available",-11);goto done;}
    if(!map(c,WRAPPER)){stage(c,"PHY reset mapping failed",-9);goto done;}
    wr(c,0x408,0x204dU);delay(c,2);wr(c,0x408,0x2047U);delay(c,1);wr(c,0x408,0x2045U);delay(c,1);
    if(!map(c,D11)){stage(c,"PHY mapping failed",-9);goto done;}
    result->phy_version=read16(c,0x3e0);
    if(((result->phy_version>>8)&15U)!=8U || (result->phy_version&15U)>2U){stage(c,"Unexpected PHY type/revision (expected LCN rev0..2)",-12);goto done;}
    u32 id[3];for(u32 i=0;i<3;i++){write16(c,0x3d8,(u16)i);(void)read16(c,0x3d8);id[i]=read16(c,0x3da);}
    result->radio_id=(((id[2]<<8)|id[1])&0xffffU);
    if(result->radio_id!=0x2064U){stage(c,"Unexpected radio ID (expected BCM2064)",-13);goto done;}
    progress(c,"Starting Broadcom microcode...");
    wr(c,0x120,0x84000404U);wr(c,0x160,0x03000000U);
    for(usize i=0;i<fw.lcn_bytes;i+=4U)write32(c,0x164,le32(firmware+fw.lcn_offset+i));
    wr(c,0x128,0xffffffffU);wr(c,0x120,0x84020402U);
    if(wait_bits(c,0x128,1U,1U,100000U)){stage(c,"Firmware did not reach its initialized/suspended state",-14);goto done;}
    if(initvals(c,header,header_bytes,firmware,2U) || initvals(c,header,header_bytes,firmware,1U)) {
        stage(c,"Invalid D11 firmware initialization table",-15);goto done;
    }
    wr(c,0x12c,0);wr(c,0x24,0);wr(c,0x120,MAC_SCAN);
    /* Core reset leaves MPCLKE clear. The microcode needs this clock
       interface even when PCLKE (the host's PHY access clock) is already on. */
    if(!map(c,WRAPPER)){stage(c,"MAC/PHY clock mapping failed",-9);goto done;}
    wr(c,0x408,read32(c,0x408)|MAC_PHY_CLOCK);
    result->receive_ioctl=read32(c,0x408);
    if(!(result->receive_ioctl&MAC_PHY_CLOCK) || result->receive_ioctl==0xffffffffU) {
        stage(c,"MAC/PHY receive clock enable did not latch",-21);goto done;
    }
    if(!map(c,D11)){stage(c,"D11 receiver setup mapping failed",-9);goto done;}
    shm(c,0x16,24);shm(c,0xc0,(u16)read32(c,0x15c));shm(c,0xc2,(u16)(read32(c,0x15c)>>16));
    shm(c,0x50,(u16)(result->phy_version&15U));shm(c,0x52,8);write16(c,0x6a8,3700);
    /* Null address match prevents firmware ACKs during passive receive. */
    write16(c,0x420,0x20);for(u32 i=0;i<3;i++)write16(c,0x422,0);
    progress(c,"Initializing LCN baseband and BCM2064 receiver...");
    if(wifi_lcn_init(&c->io,&info,result->phy_version&15U)){stage(c,"LCN receiver initialization/calibration failed",-16);goto done;}
    if(info.calibration[0x9c]&3U) {
        wr(c,0x160,0x10000U|(0x5eU>>2));u16 flags=read16(c,0x166);
        shm(c,0x5e,(u16)((flags&~1U)|((info.calibration[0x9c]&3U)==3U?1U:0U)));
    }
    if(!map(c,CC)){stage(c,"ChipCommon receiver setup failed",-9);goto done;}
    cc_index_write(c,0x658,0,(saved_reg&~15U)|9U);cc_index_write(c,0x650,0,0x03cdddddU);
    if(!map(c,D11)){stage(c,"D11 receive DMA map failed",-9);goto done;}
    receiver_ready=1;
    result->phydebug_seen=read32(c,0x158);
    if(result->phydebug_seen&PHY_RF_DISABLED) {
        stage(c,"Hardware radio-disable input asserted; check the wireless switch",-20);goto done;
    }
    shm(c,0x5c,10); /* M_MAX_ANTCNT: firmware antenna diversity threshold. */
    progress(c,"Starting bounded receive DMA (transmit disabled)...");
    if(dma_start(c,command))goto done;
    if(!hotspot) {
    struct WifiRadioIo radio={c,channel,receive,no_transmit,0x3ffeU,{0}};
    for(u32 i=0;i<6;i++)radio.mac[i]=info.mac[i];
    progress(c,"Listening for beacons on 2.4 GHz channels 1-13 (Esc cancels)...");
    rc=wifi_scan_begin(&c->management,&radio,0);
    for(u32 ms=0;!rc && ms<4000U;ms++) {
        if(api->read_char_nonblock && api->read_char_nonblock()==27){stage(c,"Scan cancelled",-17);rc=-17;break;}
        rc=wifi_management_poll(&c->management,ms);delay(c,1000);
        if(api->yield)api->yield();
    }
    result->count=c->management.count;
    for(u32 i=0;i<result->count;i++){
        result->networks[i]=c->management.networks[i];
        for(u32 j=0;j<c->signal_count;j++){int same=1;for(int k=0;k<6;k++)if(result->networks[i].network.bssid[k]!=c->signal_bssid[j][k])same=0;
            if(same){result->networks[i].signal_dbm=c->signal_dbm[j];result->networks[i].signal_valid=1;break;}}
    }
    if(rc>0)stage(c,result->count?"Passive scan complete":"Scan complete; no valid network beacons received",0);
    else if(!result->error)stage(c,"Passive scan timed out",-18);
    }
    if((request || hotspot) && !result->error) {
        if(!(hotspot?start_hotspot(c,hotspot):start_connection(c,request))) {
            c->saved_window=saved_window;c->saved_pmu=saved_pmu;c->saved_reg=saved_reg;c->saved_chip=saved_chip;
            c->saved_min=saved_min;c->saved_max=saved_max;c->old_ioctl=old_ioctl;
            for(u32 i=0;i<3;i++){c->saved_pll[i]=saved_pll[i];c->saved_index[i]=saved_index[i];}
            c->command=command;c->msi=msi;c->msix=msix;c->msi_ctl=msi_ctl;c->msix_ctl=msix_ctl;
            c->dma_memory=dma;connected=c;*link=c->link;
            api->mem_free(header);api->mem_free(firmware);return 0;
        }
    }
done:
    wifi_lcn_stop();
    if(changed) {
        if(core_changed && map(c,D11)) {
            result->maccontrol=read32(c,0x120);result->macstatus=read32(c,0x128);result->psmdebug=read32(c,0x154);result->clock=read32(c,0x1e0);
            result->rxstatus0=read32(c,RX_REG+16U);result->rxstatus1=read32(c,RX_REG+20U);
            result->dma_control=read32(c,RX_REG);result->dma_base_low=read32(c,RX_REG+8U);
            result->dma_base_high=read32(c,RX_REG+12U);result->dma_pointer=read32(c,RX_REG+4U);
            result->dma_irq_status|=read32(c,0x20);result->mac_channel_status=read32(c,0x150);
            result->pci_status=drv_pci_read(&c->pci,4);
            if(c->buffers)result->rx_first_length=*(volatile u16*)c->buffers;
            result->phydebug=read32(c,0x158);result->phydebug_seen|=result->phydebug;
            if(receiver_ready) {
                /* SHM counters are 16-bit snapshots, not host DMA counts.
                   macstat starts at 0xe0; d11.h field comments start at 0x80. */
                result->mac_rx_start=shm_read(c,0xe0U+0x30U);
                result->mac_bad_plcp=shm_read(c,0xe0U+0x2cU);
                result->mac_bad_fcs=shm_read(c,0xe0U+0x2aU);
                result->mac_beacons=(u32)shm_read(c,0xe0U+0x4eU)+shm_read(c,0xe0U+0x52U);
                result->mac_rx_overflow=shm_read(c,0xe0U+0x5aU);
                if(!result->error && !result->received && result->mac_beacons)
                    stage(c,"Firmware received beacons but DMA delivered no frames",-24);
                /* Do not share the PHY address/data window with running PSM. */
                wr(c,0x120,MAC_SCAN);
                if(!wait_bits(c,0x128,1U,1U,10000U)) {
                    result->phy_receive_control=phy_read(c,0x410);
                    result->phy_rf_override=phy_read(c,0x4b0);
                    result->phy_rf_override_value=phy_read(c,0x4b1);
                    result->receive_diagnostics=1;
                }
            }
            wr(c,0x12c,0);wr(c,0x24,0);wr(c,0x120,0x84000404U);wr(c,0x200,0);wr(c,RX_REG,0);(void)wait_bits(c,RX_REG+16U,0xf0000000U,0,10000U);
        }
        drv_pci_write16(&c->pci,4,(command|0x402U)&~4U);
        int dma_off=!(drv_pci_read(&c->pci,4)&4U);
        if(core_changed && map(c,WRAPPER)) {
            wr(c,0x800,1U);delay(c,10);wr(c,0x408,old_ioctl);delay(c,10);
            result->restored=read32(c,0x800)==old_reset && read32(c,0x408)==old_ioctl && dma_off;
        } else if(!core_changed)result->restored=dma_off;
        if(cc_saved && map(c,CC)) {
            for(u32 i=0;i<3;i++)cc_index_write(c,0x660,i+2U,saved_pll[i]);
            wr(c,0x600,saved_pmu|0x400U);cc_index_write(c,0x658,0,saved_reg);cc_index_write(c,0x650,0,saved_chip);
            wr(c,0x618,saved_min);wr(c,0x61c,saved_max);
            wr(c,0x650,saved_index[0]);wr(c,0x658,saved_index[1]);wr(c,0x660,saved_index[2]);
        }
        drv_pci_write(&c->pci,0x80,saved_window);
        if(result->restored) {
            if(msi)drv_pci_write16(&c->pci,msi+2U,msi_ctl);
            if(msix)drv_pci_write16(&c->pci,msix+2U,msix_ctl);
            drv_pci_write16(&c->pci,4,command);
        } else {
            /* Quarantine DMA memory if reset/PCI shutdown cannot be verified. */
            dma=0;c->tx_memory=0;stage(c,"Controller shutdown not verified; reboot before another Wi-Fi operation",-19);
        }
    }
    if(dma)api->mem_free(dma);
    if(header)api->mem_free(header);
    if(firmware)api->mem_free(firmware);
    if(c->tx_memory)api->mem_free(c->tx_memory);
    release_hotspot(c);
    if(link) {
        *link=c->link;link->size=sizeof(*link);link->error=result->error;
        for(u32 i=0;i<sizeof(result->stage);i++){link->stage[i]=result->stage[i];if(!result->stage[i])break;}
    }
    wifi_wipe(&c->wpa,sizeof(c->wpa));
    rc=result->error;api->mem_free(c);if(rc!=-19)busy=0;return rc;
}

int bcm4313_scan(const struct KernelApi* api,struct WifiScanResult* result,usize size) {
    return radio_run(api,result,size,0,0,0);
}

#include "connection.inc"
#include "hotspot.inc"
