#ifndef SDOS_TCP_DRIVER_H
#define SDOS_TCP_DRIVER_H
#include "net.h"
/* Contexts built into each driver. More are allocated through set_memory. */
#define NET_TCP_SOCKETS 16U
/* Separate optional export: the original 15-pointer NetDriverApi never grows.
   Socket IDs are generation tagged and strictly positive. start returns an ID;
   poll/recv/send use 0=success, 2=pending/would-block, negative=error. */
struct NetTcpDriverApi {
    u32 version, size;
    void (*set_clock)(u32 (*milliseconds)(void));
    int (*start)(const char* host,u16 port,u32 timeout);
    int (*poll)(int socket);
    int (*send)(int socket,const void* data,usize size);
    int (*recv)(int socket,void* data,usize capacity,usize* size,u32 timeout);
    int (*close)(int socket);
    int (*drain)(int socket);
    /* v2+. Kernel-owned storage, never task-owned application memory. */
    void (*set_memory)(void* (*allocate)(usize),void (*release)(void*));
    /* v3 only. NET_DNS_GET/SET/AUTO; returns mode or a negative error.
       Copies the effective resolver to address on success. */
    int (*dns_config)(u32 operation,u8 address[4]);
    /* Present when size covers them (the version stays 3, so older kernels keep
       accepting the driver). listen returns a listener ID; *port 0 picks a free
       port. accept returns 0 with a connection, 2 while none is waiting.
       Closing an accepted connection still delivers the data queued on it. */
    int (*listen)(u16* port);
    int (*accept)(int listener,int* socket,u8 address[4],u16* port);
    /* Ends our direction only: queued data, then a FIN. Receiving goes on. 2 while not connected yet. */
    int (*finish)(int socket);
    /* The IPv6 address behind 240.x.x.x as text; address 0: this computer's own, one per line. */
    int (*ipv6)(const u8 address[4],char* text,usize size);
};
#define NET_TCP_DRIVER_V1_SIZE (8U + 7U * sizeof(void*))
#define NET_TCP_DRIVER_V2_SIZE (8U + 8U * sizeof(void*))
#define NET_TCP_DRIVER_V3_SIZE (8U + 9U * sizeof(void*))
#define NET_TCP_DRIVER_SERVER_SIZE (8U + 11U * sizeof(void*))
#define NET_TCP_DRIVER_FINISH_SIZE (8U + 12U * sizeof(void*))
const struct NetTcpDriverApi* net_tcp_api(void);
#endif
