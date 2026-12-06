#include "udp.h"
static int valid(const struct UdpSocket* s) {
    return s&&s->handle&&s->api&&s->api->net_transport&&s->api->proc_getpid&&
        s->owner==s->api->proc_getpid();
}
int udp_open_impl(const struct KernelApi* api,struct UdpSocket* s,u16 port) {
    if(!api||!s||!api->net_transport||!api->proc_getpid)return NET_TRANSPORT_INVALID;
    if(s->handle)return NET_TRANSPORT_BUSY;
    struct NetTransportRequest r={.version=1,.port=port};
    int rc=api->net_transport(NET_UDP_OPEN,&r,sizeof(r));
    if(!rc){s->api=api;s->handle=r.handle;s->owner=api->proc_getpid();s->port=r.port;}
    return rc;
}
int udp_send_impl(struct UdpSocket* s,const char* host,u16 port,const void* data,usize length) {
    if(!valid(s))return NET_TRANSPORT_OWNER;
    if(!host||!host[0]||!port||(!data&&length)||length>NET_UDP_MAX_PAYLOAD)return NET_TRANSPORT_INVALID;
    struct NetTransportRequest r={.version=1,.handle=s->handle,.host=host,.port=port,
        .data=(void*)data,.length=length};
    return s->api->net_transport(NET_UDP_SEND,&r,sizeof(r));
}
int udp_recv_impl(struct UdpSocket* s,void* data,usize capacity,usize* got,struct UdpPeer* peer,u32 timeout) {
    if(got)*got=0;
    if(!valid(s))return NET_TRANSPORT_OWNER;
    if(!data||!got||!peer)return NET_TRANSPORT_INVALID;
    struct NetTransportRequest r={.version=1,.handle=s->handle,.data=data,.length=capacity,.timeout_ms=timeout};
    int rc=s->api->net_transport(NET_UDP_RECV,&r,sizeof(r));*got=r.transferred;
    if(!rc){for(int i=0;i<4;i++)peer->address[i]=r.address[i];peer->port=r.port;}
    return rc;
}
int udp_close_impl(struct UdpSocket* s) {
    if(!valid(s))return NET_TRANSPORT_OWNER;
    struct NetTransportRequest r={.version=1,.handle=s->handle};
    int rc=s->api->net_transport(NET_UDP_CLOSE,&r,sizeof(r));
    if(rc!=NET_TRANSPORT_OWNER&&rc!=NET_TRANSPORT_BUSY)*s=(struct UdpSocket){0};
    return rc;
}
