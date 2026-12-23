%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern net_init, net_poll, net_is_ready, net_get_mac, net_get_rx_count
extern net_get_tx_count, net_send_test_frame, net_resolve_host, net_ping_host
extern net_get_debug, net_http_get, net_tcp_connect, net_tcp_send
extern net_tcp_recv, net_tcp_close
extern net_udp_open, net_udp_send, net_udp_recv, net_udp_close
extern net_tcp_api
extern net_route_api
extern net_port_api
extern driver_shutdown
%macro EXPORT 3
 dw %1,0
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2, 23
EXPORT 1,'net_init',net_init
EXPORT 2,'net_poll',net_poll
EXPORT 3,'net_is_ready',net_is_ready
EXPORT 4,'net_get_mac',net_get_mac
EXPORT 5,'net_get_rx_count',net_get_rx_count
EXPORT 6,'net_get_tx_count',net_get_tx_count
EXPORT 7,'net_send_test_frame',net_send_test_frame
EXPORT 8,'net_resolve_host',net_resolve_host
EXPORT 9,'net_ping_host',net_ping_host
EXPORT 10,'net_get_debug',net_get_debug
EXPORT 11,'net_http_get',net_http_get
EXPORT 12,'net_tcp_connect',net_tcp_connect
EXPORT 13,'net_tcp_send',net_tcp_send
EXPORT 14,'net_tcp_recv',net_tcp_recv
EXPORT 15,'net_tcp_close',net_tcp_close
EXPORT 16,'net_udp_open',net_udp_open
EXPORT 17,'net_udp_send',net_udp_send
EXPORT 18,'net_udp_recv',net_udp_recv
EXPORT 19,'net_udp_close',net_udp_close
EXPORT 20,'net_tcp_api',net_tcp_api
EXPORT 21,'net_route_api',net_route_api
EXPORT 22,'net_port_api',net_port_api
EXPORT 23, 'driver_shutdown', driver_shutdown
_start: jmp net_init
section .note.GNU-stack noalloc noexec nowrite progbits
