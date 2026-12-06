#ifndef SDOS_HOTSPOT_ROUTER_H
#define SDOS_HOTSPOT_ROUTER_H
#include "net_route.h"

#define HOTSPOT_MAX_CLIENTS 64U
#define HOTSPOT_MAX_RESERVATIONS 64U
#define HOTSPOT_MAX_NAT 1024U
#define HOTSPOT_UPSTREAM_QUEUE 64U
#define HOTSPOT_DOWNSTREAM_QUEUE 128U
#define HOTSPOT_QUEUE_TTL_MS 3000U
#define HOTSPOT_TX_POLL_BUDGET 64U
#define HOTSPOT_ROUTER_STATE_BYTES (1024U * 1024U)
#define HOTSPOT_ROUTER_COLLISION (-4)
#define HOTSPOT_VIRTUAL_LIMIT (-5)
#define HOTSPOT_VIRTUAL_EXISTS (-6)
#define HOTSPOT_DEVICE_LIMIT (-7)
#define HOTSPOT_DEVICE_EOF 1
#define HOTSPOT_POLICY_MAX_INTERVAL 0x7fffffffU

struct WifiDevicePolicy;
struct WifiDeviceInfo;
struct WifiDeviceUsage;

/* Shared wire entry; also declared by the userspace wifi_router.h ABI. */
#ifndef SDOS_WIFI_ROUTER_RESERVATION_DEFINED
#define SDOS_WIFI_ROUTER_RESERVATION_DEFINED
struct WifiRouterReservation {
    unsigned char mac[6], address[4], reserved[2];
};
#endif

/* Caller-owned, no heap, globals, timer/task dependencies or background work. */
struct HotspotRouter { unsigned long long opaque[HOTSPOT_ROUTER_STATE_BYTES / 8U]; };
typedef int (*HotspotSendIpv4)(void*, const unsigned char*, unsigned int);
/* Downstream frame is borrowed Ethernet, no FCS, padded to >=60. Return 0 only
 * when accepted; any nonzero result means not accepted/no retained buffer and
 * is retried from poll, up to the bounded queue lifetime. No yielding/reentry.
 * All frames target one station MAC, including IPv4-broadcast DHCP replies.
 */
typedef int (*HotspotSendFrame)(void*, const unsigned char*, unsigned int);
struct HotspotRouterConfig {
    unsigned char mac[6];
    unsigned char reserved[2];
    struct NetRouteConfig uplink;
    HotspotSendIpv4 send_upstream;
    void* upstream_context;
    HotspotSendFrame send_downstream;
    void* downstream_context;
    /* Zero address retains the original NODE subnet. Router LANs use /24;
       gateway host must be outside the DHCP pool (.100 through .163). */
    unsigned char lan_address[4], dns_address[4];
    unsigned int isolate_upstream;
    unsigned int setup_only;
    /* Managed routers keep their portal and leases alive during WAN outages.
       Forwarding still requires a validated ready uplink and an open gate. */
    unsigned int allow_offline;
    /* Transparent NODE: send_upstream carries whole Ethernet frames, no NAT
       or local DHCP server. mac is the Ethernet host MAC, not the AP BSSID. */
    unsigned int bridge_mode;
    /* Optional trusted ingress classifier: nonzero for guest Wi-Fi MACs.
       Only isolated routed mode supports guests. The parent must bind radio
       sources to authenticated stations, keep wired MAC learning separate,
       and never relay station frames directly in the radio/firmware. A NULL
       classifier preserves ordinary routing. Classification must stay stable
       for a live lease; forget_client before moving a MAC between interfaces. */
    int (*guest_client)(const unsigned char mac[6]);
};
struct HotspotRouterStatus {
    unsigned char ip[4], subnet[4], dns[4];
    unsigned int leases, mappings, pending;
    unsigned int rx_downstream, rx_upstream, tx_downstream, tx_upstream;
    unsigned int dhcp_offers, dhcp_acks, dhcp_naks;
    unsigned int dropped_malformed, dropped_policy, dropped_full, dropped_expired;
    unsigned int tx_errors;
    /* pending is upstream-only. These counters distinguish Wi-Fi TX congestion
     * from permanent loss; retries counts poll attempts, backpressure nonzero
     * send results, and purged counts lifecycle/session invalidation. */
    unsigned int downstream_pending, downstream_peak, downstream_queued;
    unsigned int downstream_retries, downstream_backpressure;
    unsigned int downstream_expired, downstream_full, downstream_purged;
};

/* Default LAN 192.168.137.1/24. Non-isolated NODE rejects uplink overlap.
 * Isolated ROUTER uses separate L2 interfaces and never forwards private or
 * special-use destinations upstream; overlapping WAN/LAN prefixes are safe
 * only when the caller enforces that physical interface separation.
 * Parent must select wired/non-hotspot uplink and reject active Wi-Fi station.
 * Init/reinit only while receive callbacks cannot run (detached, or protected
 * by the parent's serialized busy gate). Use reconfigure, not init, when only
 * the uplink changes. Poll before receive for current ms time.
 * All calls/callbacks are serialized and must not yield or reenter the router.
 */
int hotspot_router_init(struct HotspotRouter*, const struct HotspotRouterConfig*,
                        unsigned int now_ms);
/* Pure validation for main's stopped-router policy cache. Pass the effective
 * nonzero /24 gateway, not init's zero/default shorthand. count <= 64; NULL is
 * allowed only for count=0. Entries require unique, nonzero unicast MACs and
 * unique local unicast IPs, excluding gateway/network/broadcast; reserved=0.
 * Returns NET_ROUTE_OK or NET_ROUTE_INVALID; never retains the input. */
int hotspot_router_validate_reservations(const unsigned char lan_address[4],
    const struct WifiRouterReservation* entries, unsigned int count);
/* Atomic full replacement, copied into initialized idle router storage.
 * Input entries must remain stable and not overlap opaque router storage.
 * Main enforces ROUTER-only authorization and owns persistence/prestart cache;
 * apply after init and before attaching receive callbacks. Bridge rejects it.
 * Returns INVALID for invalid state/table, BUSY on reentry, COLLISION if an
 * entry conflicts with a live offer/lease (same MAC/new IP or same IP/new MAC)
 * or declined IP. Every failure leaves ALL router state unchanged. Poll first
 * to expire old leases. Removing a policy entry does not revoke a live lease;
 * release, expiry or forget_client ends it. Reset/init discard the policy.
 * Exact reserved MAC/IP traffic may establish/refresh a static-client lease
 * (one of 64 slots); no arbitrary static clients or MAC authentication added.
 */
int hotspot_router_set_reservations(struct HotspotRouter*,
    const struct WifiRouterReservation* entries, unsigned int count);
/* Device ABI is defined in KERNEL.LIB/wifi_policy.h (56/304/56 bytes).
 * Parent owns ROUTER-only authorization, durable cache and stopped validation.
 * Install/restore after init, before forwarding. Bridge mode rejects mutation.
 * Automatic metadata/accounting tracks isolated ROUTERs; legacy standalone
 * APs without an installed policy keep their original lease-only behavior.
 * 64 stable per-MAC keeper slots are never evicted, including offline devices;
 * LIMIT means full. Query returns 0, positive EOF=1 for an empty/out-of-range
 * index, or INVALID/BUSY. Output is cleared even on EOF/error.
 * Policy replacement never clears lifetime or current-window usage. Quota
 * period changes carry existing usage conservatively into the new period.
 * Restore keeps lifetime maxima; a validated, already expired fixed window
 * does not charge the current period. Unknown/mismatched windows carry over.
 * No quota/rate applies to local DHCP/ARP/ICMP or virtual endpoint traffic.
 */
int hotspot_router_validate_device_policy(const struct WifiDevicePolicy*);
int hotspot_router_device_policy(struct HotspotRouter*, const struct WifiDevicePolicy*);
int hotspot_router_device_query(const struct HotspotRouter*, unsigned int index,
    struct WifiDeviceInfo*);
int hotspot_router_device_restore(struct HotspotRouter*, const struct WifiDeviceUsage*);
/* Seconds since 2000-01-01 UTC, supplied about once per second after poll.
 * Zero/backwards time marks the clock invalid and returns INVALID, retaining
 * its high-water mark and all usage. Quotas fail closed while invalid or the
 * clock sample is >5 seconds old; a nondecreasing valid sample recovers it.
 * Calendar weeks start Monday. CUSTOM blocks before anchor_s. CUSTOM/ROLLING
 * intervals are 1..HOTSPOT_POLICY_MAX_INTERVAL seconds. Rolling accounting
 * retains 65 conservative buckets, resolution=ceil(interval/64), never exact;
 * data can remain charged up to one resolution beyond its true window.
 * Restored rolling aggregates are held for a whole interval after the later
 * of the restore checkpoint and current clock, without reconstructing buckets.
 * Rates are decimal kbit/s, a 1500-byte token burst per direction. Paced bulk
 * queues have a 60-second TTL. Configured scheduling uses per-MAC packet
 * opportunities weighted 1:2:4, preserves each MAC's FIFO, skips paced peers,
 * and retains the bounded control-priority scheduler. No heap or syscalls.
 */
int hotspot_router_set_clock(struct HotspotRouter*, unsigned int seconds);
/* Requires initialized, idle state and an uplink valid under init's rules.
 * Errors leave all state unchanged; BUSY rejects reentry from a send callback.
 * Preserve LAN leases/timers, callbacks, counters and port quarantine. Changes
 * to IP/subnet/gateway/DNS/MTU/MAC flush NAT and queued packets, quarantining
 * released ports. Identical ready config preserves unexpired NAT/queue state.
 * Normal expiry still applies at now_ms; no lease or mapping timer is renewed.
 * ready=0 is accepted for isolated ROUTER, setup-only or allow_offline mode;
 * legacy NODE rejects it without mutation.
 */
int hotspot_router_reconfigure(struct HotspotRouter*, const struct NetRouteConfig*,
                               unsigned int now_ms);
/* Serialized, non-yielding gate. Enabling purges NAT and non-HTTP virtual
 * traffic, preserving leases, DHCP, ARP and HTTP_ONLY endpoint queues.
 * Disabling requires a valid uplink unless ROUTER/allow_offline permits waiting.
 * Invalid/busy calls do not mutate. */
int hotspot_router_set_setup_only(struct HotspotRouter*, unsigned int setup_only,
                                  unsigned int now_ms);
void hotspot_router_poll(struct HotspotRouter*, unsigned int now_ms);
/* Parent MUST authorize source MAC before every call. Routed mode isolates
 * peers; explicit bridge mode forwards according to learned station MACs. */
void hotspot_router_receive(struct HotspotRouter*, const unsigned char* frame,
                            unsigned int length);
void hotspot_router_bridge_upstream(struct HotspotRouter*, const unsigned char* frame,
                                    unsigned int length, unsigned int now_ms);
void hotspot_router_bridge_station(struct HotspotRouter*, const unsigned char mac[6],
                                   unsigned int now_ms);
/* Directly suitable as NetRouteReceive. Uses now_ms to expire stale mappings. */
int hotspot_router_upstream(void* router, const unsigned char* ipv4,
                             unsigned int length, unsigned int now_ms);
void hotspot_router_status(const struct HotspotRouter*, struct HotspotRouterStatus*);
int hotspot_router_client_ip(const struct HotspotRouter*, const unsigned char mac[6],
                              unsigned char ip[4]);
/* Call on EVERY deauthorization, including clients not yet holding a lease;
 * purges lease, mappings and queued packets, including broadcast DHCP replies.
 * The downstream callback must also enforce current radio authorization.
 */
void hotspot_router_forget_client(struct HotspotRouter*, const unsigned char mac[6]);
/* Host-side virtual aliases. These are never advertised/reachable upstream.
   Caller owns handle authorization; handles must be nonzero and not reused.
   peer is an opaque DHCP lease generation, required for every reply. */
int hotspot_router_virtual_add(struct HotspotRouter*, unsigned int handle, const unsigned char address[4], unsigned int flags);
int hotspot_router_virtual_remove(struct HotspotRouter*, unsigned int handle);
int hotspot_router_virtual_recv(struct HotspotRouter*, unsigned int handle,
    unsigned char packet[1500], unsigned int* length, unsigned int* peer);
int hotspot_router_virtual_send(struct HotspotRouter*, unsigned int handle,
    const unsigned char* packet, unsigned int length, unsigned int peer);
int hotspot_router_virtual_status(const struct HotspotRouter*, unsigned int handle,
    unsigned int* pending, unsigned int* dropped, unsigned int* sent);
/* Call after route unset_receive returned OK. Zeroes all state and callbacks. */
void hotspot_router_reset(struct HotspotRouter*);
#endif
