#ifndef SDOS_WIFI_VIRTUAL_DEVICE_H
#define SDOS_WIFI_VIRTUAL_DEVICE_H
#include "wifi_hotspot.h"

#define WIFI_VDEV_CREATE 32U
#define WIFI_VDEV_RECV 33U
#define WIFI_VDEV_SEND 34U
#define WIFI_VDEV_CLOSE 35U
#define WIFI_VDEV_STATUS 36U
#define WIFI_VDEV_MAX 8U
#define WIFI_VDEV_RX_QUEUE 16U
#define WIFI_VDEV_HTTP_ONLY 1U
#define WIFI_VDEV_EMPTY 1
#define WIFI_VDEV_OWNER (-109)
#define WIFI_VDEV_LIMIT (-110)
#define WIFI_VDEV_EXISTS (-111)

/* Exact IPv4 alias visible only to authorized, DHCP-leased hotspot clients.
   It shadows that destination before NAT, never an upstream/host interface.
   Creation requires superadmin; handles belong to a PID + generation and are
   revoked on process exit or hotspot shutdown. No application callback is
   retained by the kernel. Close before unloading the owning application.
   flags=HTTP_ONLY shadows TCP ports 80 and 443, preserving an upstream DNS server
   at the same address. flags=0 shadows all supported IPv4 traffic.
   Other addresses within the hotspot LAN (except the gateway's HTTP endpoint),
   loopback, multicast, and non-unicast addresses are rejected. */
struct WifiVirtualConfig { u32 size; u8 address[4]; u32 flags; };
struct WifiVirtualDevice {
    u32 size,handle;
    u8 address[4];
    u32 rx_pending,rx_dropped,tx_packets;
};
struct WifiVirtualHandle { u32 size,handle; };
/* data is a complete IPv4 packet with valid IP and transport checksums, no
   Ethernet header, fragmentation, or IP options. Echo peer from receive when
   replying; it binds the reply to that client's lease, not just its reused IP.
   recv: 0=packet, 1=empty. send: 0=copied/accepted, BUSY=retry. Poll and yield
   in the application; these operations never wait. */
struct WifiVirtualPacket { u32 size,handle,length,peer; u8 data[1500]; };
#endif
