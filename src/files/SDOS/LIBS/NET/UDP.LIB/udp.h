#ifndef SDOS_UDP_CLIENT_H
#define SDOS_UDP_CLIENT_H
#include "../TCP.LIB/transport.h"
#define SDOS_UDP_LIBRARY "/SDOS/LIBS/NET/UDP.LIB"
struct UdpSocket {const struct KernelApi* api;u32 handle;int owner;u16 port;};
struct UdpPeer {u8 address[4];u16 port;};
/* IPv4 unicast, one datagram per call, maximum NET_UDP_MAX_PAYLOAD bytes.
   Port zero selects an ephemeral port. Initialize socket structs to zero.
   recv: 0=datagram, 2=timeout, negative=error. A too-small receive buffer leaves
   the datagram queued and reports its required size with TRUNCATED. */
int udp_open(const struct KernelApi*,struct UdpSocket*,u16);
int udp_send(struct UdpSocket*,const char*,u16,const void*,usize);
int udp_recv(struct UdpSocket*,void*,usize,usize*,struct UdpPeer*,u32);
int udp_close(struct UdpSocket*);
#endif
