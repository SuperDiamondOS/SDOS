#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#define SDOS_EXTERNAL_NIC 1
#ifndef SDOS_TEST_WITH_IPV6
#define SDOS_TEST_WITHOUT_IPV6
#endif
#define SDOS_DRIVER_PCI_H
static u32 now_ms,delays;
static u32 receive_cost,send_cost;
static unsigned receive_calls;
static void drv_delay_us(u32 us){delays++;now_ms+=(us+999U)/1000U;}
#include "../src/kernel/core/net/net.c"

static u8 incoming[64][1600],last_sent[1600];
static usize incoming_size[64],last_sent_size;
static unsigned read_frame,write_frame,transmits;
static int transmit_ready=1;
static int idle_credit;                       /* set by a test with idle connections, which may hold more */
static void (*on_send)(const u8*,usize);
static int edge_id[NET_TCP_SOCKETS];
static u32 advertised_edge[NET_TCP_SOCKETS];
int ethernet_init(u8 mac[6]){memset(mac,1,6);return 1;}
int ethernet_link(void){return 1;}
void ethernet_debug(struct NetDebugInfo* out){(void)out;}
int ethernet_send(const u8* data,usize size){
    now_ms+=send_cost;
    if(!transmit_ready)return 0;
    unsigned credit=0;
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)if(tcp_contexts[i].state)credit+=tcp_contexts[i].credit;
    assert(credit<=TCP_RECEIVE_POOL||idle_credit);
    if(size>=54&&data[23]==IP_PROTO_TCP) {
        const u8* tcp=data+34;u8 flags=tcp[13];
        for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
            struct TcpContext* c=&tcp_contexts[i];
            if(c->state!=TCP_ESTABLISHED||c->local_port!=read_be16(tcp)||
               !(flags&TCP_FLAG_ACK)||(flags&(TCP_FLAG_SYN|TCP_FLAG_FIN|TCP_FLAG_RST)))continue;
            u32 edge=read_be32(tcp+8)+((u32)read_be16(tcp+14)<<c->receive_scale);
            if(edge_id[i]==c->id)assert(!tcp_before(edge,advertised_edge[i]));
            edge_id[i]=c->id;advertised_edge[i]=edge;
        }
    }
    assert(size<=sizeof(last_sent));memcpy(last_sent,data,size);last_sent_size=size;transmits++;
    if(on_send)on_send(data,size);
    return 1;
}
int ethernet_receive(u8* data,usize capacity){
    receive_calls++;now_ms+=receive_cost;
    if(read_frame==write_frame)return 0;
    unsigned index=read_frame++%64;usize n=incoming_size[index];assert(n<=capacity);
    memcpy(data,incoming[index],n);return (int)n;
}
static u32 clock_ms(void){return now_ms;}
static void queue_packet(struct TcpContext* c,u32 sequence,u32 acknowledgment,u8 flags,
                         u16 window,const void* data,usize size){
    assert(write_frame-read_frame<64);
    unsigned index=write_frame++%64;u8* eth=incoming[index];u8* ip=eth+14;u8* tcp=ip+20;
    memset(eth,0,54+size);write_be16(eth+12,ETH_TYPE_IPV4);
    ip[0]=0x45;ip[8]=64;ip[9]=6;write_be16(ip+2,(u16)(40+size));
    memcpy(ip+12,c->peer,4);memcpy(ip+16,c->local,4);write_be16(ip+10,checksum16(ip,20));
    write_be16(tcp,c->peer_port);write_be16(tcp+2,c->local_port);
    write_be32(tcp+4,sequence);write_be32(tcp+8,acknowledgment);
    tcp[12]=0x50;tcp[13]=flags;write_be16(tcp+14,window);
    if(size)memcpy(tcp+20,data,size);
    write_be16(tcp+16,tcp_checksum_ipv4(ip+12,ip+16,tcp,20+size));incoming_size[index]=54+size;
}
static void ack_tx(struct TcpContext* c){queue_packet(c,c->ack,c->seq,TCP_FLAG_ACK,8192,0,0);net_poll();}
int main(void){
    g_net.ready=1;dhcp_state=3;memcpy(g_net.ip,"\x0a\0\x02\x0f",4);
    memcpy(g_net.subnet,"\xff\xff\xff\0",4);memcpy(g_net.gateway,"\x0a\0\x02\x02",4);
    memcpy(g_net.arp_ip,g_net.gateway,4);memset(g_net.arp_mac,2,6);g_net.arp_valid=1;arp_learned=now_ms;
    const struct NetTcpDriverApi* api=net_tcp_api();api->set_clock(clock_ms);
    int ids[NET_TCP_SOCKETS];
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++){
        ids[i]=api->start("10.0.2.2",8080,8000);assert(ids[i]>0&&api->poll(ids[i])==2);
        assert(tcp_contexts[i].advertised==1024);
        for(unsigned j=0;j<i;j++)assert(tcp_contexts[i].local_port!=tcp_contexts[j].local_port);
    }
    assert(api->start("10.0.2.2",8080,8000)==NET_TRANSPORT_LIMIT);
    unsigned before=transmits;now_ms=500;net_poll();assert(transmits==before+16); /* lost SYNs */
    for(int i=15;i>=0;i--)queue_packet(&tcp_contexts[i],0xfffffe00U+(u32)i*10000U,
        tcp_contexts[i].seq,TCP_FLAG_SYN|TCP_FLAG_ACK,8192,0,0);
    net_poll();
    for(unsigned i=0;i<16;i++)assert(api->poll(ids[i])==0);
    assert(delays==0);
    u8 buffer[8192];usize got=99;
    assert(api->recv(ids[0],buffer,sizeof(buffer),&got,0)==2&&got==0&&delays==0);
    /* Every tuple receives a distinct binary stream in one NIC service batch. */
    u8 payload[1024];
    for(unsigned round=0;round<4;round++) {
        for(unsigned i=0;i<16;i++){
            memset(payload,(int)i,sizeof(payload));queue_packet(&tcp_contexts[i],tcp_contexts[i].ack,
                tcp_contexts[i].seq,TCP_FLAG_ACK,8192,payload,sizeof(payload));
        }
        net_poll();assert(read_frame==write_frame);
    }
    for(unsigned i=0;i<16;i++){
        assert(tcp_contexts[i].rx_used==4096&&tcp_contexts[i].advertised==0);
        assert(api->recv(ids[i],buffer,513,&got,0)==0&&got==513);
        for(usize j=0;j<got;j++)assert(buffer[j]==i);
        assert(tcp_contexts[i].advertised==513);
        assert(api->recv(ids[i],buffer,sizeof(buffer),&got,0)==0&&got==3583);
        for(usize j=0;j<got;j++)assert(buffer[j]==i);
    }
    struct TcpContext* c=tcp_lookup(ids[0]);u32 expected=c->ack;
    /* Gap, duplicate prefix, partial overlap and sequence wrap never invent bytes. */
    queue_packet(c,expected+3,c->seq,TCP_FLAG_ACK,8192,"xyz",3);net_poll();assert(c->ack==expected);
    queue_packet(c,expected,c->seq,TCP_FLAG_ACK,8192,"abc",3);net_poll();
    queue_packet(c,expected+1,c->seq,TCP_FLAG_ACK,8192,"bcdef",5);net_poll();
    assert(c->ack==expected+6&&c->rx_used==6);
    assert(api->recv(ids[0],buffer,sizeof(buffer),&got,0)==0&&got==6&&!memcmp(buffer,"abcdef",6));
    queue_packet(c,c->ack,c->seq+100,TCP_FLAG_ACK,8192,0,0);net_poll();assert(c->seq==c->una);
    /* TX is copied, atomic, bounded, respects MSS and retransmits the same bytes. */
    memset(payload,0xa5,sizeof(payload));assert(!api->send(ids[0],payload,sizeof(payload)));
    memset(payload,0,sizeof(payload));assert(api->send(ids[0],"x",1)==2);
    assert(c->flight==1024&&c->tx_len==1024&&c->tx[0]==0xa5); /* two segments at once */
    u32 sent_seq=c->una;before=transmits;now_ms+=500;net_poll();
    assert(transmits>before&&read_be32(last_sent+14+20+4)==sent_seq&&last_sent[54]==0xa5);
    queue_packet(c,c->ack,c->una+536,TCP_FLAG_ACK,8192,0,0);net_poll();assert(c->tx_len==488&&c->flight==488);ack_tx(c);assert(!c->tx_len&&!c->flight);
    assert(api->drain(ids[0])==0);
    /* Queue pressure is not treated as successful transmission or a busy wait. */
    transmit_ready=0;assert(!api->send(ids[0],"held",4));assert(!c->flight&&c->tx_len==4);
    transmit_ready=1;net_poll();assert(c->flight==4);ack_tx(c);
    queue_packet(c,c->ack,c->seq,TCP_FLAG_ACK,0,0,0);net_poll();assert(!c->peer_window);
    assert(!api->send(ids[0],"zero",4)&&!c->flight);now_ms+=1000;net_poll();assert(!c->flight);
    queue_packet(c,c->ack,c->seq,TCP_FLAG_ACK,8192,0,0);net_poll();assert(c->flight==4);ack_tx(c);
    /* Wrong-sequence reset cannot tear down a different incarnation. */
    queue_packet(c,c->ack+12,c->seq,TCP_FLAG_RST,8192,0,0);net_poll();assert(c->state==TCP_ESTABLISHED);
    u32 fin_seq=c->ack;queue_packet(c,fin_seq,c->seq,TCP_FLAG_ACK|TCP_FLAG_FIN,8192,"end",3);net_poll();
    assert(api->recv(ids[0],buffer,sizeof(buffer),&got,0)==0&&got==3&&!memcmp(buffer,"end",3));
    assert(api->recv(ids[0],buffer,sizeof(buffer),&got,0)==1&&got==0);
    u32 final_ack=c->ack;queue_packet(c,fin_seq+3,c->seq,TCP_FLAG_ACK|TCP_FLAG_FIN,8192,0,0);
    net_poll();assert(c->ack==final_ack);
    struct TcpContext old=*c;u16 old_port=c->local_port;assert(!api->close(ids[0]));
    assert(api->poll(ids[0])==NET_TRANSPORT_OWNER);
    int replacement=api->start("10.0.2.2",8080,1000);assert(replacement>0&&replacement!=ids[0]);
    c=tcp_lookup(replacement);assert(c->local_port!=old_port);
    queue_packet(&old,old.ack,old.seq,TCP_FLAG_RST,8192,0,0);net_poll();assert(api->poll(replacement)==2);
    old=*c;assert(!api->close(replacement)); /* cancel handshake; late SYN-ACK reset */
    queue_packet(&old,123,old.seq,TCP_FLAG_SYN|TCP_FLAG_ACK,8192,0,0);net_poll();
    assert(last_sent[14+20+13]==TCP_FLAG_RST);
    replacement=api->start("10.0.2.2",8080,100);assert(replacement>0);now_ms+=100;
    assert(api->poll(replacement)==NET_TRANSPORT_IO);assert(!api->close(replacement));
    for(unsigned i=1;i<16;i++)assert(!api->close(ids[i]));
    /* Four browser-like live streams get 4 KiB each, not a fixed 1 KiB.
       A fifth arrival cannot revoke any of those advertised right edges. */
    for(unsigned i=0;i<4;i++) {
        ids[i]=api->start("10.0.2.2",8080,8000);assert(ids[i]>0);
        c=tcp_lookup(ids[i]);queue_packet(c,100000U+i*10000U,c->seq,TCP_FLAG_SYN|TCP_FLAG_ACK,8192,0,0);
        net_poll();assert(api->poll(ids[i])==0);
    }
    for(unsigned i=0;i<4;i++)assert(api->recv(ids[i],buffer,sizeof(buffer),&got,0)==2);
    unsigned credit=0;u32 edges[4];
    for(unsigned i=0;i<4;i++){
        c=tcp_lookup(ids[i]);assert(c->credit==4096);credit+=c->credit;edges[i]=c->ack+c->credit;
    }
    assert(credit==16384U);
    ids[4]=api->start("10.0.2.2",8080,8000);c=tcp_lookup(ids[4]);assert(c&&c->credit==0);
    for(unsigned i=0;i<4;i++)assert(tcp_lookup(ids[i])->ack+tcp_lookup(ids[i])->credit==edges[i]);
    /* Data consumes the outstanding promises and makes credit available to 5. */
    for(unsigned i=0;i<4;i++) {
        c=tcp_lookup(ids[i]);u32 sequence=c->ack;
        for(unsigned part=0;part<4;part++)queue_packet(c,sequence+part*1024,c->seq,TCP_FLAG_ACK,8192,payload,1024);
    }
    net_poll();assert(tcp_lookup(ids[4])->credit==1024);
    for(unsigned i=0;i<5;i++)assert(!api->close(ids[i]));
    assert(delays==0&&last_sent_size>=54);
    puts("PASS: 16 TCP tuples, four 4KiB windows, 16KiB credit cap, no window shrink, nonblocking I/O, loss, overlap, wrap, EOF, cancellation and stale IDs");
}
