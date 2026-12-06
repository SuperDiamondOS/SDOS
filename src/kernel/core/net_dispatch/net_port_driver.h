#ifndef SDOS_NET_PORT_DRIVER_H
#define SDOS_NET_PORT_DRIVER_H

/* Optional net_port_api export. One independent driver image owns one NIC.
 * probe never sends host traffic; mode changes and callbacks must not yield.
 * A failed set_mode leaves the previous mode/callback unchanged.
 */
#define NET_PORT_DRIVER_VERSION 1U
#define NET_PORT_DISABLED 0U
#define NET_PORT_WAN 1U
#define NET_PORT_LAN 2U
#define NET_PORT_BRIDGE 3U
#define NET_PORT_RAW_CAPABLE 1U
#define NET_PORT_BRIDGE_CAPABLE 2U
/* BRIDGE retains the host's DHCP/IP stack and also delivers promiscuous raw
   frames to the owner. send() preserves the original Ethernet source MAC. */

typedef void (*NetRawReceive)(void* context, const unsigned char* frame,
                              unsigned int length, unsigned int now_ms);
struct NetPortDriverApi {
    unsigned int version, size, capabilities;
    int (*probe)(void);
    int (*set_mode)(unsigned int mode, NetRawReceive receive, void* context);
    /* Ethernet without FCS. 0 accepted, 1 backpressure, negative error. */
    int (*send)(const unsigned char* frame, unsigned int length);
};
const struct NetPortDriverApi* net_port_api(void);

#endif
