#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "net_dispatch.h"
#define tcp_connect tcp_connect_impl
#define tcp_send tcp_send_impl
#define tcp_recv tcp_recv_impl
#define tcp_close tcp_close_impl
#define tcp_facade tcp_facade_impl
#define tcp_release tcp_release_impl
#define tcp_start tcp_start_impl
#define tcp_poll tcp_poll_impl
#include "tcp.h"
#undef tcp_connect
#undef tcp_send
#undef tcp_recv
#undef tcp_close
#undef tcp_facade
#undef tcp_release
#undef tcp_start
#undef tcp_poll
static int (*const tcp_connect)(const struct KernelApi*,struct TcpSocket*,const char*,u16,u32)=tcp_connect_impl;
static int (*const tcp_send)(struct TcpSocket*,const void*,usize)=tcp_send_impl;
static int (*const tcp_recv)(struct TcpSocket*,void*,usize,usize*,u32)=tcp_recv_impl;
static int (*const tcp_close)(struct TcpSocket*)=tcp_close_impl;
static int (*const tcp_facade)(const struct KernelApi*,struct KernelApi*)=tcp_facade_impl;
static int (*const tcp_release)(void)=tcp_release_impl;
#define udp_open udp_open_impl
#define udp_send udp_send_impl
#define udp_recv udp_recv_impl
#define udp_close udp_close_impl
#include "udp.h"
#undef udp_open
#undef udp_send
#undef udp_recv
#undef udp_close
static int (*const udp_open)(const struct KernelApi*,struct UdpSocket*,u16)=udp_open_impl;
static int (*const udp_send)(struct UdpSocket*,const char*,u16,const void*,usize)=udp_send_impl;
static int (*const udp_recv)(struct UdpSocket*,void*,usize,usize*,struct UdpPeer*,u32)=udp_recv_impl;
static int (*const udp_close)(struct UdpSocket*)=udp_close_impl;
static int current=1,connects,closes,sends,udp_closes,receive_result;
static u32 identity_groups=1;
static int identity_valid=1;
int users_identity(u32* uid,u32* groups){*uid=1;*groups=identity_groups;return identity_valid;}
static u32 task_generation=1;
static u32 now_ticks,yield_ticks=1;
static unsigned yields,flow_reads;
static int pending_reads,flow_result;
static int udp_pending;
static int sockets[8];
void* kernel_api_mem_alloc(usize size){return malloc(size);}
void kernel_api_mem_free(void* pointer){free(pointer);}
int task_current(void){return current;}
static int process;
int kernel_api_process_task(int task){return process&&task==6?process:task;}
u32 task_ticks(void){return now_ticks;}
void task_yield(void){yields++;now_ticks+=yield_ticks;}
int task_usage(int id,u32* cpu,u32* total,u32* generation){(void)id;*cpu=*total=0;*generation=task_generation;return 0;}
static int pid(void){return current+100;}
static int connect_driver(const char* host,u16 port,u32 timeout){
    assert(!strcmp(host,"example"));assert(port==80);assert(timeout<=60000);connects++;return 0;
}
static int send_driver(const void* data,usize size){assert(size==3&&!memcmp(data,"abc",3));sends++;return 0;}
static int recv_driver(void* data,usize cap,usize* got,u32 timeout){
    (void)timeout;assert(cap>=3);*got=0;
    if(receive_result)return receive_result;
    memcpy(data,"def",3);*got=3;return 0;
}
static int close_driver(void){closes++;return 0;}
static int resolve_driver(const char* host,u8 ip[4]){assert(!strcmp(host,"example"));memcpy(ip,"\x0a\0\x02\x02",4);return 0;}
static int udp_open_driver(u16* port){
    for(int i=0;i<8;i++)if(!sockets[i]){sockets[i]=1;if(!*port)*port=(u16)(55000+i);return i+1;}
    return NET_TRANSPORT_LIMIT;
}
static int udp_close_driver(int socket){assert(socket>=1&&socket<=8&&sockets[socket-1]);sockets[socket-1]=0;udp_closes++;return 0;}
static int udp_send_driver(int socket,const u8 ip[4],u16 port,const void* data,usize size){
    assert(sockets[socket-1]&&ip[0]==10&&port==9000&&size==3&&!memcmp(data,"abc",3));return 0;
}
static int udp_recv_driver(int socket,void* data,usize capacity,usize* size,u8 ip[4],u16* port,u32 timeout){
    assert(sockets[socket-1]&&timeout==0);
    if(udp_pending){*size=0;return 2;}
    *size=3;
    if(capacity<3)return NET_TRANSPORT_TRUNCATED;
    memcpy(data,"udp",3);memcpy(ip,"\x0a\0\x02\x02",4);*port=9000;return 0;
}
static int flows[16],flow_sent,flow_closes,flow_pending=1;
static void set_clock(u32 (*clock)(void)){assert(clock&&clock()==0);}
static int flow_start(const char* host,u16 port,u32 timeout){
    assert(!strcmp(host,"example")&&port==80&&timeout<=60000);
    for(int i=0;i<16;i++)if(!flows[i]){flows[i]=1;return i+1;}return NET_TRANSPORT_LIMIT;
}
static int flow_poll(int id){assert(id>0&&id<=16&&flows[id-1]);return flow_pending?2:0;}
static int flow_send(int id,const void* data,usize size){assert(flows[id-1]&&data&&size<=1460);flow_sent=id;return 0;}
static int flow_recv(int id,void* data,usize size,usize* got,u32 timeout){
    assert(flows[id-1]&&size&&timeout==0);flow_reads++;*got=0;
    if(flow_result)return flow_result;
    if(pending_reads){if(pending_reads>0)pending_reads--;return 2;}
    ((char*)data)[0]=(char)id;*got=1;return 0;
}
static int flow_close(int id){assert(flows[id-1]);flows[id-1]=0;flow_closes++;return 0;}
static int flow_drain(int id){assert(flows[id-1]);return 0;}
static int listening,waiting,listens,accept_error;static u16 bound;
static int flow_listen(u16* port){if(listening)return NET_TRANSPORT_BUSY;if(!*port)*port=50000;bound=*port;listening=1;listens++;return 99;}
static int flow_accept(int id,int* socket,u8 address[4],u16* port) {
    assert(id==99);if(!listening)return NET_TRANSPORT_OWNER;if(accept_error)return accept_error;
    if(!waiting)return 2;
    if(waiting>1){waiting--;return 2;}
    waiting=0;for(int i=0;i<16;i++)if(!flows[i]){flows[i]=1;*socket=i+1;memcpy(address,"\x0a\0\2\7",4);*port=4321;return 0;}
    return NET_TRANSPORT_LIMIT;
}
static int flow_close_any(int id){if(id==99){assert(listening);listening=0;return 0;}return flow_close(id);}
static int memory_bindings;
static void set_memory(void* (*allocate)(usize),void (*release)(void*)) {
    assert(allocate==kernel_api_mem_alloc&&release==kernel_api_mem_free);
    void* p=allocate(128);assert(p);release(p);memory_bindings++;
}
static int resolver_mode,resolver_calls;
static u8 resolver_address[4]={10,0,2,3};
static int resolver_config(u32 operation,u8 address[4]) {
    resolver_calls++;
    if(operation==NET_DNS_SET){resolver_mode=1;memcpy(resolver_address,address,4);}
    else if(operation==NET_DNS_AUTO){resolver_mode=0;memcpy(resolver_address,"\x0a\0\2\3",4);}
    else assert(operation==NET_DNS_GET);
    memcpy(address,resolver_address,4);return resolver_mode;
}
static int debug_driver(struct NetDebugInfo* out) {
    memset(out,0,sizeof(*out));out->available=1;memcpy(out->dns,resolver_address,4);return 0;
}
int main(void) {
    struct NetDriverApi driver={.tcp_connect=connect_driver,.tcp_send=send_driver,.tcp_recv=recv_driver,
        .tcp_close=close_driver,.resolve_host=resolve_driver,.get_debug=debug_driver};
    struct NetUdpDriverApi datagrams={1,sizeof(datagrams),udp_open_driver,udp_send_driver,udp_recv_driver,udp_close_driver};
    struct KernelApi api={.proc_getpid=pid,.net_transport=net_transport,.net_tcp_recv=net_tcp_recv};
    net_bind_driver(&driver);
    _Static_assert(sizeof(driver)==15*sizeof(void*),"Legacy NIC table must not grow");
    struct NetTransportRequest missing={.version=1};
    assert(net_transport(NET_UDP_OPEN,&missing,sizeof(missing))==NET_TRANSPORT_UNSUPPORTED);
    datagrams.version=9;assert(net_bind_udp_driver(&datagrams)==NET_TRANSPORT_UNSUPPORTED);
    datagrams.version=1;datagrams.size=8;assert(net_bind_udp_driver(&datagrams)==NET_TRANSPORT_UNSUPPORTED);
    datagrams.size=sizeof(datagrams);assert(!net_bind_udp_driver(&datagrams));
    assert(!net_tcp_connect("example",80,100));current=2;
    assert(net_tcp_send("abc",3)==NET_TRANSPORT_OWNER);
    assert(net_tcp_close()==NET_TRANSPORT_OWNER);
    struct TcpSocket socket={0};assert(tcp_connect(&api,&socket,"example",80,100)==NET_TRANSPORT_BUSY);
    net_transport_release_owner(1);assert(closes==1);
    assert(!tcp_connect(&api,&socket,"example",80,100));u32 old=socket.handle;
    assert(net_tcp_connect("example",80,100)==NET_TRANSPORT_BUSY);
    assert(!tcp_send(&socket,"abc",3));char data[8];usize got=0;
    assert(!tcp_recv(&socket,data,sizeof(data),&got,10)&&got==3&&!memcmp(data,"def",3));
    receive_result=2;assert(tcp_recv(&socket,data,sizeof(data),&got,0)==2&&got==0);
    assert(net_tcp_recv(data,sizeof(data),&got,0)==-1);receive_result=0;
    current=3;assert(tcp_close(&socket)==NET_TRANSPORT_OWNER);
    struct NetTransportRequest r={.version=1,.handle=old};
    assert(net_transport(NET_TCP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    current=2;assert(!tcp_close(&socket)&&!socket.handle);
    assert(!tcp_connect(&api,&socket,"example",80,100)&&socket.handle!=old);
    assert(net_transport(NET_TCP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    net_transport_release_owner(2);assert(tcp_send(&socket,"abc",3)==NET_TRANSPORT_OWNER);
    struct KernelApi adapted;assert(!tcp_facade(&api,&adapted));
    assert(tcp_facade(&api,&adapted)==NET_TRANSPORT_BUSY);
    assert(!adapted.net_tcp_connect("example",80,10));
    assert(!adapted.net_tcp_send("abc",3));
    assert(!adapted.net_tcp_recv(data,sizeof(data),&got,10)&&got==3);
    assert(!tcp_release());assert(!tcp_release());
    struct UdpSocket udp[8]={0};struct UdpPeer peer;
    for(int i=0;i<8;i++)assert(!udp_open(&api,&udp[i],0)&&udp[i].port==55000+i);
    struct UdpSocket extra={0};assert(udp_open(&api,&extra,0)==NET_TRANSPORT_LIMIT); /* the driver's, here 8 */
    assert(!udp_send(&udp[0],"example",9000,"abc",3));
    assert(udp_recv(&udp[0],data,1,&got,&peer,0)==NET_TRANSPORT_TRUNCATED&&got==3);
    assert(!udp_recv(&udp[0],data,sizeof(data),&got,&peer,0)&&got==3&&peer.port==9000);
    udp_pending=1;yields=0;
    assert(udp_recv(&udp[0],data,sizeof(data),&got,&peer,30)==2&&!got&&yields==3);
    yields=0;assert(udp_recv(&udp[0],data,sizeof(data),&got,&peer,0)==2&&!yields);
    udp_pending=0;now_ticks=0;
    old=udp[0].handle;current=4;assert(udp_close(&udp[0])==NET_TRANSPORT_OWNER);
    r=(struct NetTransportRequest){.version=1,.handle=old};
    assert(net_transport(NET_UDP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    net_transport_release_owner(2);assert(udp_closes==8);
    current=2;assert(!udp_open(&api,&extra,0)&&extra.handle!=old);
    assert(net_transport(NET_UDP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    assert(!udp_close(&extra));
    r.version=99;assert(net_transport(NET_UDP_OPEN,&r,sizeof(r))==NET_TRANSPORT_INVALID);
    assert(net_transport(NET_UDP_OPEN,&r,sizeof(r)-1)==NET_TRANSPORT_INVALID);
    assert(connects==4&&sends==2);
    struct NetTcpDriverApi streams={1,sizeof(streams),set_clock,flow_start,flow_poll,flow_send,flow_recv,flow_close,flow_drain};
    streams.version=99;assert(net_bind_tcp_driver(&streams)==NET_TRANSPORT_UNSUPPORTED);
    streams.version=1;streams.size=8;assert(net_bind_tcp_driver(&streams)==NET_TRANSPORT_UNSUPPORTED);
    /* Exact old prefix allocated separately: ASAN catches any v2 over-read. */
    streams.size=NET_TCP_DRIVER_V1_SIZE;
    void* v1=malloc(NET_TCP_DRIVER_V1_SIZE);assert(v1);
    memcpy(v1,&streams,NET_TCP_DRIVER_V1_SIZE);assert(!net_bind_tcp_driver(v1));free(v1);
    streams.version=2;assert(net_bind_tcp_driver(&streams)==NET_TRANSPORT_UNSUPPORTED);
    streams.size=NET_TCP_DRIVER_V2_SIZE;
    void* v2=malloc(NET_TCP_DRIVER_V2_SIZE);assert(v2);
    memcpy(v2,&streams,NET_TCP_DRIVER_V2_SIZE);assert(!net_bind_tcp_driver(v2));free(v2);
    streams.version=3;assert(net_bind_tcp_driver(&streams)==NET_TRANSPORT_UNSUPPORTED);
    streams.version=2;streams.size=sizeof(streams);streams.set_memory=set_memory;
    assert(!net_bind_tcp_driver(&streams)&&memory_bindings==1);
    struct TcpSocket concurrent[16]={0},overflow={0};
    for(int i=0;i<16;i++)assert(tcp_start_impl(&api,&concurrent[i],"example",80,1000)==2&&concurrent[i].handle);
    assert(tcp_start_impl(&api,&overflow,"example",80,1000)==NET_TRANSPORT_LIMIT);
    assert(net_bind_tcp_driver(0)==NET_TRANSPORT_BUSY);
    assert(tcp_poll_impl(&concurrent[0])==2);flow_pending=0;
    for(int i=0;i<16;i++){
        assert(!tcp_poll_impl(&concurrent[i]));assert(!tcp_send(&concurrent[i],"abc",3)&&flow_sent==i+1);
        assert(!tcp_recv(&concurrent[i],data,sizeof(data),&got,0)&&got==1&&data[0]==i+1);
    }
    assert(net_tcp_send("abc",3)==NET_TRANSPORT_OWNER); /* async opens never capture legacy callbacks */
    r=(struct NetTransportRequest){.version=1,.handle=concurrent[5].handle};
    assert(!net_transport(NET_TCP_SELECT,&r,sizeof(r)));
    assert(!net_tcp_send("abc",3)&&flow_sent==6);
    current=3;assert(tcp_poll_impl(&concurrent[0])==NET_TRANSPORT_OWNER);
    assert(net_transport(NET_TCP_SELECT,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    current=2;assert(!tcp_close(&concurrent[15]));
    /* All waits stay outside driver state. A 3s read offers WM 300 turns. */
    yields=flow_reads=0;pending_reads=-1;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,3000)==2&&got==0);
    assert(yields==300&&flow_reads==301);
    yields=flow_reads=0;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,0)==2&&got==0);
    assert(!yields&&flow_reads==1);
    pending_reads=3;yields=0;
    assert(!tcp_recv(&concurrent[0],data,sizeof(data),&got,3000)&&got==1&&yields==3);
    flow_result=1;yields=0;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,3000)==1&&!yields&&!got);
    flow_result=NET_TRANSPORT_IO;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,3000)==NET_TRANSPORT_IO&&!yields);
    flow_result=0;pending_reads=-1;now_ticks=0xfffffffeU;yields=0;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,30)==2&&yields==3&&now_ticks==1);
    /* The deadline includes other tasks, not just the number of poll calls. */
    yield_ticks=100;yields=0;
    assert(tcp_recv(&concurrent[0],data,sizeof(data),&got,3000)==2&&yields==3);
    yield_ticks=1;pending_reads=0;now_ticks=0;
    current=3;assert(!net_tcp_connect("example",80,1000));
    assert(!net_tcp_send("abc",3)&&flow_sent==16);assert(!net_tcp_close());
    current=2;old=concurrent[0].handle;task_generation++;
    assert(tcp_poll_impl(&concurrent[0])==NET_TRANSPORT_OWNER);
    net_transport_release_owner(2);assert(flow_closes==17);
    assert(!tcp_start_impl(&api,&overflow,"example",80,1000)&&overflow.handle!=old);
    r=(struct NetTransportRequest){.version=1,.handle=old};
    assert(net_transport(NET_TCP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    assert(!tcp_close(&overflow));assert(!net_bind_tcp_driver(0));
    r=(struct NetTransportRequest){.version=1,.address={1,1,1,1}};
    assert(net_transport(NET_DNS_SET,&r,sizeof(r))==NET_TRANSPORT_UNSUPPORTED);
    streams.version=3;streams.dns_config=resolver_config;
    assert(!net_bind_tcp_driver(&streams));
    identity_groups=0;int before_calls=resolver_calls;
    assert(net_transport(NET_DNS_SET,&r,sizeof(r))==NET_TRANSPORT_PERMISSION);
    assert(net_transport(NET_DNS_AUTO,&r,sizeof(r))==NET_TRANSPORT_PERMISSION);
    assert(resolver_calls==before_calls);
    assert(!net_transport(NET_DNS_GET,&r,sizeof(r))&&!r.handle&&r.address[0]==10);
    identity_groups=1;identity_valid=0;
    assert(net_transport(NET_DNS_AUTO,&r,sizeof(r))==NET_TRANSPORT_PERMISSION);
    identity_valid=1;
    const u8 invalid[][4]={{0,0,0,0},{0,1,2,3},{127,0,0,1},{224,0,0,1},{255,255,255,255}};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) {
        memcpy(r.address,invalid[i],4);
        assert(net_transport(NET_DNS_SET,&r,sizeof(r))==NET_TRANSPORT_INVALID);
    }
    memcpy(r.address,"\1\1\1\1",4);
    assert(!net_transport(NET_DNS_SET,&r,sizeof(r))&&r.handle==NET_DNS_MANUAL);
    assert(resolver_mode&&!memcmp(resolver_address,r.address,4));
    assert(!net_tcp_connect("example",80,1000));
    memcpy(r.address,"\10\10\10\10",4);
    assert(!net_transport(NET_DNS_SET,&r,sizeof(r))&&r.handle==NET_DNS_MANUAL);
    assert(!net_tcp_send("abc",3)&&!net_tcp_close());
    /* Simulate adapter replacement; the session policy is applied on bind. */
    net_bind_driver(&driver);resolver_mode=0;memset(resolver_address,0,4);
    assert(!net_bind_tcp_driver(&streams)&&resolver_mode&&resolver_address[0]==8);
    assert(!net_transport(NET_DNS_GET,&r,sizeof(r))&&r.handle==NET_DNS_MANUAL&&r.address[0]==8);
    /* Unsupported replacement must not silently resolve using another server. */
    net_bind_driver(&driver);u8 resolved[4];memcpy(resolver_address,"\x0a\0\2\3",4);
    assert(net_resolve_host("example",resolved)==NET_TRANSPORT_UNSUPPORTED);
    assert(net_tcp_connect("example",80,10)==NET_TRANSPORT_UNSUPPORTED);
    struct NetDebugInfo debug;
    assert(!net_get_debug(&debug)&&debug.available&&debug.dns[0]==10);
    assert(net_transport(NET_DNS_GET,&r,sizeof(r))==NET_TRANSPORT_UNSUPPORTED);
    assert(!net_transport(NET_DNS_AUTO,&r,sizeof(r))&&!r.handle);
    assert(!net_resolve_host("example",resolved));
    assert(!net_bind_tcp_driver(&streams)&&!resolver_mode);
    assert(!net_transport(NET_DNS_AUTO,&r,sizeof(r))&&!r.handle&&r.address[0]==10);
    /* Servers. A v3 driver built before listen/accept still binds. */
    r=(struct NetTransportRequest){.version=1,.port=8022};
    void* v3=malloc(NET_TCP_DRIVER_V3_SIZE);assert(v3);streams.size=NET_TCP_DRIVER_V3_SIZE;
    memcpy(v3,&streams,NET_TCP_DRIVER_V3_SIZE);assert(!net_bind_tcp_driver(v3));free(v3);
    assert(net_transport(NET_TCP_LISTEN,&r,sizeof(r))==NET_TRANSPORT_UNSUPPORTED);
    streams.size=sizeof(streams);streams.listen=flow_listen;streams.accept=flow_accept;streams.close=flow_close_any;
    assert(!net_bind_tcp_driver(&streams));
    r.port=22;identity_groups=0;assert(net_transport(NET_TCP_LISTEN,&r,sizeof(r))==NET_TRANSPORT_PERMISSION&&!listens);
    r.port=8022;assert(!net_transport(NET_TCP_LISTEN,&r,sizeof(r))&&r.handle&&bound==8022);identity_groups=1;
    u32 listener=r.handle;r=(struct NetTransportRequest){.version=1,.port=8022};
    assert(net_transport(NET_TCP_LISTEN,&r,sizeof(r))==NET_TRANSPORT_BUSY);
    r=(struct NetTransportRequest){.version=1,.handle=listener,.data=data,.length=1};
    assert(net_transport(NET_TCP_SEND,&r,sizeof(r))==NET_TRANSPORT_INVALID);
    assert(net_transport(NET_TCP_RECV,&r,sizeof(r))==NET_TRANSPORT_INVALID);
    assert(net_transport(NET_TCP_POLL,&r,sizeof(r))==NET_TRANSPORT_INVALID);
    yields=0;now_ticks=0;r=(struct NetTransportRequest){.version=1,.handle=listener,.timeout_ms=30};
    assert(net_transport(NET_TCP_ACCEPT,&r,sizeof(r))==2&&yields==3&&r.handle==listener);
    /* A worker thread of the same program accepts and owns the connection. */
    current=6;process=6;assert(net_transport(NET_TCP_ACCEPT,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    process=2;waiting=3;r.timeout_ms=1000;assert(!net_transport(NET_TCP_ACCEPT,&r,sizeof(r)));
    u32 accepted=r.handle;assert(accepted!=listener&&r.port==4321&&r.address[3]==7);
    struct TcpSocket server={&api,accepted,pid()};assert(!tcp_send(&server,"abc",3));
    current=2;r=(struct NetTransportRequest){.version=1,.handle=accepted};
    assert(net_transport(NET_TCP_CLOSE,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    int closed_before=flow_closes;net_transport_release_owner(6);assert(flow_closes==closed_before+1&&listening);
    process=0;now_ticks=0;
    /* The listener survives a driver change and does not block it. */
    assert(!net_bind_tcp_driver(&streams)&&!listening);
    r=(struct NetTransportRequest){.version=1,.port=8022};assert(net_transport(NET_TCP_LISTEN,&r,sizeof(r))==NET_TRANSPORT_BUSY);
    waiting=1;r=(struct NetTransportRequest){.version=1,.handle=listener};
    assert(!net_transport(NET_TCP_ACCEPT,&r,sizeof(r))&&listening&&bound==8022);
    assert(!net_transport(NET_TCP_CLOSE,&r,sizeof(r)));
    listening=0;waiting=1;r=(struct NetTransportRequest){.version=1,.handle=listener,.timeout_ms=100}; /* driver restarted */
    assert(!net_transport(NET_TCP_ACCEPT,&r,sizeof(r))&&listening&&!net_transport(NET_TCP_CLOSE,&r,sizeof(r)));
    accept_error=NET_TRANSPORT_IO;r=(struct NetTransportRequest){.version=1,.handle=listener};
    assert(net_transport(NET_TCP_ACCEPT,&r,sizeof(r))==NET_TRANSPORT_IO);accept_error=0;
    net_transport_release_owner(2);assert(!listening);
    assert(net_transport(NET_TCP_ACCEPT,&r,sizeof(r))==NET_TRANSPORT_OWNER);
    assert(!net_bind_tcp_driver(0));
    puts("PASS: listen/accept permissions, busy ports, worker threads, timeouts, driver changes and cleanup");
    puts("PASS: TCP/UDP ownership, busy rejection, stale handles, exit cleanup, facade and datagram API");
    puts("PASS: 16 concurrent dispatch handles, async exports, task-generation isolation and legacy selection");
    puts("PASS: cooperative 3s TCP receive, zero-timeout polling, ready/EOF/error, wrap and scheduler wall-time deadline");
    puts("PASS: DNS transport permission/validation, manual/AUTO, live TCP preservation, adapter policy and exact v1/v2 ABI allocations");
}
