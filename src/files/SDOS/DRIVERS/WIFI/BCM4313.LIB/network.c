#define SDOS_EXTERNAL_NIC 1
#include "../../../../../kernel/core/net/net.c"
#include "net_dispatch.h"
static int wifi_ready(void){return net_is_ready()&&ethernet_link();}
const struct NetDriverApi* bcm4313_net_api(void) {
    static const struct NetDriverApi api={net_init,net_poll,wifi_ready,net_get_mac,
        net_get_rx_count,net_get_tx_count,net_send_test_frame,net_resolve_host,net_ping_host,
        net_get_debug,net_http_get,net_tcp_connect,net_tcp_send,net_tcp_recv,net_tcp_close};
    return &api;
}
const struct NetUdpDriverApi* bcm4313_udp_api(void) {
    static const struct NetUdpDriverApi api={1,sizeof(api),net_udp_open,net_udp_send,net_udp_recv,net_udp_close};
    return &api;
}
