/* Shared IPv4 UDP engine compiled with each NIC's existing IP/ARP stack.
   Fixed bounded queues never retain pointers into an application's memory. */
#define UDP_SOCKETS 8
#define UDP_QUEUE 4
struct UdpDatagram {u8 address[4];u16 port,size;u8 data[NET_UDP_MAX_PAYLOAD];};
static struct {
    u16 port;
    unsigned head,count;
    struct UdpDatagram queue[UDP_QUEUE];
} udp_sockets[UDP_SOCKETS];
static u16 udp_next_port=55000;
static int udp_port_used(u16 port) {
    for(int i=0;i<UDP_SOCKETS;i++)if(udp_sockets[i].port==port)return 1;
    return 0;
}
int net_udp_open(u16* port) {
    if(!port||!g_net.ready)return NET_TRANSPORT_IO;
    /* DHCP and DNS retain their private demultiplexing ranges. */
    if(*port && (*port<1024 || (*port>=40000 && *port<44096)))return NET_TRANSPORT_INVALID;
    int index=-1;
    for(int i=0;i<UDP_SOCKETS;i++)if(!udp_sockets[i].port){index=i;break;}
    if(index<0)return NET_TRANSPORT_LIMIT;
    if(*port && udp_port_used(*port))return NET_TRANSPORT_BUSY;
    if(!*port) {
        do {if(++udp_next_port>59999)udp_next_port=55000;}while(udp_port_used(udp_next_port));
        *port=udp_next_port;
    }
    udp_sockets[index].port=*port;udp_sockets[index].head=udp_sockets[index].count=0;
    return index+1;
}
int net_udp_close(int socket) {
    if(socket<=0||socket>UDP_SOCKETS||!udp_sockets[socket-1].port)return NET_TRANSPORT_INVALID;
    udp_sockets[socket-1].port=0;udp_sockets[socket-1].count=0;return 0;
}
int net_udp_send(int socket,const u8 address[4],u16 port,const void* data,usize size) {
    if(socket<=0||socket>UDP_SOCKETS||!udp_sockets[socket-1].port||!address||!port||
       (!data&&size)||size>NET_UDP_MAX_PAYLOAD)return NET_TRANSPORT_INVALID;
    u8 packet[8+NET_UDP_MAX_PAYLOAD];
    write_be16(packet,udp_sockets[socket-1].port);write_be16(packet+2,port);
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
    if(read_be16(udp+6)&&udp_checksum_ipv4(source,destination,udp,size))return;
    u16 port=read_be16(udp+2);
    for(int i=0;i<UDP_SOCKETS;i++)if(udp_sockets[i].port==port) {
        if(udp_sockets[i].count==UDP_QUEUE)return; /* Drop newest on overflow. */
        struct UdpDatagram* q=&udp_sockets[i].queue[(udp_sockets[i].head+udp_sockets[i].count)%UDP_QUEUE];
        memory_copy(q->address,source,4);q->port=read_be16(udp);q->size=(u16)(size-8);
        if(q->size)memory_copy(q->data,udp+8,q->size);
        udp_sockets[i].count++;return;
    }
}
int net_udp_recv(int socket,void* data,usize capacity,usize* size,u8 address[4],u16* port,u32 timeout) {
    if(size)*size=0;
    if(socket<=0||socket>UDP_SOCKETS||!udp_sockets[socket-1].port||!data||!size||!address||!port)
        return NET_TRANSPORT_INVALID;
    if(timeout>60000)timeout=60000;
    for(u32 elapsed=0;;elapsed++) {
        net_poll();
        int index=socket-1;
        if(udp_sockets[index].count) {
            struct UdpDatagram* q=&udp_sockets[index].queue[udp_sockets[index].head];
            *size=q->size;
            if(capacity<q->size)return NET_TRANSPORT_TRUNCATED;
            memory_copy(address,q->address,4);*port=q->port;
            if(q->size)memory_copy(data,q->data,q->size);
            udp_sockets[index].head=(udp_sockets[index].head+1)%UDP_QUEUE;
            udp_sockets[index].count--;return 0;
        }
        if(elapsed>=timeout)return 2;
        drv_delay_us(1000);
    }
}
