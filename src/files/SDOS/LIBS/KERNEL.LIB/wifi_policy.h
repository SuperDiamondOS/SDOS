#ifndef SDOS_WIFI_POLICY_H
#define SDOS_WIFI_POLICY_H

/* Pointer-free ABI: identical layout on i686, x86_64 and ARM32. */
#define WIFI_ROUTER_DEVICE_QUERY 46U
#define WIFI_ROUTER_DEVICE_POLICY 47U
#define WIFI_ROUTER_DEVICE_RESTORE 48U
#define WIFI_QUOTA_NONE 0U
#define WIFI_QUOTA_COMBINED 1U
#define WIFI_QUOTA_SEPARATE 2U
#define WIFI_PERIOD_HOUR 1U
#define WIFI_PERIOD_DAY 2U
#define WIFI_PERIOD_WEEK 3U
#define WIFI_PERIOD_MONTH 4U
#define WIFI_PERIOD_CUSTOM 5U
#define WIFI_PERIOD_ROLLING 6U
#define WIFI_DEVICE_PRESENT 1U
#define WIFI_DEVICE_ONLINE 2U
#define WIFI_DEVICE_RANDOM_MAC 4U
#define WIFI_DEVICE_QUOTA_BLOCKED 8U

struct WifiDevicePolicy {
    unsigned int size;
    unsigned char mac[6], quota_mode, period;
    unsigned int interval_s, anchor_s, upload_kbps, download_kbps, priority;
    unsigned long long limit_up, limit_down, limit_total;
};
struct WifiDeviceQuery { unsigned int size, index; };
struct WifiDeviceInfo {
    unsigned int size, index, flags, last_seen_ms;
    unsigned char mac[6], address[4], initial_ttl, dhcp_prl_len;
    unsigned int reserved;
    unsigned long long upload_bytes, download_bytes, used_up, used_down;
    unsigned int window_start_s, window_end_s, rolling_resolution_s;
    unsigned int dropped_quota, rate_delays, reserved2;
    char hostname[64], vendor[64];
    unsigned char dhcp_prl[32];
    struct WifiDevicePolicy policy;
};
struct WifiDeviceUsage {
    unsigned int size, checkpoint_s;
    unsigned char mac[6], reserved[2];
    unsigned int window_start_s, window_end_s;
    unsigned long long upload_bytes, download_bytes, used_up, used_down;
};

/* Calendar times are seconds since 2000-01-01, from the OS RTC. Rates use
 * decimal kbit/s; zero means unlimited. Priority 0/1/2 = low/normal/high.
 * Quotas count forwarded IPv4 bytes, not DHCP/ARP/administration traffic.
 * A zero cap in an enabled direction blocks that direction. Limits never
 * grant access otherwise denied by setup, upstream isolation or blocking.
 * QUERY is admin-only; POLICY/RESTORE also require the managed router owner.
 * Changes are ROUTER-only. Do not infer identity from spoofable DHCP/MAC data.
 */
#endif
