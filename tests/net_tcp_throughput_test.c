#include <stdlib.h>
#define main legacy_concurrent_main
#include "net_tcp_concurrent_test.c"
#undef main

static unsigned allocations,frees,allocation_attempts;
static usize allocation_limit=(usize)-1;
static void* test_allocate(usize size) {
    allocation_attempts++;if(size>allocation_limit)return 0;
    void* p=malloc(size);if(p)allocations++;return p;
}
static void test_release(void* p){assert(p);frees++;free(p);}
static const struct NetTcpDriverApi* api;
static void setup(int heap) {
    tcp_reset();assert(allocations==frees&&tcp_heap_bytes==0);
    memset(dns_queries,0,sizeof(dns_queries));memset(arp_cache,0,sizeof(arp_cache));
    memset(&g_net,0,sizeof(g_net));g_net.ready=1;dhcp_state=3;
    dhcp_active=dhcp_last_state=0;dhcp_last=dhcp_started=dhcp_attempts=0;
    memcpy(g_net.ip,"\x0a\0\x02\x0f",4);memcpy(g_net.subnet,"\xff\xff\xff\0",4);
    memcpy(g_net.gateway,"\x0a\0\x02\x02",4);memcpy(g_net.dns,g_net.gateway,4);
    memcpy(g_net.arp_ip,g_net.gateway,4);memset(g_net.arp_mac,2,6);g_net.arp_valid=1;arp_learned=now_ms;
    read_frame=write_frame=0;transmit_ready=1;api=net_tcp_api();
    api->set_clock(clock_ms);api->set_memory(heap?test_allocate:0,heap?test_release:0);
}
static void syn_ack(struct TcpContext* c,int scale) {
    queue_packet(c,0xfffffe00U,c->seq,TCP_FLAG_SYN|TCP_FLAG_ACK,32768,0,0);
    if(scale>=0) {
        unsigned index=(write_frame-1U)%64U;u8* ip=incoming[index]+14;u8* p=ip+20;
        p[12]=0x70;p[20]=2;p[21]=4;write_be16(p+22,1460);
        p[24]=1;p[25]=3;p[26]=3;p[27]=(u8)scale;incoming_size[index]+=8;
        write_be16(ip+2,48);write_be16(ip+10,0);write_be16(ip+10,checksum16(ip,20));
        write_be16(p+16,0);write_be16(p+16,tcp_checksum_ipv4(c->peer,c->local,p,28));
    }
    net_poll();assert(api->poll(c->id)==0);
}
static struct TcpContext* connected(int scale,int grow) {
    int id=api->start("10.0.2.2",8080,8000);assert(id>0);
    struct TcpContext* c=tcp_lookup(id);assert(c->state==TCP_SYN_SENT&&c->syn_sent);
    if(c->heap_bytes)assert(last_sent[34+12]==0x70&&last_sent[34+27]==3);
    else assert(last_sent[34+12]==0x60);
    assert(read_be16(last_sent+34+14)==TCP_RECEIVE_INITIAL);
    syn_ack(c,scale);assert(c->peer_window==32768); /* SYN windows are unscaled. */
    u8 byte;usize got;assert(api->recv(id,&byte,1,&got,0)==2);
    if(grow)for(int i=0;i<40;i++)net_poll();
    return c;
}
static void test_configuring(void) {
    setup(1);dhcp_state=0;unsigned wait_before=delays;u32 generation=dns_generation;
    char host[]="retained.example";g_net.ip[3]=99;
    int named=api->start(host,80,8000),numeric=api->start("10.0.2.2",80,8000);
    struct TcpContext* c=tcp_lookup(named);struct TcpContext* n=tcp_lookup(numeric);
    assert(c&&n&&c->state==TCP_CONFIGURING&&n->state==TCP_CONFIGURING);
    assert(!read_be32(c->local)&&!read_be32(n->local)&&!c->dns_token&&!n->dns_token);
    memset(host,'x',sizeof(host)-1);
    for(unsigned i=0;i<5;i++)assert(api->poll(named)==2);
    assert(dns_generation==generation&&!c->syn_sent&&!n->syn_sent&&delays==wait_before);
    int cancelled=api->start("cancelled.example",80,8000);assert(cancelled>0);
    assert(!api->close(cancelled)&&dns_generation==generation);
    int timed=api->start("timeout.example",80,10);assert(timed>0);now_ms+=10;
    assert(api->poll(timed)==NET_TRANSPORT_IO&&!tcp_lookup(timed)->dns_token);
    assert(!api->close(timed)&&dns_generation==generation);
    g_net.ip[3]=15;g_net.dns[3]=3;dhcp_state=3;arp_learned=now_ms;
    net_poll();
    assert(c->state==TCP_RESOLVING&&n->state==TCP_SYN_SENT&&n->syn_sent);
    assert(bytes_equal(c->local,g_net.ip,4)&&bytes_equal(n->local,g_net.ip,4));
    struct DnsQuery* query=dns_find(c->dns_token);
    assert(query&&!strcmp(query->name,"retained.example")&&bytes_equal(query->server,g_net.dns,4));
    assert(!api->close(named)&&!api->close(numeric)&&allocations==frees);
    setup(1);dhcp_state=0;dhcp_attempts=1;dhcp_last=now_ms;generation=dns_generation;
    int failed=api->start("failed.example",80,8000);assert(failed>0);
    assert(api->poll(failed)==NET_TRANSPORT_IO&&!tcp_lookup(failed)->dns_token);
    assert(!api->close(failed)&&dns_generation==generation);
    setup(1);dhcp_state=0;int pending=api->start("reset.example",80,8000);
    assert(tcp_lookup(pending)->state==TCP_CONFIGURING);tcp_reset();
    assert(allocations==frees&&!tcp_heap_bytes&&delays==wait_before);
    char oversized[257];memset(oversized,'a',sizeof(oversized));oversized[256]=0;
    assert(api->start(oversized,80,8000)==NET_TRANSPORT_INVALID);
    puts("PASS: IPv4 configuration gate, owned hostname, deferred DNS/local IP, cancellation, timeout, failure and reset");
}
static void test_setup(void) {
    setup(1);unsigned wait_before=delays;
    int a=api->start("shared.example",80,1000),b=api->start("shared.example",80,1000);
    struct TcpContext* c=tcp_lookup(a);assert(c&&c->state==TCP_RESOLVING);
    int token=c->dns_token;assert(token==tcp_lookup(b)->dns_token&&dns_find(token)->references==2);
    assert(!api->close(a)&&dns_find(token)->references==1);
    assert(!api->close(b)&&dns_find(token)->references==0&&dns_find(token)->state==DNS_UNUSED);
    a=api->start("ready.example",80,1000);c=tcp_lookup(a);token=c->dns_token;
    memcpy(dns_find(token)->address,g_net.gateway,4);dns_finish(dns_find(token),1,0);
    net_poll();assert(c->state==TCP_SYN_SENT&&!c->dns_token&&!dns_find(token)->references);
    assert(!api->close(a));
    a=api->start("timeout.example",80,10);token=tcp_lookup(a)->dns_token;
    now_ms+=10;assert(api->poll(a)==NET_TRANSPORT_IO&&!dns_find(token)->references);
    assert(!api->close(a));
    a=api->start("failure.example",80,1000);token=tcp_lookup(a)->dns_token;
    dns_finish(dns_find(token),0,2);assert(api->poll(a)==NET_TRANSPORT_IO&&!dns_find(token)->references);
    assert(!api->close(a));
    g_net.arp_valid=0;unsigned before=transmits;
    a=api->start("10.0.2.2",80,1000);c=tcp_lookup(a);
    assert(c->state==TCP_ROUTING&&transmits==before+1);
    for(int i=0;i<100;i++)assert(api->poll(a)==2);
    assert(transmits==before+1);now_ms+=250;net_poll();assert(transmits==before+2);
    g_net.arp_valid=1;now_ms+=250;arp_learned=now_ms;net_poll();assert(c->state==TCP_SYN_SENT);
    assert(!api->close(a));
    g_net.arp_valid=0;a=api->start("10.0.2.2",80,20);now_ms+=20;
    assert(api->poll(a)==NET_TRANSPORT_IO);assert(!api->close(a));
    a=api->start("reset.example",80,1000);token=tcp_lookup(a)->dns_token;tcp_reset();
    assert(!dns_find(token)->references&&allocations==frees&&delays==wait_before);
    puts("PASS: async DNS/ARP, shared-token cancellation, failure, timeout and reset cleanup; no delays");
}
static void test_buffers(void) {
    setup(1);allocation_limit=0;unsigned attempts=allocation_attempts;
    struct TcpContext* c=connected(3,1);assert(!c->heap_bytes&&!c->receive_scale);
    assert(c->credit==4096&&allocation_attempts==attempts+3);assert(!api->close(c->id));
    allocation_limit=80000;c=connected(3,1);assert(c->heap_bytes&&c->rx_capacity==65544);
    assert(c->credit==65536);assert(!api->close(c->id));
    allocation_limit=(usize)-1;c=connected(-1,1);assert(!c->receive_scale&&c->credit==65535);
    assert(!api->close(c->id));
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)assert(api->start("10.0.2.2",80,1000)>0);
    assert(tcp_heap_bytes<=TCP_RECEIVE_HEAP_MAX&&tcp_heap_bytes>4U*1024U*1024U);
    tcp_reset();assert(allocations==frees&&!tcp_heap_bytes);
    puts("PASS: allocator failure fallback, smaller allocations, non-WS peer and bounded 16-flow heap cleanup");
}
static void test_data(void) {
    setup(1);struct TcpContext* c=connected(4,1);int id=c->id;
    assert(c->credit==TCP_RECEIVE_WINDOW_MAX&&c->receive_scale==3&&c->peer_scale==4);
    u32 seq=c->ack;u8 output[8192];usize got;
    queue_packet(c,seq+3,c->seq,TCP_FLAG_ACK,40000,"def",3);net_poll();
    assert(c->rx_pending==3);
    queue_packet(c,seq+4,c->seq,TCP_FLAG_ACK,40000,"XX",2);net_poll();
    assert(c->ack==seq&&!c->rx_used&&c->rx_pending==3&&c->peer_window==640000);
    queue_packet(c,seq,c->seq,TCP_FLAG_ACK,40000,"abc",3);net_poll();
    assert(c->ack==seq+6&&api->recv(id,output,sizeof(output),&got,0)==0&&got==6&&!memcmp(output,"abcdef",6));
    assert(!c->rx_pending);
    /* Old ACK/sequence pairs must not shrink a newly learned peer window. */
    queue_packet(c,seq,c->seq,TCP_FLAG_ACK,0,0,0);net_poll();assert(c->peer_window==640000);
    transmit_ready=0;seq=c->ack;u32 edge=c->advertised_edge;
    queue_packet(c,seq,c->seq,TCP_FLAG_ACK,40000,"busy",4);net_poll();
    assert(c->ack_pending&&c->ack==seq+4&&c->advertised_edge==edge);
    transmit_ready=1;net_poll();assert(!c->ack_pending&&read_be32(last_sent+42)==c->ack);
    assert(!api->recv(id,output,sizeof(output),&got,0)&&got==4&&!memcmp(output,"busy",4));
    /* Reordered FIN waits for missing bytes and never delivers bytes after EOF. */
    seq=c->ack;queue_packet(c,seq+3,c->seq,TCP_FLAG_ACK|TCP_FLAG_FIN,40000,"def",3);net_poll();
    assert(!c->eof&&c->fin_pending);
    queue_packet(c,seq,c->seq,TCP_FLAG_ACK,40000,"abc",3);net_poll();assert(c->eof&&c->ack==seq+7);
    assert(!api->recv(id,output,sizeof(output),&got,0)&&got==6&&!memcmp(output,"abcdef",6));
    assert(api->recv(id,output,sizeof(output),&got,0)==1);assert(!api->close(id));
    c=connected(3,1);id=c->id;u8 payload[1460];memset(payload,0xa5,sizeof(payload));
    /* Fill through scale-quantization boundaries; every emitted edge is checked
       in ethernet_send, including sequence wrap and sub-quantum reads. */
    for(unsigned n=0;n<2000;n++) {
        u32 available=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
        if(!available)break;usize size=available>sizeof(payload)?sizeof(payload):1;
        queue_packet(c,c->ack,c->seq,TCP_FLAG_ACK,65535,payload,size);net_poll();
        assert(c->rx_used+c->credit<c->rx_capacity&&!c->rx_pending);
    }
    assert(c->rx_used>=TCP_RECEIVE_WINDOW_MAX-8U);
    for(unsigned n=0;n<16;n++) {
        assert(!api->recv(id,output,1,&got,0)&&got==1&&output[0]==0xa5);
        u32 available=tcp_before(c->ack,c->advertised_edge)?c->advertised_edge-c->ack:0;
        if(available){queue_packet(c,c->ack,c->seq,TCP_FLAG_ACK,65535,payload,1);net_poll();}
        assert(c->rx_used+c->credit<c->rx_capacity);
    }
    /* Consume and refill repeatedly to wrap the heap ring and bitmap. */
    while(c->rx_used)assert(!api->recv(id,output,sizeof(output),&got,0));
    for(unsigned round=0;round<300;round++) {
        seq=c->ack;queue_packet(c,seq+730,c->seq,TCP_FLAG_ACK,65535,payload+730,730);
        queue_packet(c,seq,c->seq,TCP_FLAG_ACK,65535,payload,730);net_poll();
        assert(!api->recv(id,output,sizeof(output),&got,0)&&got==1460);
        assert(!c->rx_pending);
        for(usize n=0;n<got;n++)assert(output[n]==0xa5);
    }
    assert(!api->close(id));
    puts("PASS: scaled windows, OOO first-byte retention, reordered FIN, ACK TX-busy recovery, wrap and full-buffer monotonic edges");
}
static void test_fairness(void) {
    setup(1);struct TcpContext* flows[NET_TCP_SOCKETS];
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++) {
        int id=api->start("10.0.2.2",80,8000);flows[i]=tcp_lookup(id);syn_ack(flows[i],3);
    }
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)flows[i]->active=1;
    for(unsigned turn=0;turn<160;turn++) {
        u32 before=0,after=0;
        for(unsigned i=0;i<NET_TCP_SOCKETS;i++)before+=flows[i]->credit;
        net_poll();
        for(unsigned i=0;i<NET_TCP_SOCKETS;i++)after+=flows[i]->credit;
        assert(after>=before&&after-before<=TCP_RECEIVE_POLL_GRANT+NET_TCP_SOCKETS*7U);
    }
    for(unsigned i=0;i<NET_TCP_SOCKETS;i++)assert(flows[i]->credit>=64000U);
    tcp_reset();assert(allocations==frees);
    setup(1);transmit_ready=0;int id=api->start("10.0.2.2",80,1000);
    struct TcpContext* c=tcp_lookup(id);assert(c&&!c->syn_sent);
    transmit_ready=1;net_poll();assert(c->syn_sent&&c->rto==500);
    transmit_ready=0;syn_ack(c,3);assert(c->ack_pending);
    transmit_ready=1;net_poll();assert(!c->ack_pending);
    assert(!api->close(id));
    puts("PASS: 16-flow grant fairness, bounded per-poll growth and SYN/final-ACK TX-busy retries");
}
/* Four finished keep-alive connections hold promises for the whole pool. Another
   one must not wait for them: this stopped downloads for good. */
static void test_idle(void) {
    setup(1);struct TcpContext* idle[4];u8 output[2048];usize got;idle_credit=1;
    for(unsigned i=0;i<4;i++)idle[i]=connected(3,1);
    for(unsigned i=0;i<4;i++)assert(idle[i]->credit>=TCP_RECEIVE_WINDOW_MAX-1024U);
    now_ms+=1000;struct TcpContext* c=connected(3,0);int id=c->id;
    for(unsigned i=0;i<60;i++)net_poll();
    assert(c->credit>=200000U&&c->advertised_edge-c->ack>=200000U);
    /* What was promised stays valid when an idle connection goes on. */
    for(unsigned i=0;i<4;i++) {
        u32 edge=idle[i]->advertised_edge;u8 payload[1460];memset(payload,(int)i+1,sizeof(payload));
        queue_packet(idle[i],idle[i]->ack,idle[i]->seq,TCP_FLAG_ACK,65535,payload,sizeof(payload));net_poll();
        assert(!tcp_before(idle[i]->advertised_edge,edge));
        assert(!api->recv(idle[i]->id,output,sizeof(output),&got,0)&&got==1460&&output[1459]==i+1);
    }
    for(unsigned i=0;i<4;i++)assert(!api->close(idle[i]->id));
    assert(!api->close(id));idle_credit=0;tcp_reset();assert(allocations==frees);
    puts("PASS: idle connections do not keep the receive window from an active one");
}
static u32 benchmark(int heap) {
    setup(heap);struct TcpContext* c=connected(heap?3:-1,0);int id=c->id;
    const u32 total=1024U*1024U,rtt=100;u32 history[100]={0},edge=c->advertised_edge;
    u32 next=c->ack,started=now_ms,received=0,sent=0,max_ring=0;u8 payload[1460],output[16384];
    memset(payload,0x5a,sizeof(payload));
    for(u32 tick=0;received<total&&tick<60000;tick++) {
        now_ms=started+tick;unsigned index=tick%rtt;
        if(tick>=rtt)edge=history[index];
        u32 wire=0,budget=12500; /* 100 Mbit/s sender, service NIC each millisecond. */
        while(budget&&tcp_before(next,edge)) {
            u32 left=total-sent;
            if(!left)break;
            u32 n=edge-next;if(n>sizeof(payload))n=sizeof(payload);if(n>budget)n=budget;if(n>left)n=left;
            wire+=n+58U;assert(wire<=32768U);
            queue_packet(c,next,c->seq,TCP_FLAG_ACK,65535,payload,n);next+=n;budget-=n;sent+=n;
        }
        if(wire>max_ring)max_ring=wire;
        net_poll();usize got=0;
        if(c->rx_used) {
            assert(!api->recv(id,output,sizeof(output),&got,0));received+=(u32)got;
            for(usize i=0;i<got;i++)assert(output[i]==0x5a);
        }
        history[index]=c->advertised_edge;
    }
    assert(received==total);u32 elapsed=now_ms-started+1;
    printf("MEASURE: %s 1MiB, 100ms RTT, 100Mbit/s link, 32KiB NIC: %ums, %.3f Mbit/s, max queued frame bytes %u, zero drops\n",
           heap?"v2 scaled":"v1 fallback",elapsed,(double)total*8.0/((double)elapsed*1000.0),max_ring);
    assert(!api->close(id));return elapsed;
}
int main(void) {
    setvbuf(stdout,0,_IONBF,0);
    test_configuring();test_setup();test_buffers();test_data();test_fairness();test_idle();
    u32 old=benchmark(0),improved=benchmark(1);assert(old>improved*10U);
    tcp_reset();assert(allocations==frees&&!tcp_heap_bytes&&!delays);
    printf("MEASURE: speedup %.2fx; TCP context BSS %u bytes; max heap per connection %u bytes\n",
        (double)old/improved,(unsigned)sizeof(tcp_contexts),(unsigned)((TCP_RECEIVE_WINDOW_MAX+8U)*9U/8U));
    puts("PASS: bounded receive-window throughput improvement (deterministic model, not QEMU/hardware)");
    return 0;
}
