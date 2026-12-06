#ifndef SDOS_WIFI_ROUTER_H
#define SDOS_WIFI_ROUTER_H
#include "wifi_hotspot.h"
#include "wifi_policy.h"

#define WIFI_ROUTER_CONFIGURE 40U
#define WIFI_ROUTER_STATUS 41U
#define WIFI_ROUTER_START 42U
#define WIFI_ROUTER_BLOCK 43U
#define WIFI_ROUTER_SETUP_GUARD 44U
#define WIFI_ROUTER_RESERVATIONS 45U
#define WIFI_ROUTER_SETUP_ONLY 1U
#define WIFI_ROUTER_MANAGED 2U
#define WIFI_ROUTER_GUEST 4U
#define WIFI_ROUTER_NODE 0U
#define WIFI_ROUTER_ROUTER 1U
#define WIFI_ROUTER_AUTO_PORT 0xffffffffU
#define WIFI_ROUTER_MAX_PORTS 8U
#define WIFI_ROUTER_MAX_CLIENTS 64U
#define WIFI_ROUTER_MAX_RESERVATIONS 64U
#define WIFI_ROUTER_PORT_OFF 0U
#define WIFI_ROUTER_PORT_INPUT 1U
#define WIFI_ROUTER_PORT_OUTPUT 2U

/* Port ids are 1-based discovery ids; persist the MAC alongside a selection
 * and re-resolve it after reboot. Never apply a stale id to another adapter.
 * wan_port=0 selects LAN-only, AUTO selects a usable Ethernet uplink.
 * A port cannot be INPUT and OUTPUT. lan_ports uses bit (id-1). One active
 * INPUT is supported, not WAN load balancing. Configure only while stopped.
 * ROUTER is a separate /24 with DHCP/NAT and private-upstream isolation.
 * After setup, NODE transparently bridges a raw-capable Ethernet INPUT to
 * the AP; upstream DHCP configures clients directly, with no local NAT/DHCP.
 * NODE cannot use a 3-address Wi-Fi station uplink. SETUP_ONLY keeps an
 * isolated local setup LAN until a full restart into the bridge.
 * address=0 selects 192.168.8.1 (ROUTER) or 192.168.137.1 (setup NODE).
 * Active bridge STATUS config.address reports SDOS's own uplink DHCP IP,
 * or zero while pending, never the upstream router/gateway address.
 * SETUP_ONLY permits DHCP, ARP and HTTP_ONLY virtual endpoints, never NAT.
 * GUEST isolates the existing Wi-Fi SSID, not an additional simultaneous SSID.
 * Requires ROUTER with wifi_enabled=1; NODE cannot provide guest isolation.
 * Guest stations cannot reach peers, wired OUTPUTs, private/special IPv4,
 * the upstream subnet/gateway, IPv6 or multicast discovery. DHCP, router ARP
 * and public IPv4 NAT (including DNS) remain available. The local gateway's
 * HTTP_ONLY portal on TCP 80/443 remains explicitly reachable for management;
 * this is a no-lockout exception, not an isolated management plane.
 * Unknown flags and all three reserved bytes must be zero. */
struct WifiRouterConfig {
    u32 size,mode,wan_port,lan_ports,wifi_enabled;
    u8 address[4],flags,reserved[3];
};
struct WifiRouterPort {
    u32 id,role,available,raw_capable;
    u8 mac[6],reserved[2];
    char name[32];
};
struct WifiRouterClient {
    u8 mac[6],address[4],reserved[2];
    u32 port,blocked,rx_packets,tx_packets,last_seen_ms;
};
struct WifiRouterStatus {
    u32 size,active,uplink_ready,port_count,client_count;
    int error;
    struct WifiRouterConfig config;
    char stage[128];
    struct WifiRouterPort ports[WIFI_ROUTER_MAX_PORTS];
    struct WifiRouterClient clients[WIFI_ROUTER_MAX_CLIENTS];
};
struct WifiRouterBlock { u32 size,blocked; u8 mac[6],reserved[2]; };
#ifndef SDOS_WIFI_ROUTER_RESERVATION_DEFINED
#define SDOS_WIFI_ROUTER_RESERVATION_DEFINED
struct WifiRouterReservation { u8 mac[6],address[4],reserved[2]; };
#endif
struct WifiRouterReservations {
    u32 size,count;
    struct WifiRouterReservation entries[WIFI_ROUTER_MAX_RESERVATIONS];
};
/* RESERVATIONS: full replacement, size=sizeof(WifiRouterReservations), count
 * <=64 (zero clears); unused entries ignored. ROUTER-only, superadmin/managed
 * owner mutation. Main owns durable storage and caches policy while stopped.
 * Unique nonzero unicast MACs/IPs, local /24 excluding gateway/.0/.255, entry
 * reserved bytes zero. Reservations may be outside dynamic .100-.163 pool.
 * Active offer/lease conflicts fail atomically; no implicit eviction/remap.
 * Removing an entry preserves its current lease until release/expiry/forget.
 * Exact reserved MAC/IP static clients are admitted subject to authorization
 * and the same 64-client limit. This is not protection against impersonation. */
/* Reuses WifiHotspotConfig for START; ignored when wifi_enabled=0. Mutations
 * require superadmin. BLOCK revokes leases, queued replies and NAT state;
 * it is MAC-based access control, not protection against MAC impersonation.
 * WIFI_HOTSPOT_DISABLE stops radio and wired routing together. */
/* SETUP_GUARD: request points to u32 (0 or 1), output is WifiRouterStatus.
 * Superadmin only; requires a configured or active router. Enabling atomically
 * gates forwarding and purges NAT maps/queues while preserving DHCP/portal.
 * NODE setup must restart to enter bridge mode; disabling an already-bridged
 * guard can wait for DHCP. Configuration is
 * kernel-owned and survives caller exit. Guard before durable setup reset. */
/* MANAGED configure claims the caller's PID and task generation. Subsequent
 * router/hotspot mutations and virtual endpoint creation require that owner;
 * failures return WIFI_HOTSPOT_PERMISSION. Router/hotspot status stays public.
 * After SETUP_ONLY clears, any superadmin may issue WIFI_HOTSPOT_OTP; other
 * configuration mutations remain owner-only. During setup OTP is owner-only.
 * Superadmin DISABLE is always allowed and releases the claim on success,
 * retaining SETUP_ONLY. Owner exit never opens forwarding or releases control. */
#endif
