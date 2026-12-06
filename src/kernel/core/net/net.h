#ifndef NET_H
#define NET_H

#include "user_api.h"
#include "../../../files/SDOS/LIBS/NET/TCP.LIB/transport.h"

#define NET_PING_OK 0
#define NET_PING_TIMEOUT -1
#define NET_PING_RESOLVE_FAILED -2
#define NET_PING_NO_NIC -3

void net_init(void);
void net_poll(void);
int net_is_ready(void);
void net_get_mac(u8 out_mac[6]);
u32 net_get_rx_count(void);
u32 net_get_tx_count(void);
int net_send_test_frame(void);
int net_resolve_host(const char* host, u8 out_ip[4]);
int net_ping_host(const char* host, u32 timeout_ms, u32* out_rtt_ms, u8 out_ip[4], u8* out_ttl);
int net_get_debug(struct NetDebugInfo* out_debug);
int net_http_get(const char* url, char* out_data, usize out_size, usize* out_len);
int net_tcp_connect(const char* host, u16 port, u32 timeout_ms);
int net_tcp_send(const void* data, usize len);
int net_tcp_recv(void* data, usize max_len, usize* out_len, u32 timeout_ms);
int net_tcp_close(void);
int net_udp_open(u16* port);
int net_udp_send(int socket,const u8 address[4],u16 port,const void* data,usize size);
int net_udp_recv(int socket,void* data,usize capacity,usize* size,u8 address[4],u16* port,u32 timeout);
int net_udp_close(int socket);

#endif
