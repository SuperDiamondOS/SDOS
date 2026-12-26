#ifndef SDOS_NET_DISPATCH_H
#define SDOS_NET_DISPATCH_H

#include "net.h"
#include "tcp_driver.h"
#include "net_route.h"
#include "net_port_driver.h"
#include "wifi_router.h"

void net_probe_failed(const struct NetDebugInfo* debug);
/* DRIVER RESET (driver_api.h). Open connections end; listeners bind their port
   again. status: the driver's own message. */
int net_has_driver(const char* path);
int net_reset_driver(const char* path,int (*shutdown)(void),char* status,usize size);
/* DRIVER DISABLE and ENABLE. Disabled: open connections end, new ones fail. */
int net_switch_driver(const char* path,int (*shutdown)(void),int disable,char* status,usize size);
struct NetDriverApi {
    void (*init)(void);
    void (*poll)(void);
    int (*is_ready)(void);
    void (*get_mac)(u8 out_mac[6]);
    u32 (*get_rx_count)(void);
    u32 (*get_tx_count)(void);
    int (*send_test_frame)(void);
    int (*resolve_host)(const char* host, u8 out_ip[4]);
    int (*ping_host)(const char* host, u32 timeout_ms, u32* out_rtt_ms,
                     u8 out_ip[4], u8* out_ttl);
    int (*get_debug)(struct NetDebugInfo* out_debug);
    int (*http_get)(const char* url, char* out_data, usize out_size,
                    usize* out_len);
    int (*tcp_connect)(const char* host, u16 port, u32 timeout_ms);
    int (*tcp_send)(const void* data, usize len);
    int (*tcp_recv)(void* data, usize max_len, usize* out_len,
                    u32 timeout_ms);
    int (*tcp_close)(void);
};
/* Optional extension, never read past an older driver's 15-entry TCP table. */
struct NetUdpDriverApi {
    u32 version, size;
    int (*udp_open)(u16* port);
    int (*udp_send)(int socket,const u8 address[4],u16 port,const void* data,usize size);
    int (*udp_recv)(int socket,void* data,usize capacity,usize* size,u8 address[4],u16* port,u32 timeout);
    int (*udp_close)(int socket);
};

void net_bind_driver(const struct NetDriverApi* driver);
int net_bind_udp_driver(const struct NetUdpDriverApi* driver);
int net_bind_tcp_driver(const struct NetTcpDriverApi* driver);
int net_bind_route_driver(const struct NetRouteApi* driver);
int net_wifi_control(u32 operation,const void* request,void* status,usize status_size);
void net_background_poll(void);
int net_transport(u32 operation,void* request,usize size);
void net_transport_release_owner(int task_id);

/* IDs are immutable for this boot, 1..NET_PORT_MAX; masks use bit (id-1).
 * Persist MAC/path as well as ID, since discovery order can change next boot.
 * Registration retains a boot-owned library reference (caller must not close).
 * Additional NICs remain DISABLED, never implicitly become LAN ports.
 */
#define NET_PORT_MAX 8U
#define NET_PORT_AUTO 0xffffffffU
struct NetPortInfo {
    u32 id, role, available, link_mbps, capabilities;
    u8 mac[6];
    char driver[32], path[256];
};
struct NetPortsSnapshot { u32 count, wan_id, lan_mask; };
typedef void (*NetLanReceive)(void* context, u32 port_id, const u8* frame, u32 length);
int net_port_register(const char* path, const struct NetDriverApi* driver,
    const struct NetUdpDriverApi* udp, const struct NetTcpDriverApi* tcp,
    const struct NetRouteApi* route, const struct NetPortDriverApi* raw);
u32 net_ports_count(void);
int net_port_info(u32 index, struct NetPortInfo* info);
void net_ports_snapshot(struct NetPortsSnapshot* snapshot);
u32 net_ports_wan(void);
u32 net_ports_lan_mask(void);
/* Change roles before attaching the router hook. Fails with live transports,
 * Wi-Fi station, router or callback. All-or-nothing; WAN cannot also be LAN.
 * wan_id=0 disables the host uplink; AUTO prefers a live/leased Ethernet WAN,
 * excluding OUTPUT ports. Bridge configure additionally requires the raw
 * BRIDGE capability and keeps host DHCP alongside promiscuous L2 callbacks.
 * Receive is borrowed; detach successfully before freeing its context.
 */
int net_ports_validate(u32 wan_id, u32 lan_mask);
int net_ports_configure(u32 wan_id, u32 lan_mask, NetLanReceive receive, void* context);
int net_ports_configure_bridge(u32 wan_id, NetLanReceive receive, void* context);
int net_ports_release(void* context);
int net_port_send(u32 port_id, const u8* frame, u32 length);
int net_ports_send(u32 port_id, const u8* frame, u32 length);
u32 net_ports_info(struct WifiRouterPort* out, u32 capacity);
void net_ports_poll(void);

#endif
