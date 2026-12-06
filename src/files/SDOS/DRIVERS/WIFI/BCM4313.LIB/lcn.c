/* SPDX-License-Identifier: ISC
 * Broadcom LCN receive-only adaptation. See vendor/brcmsmac/sdos/README.md.
 */
#include "radio.h"
typedef signed char s8;
typedef signed short s16;
typedef signed int s32;
typedef unsigned int uint;
typedef int bool;
#define true 1
#define false 0
#define NULL ((void*)0)
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define CHSPEC_CHANNEL(c) ((c)&255U)
#define CHSPEC_IS2G(c) (((c)&0xf000U)==0x2000U)
#define CHSPEC_IS5G(c) (!CHSPEC_IS2G(c))
#define CHSPEC_IS40(c) (((c)&0xc00U)==0xc00U)
#define LCNREV_IS(a,b) ((a)==(b))
#define BFL_FEM 0x800U
#define BFL_EXTLNA 0x1000U
#define BFL_FEM_BT 0x400000U
#define BFL_EXTLNA_5GHz 0x10000000U
#define BCMA_CC_PMU_CTL 0x600U
#define BCMA_CC_PMU_CTL_PLL_UPD 0x400U
#define LCNPHY_TBL_ID_TXPWRCTL 7U
#define LCNPHY_TBL_ID_PAPDCOMPDELTATBL 0x18U
struct phytbl_info {const void* tbl_ptr;u32 tbl_len,tbl_id,tbl_offset,tbl_width;};
struct lcnphy_radio_regs {u16 address;u8 init_a,init_g,do_init_a,do_init_g;};
struct brcms_phy_lcnphy {u32 lcnphy_bandedge_corr;bool lcnphy_spurmod;u8 lcnphy_rssi_vf,lcnphy_rssi_vc,lcnphy_rssi_gs;};
struct cc_port {u32 unused;};
struct bus_port {struct cc_port drv_cc;};
struct core_port {struct bus_port* bus;};
struct shared_port {u32 boardflags,boardrev;void* physhim;};
struct brcms_phy {
    struct {u32 phy_rev;} pubpi;
    struct {struct brcms_phy_lcnphy* pi_lcnphy;} u;
    struct shared_port* sh;
    struct core_port* d11core;
    u32 xtalfreq;
    u16 radio_chanspec;
    bool temppwrctrl_capable;
};
static const struct WifiHwIo* hw;
static int fault;
static struct brcms_phy pi_state;
static struct brcms_phy_lcnphy lcn_state;
static struct shared_port shared;
static struct bus_port bus;
static struct core_port core={&bus};
static void* memset(void* p,int v,unsigned long n) {u8* b=p;while(n--)*b++=(u8)v;return p;}
static void delay(u32 us) {hw->core.delay(hw->core.context,us);}
#define udelay(us) delay(us)
#define mdelay(ms) delay((ms)*1000U)
#define SPINWAIT(condition,us) do {u32 left=(us)/10U;while((condition)&&left--)delay(10);if(condition)fault=1;}while(0)
static u16 r16(u32 reg) {return fault?0xffffU:hw->read16(hw->core.context,reg);}
static void w16(u32 reg,u16 value) {if(!fault)hw->write16(hw->core.context,reg,value);}
static u16 read_phy_reg(struct brcms_phy* pi,u16 reg) {
    (void)pi;w16(0x3fc,reg);(void)r16(0x3fc);return r16(0x3fe);
}
static void write_phy_reg(struct brcms_phy* pi,u16 reg,u16 value) {
    (void)pi;w16(0x3fc,reg);(void)r16(0x3fc);w16(0x3fe,value);(void)r16(0x3e0);
}
static void mod_phy_reg(struct brcms_phy* p,u16 r,u16 mask,u16 v){write_phy_reg(p,r,(read_phy_reg(p,r)&~mask)|(v&mask));}
static void and_phy_reg(struct brcms_phy* p,u16 r,u16 v){write_phy_reg(p,r,read_phy_reg(p,r)&v);}
static void or_phy_reg(struct brcms_phy* p,u16 r,u16 v){write_phy_reg(p,r,read_phy_reg(p,r)|v);}
static u16 read_radio_reg(struct brcms_phy* p,u16 reg) {
    (void)p;w16(0x3d8,reg|0x200U);(void)r16(0x3d8);return r16(0x3da);
}
static void write_radio_reg(struct brcms_phy* p,u16 reg,u16 value) {
    (void)p;w16(0x3d8,reg);(void)r16(0x3d8);w16(0x3da,value);(void)r16(0x3e0);
}
static void mod_radio_reg(struct brcms_phy* p,u16 r,u16 mask,u16 v){write_radio_reg(p,r,(read_radio_reg(p,r)&~mask)|(v&mask));}
static void and_radio_reg(struct brcms_phy* p,u16 r,u16 v){write_radio_reg(p,r,read_radio_reg(p,r)&v);}
static void or_radio_reg(struct brcms_phy* p,u16 r,u16 v){write_radio_reg(p,r,read_radio_reg(p,r)|v);}
static int cc_map(void) {
    if(!hw->core.map(hw->core.context,0x18000000U)){fault=1;return 0;}return 1;
}
static void cc_done(void) {if(!hw->core.map(hw->core.context,0x18001000U))fault=1;}
static void bcma_chipco_pll_write(struct cc_port* c,u32 index,u32 value) {
    (void)c;if(!cc_map())return;
    hw->core.write(hw->core.context,0x660,index);(void)hw->core.read(hw->core.context,0x660);
    hw->core.write(hw->core.context,0x664,value);(void)hw->core.read(hw->core.context,0x664);cc_done();
}
static void bcma_chipco_pll_maskset(struct cc_port* c,u32 index,u32 mask,u32 value) {
    (void)c;if(!cc_map())return;
    hw->core.write(hw->core.context,0x660,index);(void)hw->core.read(hw->core.context,0x660);
    u32 old=hw->core.read(hw->core.context,0x664);
    hw->core.write(hw->core.context,0x664,(old&mask)|value);(void)hw->core.read(hw->core.context,0x664);cc_done();
}
static void bcma_cc_set32(struct cc_port* c,u32 reg,u32 value) {
    (void)c;if(!cc_map())return;
    hw->core.write(hw->core.context,reg,hw->core.read(hw->core.context,reg)|value);
    (void)hw->core.read(hw->core.context,reg);cc_done();
}
static void wlapi_switch_macfreq(void* unused,bool spur) {
    (void)unused;w16(0x62e,spur?0x7ce0:0xcccd);w16(0x630,0xc);
}
static void wlc_phy_write_table(struct brcms_phy* p,const struct phytbl_info* t,u16 addr,u16 hi,u16 lo) {
    if(t->tbl_id>63U || t->tbl_offset>1023U || t->tbl_len>1024U-t->tbl_offset ||
       (t->tbl_width!=8U && t->tbl_width!=16U && t->tbl_width!=32U)){fault=1;return;}
    write_phy_reg(p,addr,(u16)((t->tbl_id<<10)|t->tbl_offset));
    for(u32 i=0;i<t->tbl_len;i++) {
        u32 v=t->tbl_width==32?((const u32*)t->tbl_ptr)[i]:t->tbl_width==16?((const u16*)t->tbl_ptr)[i]:((const u8*)t->tbl_ptr)[i];
        if(t->tbl_width==32)write_phy_reg(p,hi,(u16)(v>>16));
        write_phy_reg(p,lo,(u16)v);
    }
}
#include "lcn_radio.inc"
#include "lcn_tables_decl.inc"
#include "lcn_tables.inc"
#include "lcn_rx.inc"

int wifi_lcn_channel(u8 channel) {
    if(!hw || fault || channel<1 || channel>13)return -1;
    struct brcms_phy* p=&pi_state;
    p->radio_chanspec=(u16)(0x2b00U|channel); /* 2 GHz, 20 MHz, no sideband. */
    wlc_lcnphy_set_chanspec_tweaks(p,p->radio_chanspec);
    wlc_lcnphy_radio_2064_channel_tune_4313(p,channel);
    delay(1000);wlc_lcnphy_toggle_afe_pwdn(p);
    write_phy_reg(p,0x657,lcnphy_sfo_cfg[channel-1].ptcentreTs20);
    write_phy_reg(p,0x658,lcnphy_sfo_cfg[channel-1].ptcentreFactor);
    (void)wlc_lcnphy_load_tx_iir_filter(p,false,2);
    (void)wlc_lcnphy_load_tx_iir_filter(p,true,0);
    mod_phy_reg(p,0x4eb,7,1);
    /* wlc_lcnphy_deaf_mode(false): the omitted TX calibration normally
       restores these receive enables. Preserve antenna selection bits. */
    mod_phy_reg(p,0x4b0,1U<<5,0);
    mod_phy_reg(p,0x4b1,1U<<9,0);
    mod_phy_reg(p,0x410,0xe0U,0x60U);
    return fault?-1:0;
}
int wifi_lcn_init(const struct WifiHwIo* io,const struct WifiInfo* device,u32 phyrev) {
    if(!io || !io->read16 || !io->write16 || !device || phyrev>2)return -1;
    hw=io;fault=0;memset(&pi_state,0,sizeof(pi_state));memset(&lcn_state,0,sizeof(lcn_state));
    shared.boardflags=device->board_flags;shared.boardrev=device->board_revision;
    pi_state.sh=&shared;pi_state.d11core=&core;pi_state.u.pi_lcnphy=&lcn_state;
    /* BCM4313 has a fixed 20 MHz ALP crystal (bcma_pmu_get_alp_clock). */
    pi_state.xtalfreq=20000000U;pi_state.pubpi.phy_rev=phyrev;pi_state.radio_chanspec=0x2b01;
    lcn_state.lcnphy_rssi_vf=device->calibration[0xa4]&15U;
    lcn_state.lcnphy_rssi_vc=device->calibration[0xa4]>>4;
    lcn_state.lcnphy_rssi_gs=device->calibration[0xa5]&7U;
    struct brcms_phy* p=&pi_state;
    and_phy_reg(p,0x43b,(u16)~7U);
    and_phy_reg(p,0x44c,(u16)~0x1f00U);and_phy_reg(p,0x4b0,(u16)~0x808U);and_phy_reg(p,0x4f9,(u16)~8U);
    or_phy_reg(p,0x44a,0x80);and_phy_reg(p,0x44a,0x7f);
    wlc_lcnphy_afe_clk_init(p,1);write_phy_reg(p,0x60a,0xa0);write_phy_reg(p,0x46a,25);
    wlc_lcnphy_baseband_init(p);wlc_lcnphy_radio_init(p);
    if(fault)return -2;
    /* Select the fitted antenna(s), rather than assuming antenna zero. */
    u8 antennas=device->calibration[0x9c]&3U;
    if(antennas)mod_phy_reg(p,0x410,3U,antennas==3U?2U:antennas==2U?1U:0U);
    /* No automatic transmit power control or TX DMA in a passive scan. */
    mod_phy_reg(p,0x4a4,0xe000U,0);
    mod_phy_reg(p,0x448,1U<<14,1U<<14);delay(100);mod_phy_reg(p,0x448,1U<<14,0);
    return wifi_lcn_channel(1);
}
void wifi_lcn_stop(void) {hw=0;}

int wifi_lcn_tx_prepare(const struct WifiInfo* device) {
    if(!hw || fault || device->nvm_status!=1U || device->d11_revision!=24U ||
       device->board_revision!=0x1206U || device->board_flags!=0x2200U ||
       pi_state.pubpi.phy_rev!=1U)return -1;
    struct brcms_phy* p=&pi_state;
    /* Initial 1 Mbps bring-up uses the lowest-gain entry, never the upstream
       fixed index 52/high-power default. Closed-loop TX power/rate adaptation
       remains separate from this conservative association path. */
    const struct lcnphy_tx_gain_tbl_entry* g=&dot11lcnphy_2GHz_gaintable_rev0[127];
    wlc_lcnphy_load_tx_gain_table(p,dot11lcnphy_2GHz_gaintable_rev0);
    mod_phy_reg(p,0x4a4,0xe000U,0);
    struct lcnphy_txgains gains={15,g->pga,g->pad,g->dac};
    wlc_lcnphy_set_tx_gain(p,&gains);wlc_lcnphy_set_pa_gain(p,0x60);
    wlc_lcnphy_set_bbmult(p,g->bb_mult);wlc_lcnphy_set_tx_gain_override(p,true);
    return fault?-1:0;
}
