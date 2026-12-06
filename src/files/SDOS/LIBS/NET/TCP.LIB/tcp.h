#ifndef SDOS_TCP_CLIENT_H
#define SDOS_TCP_CLIENT_H
#include "transport.h"
#define SDOS_TCP_LIBRARY "/SDOS/LIBS/NET/TCP.LIB"
struct TcpSocket { const struct KernelApi* api; u32 handle; int owner; };
/* Initialize sockets to zero. A socket may not be copied or passed to another
   process. recv returns 0=data, 1=EOF, 2=timeout, or a negative error. */
int tcp_connect(const struct KernelApi*,struct TcpSocket*,const char*,u16,u32);
/* start may resolve DNS/ARP once, but never waits for a handshake. On 0/2 the
   socket is owned until close. poll: 0=connected, 2=pending, negative=failure.
   Async send accepts <=NET_TCP_SEND_MAX bytes atomically: 0=copied, 2=retry.
   recv(timeout=0) never waits: 0=data, 1=EOF, 2=would-block. close cancels. */
int tcp_start(const struct KernelApi*,struct TcpSocket*,const char*,u16,u32);
int tcp_poll(struct TcpSocket*);
int tcp_send(struct TcpSocket*,const void*,usize);
int tcp_recv(struct TcpSocket*,void*,usize,usize*,u32);
int tcp_close(struct TcpSocket*);
/* Compatibility adapter for TLS libraries accepting a KernelApi table. It
   preserves callbacks (including browser I/O pumps) and substitutes only TCP.
   Exactly one adapter lease per loaded TCP.LIB instance; release before unload. */
int tcp_facade(const struct KernelApi*,struct KernelApi*);
int tcp_release(void);
#endif
