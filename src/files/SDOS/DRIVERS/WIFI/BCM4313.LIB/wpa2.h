/* SPDX-License-Identifier: ISC */
#ifndef SDOS_WIFI_WPA2_H
#define SDOS_WIFI_WPA2_H
#include "crypto.h"
#include "wifi_session.h"
struct WifiWpa {
    u8 pmk[32],ptk[48],snonce[32],anonce[32],aa[6],sa[6];
    u8 rsn[128],rsn_len,gtk[4][16],gtk_valid[4];
    u64 replay,m3_replay,rx_pn[17],group_pn[4][17],tx_pn;
    u8 m3_mic[16];
    u32 state,last_reject,mic_failures;
};
/* 0 = unsupported/malformed RSN, 1 = WPA2-PSK with CCMP, optional PMF. */
int wifi_rsn_supported(const u8*,usize);
int wifi_wpa_init(struct WifiWpa*,const char*,const u8*,usize,const u8[6],const u8[6],const u8*,usize,const u8[32]);
/* 1 = reply produced; 0 = ignored; negative = authentication failed. */
int wifi_wpa_receive(struct WifiWpa*,const u8*,usize,u8*,usize*);
usize wifi_rsn_request(u8*);
#endif
