#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "transport.h"
#define IP_PROTO_UDP 17
static struct {int ready;u8 ip[4];} g_net={1,{10,0,2,15}};
static u8 sent[1500];static usize sent_size;static unsigned waited;
static void memory_set(void* d,int v,usize n){memset(d,v,n);}
static int blocks;static void* take(usize n){blocks++;return malloc(n);}static void give(void* p){blocks--;free(p);}
static void* (*tcp_allocate)(usize)=take;static void (*tcp_release)(void*)=give;
static void memory_copy(void* d,const void* s,usize n){memcpy(d,s,n);}
static int bytes_equal(const void* a,const void* b,usize n){return !memcmp(a,b,n);}
static u16 read_be16(const u8* p){return (u16)((p[0]<<8)|p[1]);}
static void write_be16(u8* p,u16 v){p[0]=(u8)(v>>8);p[1]=(u8)v;}
static u16 udp_checksum_ipv4(const u8* src,const u8* dst,const u8* data,usize n){
    unsigned sum=17+(unsigned)n;
    for(int i=0;i<4;i+=2)sum+=read_be16(src+i)+read_be16(dst+i);
    for(usize i=0;i<n;i+=2)sum+=(unsigned)data[i]*256+(i+1<n?data[i+1]:0);
    while(sum>>16)sum=(sum&65535)+(sum>>16);
    return (u16)~sum;
}
static int send_ipv4_packet(const u8* dst,u8 proto,const void* data,usize n,u8 ttl){
    assert(dst[0]==10&&proto==17&&ttl==64&&n<=sizeof(sent));memcpy(sent,data,n);sent_size=n;return 1;
}
static void net_poll(void){}
static void drv_delay_us(u32 us){assert(us==1000);waited++;}
#include "../src/kernel/core/net/udp_engine.h"
static u8 source[4]={10,0,2,2};
static void packet(u16 port,const char* text,usize n,int checksum,int fragment) {
    u8 ip[1500]={0};ip[0]=0x45;write_be16(ip+6,(u16)fragment);
    u8* udp=ip+20;write_be16(udp,9000);write_be16(udp+2,port);write_be16(udp+4,(u16)(n+8));
    if(n)memcpy(udp+8,text,n);
    if(checksum){u16 c=udp_checksum_ipv4(source,g_net.ip,udp,n+8);write_be16(udp+6,c?c:65535);}
    if(checksum<0)udp[7]^=1;
    process_user_udp(ip,n+28,source,g_net.ip);
}
int main(void) {
    u16 port=0;int socket=net_udp_open(&port);assert(socket>0&&port>=49152);
    u16 duplicate=port;assert(net_udp_open(&duplicate)==NET_TRANSPORT_BUSY);
    u16 reserved=68;assert(net_udp_open(&reserved)==NET_TRANSPORT_INVALID);
    reserved=40001;assert(net_udp_open(&reserved)==NET_TRANSPORT_INVALID);
    char data[1500];usize size;u8 peer[4];u16 peer_port;
    assert(net_udp_recv(socket,data,sizeof(data),&size,peer,&peer_port,3)==2&&waited==3);
    packet(port,"bad",3,-1,0);packet(port,"fragment",8,1,0x2000);packet((u16)(port+1),"other",5,1,0);
    assert(net_udp_recv(socket,data,sizeof(data),&size,peer,&peer_port,0)==2);
    packet(port,"abc",3,1,0);
    assert(net_udp_recv(socket,data,2,&size,peer,&peer_port,0)==NET_TRANSPORT_TRUNCATED&&size==3);
    assert(!net_udp_recv(socket,data,sizeof(data),&size,peer,&peer_port,0)&&size==3&&!memcmp(data,"abc",3));
    assert(peer_port==9000&&!memcmp(peer,source,4));
    packet(port,"",0,0,0);assert(!net_udp_recv(socket,data,0,&size,peer,&peer_port,0)&&size==0);
    for(int i=0;i<300;i++){char c=(char)('a'+i%26);packet(port,&c,1,1,0);}
    for(int i=0;i<256;i++)assert(!net_udp_recv(socket,data,sizeof(data),&size,peer,&peer_port,0)&&data[0]=='a'+i%26);
    assert(net_udp_recv(socket,data,sizeof(data),&size,peer,&peer_port,0)==2);
    memset(data,0xab,NET_UDP_MAX_PAYLOAD);
    assert(!net_udp_send(socket,source,9000,data,NET_UDP_MAX_PAYLOAD));assert(sent_size==1480);
    assert(!udp_checksum_ipv4(g_net.ip,source,sent,sent_size));
    assert(net_udp_send(socket,source,9000,data,NET_UDP_MAX_PAYLOAD+1)==NET_TRANSPORT_INVALID);
    assert(!net_udp_send(socket,source,9000,0,0)&&sent_size==8);
    assert(!net_udp_close(socket));assert(net_udp_close(socket)==NET_TRANSPORT_INVALID);
    /* No limit: every port of the range, each with its own datagram; then none is left. */
    static int many[16384];static u16 ports[16384];
    for(int i=0;i<16384;i++){ports[i]=0;many[i]=net_udp_open(&ports[i]);assert(many[i]>0&&ports[i]>=49152);}
    port=0;assert(net_udp_open(&port)==NET_TRANSPORT_LIMIT);port=5000;int own=net_udp_open(&port);assert(own>0);
    for(int i=0;i<16384;i+=100){char c=(char)(i/100);packet(ports[i],&c,1,1,0);}
    for(int i=0;i<16384;i+=100)assert(!net_udp_recv(many[i],data,sizeof(data),&size,peer,&peer_port,0)&&data[0]==(char)(i/100));
    /* A closed number stays invalid when its port is used again; what waits is freed. */
    packet(ports[7],"x",1,1,0);assert(!net_udp_close(many[7]));u16 again=ports[7];int fresh=net_udp_open(&again);
    assert(fresh>0&&fresh!=many[7]&&net_udp_recv(many[7],data,sizeof(data),&size,peer,&peer_port,0)==NET_TRANSPORT_INVALID);
    assert(net_udp_recv(fresh,data,sizeof(data),&size,peer,&peer_port,0)==2);
    assert(udp_any(5000,5000)&&!udp_any(5001,6000));packet(5000,"left",4,1,0);udp_reset();
    assert(!udp_any(1,65535)&&!blocks&&!udp_heap_bytes&&net_udp_close(own)==NET_TRANSPORT_INVALID);
    puts("PASS: UDP IPv4 checksum, demux, reserved ports, fragmentation rejection, bounded queues, empty datagrams and truncation");
}
