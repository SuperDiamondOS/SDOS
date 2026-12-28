#include <stdlib.h>
#define main existing_tcp_test_main
#include "net_tcp_concurrent_test.c"
#undef main

static unsigned hook_calls;
static int detach_inside,try_reenter;
static const struct NetRouteApi* route;
static int owner,other_owner;
static int hook(void* context,const unsigned char* ip,unsigned int length,unsigned int now) {
    assert(context==&owner&&length==read_be16(ip+2)&&now==now_ms);
    hook_calls++;
    if(try_reenter) {
        unsigned calls=receive_calls;
        net_poll();assert(receive_calls==calls); /* Poll's guard prevents recursion. */
    }
    if(detach_inside) {
        assert(route->unset_receive(context)==NET_ROUTE_BUSY);
        assert(route->set_receive(hook,context)==NET_ROUTE_BUSY);
    }
    return ip[9]==17&&read_be16(ip+22)==NET_ROUTE_NAT_PORT_FIRST;
}
static unsigned udp_packet(u8* ip,u16 port) {
    memset(ip,0,64);ip[0]=0x45;ip[8]=64;ip[9]=17;
    memcpy(ip+12,"\x08\x08\x08\x08",4);memcpy(ip+16,g_net.ip,4);
    write_be16(ip+2,33);write_be16(ip+20,53);write_be16(ip+22,port);write_be16(ip+24,13);
    memcpy(ip+28,"hello",5);write_be16(ip+26,udp_checksum_ipv4(ip+12,ip+16,ip+20,13));
    write_be16(ip+10,checksum16(ip,20));return 33;
}
static void* take(usize n){return malloc(n);}
static void give(void* p){free(p);}
static void setup_route(void) {
    memset(&g_net,0,sizeof(g_net));memset(arp_cache,0,sizeof(arp_cache));
    tcp_reset();udp_reset();net_tcp_api()->set_memory(take,give);
    route_receive=0;route_context=0;route_in_callback=route_arp_pending=0;
    now_ms=1000;delays=receive_calls=hook_calls=transmits=0;
    read_frame=write_frame=0;transmit_ready=1;net_in_poll=0;
    g_net.ready=1;dhcp_state=3;dhcp_active=0;
    memcpy(g_net.ip,"\x0a\0\x02\x0f",4);memcpy(g_net.subnet,"\xff\xff\xff\0",4);
    memcpy(g_net.gateway,"\x0a\0\x02\x02",4);memcpy(g_net.dns,"\x08\x08\x08\x08",4);
    memset(g_net.mac,2,6);net_tcp_api()->set_clock(clock_ms);route=net_route_api();
    assert(route->version==NET_ROUTE_VERSION&&route->size==sizeof(*route));
}
static void test_route_hook(void) {
    setup_route();struct NetRouteConfig config;
    assert(route->get_config(&config)==0&&config.ready&&config.mtu==1500);
    assert(!memcmp(config.ip,g_net.ip,4)&&config.version==1&&config.size==sizeof(config));
    assert(route->get_config(0)==NET_ROUTE_INVALID);
    dhcp_state=1;assert(route->get_config(&config)==0&&!config.ready);dhcp_state=3;
    u16 reserved=NET_ROUTE_NAT_PORT_FIRST;
    int socket=net_udp_open(&reserved);assert(socket>0);
    assert(route->set_receive(hook,&owner)==NET_ROUTE_BUSY);net_udp_close(socket);
    assert(route->set_receive(0,&owner)==NET_ROUTE_INVALID);
    assert(route->set_receive(hook,&owner)==0);
    assert(route->set_receive(hook,&owner)==NET_ROUTE_BUSY);
    assert(route->unset_receive(&other_owner)==NET_ROUTE_INVALID);
    assert(net_udp_open(&reserved)==NET_TRANSPORT_BUSY);
    u8 ip[64];unsigned length=udp_packet(ip,NET_ROUTE_NAT_PORT_FIRST);
    process_ipv4(0,ip,length);assert(hook_calls==1);
    /* Ordinary host UDP is delivered to its socket, never offered to the hook. */
    u16 host_port=12345;socket=net_udp_open(&host_port);assert(socket>0);
    length=udp_packet(ip,host_port);process_ipv4(0,ip,length);assert(hook_calls==1);
    assert(udp_lookup(socket)->count==1);
    /* Even a future core transport using a NAT port has host precedence. */
    tcp_contexts[0].state=TCP_ESTABLISHED;tcp_contexts[0].local_port=NET_ROUTE_NAT_PORT_FIRST;tcp_link(&tcp_contexts[0]);
    ip[9]=6;write_be16(ip+22,NET_ROUTE_NAT_PORT_FIRST);ip[10]=ip[11]=0;write_be16(ip+10,checksum16(ip,20));
    process_ipv4(0,ip,length);assert(hook_calls==1);tcp_free_context(&tcp_contexts[0]);
    length=udp_packet(ip,68);process_ipv4(0,ip,length);assert(hook_calls==1);
    length=udp_packet(ip,40001);process_ipv4(0,ip,length);assert(hook_calls==1);
    length=udp_packet(ip,32000);process_ipv4(0,ip,length);assert(hook_calls==2); /* Unrecognized => host path. */
    length=udp_packet(ip,NET_ROUTE_NAT_PORT_FIRST);ip[10]^=1;
    process_ipv4(0,ip,length);assert(hook_calls==2);ip[10]^=1;
    memcpy(incoming[0]+14,ip,length);write_be16(incoming[0]+12,ETH_TYPE_IPV4);
    incoming_size[0]=length+14;write_frame=1;try_reenter=detach_inside=1;
    net_poll();assert(hook_calls==3&&!route_receive&&route_context==&owner);
    assert(route->unset_receive(&owner)==0&&!route_context);
    process_ipv4(0,ip,length);assert(hook_calls==3);
    assert(net_udp_open(&reserved)>0);
    assert(!delays);
    puts("PASS route version/config, host traffic precedence, port ownership, reentry and lifetime-safe detach");
}
static void test_route_send(void) {
    setup_route();u8 ip[64];unsigned n=udp_packet(ip,53);
    memcpy(ip+12,g_net.ip,4);memcpy(ip+16,"\x08\x08\x08\x08",4);
    ip[10]=ip[11]=0;write_be16(ip+10,checksum16(ip,20));
    assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN&&transmits==1&&read_be16(last_sent+12)==ETH_TYPE_ARP);
    assert(!memcmp(last_sent+38,g_net.gateway,4));
    for(unsigned i=0;i<100;i++)assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN);
    assert(transmits==1&&!delays&&!receive_calls);
    now_ms+=250;assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN&&transmits==2);
    g_net.arp_valid=1;arp_learned=now_ms;memcpy(g_net.arp_ip,g_net.gateway,4);memset(g_net.arp_mac,3,6);
    assert(route->send_ipv4(ip,n)==0&&transmits==3&&read_be16(last_sent+12)==ETH_TYPE_IPV4);
    assert(!memcmp(last_sent,g_net.arp_mac,6)&&!memcmp(last_sent+14,ip,n));
    transmit_ready=0;assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN);transmit_ready=1;
    assert(route->send_ipv4(ip,n-1)==NET_ROUTE_INVALID);
    ip[10]^=1;assert(route->send_ipv4(ip,n)==NET_ROUTE_INVALID);ip[10]^=1;
    ip[6]=0x20;ip[10]=ip[11]=0;write_be16(ip+10,checksum16(ip,20));
    assert(route->send_ipv4(ip,n)==NET_ROUTE_INVALID);ip[6]=0;
    memcpy(ip+16,"\x0a\0\x02\x14",4);ip[10]=ip[11]=0;write_be16(ip+10,checksum16(ip,20));
    now_ms+=250;assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN&&!memcmp(last_sent+38,ip+16,4));
    arp_cache[0].valid=1;arp_cache[0].learned=now_ms;memcpy(arp_cache[0].ip,ip+16,4);memset(arp_cache[0].mac,4,6);
    assert(route->send_ipv4(ip,n)==0&&!memcmp(last_sent,arp_cache[0].mac,6));
    now_ms+=60000;assert(route->send_ipv4(ip,n)==NET_ROUTE_AGAIN);
    dhcp_state=0;assert(route->send_ipv4(ip,n)==NET_ROUTE_DOWN);
    assert(!delays&&!receive_calls);
    puts("PASS raw IPv4 nonblocking ARP/cache/backpressure, no polling/delays, length/checksum/fragment validation");
}
int main(void){test_route_hook();test_route_send();return 0;}
