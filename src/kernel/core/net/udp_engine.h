/* Shared IPv4 UDP engine compiled with each NIC's existing IP/ARP stack.
   Any number of sockets: the first ones are built in, more come from the heap
   (tcp_allocate, tcp_engine.h). Datagrams that wait are copies in the heap and
   never pointers into an application's memory; a socket nobody reads keeps at
   most UDP_WAITING of them. */
#define UDP_BUILT_IN 8
#define UDP_WAITING 256U
#define UDP_HEAP_MAX (16U*1024U*1024U)
#define UDP_HASH 64U
struct UdpDatagram {struct UdpDatagram* next;u8 address[4];u16 port,size;u8 data[];};
static struct UdpSocket {
    struct UdpSocket* next;
    int id;
    u16 port;
    unsigned count;
    struct UdpDatagram *first,*last;
} udp_sockets[UDP_BUILT_IN],*udp_by_port[UDP_HASH];
static usize udp_heap_bytes;
static u16 udp_next_port=55000;
static u16 udp_generation;
/* A socket's number has its port in the lower half: both are found through one hash. */
static struct UdpSocket* udp_at_port(u16 port) {
    struct UdpSocket* s=udp_by_port[port%UDP_HASH];
    while(s&&s->port!=port)s=s->next;
    return s;
}
static struct UdpSocket* udp_lookup(int id) {
    struct UdpSocket* s=id>0?udp_at_port((u16)id):0;
    return s&&s->id==id?s:0;
}
/* The first socket with a port from first to last, for those who need such a port themselves. */
static struct UdpSocket* udp_any(u16 first,u16 last) {
    for(unsigned i=0;i<UDP_HASH;i++)for(struct UdpSocket* s=udp_by_port[i];s;s=s->next)
        if(s->port>=first&&s->port<=last)return s;
    return 0;
}
static void udp_drop_first(struct UdpSocket* s) {
    struct UdpDatagram* q=s->first;s->first=q->next;if(!s->first)s->last=0;s->count--;
    udp_heap_bytes-=sizeof(*q)+q->size;tcp_release(q);
}
static void udp_drop_socket(struct UdpSocket* s) {
    while(s->first)udp_drop_first(s);
    struct UdpSocket** p=&udp_by_port[s->port%UDP_HASH];while(*p&&*p!=s)p=&(*p)->next;if(*p)*p=s->next;
    s->port=0;s->id=0;s->next=0;
    if(s<udp_sockets||s>=udp_sockets+UDP_BUILT_IN)tcp_release(s);
}
static void udp_reset(void) {for(unsigned i=0;i<UDP_HASH;i++)while(udp_by_port[i])udp_drop_socket(udp_by_port[i]);}
/* A free port of its own choice: 49152 to 65535, 0: none is left. */
static u16 udp_free_port(void) {
    for(unsigned i=0;i<16384U;i++) {
        udp_next_port=udp_next_port==65535U?49152U:(u16)(udp_next_port+1U);
        if(!udp_at_port(udp_next_port))return udp_next_port;
    }
    return 0;
}
int net_udp_open(u16* port) {
    if(!port||!g_net.ready)return NET_TRANSPORT_IO;
    /* DHCP and DNS retain their private demultiplexing ranges. */
    if(*port && (*port<1024 || (*port>=40000 && *port<44096)))return NET_TRANSPORT_INVALID;
    if(*port && udp_at_port(*port))return NET_TRANSPORT_BUSY;
    struct UdpSocket* s=0;
    for(int i=0;i<UDP_BUILT_IN&&!s;i++)if(!udp_sockets[i].port)s=&udp_sockets[i];
    if(!s&&tcp_allocate&&tcp_release)s=tcp_allocate(sizeof(*s));
    if(!s)return NET_TRANSPORT_LIMIT;
    memory_set(s,0,sizeof(*s));
    if(!*port&&!(*port=udp_free_port())) {
        if(s<udp_sockets||s>=udp_sockets+UDP_BUILT_IN)tcp_release(s);
        return NET_TRANSPORT_LIMIT;
    }
    udp_generation=(u16)(udp_generation%32767U+1U);
    s->port=*port;s->id=(int)((u32)udp_generation<<16|*port);
    s->next=udp_by_port[*port%UDP_HASH];udp_by_port[*port%UDP_HASH]=s;
    return s->id;
}
int net_udp_close(int socket) {
    struct UdpSocket* s=udp_lookup(socket);if(!s)return NET_TRANSPORT_INVALID;
    udp_drop_socket(s);return 0;
}
int net_udp_send(int socket,const u8 address[4],u16 port,const void* data,usize size) {
    struct UdpSocket* s=udp_lookup(socket);
    if(!s||!address||!port||(!data&&size)||size>NET_UDP_MAX_PAYLOAD)return NET_TRANSPORT_INVALID;
    u8 packet[8+NET_UDP_MAX_PAYLOAD];
    write_be16(packet,s->port);write_be16(packet+2,port);
    write_be16(packet+4,(u16)(size+8));write_be16(packet+6,0);
    if(size)memory_copy(packet+8,data,size);
    u16 checksum=udp_checksum_ipv4(g_net.ip,address,packet,size+8);
    write_be16(packet+6,checksum?checksum:0xffff);
    return send_ipv4_packet(address,IP_PROTO_UDP,packet,size+8,64)?0:NET_TRANSPORT_IO;
}
static void process_user_udp(const u8* ip,usize length,const u8 source[4],const u8 destination[4]) {
    usize ihl=(ip[0]&15U)*4U;
    if(!bytes_equal(destination,g_net.ip,4)||ihl+8>length || (read_be16(ip+6)&0x3fffU))return;
    const u8* udp=ip+ihl;usize size=read_be16(udp+4);
    if(size<8||size>length-ihl||size-8>NET_UDP_MAX_PAYLOAD)return;
    struct UdpSocket* s=udp_at_port(read_be16(udp+2));
    if(!s||s->count>=UDP_WAITING||!tcp_allocate||!tcp_release)return; /* Drop newest on overflow. */
    if(read_be16(udp+6)&&udp_checksum_ipv4(source,destination,udp,size))return;
    usize bytes=sizeof(struct UdpDatagram)+size-8;
    if(udp_heap_bytes+bytes>UDP_HEAP_MAX)return;
    struct UdpDatagram* q=tcp_allocate(bytes);if(!q)return;
    q->next=0;memory_copy(q->address,source,4);q->port=read_be16(udp);q->size=(u16)(size-8);
    if(q->size)memory_copy(q->data,udp+8,q->size);
    if(s->last)s->last->next=q;else s->first=q;
    s->last=q;s->count++;udp_heap_bytes+=bytes;
}
int net_udp_recv(int socket,void* data,usize capacity,usize* size,u8 address[4],u16* port,u32 timeout) {
    if(size)*size=0;
    if(!udp_lookup(socket)||!data||!size||!address||!port)return NET_TRANSPORT_INVALID;
    if(timeout>60000)timeout=60000;
    for(u32 elapsed=0;;elapsed++) {
        net_poll();
        struct UdpSocket* s=udp_lookup(socket);if(!s)return NET_TRANSPORT_INVALID;
        if(s->first) {
            struct UdpDatagram* q=s->first;
            *size=q->size;
            if(capacity<q->size)return NET_TRANSPORT_TRUNCATED;
            memory_copy(address,q->address,4);*port=q->port;
            if(q->size)memory_copy(data,q->data,q->size);
            udp_drop_first(s);return 0;
        }
        if(elapsed>=timeout)return 2;
        drv_delay_us(1000);
    }
}
