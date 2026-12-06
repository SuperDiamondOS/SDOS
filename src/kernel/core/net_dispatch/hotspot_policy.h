#ifndef SDOS_HOTSPOT_POLICY_INTERNAL_H
#define SDOS_HOTSPOT_POLICY_INTERNAL_H
#include "../../../files/SDOS/LIBS/KERNEL.LIB/wifi_policy.h"

#define POLICY_BUCKETS 65U
#define POLICY_TOKEN_BITS 12000U
#define POLICY_QUEUE_TTL_MS 60000U
#define POLICY_CLOCK_TTL_MS 5000U

struct PolicyBucket {
    unsigned int start,active;
    unsigned long long bytes[2];
};
struct PolicyDevice {
    struct WifiDevicePolicy policy;
    unsigned int present,configured,last_seen_ms,window_valid,uncertain,not_before;
    unsigned int window_start,window_end,resolution,hold_since,hold_duration;
    unsigned int tokens[2],token_ms[2],dropped_quota,rate_delays;
    unsigned long long total[2],used[2],hold[2];
    unsigned char address[4],initial_ttl,prl_len,prl[32];
    char hostname[64],vendor[64];
    struct PolicyBucket buckets[POLICY_BUCKETS];
};
struct PolicySchedule { unsigned int cursor,credit; };
struct PolicyState {
    unsigned int clock,clock_ms,clock_valid,configured;
    struct PolicySchedule schedule[2];
    struct PolicyDevice devices[HOTSPOT_MAX_CLIENTS];
};
#endif
