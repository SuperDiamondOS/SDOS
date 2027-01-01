/* SPDX-License-Identifier: GPL-2.0-or-later
 * SDOS packet queues for the upstream Linux ALX hardware routines.
 */
#include "alx_compat.h"
#include "hw.h"
#include "net_device.h"
#define COUNT 64U         /* frames to send */
/* Received frames wait here while a program computes: 512 are 60 ms at 100 Mbit/s.
   With 32 (4 ms) many were lost, and connections stood still for seconds. */
#define RX_COUNT 512U
#define BUFFER 1536U
static struct pci_dev device;
static struct alx_hw hw;
static struct alx_txd tx[COUNT] __attribute__((aligned(128)));
static struct alx_rfd rfd[RX_COUNT] __attribute__((aligned(128)));
static volatile struct alx_rrd rrd[RX_COUNT] __attribute__((aligned(128)));
static u8 rx_data[RX_COUNT][BUFFER] __attribute__((aligned(128)));
static u8 tx_data[COUNT][BUFFER] __attribute__((aligned(128)));
static u32 tx_write,rrd_read,rx_read,rx_producer,poll_count,errors,overflows,last_status,last_length;
static int ready,link_active;
static int link_initializing;
static u32 link_phase,link_waits;
static const char* status="QCA8172 not found";
static void clear(void* p,usize n) { u8* b=p; while(n--) *b++=0; }
static void copy(void* d,const void* s,usize n) { u8* a=d; const u8* b=s; while(n--) *a++=*b++; }
static void text_copy(char* d,const char* s,usize n) { usize i=0; while(s[i]&&i+1<n) {d[i]=s[i];i++;} d[i]=0; }

static int apply_link(int previous) {
    if(hw.link_speed==SPEED_UNKNOWN) {
        if(link_active) {
            alx_write_mem32(&hw,ALX_RXQ0,alx_read_mem32(&hw,ALX_RXQ0)&~ALX_RXQ0_EN);
            alx_write_mem32(&hw,ALX_TXQ0,alx_read_mem32(&hw,ALX_TXQ0)&~ALX_TXQ0_EN);
            hw.rx_ctrl&=~(ALX_MAC_CTRL_RX_EN|ALX_MAC_CTRL_TX_EN);
            alx_write_mem32(&hw,ALX_MAC_CTRL,hw.rx_ctrl);
        }
        link_active=0; status="link down: connect Ethernet cable"; return 0;
    }
    if(!link_active || previous!=hw.link_speed) {
        alx_post_phy_link(&hw);
        alx_start_mac(&hw); link_active=1;
    }
    status=hw.link_speed==100?"100 Mbps link up":"10 Mbps link up";
    return 1;
}
static void link_read_start(u16 reg) {
    u32 clock=hw.link_speed!=SPEED_UNKNOWN?ALX_MDIO_CLK_SEL_25MD4:ALX_MDIO_CLK_SEL_25MD128;
    alx_write_mem32(&hw,ALX_MDIO,ALX_MDIO_SPRES_PRMBL|ALX_MDIO_START|ALX_MDIO_OP_READ|
        (clock<<ALX_MDIO_CLK_SEL_SHIFT)|((u32)reg<<ALX_MDIO_REG_SHIFT));
    link_waits=0;
}
static void poll_link(int start) {
    if(!link_phase&&!start)return;
    u32 value=alx_read_mem32(&hw,ALX_MDIO);
    if(value&ALX_MDIO_BUSY) {
        /* Never spin, delay, or overwrite a transaction still owned by MDIO.
           A failed sample is retried at the next periodic poll. */
        if(++link_waits>=128U){link_phase=0;link_waits=0;status="PHY MDIO read pending; retry later";}
        return;
    }
    if(!link_phase){link_read_start(MII_BMSR);link_phase=1;return;}
    if(link_phase==1){link_read_start(MII_BMSR);link_phase=2;return;} /* clear latched-low */
    u16 phy=(u16)ALX_GET_FIELD(value,ALX_MDIO_DATA);
    if(link_phase==2 && (phy&BMSR_LSTATUS)) {
        link_read_start(ALX_MII_GIGA_PSSR);link_phase=3;return;
    }
    int previous=hw.link_speed;
    if(link_phase==2) {hw.link_speed=SPEED_UNKNOWN;hw.duplex=DUPLEX_UNKNOWN;}
    else {
        int speed;
        switch(phy&ALX_GIGA_PSSR_SPEED) {
            case ALX_GIGA_PSSR_1000MBS:speed=SPEED_1000;break;
            case ALX_GIGA_PSSR_100MBS:speed=SPEED_100;break;
            case ALX_GIGA_PSSR_10MBS:speed=SPEED_10;break;
            default:speed=SPEED_UNKNOWN;break;
        }
        if(!(phy&ALX_GIGA_PSSR_SPD_DPLX_RESOLVED)||speed==SPEED_UNKNOWN) {
            link_phase=0;status="PHY speed/duplex unresolved";return;
        }
        hw.link_speed=speed;hw.duplex=(phy&ALX_GIGA_PSSR_DPLX)?DUPLEX_FULL:DUPLEX_HALF;
    }
    link_phase=0;link_waits=0;
    (void)apply_link(previous);
}
int ethernet_link(void) {
    if(!ready)return 0;
    if(!link_initializing){poll_link(1);return link_active;}
    int previous=hw.link_speed;
    if(alx_read_phy_link(&hw)!=0){status="PHY MDIO read failed";return 0;}
    return apply_link(previous);
}
int ethernet_init(u8 mac[6]) {
    u32 bar=0;
    ready=link_active=link_initializing=0;link_phase=link_waits=0;clear(&hw,sizeof(hw));status="QCA8172 not found";
    for(u32 b=0;b<256 && !bar;b++) for(u32 s=0;s<32 && !bar;s++) for(u32 f=0;f<8;f++) {
        device.address.bus=(u8)b; device.address.slot=(u8)s; device.address.function=(u8)f;
        u32 id=drv_pci_read(&device.address,0);
        if((u16)id==0xffff) { if(!f) break; else continue; }
        if(id!=0x10a01969U || (drv_pci_read(&device.address,8)>>16)!=0x0200U) continue;
        bar=drv_pci_bar(&device.address,0x10);
        if(!bar) { status="QCA8172 MMIO BAR unavailable"; return 0; }
        device.device=0x10a0; device.revision=(u8)drv_pci_read(&device.address,8);
        break;
    }
    if(!bar) return 0;
    hw.pdev=&device; hw.hw_addr=(u8*)(usize)bar; hw.mtu=1500;
    /* The chip may still be receiving for an earlier driver (SEMIREBOOT, boot
       ROM). Stop its queues while DMA is off, or it would write to RAM that
       belongs to somebody else by now. */
    drv_pci_write16(&device.address,4,(u16)((drv_pci_read(&device.address,4)|0x402U)&~4U));
    u8 power=drv_pci_cap(&device.address,1);
    if(power&&(drv_pci_read(&device.address,(u8)(power+4))&3U)) {
        drv_pci_write16(&device.address,(u8)(power+4),(u16)(drv_pci_read(&device.address,(u8)(power+4))&~0x8003U));
        drv_delay_us(10000);
    }
    alx_write_mem32(&hw,ALX_RXQ0,alx_read_mem32(&hw,ALX_RXQ0)&~ALX_RXQ0_EN);
    alx_write_mem32(&hw,ALX_TXQ0,alx_read_mem32(&hw,ALX_TXQ0)&~ALX_TXQ0_EN);
    alx_write_mem32(&hw,ALX_MAC_CTRL,alx_read_mem32(&hw,ALX_MAC_CTRL)&~(ALX_MAC_CTRL_RX_EN|ALX_MAC_CTRL_TX_EN));
    drv_delay_us(1000);
    drv_pci_enable(&device.address); drv_delay_us(1000);
    hw.imt=200; hw.dma_chnl=hw.max_dma_chnl=4; hw.ith_tpd=8; hw.smb_timer=400;
    hw.link_speed=SPEED_UNKNOWN; hw.duplex=DUPLEX_UNKNOWN;
    hw.rx_ctrl=ALX_MAC_CTRL_WOLSPED_SWEN|ALX_MAC_CTRL_MHASH_ALG_HI5B|
        ALX_MAC_CTRL_BRD_EN|ALX_MAC_CTRL_MULTIALL_EN|ALX_MAC_CTRL_PCRCE|ALX_MAC_CTRL_CRCE|   /* multicast: IPv6 */
        (7U<<ALX_MAC_CTRL_PRMBLEN_SHIFT);
    int started=0;
    for(u32 attempt=0;attempt<3&&!started;attempt++) {
        if(attempt)drv_delay_us(100000);
        alx_reset_pcie(&hw);
        /* Keep power-saving states disabled until the basic polling driver is stable. */
        alx_enable_aspm(&hw,false,false);
        alx_reset_phy(&hw);
        status="MAC reset failed";
        if(alx_reset_mac(&hw)) continue;
        status="MAC address could not be read";
        started=!alx_get_perm_macaddr(&hw,hw.mac_addr);
    }
    if(!started) return 0;
    copy(mac,hw.mac_addr,6);
    hw.adv_cfg=ADVERTISED_Autoneg|ADVERTISED_10baseT_Half|ADVERTISED_10baseT_Full|
               ADVERTISED_100baseT_Half|ADVERTISED_100baseT_Full;
    status="PHY autonegotiation setup failed";
    if(alx_setup_speed_duplex(&hw,hw.adv_cfg,0)) return 0;
    clear(tx,sizeof(tx)); clear(rfd,sizeof(rfd)); clear((void*)rrd,sizeof(rrd));
    for(u32 i=0;i<RX_COUNT;i++) rfd[i].addr=(u32)(usize)rx_data[i];
    tx_write=rrd_read=rx_read=poll_count=errors=overflows=0; rx_producer=RX_COUNT-1;
    alx_write_mem32(&hw,ALX_TX_BASE_ADDR_HI,0);
    alx_write_mem32(&hw,ALX_TPD_PRI0_ADDR_LO,(u32)(usize)tx);
    alx_write_mem32(&hw,ALX_TPD_RING_SZ,COUNT);
    alx_write_mem32(&hw,ALX_RX_BASE_ADDR_HI,0);
    alx_write_mem32(&hw,ALX_RFD_ADDR_LO,(u32)(usize)rfd);
    alx_write_mem32(&hw,ALX_RRD_ADDR_LO,(u32)(usize)rrd);
    alx_write_mem32(&hw,ALX_RFD_RING_SZ,RX_COUNT);
    alx_write_mem32(&hw,ALX_RRD_RING_SZ,RX_COUNT);
    alx_write_mem32(&hw,ALX_RFD_BUF_SZ,BUFFER);
    __asm__ volatile("":::"memory");
    alx_write_mem32(&hw,ALX_SRAM9,ALX_SRAM_LOAD_PTR);
    alx_configure_basic(&hw); alx_disable_rss(&hw);
    alx_write_mem32(&hw,ALX_IMR,0); alx_write_mem32(&hw,ALX_ISR,ALX_ISR_DIS);
    alx_write_mem16(&hw,ALX_RFD_PIDX,(u16)rx_producer);
    ready=link_initializing=1;
    for(u32 i=0;i<150 && !ethernet_link();i++) drv_delay_us(10000);
    link_initializing=0;
    return 1;
}
/* Interrupts off, queues and MAC stopped, MAC and DMA reset. The chip keeps the
   settings that it only loads after a bus reset (no trip through D3). */
int driver_shutdown(void) {
    if(!hw.hw_addr) return 0;
    ready=link_active=0; status="stopped";
    alx_write_mem32(&hw,ALX_ISR,ALX_ISR_DIS); alx_write_mem32(&hw,ALX_IMR,0);
    int rc=alx_reset_mac(&hw);
    drv_pci_write16(&device.address,4,(u16)(drv_pci_read(&device.address,4)&~4U));
    return rc?-1:0;
}
int ethernet_send(const u8* data,usize size) {
    if(!ready || !link_active || size<14 || size>BUFFER) return 0;
    u32 next=(tx_write+1)%COUNT;
    if(next==alx_read_mem16(&hw,ALX_TPD_PRI0_CIDX))return 0;
    copy(tx_data[tx_write],data,size);
    tx[tx_write].len=(u16)size; tx[tx_write].vlan_tag=0;
    tx[tx_write].adrl.addr=(u32)(usize)tx_data[tx_write];
    tx[tx_write].word1=1U<<31;
    __asm__ volatile("":::"memory");
    tx_write=next; alx_write_mem16(&hw,ALX_TPD_PRI0_PIDX,(u16)next);
    return 1;
}
int ethernet_set_raw_mode(int enabled) {
    if (!ready) return -1;
    u32 control=alx_read_mem32(&hw, ALX_MAC_CTRL);
    if (enabled) hw.rx_ctrl |= ALX_MAC_CTRL_PROMISC_EN;
    else hw.rx_ctrl &= ~ALX_MAC_CTRL_PROMISC_EN;
    control=(control&~ALX_MAC_CTRL_PROMISC_EN)|(hw.rx_ctrl&ALX_MAC_CTRL_PROMISC_EN);
    alx_write_mem32(&hw, ALX_MAC_CTRL, control);
    return 0;
}
int ethernet_receive(u8* data,usize capacity) {
    if(!ready) return 0;
    poll_link((++poll_count&8191U)==0);
    u32 w3=rrd[rrd_read].word3;
    if(!(w3&(1U<<31))) return 0;
    __asm__ volatile("":::"memory");
    u32 w0=rrd[rrd_read].word0, index=w0>>20, count=(w0>>16)&15, length=w3&0x3fff;
    last_status=w3; last_length=length;
    if(index>=RX_COUNT || index!=rx_read || count!=1) {
        errors++; ready=0; status="RX descriptor ownership error; DMA stopped";
        (void)alx_reset_mac(&hw); return -1;
    }
    int good=!(w3&((1U<<20)|(1U<<29))) && length>=18 && length<=BUFFER && length-4<=capacity;
    if(good) copy(data,rx_data[index],length-4); else errors++;
    rrd[rrd_read].word3=0;
    rrd_read=(rrd_read+1)%RX_COUNT; rx_read=(rx_read+1)%RX_COUNT;
    rx_producer=(rx_producer+1)%RX_COUNT;
    __asm__ volatile("":::"memory");
    alx_write_mem16(&hw,ALX_RFD_PIDX,(u16)rx_producer);
    return good?(int)(length-4):-1;
}
void ethernet_debug(struct NetDebugInfo* out) {
    out->mmio_base=(u32)(usize)hw.hw_addr;
    out->link_mbps=link_active?(u32)hw.link_speed:0;
    out->rx_offset=rx_read; out->capr=(u16)rrd_read;
    out->last_rx_status=(u16)(last_status>>16); out->last_rx_length=(u16)last_length;
    out->rx_errors=errors;
    /* Frames that found no room; the chip's counters start again when read. */
    if(ready) overflows+=alx_read_mem32(&hw,ALX_MIB_RX_OV_RXF)+alx_read_mem32(&hw,ALX_MIB_RX_OV_RRD);
    out->rx_overflows=overflows;
    text_copy(out->driver,"QCA8172",sizeof(out->driver));
    text_copy(out->device_status,status,sizeof(out->device_status));
}
