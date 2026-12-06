#include "wifi_vdev.h"

static struct {
    u32 handle,generation;
    int owner;
    u8 address[4];
} hotspot_virtual[WIFI_VDEV_MAX];
static u32 hotspot_virtual_serial;

static void hotspot_virtual_reset(void) {
    hotspot_zero(hotspot_virtual,sizeof(hotspot_virtual));
}
static void hotspot_virtual_reap(void) {
    if(!hotspot_router){hotspot_virtual_reset();return;}
    for(u32 i=0;i<WIFI_VDEV_MAX;i++)if(hotspot_virtual[i].handle&&hotspot_virtual[i].owner<0) {
        if(!hotspot_router_virtual_remove(hotspot_router,hotspot_virtual[i].handle))
            hotspot_zero(&hotspot_virtual[i],sizeof(hotspot_virtual[i]));
    }
}
static void hotspot_virtual_release_owner(int id) {
    /* Mark first; an in-progress router callback contains only copied packets,
       never an application address. Reap once the shared router is idle. */
    for(u32 i=0;i<WIFI_VDEV_MAX;i++)
        if(hotspot_virtual[i].handle&&hotspot_virtual[i].owner==id)hotspot_virtual[i].owner=-1;
    if(!hotspot_busy)hotspot_virtual_reap();
}
static int hotspot_virtual_error(int rc) {
    if(rc==NET_ROUTE_BUSY||rc==NET_ROUTE_AGAIN)return WIFI_HOTSPOT_BUSY;
    if(rc==HOTSPOT_VIRTUAL_LIMIT)return WIFI_VDEV_LIMIT;
    if(rc==HOTSPOT_VIRTUAL_EXISTS)return WIFI_VDEV_EXISTS;
    if(rc==NET_ROUTE_DOWN)return WIFI_HOTSPOT_NOT_RUNNING;
    return rc?WIFI_HOTSPOT_INVALID:0;
}
static int hotspot_virtual_control(u32 op,const void* request,void* output,usize capacity) {
    if(!request)return WIFI_HOTSPOT_INVALID;
    if(hotspot_busy||wifi_busy)return WIFI_HOTSPOT_BUSY;
    if(!hotspot_router||(!hotspot_handle&&!hotspot_wired_active)||!hotspot_last.active||hotspot_quarantined)return WIFI_HOTSPOT_NOT_RUNNING;
    const struct WifiVirtualHandle* h=request;
    if(op==WIFI_VDEV_CREATE) {
        if(h->size!=sizeof(struct WifiVirtualConfig)||!output||capacity<sizeof(struct WifiVirtualDevice))return WIFI_HOTSPOT_INVALID;
    } else if(op==WIFI_VDEV_SEND) {
        if(h->size!=sizeof(struct WifiVirtualPacket))return WIFI_HOTSPOT_INVALID;
    } else {
        if(h->size!=sizeof(*h))return WIFI_HOTSPOT_INVALID;
        if(op==WIFI_VDEV_RECV&&(!output||capacity<sizeof(struct WifiVirtualPacket)))return WIFI_HOTSPOT_INVALID;
        if(op==WIFI_VDEV_STATUS&&(!output||capacity<sizeof(struct WifiVirtualDevice)))return WIFI_HOTSPOT_INVALID;
        if(op!=WIFI_VDEV_RECV&&op!=WIFI_VDEV_STATUS&&op!=WIFI_VDEV_CLOSE)return WIFI_HOTSPOT_INVALID;
    }
    hotspot_busy=1;hotspot_virtual_reap();
    int rc=WIFI_VDEV_OWNER,index=-1,owner=task_current();
    u32 generation=owner_generation(owner);
    if(op==WIFI_VDEV_CREATE) {
        u32 uid=0,groups=0;
        if(!users_identity(&uid,&groups)||!(groups&1U)){rc=WIFI_HOTSPOT_PERMISSION;goto done;}
        if(!hotspot_owner_allowed()){rc=WIFI_HOTSPOT_PERMISSION;goto done;}
        const struct WifiVirtualConfig* config=request;
        if(config->flags>WIFI_VDEV_HTTP_ONLY){rc=WIFI_HOTSPOT_INVALID;goto done;}
        for(u32 i=0;i<WIFI_VDEV_MAX;i++)if(!hotspot_virtual[i].handle){index=(int)i;break;}
        if(index<0||hotspot_virtual_serial==0xffffffffU){rc=WIFI_VDEV_LIMIT;goto done;}
        u32 handle=++hotspot_virtual_serial;
        rc=hotspot_virtual_error(hotspot_router_virtual_add(hotspot_router,handle,config->address,config->flags));
        if(rc)goto done;
        hotspot_virtual[index].handle=handle;hotspot_virtual[index].owner=owner;hotspot_virtual[index].generation=generation;
        for(u32 i=0;i<4;i++)hotspot_virtual[index].address[i]=config->address[i];
    } else {
        for(u32 i=0;i<WIFI_VDEV_MAX;i++)if(h->handle&&hotspot_virtual[i].handle==h->handle&&
           hotspot_virtual[i].owner==owner&&hotspot_virtual[i].generation==generation){index=(int)i;break;}
        if(index<0)goto done;
    }
    if(op==WIFI_VDEV_CREATE||op==WIFI_VDEV_STATUS) {
        struct WifiVirtualDevice* d=output;hotspot_zero(d,sizeof(*d));d->size=sizeof(*d);
        d->handle=hotspot_virtual[index].handle;
        for(u32 i=0;i<4;i++)d->address[i]=hotspot_virtual[index].address[i];
        rc=hotspot_virtual_error(hotspot_router_virtual_status(hotspot_router,d->handle,&d->rx_pending,&d->rx_dropped,&d->tx_packets));
    } else if(op==WIFI_VDEV_RECV) {
        u32 handle=h->handle;
        struct WifiVirtualPacket* p=output;hotspot_zero(p,sizeof(*p));p->size=sizeof(*p);p->handle=handle;
        rc=hotspot_router_virtual_recv(hotspot_router,handle,p->data,&p->length,&p->peer);
        if(rc!=NET_ROUTE_AGAIN)rc=hotspot_virtual_error(rc);
    } else if(op==WIFI_VDEV_SEND) {
        const struct WifiVirtualPacket* p=request;
        rc=hotspot_virtual_error(hotspot_router_virtual_send(hotspot_router,p->handle,p->data,p->length,p->peer));
    } else {
        rc=hotspot_virtual_error(hotspot_router_virtual_remove(hotspot_router,h->handle));
        if(!rc)hotspot_zero(&hotspot_virtual[index],sizeof(hotspot_virtual[index]));
    }
done:
    hotspot_busy=0;return rc;
}
