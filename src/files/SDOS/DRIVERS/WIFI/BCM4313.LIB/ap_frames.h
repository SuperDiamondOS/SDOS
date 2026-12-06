/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDOS_WIFI_AP_FRAMES_H
#define SDOS_WIFI_AP_FRAMES_H
#include "wifi_hotspot.h"
#define WIFI_AP_CAP_HT20 1U
#define WIFI_AP_CAP_RX_SGI20 2U
#define WIFI_AP_TIM_BYTES 9U
#define WIFI_AP_AID_MAX 64U
#define WIFI_AP_AMSDU_MAX 3839U
struct WifiApPeerCaps {
    u8 rates[16],rate_count,ht_mcs,wmm,ht20,sgi20;
    u16 ht_cap;
};
/* Rates are unique recognized 500-kbps codes (no basic-rate marker).
   ht_mcs is the peer RX MCS0..7 mask available for AP TX. TX is ALWAYS long
   GI. sgi20 records the intersection, not permission for short-GI TX.
   features=0 is legacy-only; RX_SGI20 requires HT20 and the existing LCN RX
   path. HT needs WMM and basic MCS0. No HT40/LDPC/STBC/greenfield/HE/EHT.
   Return IEEE association status (0 success); zero peer on any error. */
int wifi_ap_association_caps(const u8*,usize,const char*,int,u32,struct WifiApPeerCaps*);
/* Rates plus WMM/HT capability and operation IEs; peer=NULL advertises AP
   capabilities, otherwise emits only negotiated extensions. 96 bytes suffice.
   WMM uses AIFSN=7, ECWmin=5, ECWmax=10, TXOP=0 for all four ACs; no U-APSD.
   Parent must set matching timing and decline ADDBA (no BA/reorder engine).
   HT RX requires the authenticated AP A-MSDU path below before advertising. */
usize wifi_ap_capability_ies(u8*,usize,u8,u32,const struct WifiApPeerCaps*);
/* pending holds little-bit-order AID bits, NOT station-index bits: AID 64
   is pending[8]&1. AID 0/high unused bits are cleared; no group buffering.
   pending_bytes=0 emits an empty TIM. Maximum 9 bytes. The largest beacon is
   206 bytes (212 with hardware's 6-byte PLCP): max SSID, 64 clients, WPA2
   and HT20. Probe responses have no TIM. Hidden beacons carry a zero-length
   SSID IE; directed probe responses still carry the real SSID. This is not security.
   Constructors return 0 without output mutation on error/short capacity. */
usize wifi_ap_beacon_ex(u8*,usize,const struct WifiHotspotConfig*,const u8[6],u16,
                        const u8* pending,usize pending_bytes,u32 features,
                        u32 tsf_low,u32 tsf_high,int probe,const u8* dest);
/* Reject malformed/duplicate SSID IEs and unknown flags. Hidden mode only
   matches a nonempty, exact directed SSID; visible mode also accepts wildcard. */
int wifi_ap_probe_matches_ex(const u8*,usize,const char*,u32 flags);
/* Parent verifies association/address binding and CCMP before conversion.
   Protected bit must be cleared by successful decrypt. Accept ordinary data
   or negotiated QoS TID0..7, normal ACK; reject HTC, fragments and A-MSDU.
   Ignore ToDS QoS queue-size/TXOP hints (bit 4 and the upper control byte).
   Use per-TID replay and sequence state (non-QoS index 16). TX tid=1 matches
   existing FIFO 0; a non-WMM peer gets ordinary data regardless of tid. */
int wifi_ap_to_ethernet_peer(const u8*,usize,const struct WifiApPeerCaps*,u8*,usize);
usize wifi_ap_from_ethernet_peer(const u8*,usize,const u8[6],const u8[6],u16,
                                const struct WifiApPeerCaps*,u8,u8*,usize);
/* AP ToDS aggregates only, after authorization + CCMP and before delivery.
   Validate the ENTIRE aggregate before releasing any subframe. Inner SA must
   match outer transmitter; unicast DA must be AP receiver, multicast may
   reach router policy only. Reject SNAP-as-DA injection, aggregated EAPOL,
   malformed padding/lengths, >3839 aggregate bytes, and >1500 MSDU payloads.
   validate: 0 success/-1 error. next: Ethernet bytes/0 end/-1 error; cursor
   starts at 0 and advances only on success. Buffers must not overlap. */
int wifi_ap_amsdu_validate(const u8*,usize,const struct WifiApPeerCaps*);
int wifi_ap_amsdu_next(const u8*,usize,const struct WifiApPeerCaps*,usize*,u8*,usize);
/* Compatibility entry points: legacy-only behavior, original signatures. */
usize wifi_ap_beacon(u8*,usize,const struct WifiHotspotConfig*,const u8[6],u16,u16,u32,u32,int,const u8*);
int wifi_ap_probe_matches(const u8*,usize,const char*);
int wifi_ap_association(const u8*,usize,const char*,int,u8[22]);
int wifi_ap_to_ethernet(const u8*,usize,u8*,usize);
usize wifi_ap_from_ethernet(const u8*,usize,const u8[6],const u8[6],u16,u8*,usize);
#endif
