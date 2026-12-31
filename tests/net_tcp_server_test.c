#define main tcp_regression_main
#include "net_tcp_concurrent_test.c"
#undef main
#include <stdlib.h>
/* Listening sockets and the multi-segment sender, against a simulated client. */
static usize live_blocks;
static void* counted_alloc(usize n){void* p=malloc(n);if(p){memset(p,0xcc,n);live_blocks++;}return p;}
static void counted_free(void* p){assert(p);live_blocks--;free(p);}
static const struct NetTcpDriverApi* api;
#define TOTAL (1024U*1024U)
static struct TcpContext cl;      /* only the addresses and ports are used */
static u32 first_seq,client_seq,rcv_nxt,fins,resets,synacks,dropped,window=65535;
static u8 syn_header,have[TOTAL+4096],expected_fill;
static struct {u32 at,seq,size,flags;} air[4096];static unsigned air_head,air_tail;
static struct {u32 at,ack;} back[4096];static unsigned back_head,back_tail;
static u32 half_rtt;static unsigned loss_every,data_segments,lose_fins;
static u8 pattern(u32 i){return (u8)(i*7U+(i>>8)+expected_fill);}
static void hook(const u8* f,usize size) {
    const u8* p=f+34;u8 flags=p[13];if(f[23]!=6||read_be16(p+2)!=cl.peer_port)return;
    u32 seq=read_be32(p+4);usize h=(p[12]>>4)*4U,n=size-34-h;
    /* The IP length, not the padded frame, says how much data there is. */
    n=read_be16(f+16)-20U-h;
    if(flags&TCP_FLAG_RST){resets++;return;}
    if(flags&TCP_FLAG_SYN){assert(flags&TCP_FLAG_ACK);synacks++;syn_header=p[12];first_seq=seq+1;rcv_nxt=first_seq;return;}
    if(!n&&!(flags&TCP_FLAG_FIN))return;
    if((flags&TCP_FLAG_FIN)&&lose_fins){lose_fins--;dropped++;return;}
    if(n){data_segments++;for(usize i=0;i<n;i++)assert(p[h+i]==pattern(seq-first_seq+(u32)i));}
    if(loss_every&&n&&data_segments%loss_every==0){dropped++;return;}
    assert(air_head-air_tail<4096);
    air[air_head%4096].at=now_ms+half_rtt;air[air_head%4096].seq=seq;air[air_head%4096].size=(u32)n;air[air_head++%4096].flags=flags;
}
static void client_step(void) { /* deliver what is due, acknowledge everything */
    while(air_tail!=air_head&&!tcp_before(now_ms,air[air_tail%4096].at)) {
        u32 at=air[air_tail%4096].seq-first_seq,n=air[air_tail%4096].size,flags=air[air_tail%4096].flags;air_tail++;
        assert(at+n<=sizeof(have));memset(have+at,1,n);
        while(rcv_nxt-first_seq<sizeof(have)&&have[rcv_nxt-first_seq])rcv_nxt++;
        if((flags&TCP_FLAG_FIN)&&at+n==rcv_nxt-first_seq){fins++;have[rcv_nxt-first_seq]=1;rcv_nxt++;}
        else if((flags&TCP_FLAG_FIN)&&tcp_before(first_seq+at+n,rcv_nxt))fins++;
        back[back_head%4096].at=now_ms+half_rtt;back[back_head++%4096].ack=rcv_nxt;
    }
    while(back_tail!=back_head&&!tcp_before(now_ms,back[back_tail%4096].at)&&write_frame-read_frame<60)
        queue_packet(&cl,client_seq,back[back_tail++%4096].ack,TCP_FLAG_ACK,(u16)window,0,0);
}
static void tick(u32 ms){while(ms--){now_ms++;arp_learned=now_ms;client_step();net_poll();}}
static void reset(void) {
    on_send=0;tcp_reset();assert(!live_blocks&&!tcp_tx_heap_bytes&&!tcp_heap_bytes);
    memset(&g_net,0,sizeof(g_net));g_net.ready=1;dhcp_state=3;
    memcpy(g_net.ip,"\x0a\0\x02\x0f",4);memcpy(g_net.subnet,"\xff\xff\xff\0",4);memcpy(g_net.gateway,"\x0a\0\x02\x02",4);
    memcpy(g_net.arp_ip,g_net.gateway,4);memset(g_net.arp_mac,2,6);g_net.arp_valid=1;arp_learned=now_ms;
    read_frame=write_frame=transmits=0;transmit_ready=1;memset(have,0,sizeof(have));
    air_head=air_tail=back_head=back_tail=0;fins=resets=synacks=dropped=data_segments=0;half_rtt=loss_every=lose_fins=0;window=65535;
    api=net_tcp_api();api->set_clock(clock_ms);tcp_set_memory(counted_alloc,counted_free);on_send=hook;
}
static void client(u16 port,u16 from) {
    memset(&cl,0,sizeof(cl));memcpy(cl.peer,"\x0a\0\2\7",4);memcpy(cl.local,g_net.ip,4);cl.peer_port=from;cl.local_port=port;
    client_seq=0xfffffff0U+from;
}
static void syn(int scale) {
    queue_packet(&cl,client_seq-1U,0,TCP_FLAG_SYN,65535,0,0);
    unsigned index=(write_frame-1U)%64U;u8* ip=incoming[index]+14;u8* p=ip+20;usize extra=scale>=0?8:4;
    p[12]=(u8)((20+extra)<<2);p[20]=2;p[21]=4;write_be16(p+22,1460);
    if(scale>=0){p[24]=1;p[25]=3;p[26]=3;p[27]=(u8)scale;}
    incoming_size[index]+=extra;write_be16(ip+2,(u16)(40+extra));write_be16(ip+10,0);write_be16(ip+10,checksum16(ip,20));
    write_be16(p+16,0);write_be16(p+16,tcp_checksum_ipv4(cl.peer,cl.local,p,20+extra));net_poll();
}
static void ack(void){queue_packet(&cl,client_seq,rcv_nxt,TCP_FLAG_ACK,(u16)window,0,0);net_poll();}
static unsigned contexts(void){unsigned n=0;TCP_EACH(c)if(c->state)n++;return n;}
static int accepted(int listener) {
    int id=0;u8 address[4];u16 port=0;assert(!api->accept(listener,&id,address,&port));
    assert(id>0&&!memcmp(address,cl.peer,4)&&port==cl.peer_port);return id;
}
static int serve(u16 port,u16 from,int scale,int* listener) {
    *listener=api->listen(&port);assert(*listener>0);client(port,from);syn(scale);assert(synacks==1);ack();return accepted(*listener);
}
static void handshake(void) {
    reset();u16 port=22,other=22,any=0;int l=api->listen(&port);assert(l>0&&!api->poll(l));
    assert(api->listen(&other)==NET_TRANSPORT_BUSY);
    int m=api->listen(&any);assert(m>0&&any>=49152);assert(!api->close(m));
    int id;u8 address[4];u16 from;assert(api->accept(l,&id,address,&from)==2);
    assert(api->send(l,"x",1)==NET_TRANSPORT_INVALID&&!tcp_any());
    client(23,5000);syn(7);assert(!synacks&&contexts()==1);      /* nobody listens there */
    client(22,5000);syn(7);assert(synacks==1&&syn_header==0x70);
    u32 again=first_seq;tick(999);assert(synacks==1);tick(1);assert(synacks==2&&first_seq==again); /* lost SYN-ACK */
    syn(7);assert(synacks==3&&first_seq==again&&contexts()==2);
    queue_packet(&cl,client_seq,rcv_nxt+5,TCP_FLAG_ACK,1000,0,0);net_poll();assert(api->accept(l,&id,address,&from)==2);
    /* The final ACK is lost, data arrives instead. */
    queue_packet(&cl,client_seq,rcv_nxt,TCP_FLAG_ACK,1000,"hello",5);net_poll();client_seq+=5;
    id=accepted(l);assert(tcp_lookup(id)->peer_window==1000U<<7);
    u8 data[16];usize got;assert(!api->recv(id,data,16,&got,0)&&got==5&&!memcmp(data,"hello",5));
    assert(api->accept(l,&id,address,&from)==2);
    client(22,5001);syn(-1);assert(syn_header==0x60);      /* no scaling offered, none used */
    queue_packet(&cl,client_seq,0,TCP_FLAG_RST,0,0,0);net_poll();assert(contexts()==2);
    /* A listener that closes resets what it never handed out. */
    client(22,5002);syn(2);ack();client(22,5003);syn(2);client(22,5002);
    assert(contexts()==4&&!api->close(l)&&contexts()==1&&resets==1);
    puts("PASS: listen, busy and free ports, lost SYN-ACK, bad ACK, data with the final ACK, reset, listener close");
}
static void floods(void) {
    reset();u16 port=80;int l=api->listen(&port);
    for(unsigned i=0;i<500;i++){client(80,(u16)(1000+i));syn(7);assert(contexts()<=1+TCP_HALF_OPEN_MAX);}
    client(80,9000);synacks=0;syn(7);assert(synacks==1);ack();int id=accepted(l);
    tick(TCP_HANDSHAKE_TIMEOUT+5000);assert(contexts()==2);assert(!api->close(id));
    for(unsigned i=0;i<TCP_BACKLOG_MAX+5;i++){client(80,(u16)(2000+i));synacks=0;syn(7);if(synacks)ack();}
    assert(!synacks&&contexts()==1+TCP_BACKLOG_MAX);
    client(80,2000);accepted(l);client(80,3000);syn(7);assert(synacks==1);
    tcp_reset();assert(!live_blocks);
    puts("PASS: SYN flood and accept backlog stay bounded, real clients still get in");
}
static u32 bulk(u32 rtt,unsigned loss,int close_early) {
    reset();int l,id=serve(22,6000,7,&l);half_rtt=rtt/2;loss_every=loss;expected_fill=(u8)rtt;
    u8 data[1460];u32 sent=0,start=now_ms;
    while(sent<TOTAL) {
        u32 n=TOTAL-sent<1460?TOTAL-sent:1460;if((sent/1460)%5==0&&n>100)n=100;
        for(u32 i=0;i<n;i++)data[i]=pattern(sent+i);
        int rc=api->send(id,data,n);assert(rc==0||rc==2);if(rc){tick(1);assert(now_ms-start<600000);continue;}
        sent+=n;
    }
    if(!close_early)while(api->drain(id)==2)tick(1);
    assert(!api->close(id));assert(api->poll(id)==NET_TRANSPORT_OWNER);
    while(!fins){tick(1);assert(now_ms-start<600000);}
    assert(rcv_nxt-first_seq==TOTAL+1U&&!resets);u32 took=now_ms-start;
    tick(100);assert(contexts()==1&&!tcp_tx_heap_bytes);assert(!api->close(l));tcp_reset();
    printf("MEASURE: 1 MiB, %u ms RTT, loss 1/%u: %u ms, %u segments, %u lost\n",rtt,loss,took,data_segments,dropped);
    return took;
}
static void idle(void) {
    reset();int l,id=serve(22,7000,2,&l);expected_fill=0;
    /* Window closed for a minute: the client answers probes, so it stays. */
    window=0;ack();u8 data[3];for(u32 i=0;i<3;i++)data[i]=pattern(i);assert(!api->send(id,data,3));
    for(int i=0;i<60;i++){tick(1000);ack();}
    assert(!api->poll(id)&&!data_segments);window=65535;ack();tick(2);assert(data_segments==1&&!api->drain(id));
    /* Idle but alive: every probe gets an answer. */
    for(int i=0;i<400;i++){tick(1000);if(transmits){transmits=0;ack();}}
    assert(!api->poll(id));
    /* The client's power fails. */
    tick(TCP_KEEPALIVE_LIMIT+1000);assert(api->poll(id)==NET_TRANSPORT_IO&&resets==1&&!api->close(id));
    /* A new connection from the same port as one in TIME-WAIT. */
    client(22,7100);synacks=0;syn(2);ack();id=accepted(l);assert(!api->close(id));tick(5);assert(fins==1);
    client_seq+=5000;synacks=0;syn(2);assert(synacks==1);ack();id=accepted(l);
    /* Half-closed client still gets its answer (e.g. "echo hi | nc"). */
    queue_packet(&cl,client_seq,rcv_nxt,TCP_FLAG_ACK|TCP_FLAG_FIN,65535,0,0);net_poll();client_seq++;
    usize got;assert(api->recv(id,data,3,&got,0)==1);for(u32 i=0;i<3;i++)data[i]=pattern(i);
    memset(have,0,sizeof(have));fins=0;assert(!api->send(id,data,3)&&!api->close(id));
    tick(5);assert(fins==1&&rcv_nxt-first_seq==4);assert(!api->close(l));
    tcp_reset();assert(!live_blocks);
    puts("PASS: closed window, keepalive, vanished client, port reuse in TIME-WAIT, half-closed client");
}
/* shutdown(SHUT_WR): the FIN comes after the data, gets repeated, and receiving goes on. */
static void half_close(void) {
    u8 data[1460];usize got;
    for(int early=0;early<2;early++) {
        reset();int l,id=serve(22,7300,7,&l);expected_fill=3;half_rtt=20;lose_fins=2;
        assert(api->finish(l)==NET_TRANSPORT_INVALID&&api->finish(12345)==NET_TRANSPORT_OWNER);
        for(u32 at=0;at<14600;at+=1460){for(u32 i=0;i<1460;i++)data[i]=pattern(at+i);assert(!api->send(id,data,1460));}
        assert(!api->finish(id)&&!fins&&api->send(id,"x",1)==NET_TRANSPORT_IO&&!api->finish(id));
        tick(120);assert(rcv_nxt-first_seq==14600&&!fins&&!api->drain(id)&&dropped==1);
        if(early)assert(!api->close(id));     /* the FIN is still on its way */
        tick(5000);assert(fins==1&&dropped==2&&rcv_nxt-first_seq==14601&&!resets);
        if(!early) {
            /* The answer arrives long after our FIN, then the FIN of the client. */
            assert(tcp_lookup(id)->finish==TCP_FIN_ACKNOWLEDGED&&api->recv(id,data,16,&got,0)==2);
            tick(20000);queue_packet(&cl,client_seq,rcv_nxt,TCP_FLAG_ACK,65535,"answer",6);net_poll();client_seq+=6;
            assert(!api->recv(id,data,16,&got,0)&&got==6&&!memcmp(data,"answer",6));
            queue_packet(&cl,client_seq,rcv_nxt,TCP_FLAG_ACK|TCP_FLAG_FIN,65535,0,0);net_poll();client_seq++;
            assert(api->recv(id,data,16,&got,0)==1&&!api->close(id));
        }
        tick(5000);assert(fins==1&&contexts()==1&&!resets&&!api->close(l));tcp_reset();assert(!live_blocks);
    }
    /* Nobody acknowledges the FIN: the connection ends instead of waiting forever. */
    reset();int l,id=serve(22,7400,7,&l);lose_fins=1000;assert(!api->finish(id));
    tick(TCP_TX_TIMEOUT+100);assert(api->poll(id)==NET_TRANSPORT_IO&&resets==1&&!api->close(id)&&!api->close(l));
    tcp_reset();puts("PASS: half-close after queued data, lost FIN, late answer, close before the FIN arrived, vanished client");
}
int main(void) {
    setvbuf(stdout,0,_IONBF,0);handshake();floods();
    u32 clean=bulk(40,0,0);assert(clean<2000);
    bulk(2,0,1);bulk(40,100,1);bulk(40,20,0);idle();half_close();
    puts("PASS: bulk sending is complete and in order with loss, and close delivers queued data");
}
