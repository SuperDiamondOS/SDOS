#ifndef SDOS_WIFI_HOTSPOT_H
#define SDOS_WIFI_HOTSPOT_H
#include "wifi_session.h"

#define WIFI_HOTSPOT_ENABLE 16U
#define WIFI_HOTSPOT_DISABLE 17U
#define WIFI_HOTSPOT_STATUS 18U
#define WIFI_HOTSPOT_SETPASSWD 19U
#define WIFI_HOTSPOT_OTP 20U
#define WIFI_HOTSPOT_MODE 21U
#define WIFI_HOTSPOT_DRIVER_VERSION 3U
#define WIFI_HOTSPOT_MAX_CLIENTS 64U
#define WIFI_HOTSPOT_DEFAULT_OTP_SECONDS 300U
#define WIFI_HOTSPOT_MAX_OTP_SECONDS 86400U
#define WIFI_HOTSPOT_OPEN 0U
#define WIFI_HOTSPOT_PASSWORD 1U
#define WIFI_HOTSPOT_OTP_ONLY 2U
/* Discovery only: hiding the SSID does not provide encryption or privacy. */
#define WIFI_HOTSPOT_HIDDEN_SSID 1U
#define WIFI_HOTSPOT_KNOWN_FLAGS WIFI_HOTSPOT_HIDDEN_SSID

enum WifiHotspotError {
    WIFI_HOTSPOT_INVALID=-100, WIFI_HOTSPOT_BUSY=-101,
    WIFI_HOTSPOT_UNSUPPORTED=-102, WIFI_HOTSPOT_NO_UPLINK=-103,
    WIFI_HOTSPOT_PERMISSION=-104, WIFI_HOTSPOT_NO_ENTROPY=-105,
    WIFI_HOTSPOT_NOT_RUNNING=-106, WIFI_HOTSPOT_NO_PASSWORD=-107,
    WIFI_HOTSPOT_ABI_MISMATCH=-108
};

struct WifiHotspotConfig {
    u32 size,mode,channel;
    char ssid[33],password[65];
    u32 flags;
};
struct WifiHotspotPassword { u32 size; char password[65]; };
struct WifiHotspotMode { u32 size,mode; };
struct WifiHotspotOtpRequest { u32 size,timeout_seconds; };
/* Only the OTP creation call returns this secret; status never does. */
struct WifiHotspotOtp { u32 size,timeout_seconds; char password[33]; };
struct WifiHotspotClient {
    u8 mac[6],address[4];
    u32 associated,authorized,used_otp,rx_packets,tx_packets,session_id;
    /* PHY rates/capability in kbps (0=not reported), not IP throughput. ht20 is 0/1.
       ACKed/failed count completed data frames; retries count extra attempts. */
    u32 tx_rate_kbps,tx_max_kbps,tx_acked,tx_retries,tx_failed,ht20;
};
struct WifiHotspotStatus {
    u32 size,active,mode,channel,clients,uplink_ready;
    int error;
    char ssid[33],stage[128];
    u8 mac[6],address[4],netmask[4],uplink_address[4];
    u32 otp_available,otp_seconds_left,rx_packets,tx_packets,dropped;
    struct WifiHotspotClient stations[WIFI_HOTSPOT_MAX_CLIENTS];
    /* Driver-only wrapping counters, never combined with router counters.
       RX/queue drops are subsets of driver_dropped, not additive totals. */
    u32 driver_dropped,rx_dropped,rx_queue_dropped,tx_queue_dropped;
    /* tx_busy counts backpressure events, not necessarily discarded frames.
       TX pending includes software/power-save queues and in-flight DMA;
       RX pending counts decoded Ethernet frames waiting for routing. */
    u32 tx_busy,tx_acked,tx_retries,tx_failed,tx_pending,rx_pending;
    /* Router-only counters. tx_busy counts upstream NET_ROUTE_AGAIN events;
       pending is the total upstream + downstream retry queue occupancy. */
    u32 router_dropped_malformed,router_dropped_policy,router_dropped_full,router_dropped_expired;
    u32 router_tx_errors,router_tx_busy,router_pending;
    /* Downstream = router-to-Wi-Fi. busy counts rejected send attempts, retries
       counts poll retry attempts; expired/full are subsets of router drops. */
    u32 router_downstream_pending,router_downstream_busy,router_downstream_retries;
    u32 router_downstream_expired,router_downstream_full;
};

/* Version 3 appends config flags; version 2 changed client/status layout. Rebuild callers,
   kernel and driver together; successful status producers must set size.
   Kernel-owned radio service: packet buffers are copied before returning. */
struct WifiHotspotDriverApi {
    u32 version,size;
    int (*start)(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiHotspotStatus*,usize);
    int (*stop)(void);
    int (*control)(u32,const void*,void*,usize);
    int (*status)(struct WifiHotspotStatus*,usize);
    void (*poll)(void);
    int (*send)(const u8*,usize);
    int (*receive)(u8*,usize);
};
typedef const struct WifiHotspotDriverApi* (*wifi_hotspot_api_fn)(void);
#endif
