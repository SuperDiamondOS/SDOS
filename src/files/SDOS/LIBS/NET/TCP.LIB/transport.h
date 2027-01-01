#ifndef SDOS_NET_TRANSPORT_H
#define SDOS_NET_TRANSPORT_H
#include "user_api.h"

#define NET_TRANSPORT_VERSION 1U
#define NET_TRANSPORT_INVALID -20
#define NET_TRANSPORT_BUSY -21
#define NET_TRANSPORT_OWNER -22
#define NET_TRANSPORT_UNSUPPORTED -23
#define NET_TRANSPORT_IO -24
#define NET_TRANSPORT_LIMIT -25
#define NET_TRANSPORT_TRUNCATED -26
#define NET_TRANSPORT_PERMISSION -27
#define NET_UDP_MAX_PAYLOAD 1472U
#define NET_TCP_SEND_MAX 1460U
enum NetTransportOperation {
    NET_TCP_OPEN=1, NET_TCP_SEND, NET_TCP_RECV, NET_TCP_CLOSE,
    NET_UDP_OPEN, NET_UDP_SEND, NET_UDP_RECV, NET_UDP_CLOSE,
    NET_TCP_START, NET_TCP_POLL, NET_TCP_SELECT,
    NET_DNS_GET, NET_DNS_SET, NET_DNS_AUTO,
    NET_TCP_LISTEN, NET_TCP_ACCEPT,
    NET_TCP_SHARE, NET_TCP_DRAIN, NET_TCP_FINISH,
    NET_IPV6_TEXT
};
/* IPv6 addresses look like 240.x.x.x to programs; a host may also be given as an IPv6 address
   in text. IPV6_TEXT writes the real address behind such a number to data (48 bytes are enough).
   With address 0.0.0.0: this computer's IPv6 addresses, gateway and DNS, one per line. */
/* SHARE hands a connection or UDP socket to the whole program: every thread may
   use it, it outlives the thread that opened it, and SEND no longer waits (2 =
   try again). DRAIN returns 2 while sent data is not yet acknowledged.
   FINISH tells the other side that no more data comes; SEND fails from then on,
   RECV still works. UNSUPPORTED with an older network driver. */
/* Servers. LISTEN takes port (0 picks a free one, returned in port) and returns
   a listener in handle; ports below 1024 need an administrator or the system.
   ACCEPT waits up to timeout_ms and returns 2 when nobody called. On 0, handle
   is replaced by the new connection, owned by the calling task, and address and
   port are the client's. Every thread of the listening program may accept.
   SEND on an accepted connection returns once the data is queued, and CLOSE
   still delivers it. CLOSE also ends a listener. */
#define NET_DNS_AUTOMATIC 0U
#define NET_DNS_MANUAL 1U
/* DNS controls reuse address for the resolver and return its mode in handle.
   SET takes a unicast IPv4 address; AUTO restores DHCP (or the static default).
   GET is read-only. SET/AUTO require admin permission and last until reboot. */
static inline int net_dns_address_valid(const u8 address[4]) {
    return address && address[0] && address[0] < 224 && address[0] != 127;
}
/* There is no fixed number of TCP connections: OPEN/START return
   NET_TRANSPORT_LIMIT only when the system is out of memory. */
/* All pointers are caller-owned for the duration of the call. No kernel-side
   operation retains an application buffer. TCP recv: 0=data, 1=EOF, 2=timeout.
   UDP recv: 0=datagram (including empty), 2=timeout; no implicit truncation. */
struct NetTransportRequest {
    u32 version, handle;
    const char* host;
    u16 port;
    u8 address[4];
    void* data;
    usize length, transferred;
    u32 timeout_ms;
};
#endif
