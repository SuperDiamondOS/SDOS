#ifndef SDOS_WIFI_MANAGEMENT_H
#define SDOS_WIFI_MANAGEMENT_H
#include "wifi_driver.h"

#define WIFI_SCAN_MAX 32U
#define WIFI_MGMT_IDLE 0U
#define WIFI_MGMT_SCAN 1U
#define WIFI_MGMT_AUTH 2U
#define WIFI_MGMT_ASSOC 3U
#define WIFI_MGMT_ASSOCIATED 4U
#define WIFI_MGMT_FAILED 5U
#define WIFI_MGMT_COMPLETE 6U
#define WIFI_ERROR_RADIO (-20)
#define WIFI_ERROR_TIMEOUT (-21)
#define WIFI_ERROR_REJECTED (-22)
#define WIFI_ERROR_SECURITY (-23)

/* The adapter supplies raw management frames without PHY headers or FCS.
   allowed_channels is a board/regulatory-derived mask, never guessed here. */
struct WifiRadioIo {
    void* context;
    int (*channel)(void*,u8);
    int (*receive)(void*,u8*,usize,usize*);
    int (*transmit)(void*,const u8*,usize);
    u16 allowed_channels;
    u8 mac[6];
};
struct WifiScanEntry {
    struct WifiNetwork network;
    u16 capability;
    u8 rates[16],rate_count;
    u8 rsn[128],rsn_length;
    u16 ht_cap;
    u8 ht_mcs,ht_present,ht_primary,ht_operation,wmm;
    u8 qos_aifs,qos_cwmin,qos_cwmax;
    int signal_dbm,signal_valid;
};
struct WifiManagement {
    struct WifiRadioIo radio;
    u32 state,deadline,count;
    int error;
    u16 sequence,aid,peer_status;
    u8 channel;
    u8 ht_requested,ht_enabled,ht_fallback;
    struct WifiScanEntry selected,networks[WIFI_SCAN_MAX];
};
struct WifiManagementApi {
    u32 version,state_size;
    int (*scan)(struct WifiManagement*,const struct WifiRadioIo*,u32);
    int (*connect)(struct WifiManagement*,const struct WifiRadioIo*,
                   const struct WifiScanEntry*,const char*,u32);
    int (*poll)(struct WifiManagement*,u32);
    void (*cancel)(struct WifiManagement*);
};
int wifi_scan_begin(struct WifiManagement*,const struct WifiRadioIo*,u32);
int wifi_connect_begin(struct WifiManagement*,const struct WifiRadioIo*,
                        const struct WifiScanEntry*,const char*,u32);
int wifi_management_poll(struct WifiManagement*,u32);
void wifi_management_cancel(struct WifiManagement*);
const struct WifiManagementApi* wifi_management_api(void);
#endif
