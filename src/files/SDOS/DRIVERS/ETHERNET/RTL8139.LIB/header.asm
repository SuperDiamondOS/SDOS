%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern net_init
extern net_poll
extern net_is_ready
extern net_get_mac
extern net_get_rx_count
extern net_get_tx_count
extern net_send_test_frame
extern net_resolve_host
extern net_ping_host
extern net_get_debug
extern net_http_get
extern net_tcp_connect
extern net_tcp_send
extern net_tcp_recv
extern net_tcp_close
extern net_udp_open, net_udp_send, net_udp_recv, net_udp_close
extern net_tcp_api
extern net_route_api
extern net_port_api
extern driver_shutdown

section .text
global _start
global rtl8139_init
global rtl8139_poll
global rtl8139_is_ready
global rtl8139_get_mac
global rtl8139_get_rx_count
global rtl8139_get_tx_count
global rtl8139_send_test_frame
global rtl8139_resolve_host
global rtl8139_ping_host
global rtl8139_get_debug
global rtl8139_http_get
global rtl8139_tcp_connect
global rtl8139_tcp_send
global rtl8139_tcp_recv
global rtl8139_tcp_close

%macro EXPORT 3
    dw %1
    dw 0
    dd (%3 - $$)
%%name_start:
    db %2, 0
    times NAME_SIZE - ($ - %%name_start) db 0
%endmacro

db 'K','L','I','B'
dw LIB_VERSION
dw 23

EXPORT 1, "net_init", rtl8139_init
EXPORT 2, "net_poll", rtl8139_poll
EXPORT 3, "net_is_ready", rtl8139_is_ready
EXPORT 4, "net_get_mac", rtl8139_get_mac
EXPORT 5, "net_get_rx_count", rtl8139_get_rx_count
EXPORT 6, "net_get_tx_count", rtl8139_get_tx_count
EXPORT 7, "net_send_test_frame", rtl8139_send_test_frame
EXPORT 8, "net_resolve_host", rtl8139_resolve_host
EXPORT 9, "net_ping_host", rtl8139_ping_host
EXPORT 10, "net_get_debug", rtl8139_get_debug
EXPORT 11, "net_http_get", rtl8139_http_get
EXPORT 12, "net_tcp_connect", rtl8139_tcp_connect
EXPORT 13, "net_tcp_send", rtl8139_tcp_send
EXPORT 14, "net_tcp_recv", rtl8139_tcp_recv
EXPORT 15, "net_tcp_close", rtl8139_tcp_close
EXPORT 16, "net_udp_open", rtl8139_udp_open
EXPORT 17, "net_udp_send", rtl8139_udp_send
EXPORT 18, "net_udp_recv", rtl8139_udp_recv
EXPORT 19, "net_udp_close", rtl8139_udp_close
EXPORT 20, "net_tcp_api", rtl8139_tcp_api
EXPORT 21, "net_route_api", net_route_api
EXPORT 22, "net_port_api", net_port_api
EXPORT 23, "driver_shutdown", driver_shutdown

align 16, db 0

_start:
    jmp rtl8139_init

rtl8139_init:
    jmp net_init

rtl8139_poll:
    jmp net_poll

rtl8139_is_ready:
    jmp net_is_ready

rtl8139_get_mac:
    jmp net_get_mac

rtl8139_get_rx_count:
    jmp net_get_rx_count

rtl8139_get_tx_count:
    jmp net_get_tx_count

rtl8139_send_test_frame:
    jmp net_send_test_frame

rtl8139_resolve_host:
    jmp net_resolve_host

rtl8139_ping_host:
    jmp net_ping_host

rtl8139_get_debug:
    jmp net_get_debug

rtl8139_http_get:
    jmp net_http_get

rtl8139_tcp_connect:
    jmp net_tcp_connect

rtl8139_tcp_send:
    jmp net_tcp_send

rtl8139_tcp_recv:
    jmp net_tcp_recv

rtl8139_tcp_close:
    jmp net_tcp_close
rtl8139_udp_open: jmp net_udp_open
rtl8139_udp_send: jmp net_udp_send
rtl8139_udp_recv: jmp net_udp_recv
rtl8139_udp_close: jmp net_udp_close
rtl8139_tcp_api: jmp net_tcp_api

section .note.GNU-stack noalloc noexec nowrite progbits
