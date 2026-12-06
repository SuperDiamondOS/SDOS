/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDOS_WIFI_RADIO_H
#define SDOS_WIFI_RADIO_H
#include "management.h"
#include "ucode.h"

struct WifiHwIo {
    struct WifiCoreIo core;
    u16 (*read16)(void*,u32);
    void (*write16)(void*,u32,u16);
};
struct WifiScanResult {
    u32 count,received,rejected,channel,phy_version,radio_id;
    u32 maccontrol,macstatus,psmdebug,clock,rxstatus0,rxstatus1,restored;
    int error;
    char stage[96];
    struct WifiScanEntry networks[WIFI_SCAN_MAX];
    u32 reset_before,reset_status_before,ioctl_before;
    u32 reset_after,reset_status_after,ioctl_after;
    u32 receive_diagnostics,receive_ioctl,phydebug,phydebug_seen;
    u32 phy_receive_control,phy_rf_override,phy_rf_override_value;
    u32 mac_rx_start,mac_bad_plcp,mac_bad_fcs,mac_beacons,mac_rx_overflow;
    u32 dma_align_required,dma_expected_base,dma_control,dma_base_low,dma_base_high,dma_pointer;
    u32 dma_irq_status,mac_channel_status,pci_status,rx_first_length;
};
typedef int (*wifi_scan_fn)(const struct KernelApi*,struct WifiScanResult*,usize);
int bcm4313_scan(const struct KernelApi*,struct WifiScanResult*,usize);
int wifi_lcn_init(const struct WifiHwIo*,const struct WifiInfo*,u32);
int wifi_lcn_channel(u8 channel);
int wifi_lcn_tx_prepare(const struct WifiInfo*);
void wifi_lcn_stop(void);
/* D11's DMA header contains an offset-38 PLCP header, optional pad and FCS. */
int wifi_d11_frame(const u8*,usize,const u8**,usize*);
u32 wifi_d11_rx_rate(const u8*,usize);
int wifi_d11_rssi(const u8*,usize);
int wifi_initvals_validate(const u8*,usize);
#endif
