#include "tcp.h"
static int valid(const struct TcpSocket* s) {
    return s && s->api && s->handle && s->api->net_transport &&
        s->api->proc_getpid && s->api->proc_getpid()==s->owner;
}
static int open_socket(const struct KernelApi* api,struct TcpSocket* s,
                       const char* host,u16 port,u32 timeout,u32 operation) {
    if(!api||!s||!host||!host[0]||!port||!api->proc_getpid||!api->net_transport)
        return NET_TRANSPORT_INVALID;
    if(s->handle)return NET_TRANSPORT_BUSY;
    struct NetTransportRequest r={.version=1,.host=host,.port=port,.timeout_ms=timeout};
    int rc=api->net_transport(operation,&r,sizeof(r));
    if(rc==0||rc==2){s->api=api;s->handle=r.handle;s->owner=api->proc_getpid();}
    return rc;
}
int tcp_connect_impl(const struct KernelApi* api,struct TcpSocket* s,
                     const char* host,u16 port,u32 timeout) {
    return open_socket(api,s,host,port,timeout,NET_TCP_OPEN);
}
int tcp_start_impl(const struct KernelApi* api,struct TcpSocket* s,
                   const char* host,u16 port,u32 timeout) {
    return open_socket(api,s,host,port,timeout,NET_TCP_START);
}
int tcp_poll_impl(struct TcpSocket* s) {
    if(!valid(s))return NET_TRANSPORT_OWNER;
    struct NetTransportRequest r={.version=1,.handle=s->handle};
    return s->api->net_transport(NET_TCP_POLL,&r,sizeof(r));
}
int tcp_send_impl(struct TcpSocket* s,const void* data,usize length) {
    if(!valid(s))return NET_TRANSPORT_OWNER;
    if(!data&&length)return NET_TRANSPORT_INVALID;
    if(!length)return 0;
    struct NetTransportRequest r={.version=1,.handle=s->handle,.data=(void*)data,.length=length};
    return s->api->net_transport(NET_TCP_SEND,&r,sizeof(r));
}
int tcp_recv_impl(struct TcpSocket* s,void* data,usize capacity,usize* size,u32 timeout) {
    if(size)*size=0;
    if(!valid(s))return NET_TRANSPORT_OWNER;
    if(!data||!capacity||!size)return NET_TRANSPORT_INVALID;
    struct NetTransportRequest r={.version=1,.handle=s->handle,.data=data,.length=capacity,.timeout_ms=timeout};
    int rc=s->api->net_transport(NET_TCP_RECV,&r,sizeof(r));*size=r.transferred;return rc;
}
int tcp_close_impl(struct TcpSocket* s) {
    if(!valid(s))return NET_TRANSPORT_OWNER;
    struct NetTransportRequest r={.version=1,.handle=s->handle};
    int rc=s->api->net_transport(NET_TCP_CLOSE,&r,sizeof(r));
    if(rc!=NET_TRANSPORT_OWNER && rc!=NET_TRANSPORT_BUSY)*s=(struct TcpSocket){0};
    return rc;
}
static struct KernelApi source;
static struct TcpSocket facade_socket;
static int leased;
static int connect_adapter(const char* host,u16 port,u32 timeout) {
    return tcp_connect_impl(&source,&facade_socket,host,port,timeout);
}
static int send_adapter(const void* data,usize n){return tcp_send_impl(&facade_socket,data,n);}
static int recv_adapter(void* data,usize n,usize* got,u32 timeout){
    /* Keep the caller's short-read service callback. It wraps the original
       kernel recv API, which shares this socket's ownership in net_dispatch. */
    if(!valid(&facade_socket)){if(got)*got=0;return NET_TRANSPORT_OWNER;}
    struct NetTransportRequest r={.version=1,.handle=facade_socket.handle};
    int rc=source.net_transport(NET_TCP_SELECT,&r,sizeof(r));
    /* Older kernels expose only one owned TCP stream and cannot select it. */
    if(rc<0&&rc!=NET_TRANSPORT_INVALID&&rc!=NET_TRANSPORT_UNSUPPORTED){if(got)*got=0;return rc;}
    return source.net_tcp_recv?source.net_tcp_recv(data,n,got,timeout):
        tcp_recv_impl(&facade_socket,data,n,got,timeout);
}
static int close_adapter(void){return tcp_close_impl(&facade_socket);}
int tcp_facade_impl(const struct KernelApi* api,struct KernelApi* out) {
    if(!api||!out||!api->net_transport||!api->proc_getpid)return NET_TRANSPORT_UNSUPPORTED;
    if(leased)return NET_TRANSPORT_BUSY;
    source=*api;*out=*api;facade_socket=(struct TcpSocket){0};leased=1;
    out->net_tcp_connect=connect_adapter;out->net_tcp_send=send_adapter;
    out->net_tcp_recv=recv_adapter;out->net_tcp_close=close_adapter;return 0;
}
int tcp_release_impl(void) {
    if(!leased)return 0;
    int rc=facade_socket.handle?tcp_close_impl(&facade_socket):0;
    if(rc==NET_TRANSPORT_OWNER||rc==NET_TRANSPORT_BUSY)return rc;
    leased=0;source=(struct KernelApi){0};return rc;
}
