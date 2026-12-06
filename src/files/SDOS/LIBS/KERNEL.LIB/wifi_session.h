#ifndef SDOS_WIFI_SESSION_H
#define SDOS_WIFI_SESSION_H
#include "user_api.h"
#define WIFI_CONTROL_CONNECT 1U
#define WIFI_CONTROL_STATUS 2U
#define WIFI_CONTROL_DISCONNECT 3U
#define WIFI_CONTROL_SCAN 4U
#define WIFI_VISIBLE_MAX 32U
struct WifiVisibleNetwork {
    char ssid[33];u8 bssid[6],channel,security;
    int signal_dbm,signal_valid;
};
struct WifiNetworkList {
    u32 size,count;int error;char stage[96];
    struct WifiVisibleNetwork networks[WIFI_VISIBLE_MAX];
};
enum WifiEapolReject {
    WIFI_EAPOL_OK, WIFI_EAPOL_LENGTH, WIFI_EAPOL_VERSION, WIFI_EAPOL_TYPE,
    WIFI_EAPOL_DESCRIPTOR, WIFI_EAPOL_KEY_DATA, WIFI_EAPOL_FLAGS,
    WIFI_EAPOL_KEY_LENGTH, WIFI_EAPOL_REPLAY, WIFI_EAPOL_STATE,
    WIFI_EAPOL_MIC, WIFI_EAPOL_NONCE, WIFI_EAPOL_UNWRAP, WIFI_EAPOL_RSN
};
struct WifiConnectRequest {
    char ssid[33];
    char password[65];
    u8 bssid[6];
    u8 use_bssid,open,legacy;
};
struct WifiConnectionStatus {
    u32 size,connected,channel,aid,tx_submitted,tx_completed,tx_status,rx_frames;
    u32 tx_phy_status;
    int error;
    u8 bssid[6],mac[6];
    char ssid[33],stage[128];
    /* Protocol metadata only: never include passwords, nonces or keys. */
    u32 handshake_state,eapol_rx,eapol_tx,eapol_starts,eapol_ignored,eapol_mic_failures;
    u32 rx_ap_data,rx_filtered,rx_bad_llc,rx_bad_frames,last_rx_fc,last_rx_status;
    u32 last_eapol_version,last_eapol_type,last_eapol_descriptor,last_eapol_key_info;
    u32 last_eapol_length,last_eapol_bytes,last_eapol_reject;
    u32 tx_rate_kbps,tx_acked,tx_retries,tx_failed;
    /* PHY rates, not measured IP throughput. HT20 RX may use short GI;
       TX remains long GI. The AP independently chooses its sending rate. */
    u32 ht20,ht_fallback,tx_max_kbps,rx_rate_kbps,rx_bytes,tx_bytes;
};
typedef int (*wifi_connect_fn)(const struct KernelApi*,const struct WifiConnectRequest*,struct WifiConnectionStatus*,usize);
typedef int (*wifi_disconnect_fn)(void);
typedef int (*wifi_status_fn)(struct WifiConnectionStatus*,usize);
#endif
