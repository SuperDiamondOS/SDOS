/* IPv6 in the network stack: addresses, neighbours, router, TCP, UDP, DNS, and packets that must be ignored. */
#include <stdlib.h>
#define SDOS_TEST_WITH_IPV6
#define main tcp_regression_main
#include "net_tcp_concurrent_test.c"
#undef main
static u8 seen[64][1600];static usize seen_size[64];static unsigned seen_count;
static void record(const u8* f,usize n){if(seen_count<64){memcpy(seen[seen_count],f,n);seen_size[seen_count++]=n;}}
static const u8 router_mac[6]={2,0,0,0,0,1},router_ll[16]={0xfe,0x80,[15]=1},far[16]={0x20,1,0x0d,0xb8,[15]=0x99};
static const u8 prefix[8]={0x20,1,0x0d,0xb8,0,1,0,2};
static u8 ours[16];
static void tick(u32 ms){while(ms--){now_ms++;net_poll();}}
static void put(const u8* from,const u8* to,u8 next,u8 hops,const u8* data,usize n) {
    unsigned i=write_frame++%64;u8* f=incoming[i];memset(f,0,54);
    memcpy(f,g_net.mac,6);memcpy(f+6,router_mac,6);write_be16(f+12,0x86dd);
    f[14]=0x60;write_be16(f+18,(u16)n);f[20]=next;f[21]=hops;memcpy(f+22,from,16);memcpy(f+38,to,16);memcpy(f+54,data,n);
    incoming_size[i]=54+n;net_poll();
}
static void icmp(const u8* from,const u8* to,u8 hops,u8* m,usize n) {
    write_be16(m+2,0);write_be16(m+2,ip6_sum(from,to,58,m,n));put(from,to,58,hops,m,n);
}
static void advertise(u16 life,u32 valid,u8 hops,int dns) {
    u8 m[80]={134};usize n=16;write_be16(m+6,life);
    m[n]=1;m[n+1]=1;memcpy(m+n+2,router_mac,6);n+=8;
    m[n]=3;m[n+1]=4;m[n+2]=64;m[n+3]=0xc0;write_be32(m+n+4,valid);write_be32(m+n+8,valid);memcpy(m+n+16,prefix,8);n+=32;
    if(dns){m[n]=25;m[n+1]=3;write_be32(m+n+4,600);memcpy(m+n+8,far,16);m[n+23]=0x53;n+=24;}
    icmp(router_ll,ip6_all_nodes,hops,m,n);
}
static const u8* sent(u8 next,int type) {            /* the newest such packet: its content */
    for(unsigned i=seen_count;i--;) {
        const u8* f=seen[i];
        if(seen_size[i]>=54&&read_be16(f+12)==0x86dd&&f[20]==next&&(type<0||f[54]==type))return f+54;
    }
    return 0;
}
static void tcp(const u8* from,const u8* to,u16 source,u16 port,u32 seq,u32 ack,u8 flags,const void* data,usize n) {
    u8 p[1300]={0};write_be16(p,source);write_be16(p+2,port);write_be32(p+4,seq);write_be32(p+8,ack);
    p[12]=0x50;p[13]=flags;write_be16(p+14,8192);if(n)memcpy(p+20,data,n);
    write_be16(p+16,ip6_sum(from,to,6,p,20+n));put(from,to,6,64,p,20+n);
}
static void text(const char* in,const char* out) {
    u8 a[16];char b[48];if(!out){assert(!ip6_parse(in,a));return;}
    assert(ip6_parse(in,a));ip6_text(a,b);if(strcmp(b,out)){fprintf(stderr,"%s -> %s, not %s\n",in,b,out);assert(0);}
}
int main(void) {
    text("::1","::1");text("::","::");text("2001:DB8::","2001:db8::");text("2001:db8:0:0:1:0:0:1","2001:db8::1:0:0:1");
    text("1:2:3:4:5:6:7:8","1:2:3:4:5:6:7:8");text("fe80::1%eth0","fe80::1");text("[2001:db8::5]","2001:db8::5");
    text("1:0:3:4:5:6:7:8","1:0:3:4:5:6:7:8");text("::ffff:10.0.2.2","::ffff:a00:202");text("1:2:3:4:5:6::","1:2:3:4:5:6::");
    text("1:2:3:4:5:6:7",0);text("1::2::3",0);text(":1",0);text("1:2:3:4:5:6:7:8:9",0);text("12345::",0);text("",0);text("g::",0);
    text("1:",0);text("[::1",0);text("10.0.0.1",0);text("example.com",0);text(":::",0);text("1:2:3:4:5:6:7:1.2.3.4",0);

    memset(g_net.mac,1,6);g_net.ready=1;dhcp_state=3;memcpy(g_net.ip,"\x0a\0\x02\x0f",4);memcpy(g_net.subnet,"\xff\xff\xff\0",4);
    on_send=record;idle_credit=1;now_ms=5000;
    const struct NetTcpDriverApi* api=net_tcp_api();api->set_clock(clock_ms);api->set_memory(malloc,free);
    /* Start: asks whether the address is free, waits a second, then asks for a router. */
    tick(1);assert(sent(58,135)&&ip6_own[0].state==IP6_TENTATIVE&&!sent(58,133));
    tick(1100);assert(ip6_own[0].state==IP6_READY&&sent(58,133)&&!ip6_usable());
    /* Advertisements that came through a router, or from a wrong sender, do not count. */
    advertise(1800,86400,64,1);assert(!ip6_router_life);
    advertise(1800,86400,255,1);assert(ip6_router_life==1800&&!ip6_usable());
    tick(1100);assert(ip6_usable());
    for(unsigned i=1;i<IP6_OWN;i++)if(ip6_own[i].state)memcpy(ours,ip6_own[i].address,16);
    assert(!memcmp(ours,prefix,8)&&memcmp(ours+8,g_net.mac,6));
    advertise(1800,10,255,0);assert(ip6_mine(ours)->life>=7200);          /* cannot be ended at once */

    /* Questions for our address are answered, also after a start with options. */
    u8 question[32]={135};memcpy(question+8,ours,16);question[24]=1;question[25]=1;memcpy(question+26,router_mac,6);
    u8 group[16];ip6_group(ours,group);seen_count=0;icmp(router_ll,group,255,question,32);
    const u8* m=sent(58,136);assert(m&&m[4]==0x60&&!memcmp(m+8,ours,16)&&!memcmp(m+26,g_net.mac,6));
    seen_count=0;icmp(router_ll,group,64,question,32);assert(!sent(58,136));
    u8 echo[16]={128,0,0,0,1,2,3,4,'h','i'};seen_count=0;icmp(far,ours,60,echo,16);m=sent(58,129);assert(m&&!memcmp(m+4,echo+4,12));
    echo[9]^=1;seen_count=0;put(far,ours,58,60,echo,16);assert(!sent(58,129));          /* wrong checksum */
    seen_count=0;echo[0]=128;icmp(far,ip6_all_nodes,60,echo,16);assert(!sent(58,129));

    /* TCP to an address in text. */
    seen_count=0;int id=api->start("[2001:db8::99]",80,8000);assert(id>0);tick(300);
    m=sent(6,-1);assert(m&&m[13]==TCP_FLAG_SYN&&read_be16(m+2)==80&&read_be16(m+22)==IP6_TCP_MAX);
    u16 local=read_be16(m);u32 isn=read_be32(m+4);
    assert(!memcmp(m-16,far,16)&&!memcmp(m-32,ours,16)&&!memcmp(m-54,router_mac,6)&&!ip6_sum(ours,far,6,m,24+(m[12]>>4==7?4:0)));
    tcp(far,ours,80,local,1000,isn+1,TCP_FLAG_SYN|TCP_FLAG_ACK,0,0);assert(api->poll(id)==0);
    char big[1460];memset(big,'x',sizeof(big));seen_count=0;assert(!api->send(id,big,sizeof(big)));tick(5);
    for(unsigned i=0;i<seen_count;i++)assert(seen_size[i]<=14+1280);
    tcp(far,ours,80,local,1001,isn+1+1460,TCP_FLAG_ACK|TCP_FLAG_PSH,"hello",5);
    char got[16];usize n=0;assert(!api->recv(id,got,sizeof(got),&n,10)&&n==5&&!memcmp(got,"hello",5));
    u8 peer[4];char name[64];ip6_handle(far,peer);assert(!api->ipv6(peer,name,sizeof(name))&&!strcmp(name,"2001:db8::99"));
    assert(!api->close(id));

    /* A server: reached from this network, but not from outside. */
    u16 port=8080;int listener=api->listen(&port);assert(listener>0);
    static const u8 stranger[16]={0x20,1,0x0d,0xb8,9,9,[15]=7};u8 friend[16];memcpy(friend,ours,16);friend[15]^=1;
    seen_count=0;tcp(stranger,ours,5555,8080,1,0,TCP_FLAG_SYN,0,0);assert(!sent(6,-1));
    tcp(far,ours,5555,8080,1,0,TCP_FLAG_SYN,0,0);assert(!sent(6,-1));                    /* known, but outside */
    tcp(friend,ours,5555,8080,1,0,TCP_FLAG_SYN,0,0);m=sent(6,-1);assert(m&&m[13]==(TCP_FLAG_SYN|TCP_FLAG_ACK));
    tcp(friend,ours,5555,8080,2,read_be32(m+4)+1,TCP_FLAG_ACK,0,0);
    int socket=0;u16 from=0;assert(!api->accept(listener,&socket,peer,&from)&&from==5555&&peer[0]==240);
    u8 unknown[16];memcpy(unknown,friend,16);unknown[14]^=1;seen_count=0;u8 h[4];
    tcp(unknown,ours,1,9,1,0,TCP_FLAG_SYN,0,0);assert(!sent(6,-1)&&!ip6_known(unknown,h)); /* no listener: no trace */

    /* DNS: no IPv4 address, so the IPv6 one is asked for. Through IPv4 DNS here. */
    memcpy(g_net.dns,"\x0a\0\x02\3",4);memcpy(g_net.arp_ip,g_net.dns,4);g_net.arp_valid=1;arp_learned=now_ms;
    int token=dns_begin("six.example");assert(token>0);dns_service();
    struct DnsQuery* q=dns_find(token);
    for(int round=0;round<2;round++) {
        u8 p[200]={0};u8* u=p+20;u8* d=u+8;usize k=12;
        write_be16(d,q->id);write_be16(d+2,0x8180);write_be16(d+4,1);write_be16(d+6,(u16)round);
        memcpy(d+k,"\3six\7example",13);k+=13;write_be16(d+k,round?28:1);write_be16(d+k+2,1);k+=4;
        if(round){write_be16(d+k,0xc00c);write_be16(d+k+2,28);write_be16(d+k+4,1);write_be32(d+k+6,60);write_be16(d+k+10,16);memcpy(d+k+12,far,16);k+=28;}
        p[0]=0x45;write_be16(u,53);write_be16(u+2,q->port);write_be16(u+4,(u16)(8+k));
        process_dns_udp(p,28+k,g_net.dns,g_net.ip);
        if(!round){assert(q->state==DNS_PENDING&&q->type==28);dns_service();}
    }
    assert(!dns_poll(token,peer)&&peer[0]==240&&!api->ipv6(peer,name,sizeof(name))&&!strcmp(name,"2001:db8::99"));

    /* No IPv4 at all: the router's own name server is asked, and for IPv6 addresses at once. */
    assert(ip6_dns_life);dhcp_state=0;dhcp_failed=1;memset(g_net.dns,0,4);memset(dns_automatic_address,0,4);dns_manual=0;dns_apply();
    seen_count=0;token=dns_begin("only.example");assert(token>0);tick(200);q=dns_find(token);m=sent(17,-1);
    static const u8 server[16]={0x20,1,0x0d,0xb8,[15]=0x53};
    assert(m&&read_be16(m+2)==53&&!memcmp(m-16,far,15)&&q->type==28);(void)server;
    usize udp=read_be16(m+4);assert(!ip6_sum(m-32,m-16,17,m,udp)&&read_be16(m+6));
    {
        u8 p[200]={0};u8* d=p+8;usize k=12;u8 name_server[16];memcpy(name_server,m-16,16);
        write_be16(d,q->id);write_be16(d+2,0x8180);write_be16(d+4,1);write_be16(d+6,1);
        memcpy(d+k,"\4only\7example",14);k+=14;write_be16(d+k,28);write_be16(d+k+2,1);k+=4;
        write_be16(d+k,0xc00c);write_be16(d+k+2,28);write_be16(d+k+4,1);write_be32(d+k+6,60);write_be16(d+k+10,16);memcpy(d+k+12,far,16);k+=28;
        write_be16(p,53);write_be16(p+2,q->port);write_be16(p+4,(u16)(8+k));
        write_be16(p+6,ip6_sum(name_server,ours,17,p,8+k));put(name_server,ours,17,64,p,8+k);
    }
    assert(!dns_poll(token,peer)&&peer[0]==240);
    dhcp_state=3;dhcp_failed=0;

    /* Anything at all may arrive. */
    srand(1);
    for(unsigned i=0;i<200000;i++) {
        unsigned slot=write_frame++%64;u8* f=incoming[slot];usize size=14+(usize)(rand()%200);
        for(usize k=0;k<size;k++)f[k]=(u8)rand();
        write_be16(f+12,0x86dd);f[14]=0x60;
        if(size>=54){write_be16(f+18,(u16)(size-54-(rand()%4?0:(usize)rand()%8)));memcpy(f+38,rand()&1?ours:ip6_all_nodes,16);
            memcpy(f+22,rand()&1?router_ll:friend,16);f[21]=255;f[20]=(u8[]){58,58,6,17,0,43,60,44}[rand()%8];
            if(f[20]==58&&size>=62){f[54]=(u8)(128+rand()%16);f[55]=0;usize len=read_be16(f+18);if(len<=size-54){write_be16(f+56,0);write_be16(f+56,ip6_sum(f+22,f+38,58,f+54,len));}}}
        incoming_size[slot]=size;now_ms+=(u32)(rand()%50);seen_count=0;net_poll();
    }
    tcp_reset();udp_reset();ip6_reset();
    puts("PASS: IPv6 text, addresses, router, neighbours, echo, TCP both ways, outside blocked, AAAA, 200000 random packets");
    return 0;
}
