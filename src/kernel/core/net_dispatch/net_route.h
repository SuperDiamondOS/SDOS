#ifndef SDOS_NET_ROUTE_H
#define SDOS_NET_ROUTE_H

/* Optional symbol net_route_api, independent of the original NetDriverApi ABI.
 * All addresses are network-order byte arrays; times are wrapping u32 ms.
 * Calls and net_poll must be serialized by the caller (no yielding callbacks).
 */
#define NET_ROUTE_VERSION 1U
#define NET_ROUTE_OK 0
#define NET_ROUTE_AGAIN 1
#define NET_ROUTE_INVALID (-1)
#define NET_ROUTE_BUSY (-2)
#define NET_ROUTE_DOWN (-3)
#define NET_ROUTE_NAT_PORT_FIRST 30000U
/* 1024 active mappings plus headroom for quarantined ports during churn.
 * Rebuild route-aware drivers and router together: the host UDP reservation
 * and router allocator must agree on this range (the route ABI is unchanged).
 */
#define NET_ROUTE_NAT_PORT_LAST 32047U

struct NetRouteConfig {
    /* ready means configured IPv4, not a synchronous physical-carrier probe. */
    unsigned int version, size, ready, mtu;
    unsigned char ip[4], subnet[4], gateway[4], dns[4], mac[6];
    unsigned char reserved[2];
};

/* Return 1 ONLY for a recognized NAT reply (including a recognized bad reply).
 * Return 0 for host/unrelated traffic. Buffer is borrowed until return.
 */
typedef int (*NetRouteReceive)(void* context, const unsigned char* ipv4,
                               unsigned int length, unsigned int now_ms);

struct NetRouteApi {
    unsigned int version, size;
    int (*get_config)(struct NetRouteConfig* config);
    int (*set_receive)(NetRouteReceive receive, void* context);
    /* Complete IPv4 packet, at most MTU. No poll, sleeps or retained buffers.
     * OK: transmitted; AGAIN: ARP/TX busy, caller must retry; negative: error.
     */
    int (*send_ipv4)(const unsigned char* ipv4, unsigned int length);
    /* Owner-checked detach. Free callback context / unload driver only after
     * OK. BUSY means an in-flight callback must finish; call unset again.
     */
    int (*unset_receive)(void* context);
};

const struct NetRouteApi* net_route_api(void);
#endif
