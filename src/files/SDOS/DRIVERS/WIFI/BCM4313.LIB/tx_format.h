#ifndef SDOS_WIFI_TX_FORMAT_H
#define SDOS_WIFI_TX_FORMAT_H
#include "wifi_driver.h"
int wifi_d11_tx_packet(u8*,usize,const u8*,usize,u8,u16,usize*);
int wifi_d11_tx_packet_rate(u8*,usize,const u8*,usize,u8,u16,u8,usize*);
int wifi_d11_tx_packet_rates(u8*,usize,const u8*,usize,u8,u16,u8,u8,usize*);
struct WifiTxRates {
    u32 supported;
    u8 current;
    u16 good, threshold;
};
void wifi_tx_rates_init(struct WifiTxRates*,const u8*,usize);
void wifi_tx_rates_ht(struct WifiTxRates*,u8);
u32 wifi_rate_kbps(u8);
u32 wifi_tx_max_kbps(const struct WifiTxRates*);
u8 wifi_tx_rate(const struct WifiTxRates*);
void wifi_tx_feedback(struct WifiTxRates*,u8,u16,u16);
struct WifiApTxRates {
    struct WifiTxRates base;
    u32 proven;
    u8 samples,good,failed;
};
void wifi_ap_tx_rates_init(struct WifiApTxRates*,const u8*,usize,u8);
u8 wifi_ap_tx_rate(const struct WifiApTxRates*);
u8 wifi_ap_tx_fallback(const struct WifiApTxRates*);
void wifi_ap_tx_feedback(struct WifiApTxRates*,u8,u16,u16);
u32 wifi_tx_airtime_us(u8,usize);
#endif
