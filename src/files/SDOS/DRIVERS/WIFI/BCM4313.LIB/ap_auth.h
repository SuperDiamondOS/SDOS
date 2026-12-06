/* SPDX-License-Identifier: ISC */
#ifndef SDOS_WIFI_AP_AUTH_H
#define SDOS_WIFI_AP_AUTH_H
#include "crypto.h"
#include "wifi_hotspot.h"

#define WIFI_AP_AUTH_OUTPUT 256U
#define WIFI_AP_AUTH_RSN_MAX 258U
#define WIFI_AP_AUTH_RETRY_MS 1000U
#define WIFI_AP_AUTH_PHASE_MS 4000U
#define WIFI_AP_AUTH_MAX_SENDS 4U
#define WIFI_AP_AUTH_IGNORED 0
#define WIFI_AP_AUTH_TX 1
#define WIFI_AP_AUTH_AUTHORIZED 2
enum WifiApAuthState {
    WIFI_AP_AUTH_IDLE, WIFI_AP_AUTH_M1, WIFI_AP_AUTH_M3,
    WIFI_AP_AUTH_DONE, WIFI_AP_AUTH_FAILED
};
struct WifiApCredentials;
struct WifiApClient {
    struct WifiApCredentials* owner;
    u8 mac[6],anonce[32],snonce[32],ptk[48],gtk[16];
    u8 assoc_rsn[WIFI_AP_AUTH_RSN_MAX];
    usize assoc_rsn_len;
    u8 packet[WIFI_AP_AUTH_OUTPUT];
    usize packet_len;
    u64 replay;
    u32 state,used_otp,last_reject,phase_start,last_send,sends;
    int error;
};
struct WifiApCredentials {
    u8 ssid[32],aa[6],pmk[32],otp_pmk[32];
    usize ssid_len;
    u32 initialized,mode,password_valid,otp_active,otp_start,otp_duration_ms;
    u64 replay;
    struct WifiApClient* clients[WIFI_HOTSPOT_MAX_CLIENTS];
    struct WifiApClient* otp_owner;
};
/* Advertise this WPA2-PSK/CCMP RSN IE. M2 must match the association RSN IE,
   which may differ from this AP IE (capabilities, PMKIDs, suite lists).
   No WPA1, TKIP, PMF, group rekey, or in-place pairwise rekey is supported. */
extern const u8 wifi_ap_rsn[22];

/* All calls for a credentials object MUST be serialized, including status.
   Initialize credentials once, on fresh storage; clear before reinitializing.
   Zero-initialize caller-owned clients; keep addresses stable until reset.
   No heap/global auth state. WIFI_HOTSPOT_MAX_CLIENTS registered clients,
   including failed ones.
   now_ms is monotonic modulo 2^32. Poll/status at least once per 2^31 ms.
   Credential changes invalidate all clients. Parent must close controlled
   ports, kick clients and discard installed keys/PN state on such changes.
   OTP replacement/expiry/consumption never revokes already authorized peers.
   Password is 8..63 printable ASCII or 64 hex digits; NULL/empty clears it
   except in PASSWORD mode. OPEN has no EAPOL; begin authorizes immediately. */
int wifi_ap_credentials_init(struct WifiApCredentials*,const u8*,usize,
                             const u8[6],u32,const char*);
void wifi_ap_credentials_clear(struct WifiApCredentials*);
int wifi_ap_set_mode(struct WifiApCredentials*,u32);
int wifi_ap_set_password(struct WifiApCredentials*,const char*);
/* timeout 0 selects 300 seconds; otherwise 1..86400. Output only on success,
   32 hex characters (128 random bits), never retained in shared state. */
int wifi_ap_generate_otp(struct WifiApCredentials*,u32,u32,char[33]);
/* available excludes a reserved OTP; seconds_left includes reserved time.
   Status also expires OTPs and releases timed-out reservations. */
void wifi_ap_otp_status(struct WifiApCredentials*,u32,u32*,u32*);

/* Raw EAPOL, not Ethernet/LLC. Parent validates source MAC, association and
   BSSID and routes only to its matching client. Input may include trailing
   link padding. out must not overlap input or state and have >=256 bytes.
   0=no output, 1=output, 2=newly authorized, negative=WifiHotspotError.
   Install TK (ptk+32) ONLY on the single 2 event, start TX PN at 1 and RX PN
   at 0. Retransmits/duplicate M4 never produce a second authorization event.
   Keep ptk/GTK secret. The unique per-client GTK (key ID 1, RSC 0) is sent
   only for interoperability, NOT for actual group traffic: convert all
   multicast/broadcast to pairwise-encrypted unicast and enforce strict
   station isolation; never accept station-originated GTK traffic. No PN
   counters are managed here. Rekey before PN exhaustion by reset/reassociate.
   Failed clients must be reset by parent; reset/clear wipe key material. */
int wifi_ap_client_begin(struct WifiApCredentials*,struct WifiApClient*,
                         const u8[6],const u8*,usize,u32,u8*,usize,usize*);
int wifi_ap_client_input(struct WifiApCredentials*,struct WifiApClient*,
                         const u8*,usize,u32,u8*,usize,usize*);
int wifi_ap_client_poll(struct WifiApCredentials*,struct WifiApClient*,
                        u32,u8*,usize,usize*);
void wifi_ap_client_reset(struct WifiApCredentials*,struct WifiApClient*);
int wifi_ap_client_authorized(const struct WifiApClient*);
int wifi_ap_client_used_otp(const struct WifiApClient*);
#endif
