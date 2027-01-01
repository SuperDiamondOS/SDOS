#include "net_dispatch.h"
#include "wifi_session.h"
#include "kernel_api.h"
#include "radio.h"
#include "driver_api.h"
#include "task.h"
#include "../users/users.h"
#include "wifi_hotspot.h"
#include "hotspot_router.h"

static struct NetDriverApi g_driver;
static struct NetUdpDriverApi g_udp_driver,previous_udp_driver,wifi_udp_driver;
static struct NetTcpDriverApi g_tcp_driver,previous_tcp_driver,wifi_tcp_driver;
static int dns_manual;
static u8 dns_override[4];
static int dns_sync(void) {
    if(!g_tcp_driver.dns_config)return dns_manual?NET_TRANSPORT_UNSUPPORTED:0;
    u8 address[4];for(unsigned i=0;i<4;i++)address[i]=dns_override[i];
    int rc=g_tcp_driver.dns_config(dns_manual?NET_DNS_SET:NET_DNS_AUTO,address);
    return rc<0?rc:0;
}
static int g_driver_bound;
static int wifi_handle,wifi_busy,previous_bound;
static struct NetDriverApi previous_driver;
static wifi_disconnect_fn wifi_stop;
static wifi_status_fn wifi_status;
static struct WifiConnectionStatus last_wifi_status;
static struct NetDriverApi wifi_driver;
static int tcp_active,using_wifi;
static int http_active,udp_count;
static u32 handle_generation;
/* One heap record per open connection, found by handle through a hash. */
struct TcpHandle {
    struct TcpHandle* next;int owner,driver_socket,selected,async;u32 generation,handle;
    /* accepted: a connection from a listener; sends return once queued and
       closing still delivers them. listener: port is what it is bound to; it is
       not counted in tcp_active and driver_socket is 0 while no driver has it. */
    int accepted,listener,shared;u16 port;
};
static int tcp_listeners;
static void tcp_detach_listeners(void);
#define TCP_HANDLE_HASH 256U
static struct TcpHandle* tcp_handles[TCP_HANDLE_HASH];
static u32 transport_clock(void){return task_ticks()*10U;}
static u32 owner_generation(int id){u32 cpu=0,total=0,generation=0;task_usage(id,&cpu,&total,&generation);return generation;}
/* One heap record per open UDP socket, found the same way. */
#define UDP_HANDLE_HASH 64U
static struct UdpHandle {struct UdpHandle* next;int owner,driver_socket,shared;u32 handle;} *udp_handles[UDP_HANDLE_HASH];
static struct WifiScanResult scan_result;
static struct NetRouteApi g_route,previous_route;
#include "hotspot_service.inc"
#include "net_ports.inc"

/* Prefer a live wired link between transactions, never halfway through TCP.
   Keep the Wi-Fi association alive as a fallback instead of reauthenticating. */
static void prefer_wired(void){
    if(!wifi_handle||wifi_busy||tcp_active||http_active||udp_count||last_wifi_status.error||
       hotspot_handle||hotspot_wired_active||ethernet_context)return;
    struct NetDebugInfo debug={0};
    int wired=previous_bound&&previous_driver.get_debug&&
        !previous_driver.get_debug(&debug)&&debug.available&&debug.link_mbps;
    if(wired==using_wifi)tcp_detach_listeners();
    if(wired&&using_wifi){g_driver=previous_driver;g_udp_driver=previous_udp_driver;g_tcp_driver=previous_tcp_driver;g_route=previous_route;g_driver_bound=1;using_wifi=0;}
    else if(!wired&&!using_wifi){g_driver=wifi_driver;g_udp_driver=wifi_udp_driver;g_tcp_driver=wifi_tcp_driver;g_route=(struct NetRouteApi){0};g_driver_bound=1;using_wifi=1;}
    (void)dns_sync();
}

void net_bind_driver(const struct NetDriverApi* driver) {
    if(tcp_active||http_active||udp_count||hotspot_handle||hotspot_wired_active||ethernet_context)return;
    tcp_detach_listeners();
    usize i;
    u8* dst = (u8*)&g_driver;
    const u8* src = (const u8*)driver;

    g_driver_bound = 0;
    for (i = 0; i < sizeof(g_driver); i++) {
        dst[i] = driver ? src[i] : 0;
    }
    g_driver_bound = driver != 0;
    g_udp_driver=(struct NetUdpDriverApi){0};
    g_tcp_driver=(struct NetTcpDriverApi){0};
    g_route=(struct NetRouteApi){0};
}
int net_bind_route_driver(const struct NetRouteApi* driver){
    if(hotspot_handle||hotspot_wired_active||ethernet_context)return NET_ROUTE_BUSY;
    if(!driver){g_route=(struct NetRouteApi){0};return 0;}
    if(driver->version!=NET_ROUTE_VERSION||driver->size<sizeof(*driver)||!driver->get_config||
       !driver->set_receive||!driver->send_ipv4||!driver->unset_receive)return NET_ROUTE_INVALID;
    g_route=*driver;return 0;
}
int net_bind_udp_driver(const struct NetUdpDriverApi* driver) {
    if(tcp_active||http_active||udp_count||ethernet_context||hotspot_wired_active||hotspot_handle)return NET_TRANSPORT_BUSY;
    g_udp_driver=(struct NetUdpDriverApi){0};
    if(!driver)return 0;
    if(driver->version!=1||driver->size<sizeof(*driver)||!driver->udp_open||
       !driver->udp_send||!driver->udp_recv||!driver->udp_close)return NET_TRANSPORT_UNSUPPORTED;
    g_udp_driver=*driver;return 0;
}

int net_bind_tcp_driver(const struct NetTcpDriverApi* driver) {
    if(tcp_active||http_active||ethernet_context||hotspot_wired_active||hotspot_handle)return NET_TRANSPORT_BUSY;
    tcp_detach_listeners();
    g_tcp_driver=(struct NetTcpDriverApi){0};
    if(!driver)return 0;
    if((driver->version<1||driver->version>3)||driver->size<NET_TCP_DRIVER_V1_SIZE||!driver->set_clock||
       !driver->start||!driver->poll||!driver->send||!driver->recv||!driver->close||!driver->drain)
        return NET_TRANSPORT_UNSUPPORTED;
    if(driver->version>=2&&driver->size<NET_TCP_DRIVER_V2_SIZE)return NET_TRANSPORT_UNSUPPORTED;
    if(driver->version==3&&driver->size<NET_TCP_DRIVER_V3_SIZE)return NET_TRANSPORT_UNSUPPORTED;
    /* Read only the declared version's prefix, including exact old allocations. */
    const u8* source=(const u8*)driver;u8* destination=(u8*)&g_tcp_driver;
    usize size=driver->version==1?NET_TCP_DRIVER_V1_SIZE:
        driver->version==2?NET_TCP_DRIVER_V2_SIZE:
        driver->size<NET_TCP_DRIVER_SERVER_SIZE?NET_TCP_DRIVER_V3_SIZE:
        driver->size<NET_TCP_DRIVER_FINISH_SIZE?NET_TCP_DRIVER_SERVER_SIZE:
        driver->size<sizeof(*driver)?NET_TCP_DRIVER_FINISH_SIZE:sizeof(*driver);
    for(usize i=0;i<size;i++)destination[i]=source[i];
    g_tcp_driver.set_clock(transport_clock);
    if(g_tcp_driver.set_memory)g_tcp_driver.set_memory(kernel_api_mem_alloc,kernel_api_mem_free);
    return dns_sync();
}

int net_wifi_control(u32 operation,const void* request,void* status,usize size) {
    if(operation>=WIFI_ROUTER_DEVICE_QUERY&&operation<=WIFI_ROUTER_DEVICE_RESTORE)
        return hotspot_device_control(operation,request,status,size);
    if(operation>=WIFI_ROUTER_CONFIGURE&&operation<=WIFI_ROUTER_RESERVATIONS)
        return hotspot_router_control(operation,request,status,size);
    if(operation>=WIFI_VDEV_CREATE&&operation<=WIFI_VDEV_STATUS)
        return hotspot_virtual_control(operation,request,status,size);
    if(operation>=WIFI_HOTSPOT_ENABLE&&operation<=WIFI_HOTSPOT_MODE)
        return hotspot_control(operation,request,status,size);
    if(operation!=WIFI_CONTROL_STATUS&&!hotspot_owner_allowed())return WIFI_HOTSPOT_PERMISSION;
    if((hotspot_handle||hotspot_wired_active||ethernet_context)&&operation!=WIFI_CONTROL_STATUS)return WIFI_HOTSPOT_BUSY;
    if(operation==WIFI_CONTROL_SCAN){
        if(!status||size<sizeof(struct WifiNetworkList))return -1;
        struct WifiNetworkList* list=status;*list=(struct WifiNetworkList){0};list->size=sizeof(*list);
        /* The current radio cannot scan off-channel while associated. */
        if(wifi_busy||wifi_handle){list->error=-2;return -2;}
        wifi_busy=1;int rc=-1,handle=kernel_api_lib_open("/SDOS/DRIVERS/WIFI/BCM4313.LIB");
        if(handle>0){
            wifi_scan_fn scan=(wifi_scan_fn)kernel_api_lib_get_export(handle,"wifi_scan");
            scan_result=(struct WifiScanResult){0};
            if(scan){rc=scan(kernel_api_get_table(),&scan_result,sizeof(scan_result));
                list->count=scan_result.count<WIFI_VISIBLE_MAX?scan_result.count:WIFI_VISIBLE_MAX;
                for(usize i=0;i<sizeof(list->stage);i++)list->stage[i]=scan_result.stage[i];
                list->stage[95]=0;
                for(u32 i=0;i<list->count;i++){
                    struct WifiScanEntry* in=&scan_result.networks[i];struct WifiVisibleNetwork* out=&list->networks[i];
                    for(int j=0;j<32;j++)out->ssid[j]=in->network.ssid[j];
                    for(int j=0;j<6;j++)out->bssid[j]=in->network.bssid[j];
                    out->channel=in->network.channel;out->security=in->network.security;
                    out->signal_dbm=in->signal_dbm;out->signal_valid=in->signal_valid;
                }
            }
            /* Pin unsafe DMA shutdown failures, as for connection failures. */
            if(rc==-19){wifi_handle=handle;last_wifi_status.error=-19;
                wifi_stop=(wifi_disconnect_fn)kernel_api_lib_get_export(handle,"wifi_disconnect");
                previous_driver=g_driver;previous_udp_driver=g_udp_driver;previous_tcp_driver=g_tcp_driver;previous_bound=g_driver_bound;
                previous_route=g_route;
            }else kernel_api_lib_close(handle);
        }
        list->error=rc;wifi_busy=0;return rc;
    }
    if(!status||size<sizeof(struct WifiConnectionStatus))return -1;
    struct WifiConnectionStatus* out=status;
    if(operation==WIFI_CONTROL_STATUS) {
        if(wifi_handle&&wifi_status&&last_wifi_status.error!=-19)return wifi_status(out,size);
        *out=last_wifi_status;return 0;
    }
    if(wifi_busy||((operation==WIFI_CONTROL_CONNECT||operation==WIFI_CONTROL_DISCONNECT)&&
                  (tcp_active||http_active||udp_count)))return -2;
    wifi_busy=1;
    int rc=-1;
    if(operation==WIFI_CONTROL_DISCONNECT) {
        if(wifi_handle) {
            using_wifi=0;
            net_bind_driver(previous_bound?&previous_driver:0);
            net_bind_udp_driver(previous_bound?&previous_udp_driver:0);
            net_bind_tcp_driver(previous_bound?&previous_tcp_driver:0);
            net_bind_route_driver(previous_bound?&previous_route:0);
            rc=wifi_stop?wifi_stop():-19;
            if(!rc){kernel_api_lib_close(wifi_handle);wifi_handle=0;wifi_stop=0;wifi_status=0;}
        } else rc=0;
        for(usize i=0;i<sizeof(last_wifi_status);i++)((u8*)&last_wifi_status)[i]=0;
        last_wifi_status.size=sizeof(last_wifi_status);last_wifi_status.error=rc;
        *out=last_wifi_status;wifi_busy=0;return rc;
    }
    if(operation!=WIFI_CONTROL_CONNECT||!request||wifi_handle){wifi_busy=0;return -2;}
    /* Retain this reference for the entire connection, not the CLI process. */
    int handle=kernel_api_lib_open("/SDOS/DRIVERS/WIFI/BCM4313.LIB");
    for(usize i=0;i<sizeof(*out);i++)((u8*)out)[i]=0;
    out->size=sizeof(*out);
    if(handle>0) {
        wifi_connect_fn connect=(wifi_connect_fn)kernel_api_lib_get_export(handle,"wifi_connect");
        wifi_disconnect_fn stop=(wifi_disconnect_fn)kernel_api_lib_get_export(handle,"wifi_disconnect");
        wifi_status_fn get_status=(wifi_status_fn)kernel_api_lib_get_export(handle,"wifi_status");
        const struct NetDriverApi* (*get_net)(void)=(const struct NetDriverApi* (*)(void))kernel_api_lib_get_export(handle,"wifi_net_api");
        const struct NetDriverApi* net=get_net?get_net():0;
        if(connect&&stop&&get_status&&net&&net->init&&net->poll&&net->is_ready&&net->get_mac&&
           net->get_rx_count&&net->get_tx_count&&net->send_test_frame&&net->resolve_host&&net->ping_host&&
           net->get_debug&&net->http_get&&net->tcp_connect&&net->tcp_send&&net->tcp_recv&&net->tcp_close) {
            rc=connect(kernel_api_get_table(),request,out,size);
            if(!rc&&out->connected) {
                previous_driver=g_driver;previous_udp_driver=g_udp_driver;previous_tcp_driver=g_tcp_driver;previous_bound=g_driver_bound;
                previous_route=g_route;
                wifi_handle=handle;wifi_stop=stop;wifi_status=get_status;wifi_driver=*net;using_wifi=1;net_bind_driver(net);
                const struct NetUdpDriverApi* (*get_udp)(void)=
                    (const struct NetUdpDriverApi* (*)(void))kernel_api_lib_get_export(handle,"wifi_udp_api");
                net_bind_udp_driver(get_udp?get_udp():0);wifi_udp_driver=g_udp_driver;
                const struct NetTcpDriverApi* (*get_tcp)(void)=
                    (const struct NetTcpDriverApi* (*)(void))kernel_api_lib_get_export(handle,"net_tcp_api");
                net_bind_tcp_driver(get_tcp?get_tcp():0);wifi_tcp_driver=g_tcp_driver;
                net_init(); /* DHCP now uses the authorized Wi-Fi data path. */
            } else if(!rc)rc=-1;
            if(rc==-19) { /* Failed DMA shutdown: pin code/memory until reboot. */
                wifi_handle=handle;wifi_stop=stop;wifi_status=get_status;
                previous_driver=g_driver;previous_udp_driver=g_udp_driver;previous_tcp_driver=g_tcp_driver;previous_bound=g_driver_bound;
                previous_route=g_route;
            }
        } else {
            const char* message="Wi-Fi connection exports incomplete; rebuild driver and kernel together";
            for(usize i=0;message[i]&&i+1<sizeof(out->stage);i++)out->stage[i]=message[i];
        }
        if(handle!=wifi_handle)kernel_api_lib_close(handle);
    } else {
        const char* message="BCM4313 Wi-Fi driver could not be loaded";
        for(usize i=0;message[i];i++)out->stage[i]=message[i];
        rc=handle;
    }
    out->error=rc;last_wifi_status=*out;wifi_busy=0;prefer_wired();return rc;
}

void net_init(void) {
    if(tcp_active||http_active||udp_count||hotspot_handle||hotspot_wired_active||ethernet_context)return;
    if (ethernet_wan && ethernet_ports[ethernet_wan-1].off && !using_wifi) return; /* DRIVER DISABLE */
    if (g_driver_bound && g_driver.init) {
        tcp_detach_listeners();
        g_driver.init();
        (void)dns_sync();
    }
}

void net_poll(void) {
    if (g_driver_bound && g_driver.poll) {
        g_driver.poll();
    }
    if(wifi_handle&&!wifi_busy&&!last_wifi_status.error){
        if(using_wifi&&previous_bound&&previous_driver.poll)previous_driver.poll();
        if(!using_wifi&&wifi_driver.poll)wifi_driver.poll();
    }
    hotspot_poll();
}
void net_background_poll(void){
    static u32 previous;static int polling;
    u32 now=transport_clock();
    if((!hotspot_handle&&!hotspot_wired_active)||hotspot_busy||polling||now==previous)return;
    previous=now;polling=1;net_poll();polling=0;
}

int net_is_ready(void) {
    return g_driver_bound && g_driver.is_ready ? g_driver.is_ready() : 0;
}

void net_get_mac(u8 out_mac[6]) {
    usize i;
    if (!out_mac) {
        return;
    }
    if (g_driver_bound && g_driver.get_mac) {
        g_driver.get_mac(out_mac);
        return;
    }
    for (i = 0; i < 6U; i++) {
        out_mac[i] = 0;
    }
}

u32 net_get_rx_count(void) {
    return g_driver_bound && g_driver.get_rx_count ?
           g_driver.get_rx_count() : 0U;
}

u32 net_get_tx_count(void) {
    return g_driver_bound && g_driver.get_tx_count ?
           g_driver.get_tx_count() : 0U;
}

int net_send_test_frame(void) {
    return g_driver_bound && g_driver.send_test_frame ?
           g_driver.send_test_frame() : -1;
}

int net_resolve_host(const char* host, u8 out_ip[4]) {
    prefer_wired();
    if(dns_sync())return NET_TRANSPORT_UNSUPPORTED;
    return g_driver_bound && g_driver.resolve_host ?
           g_driver.resolve_host(host, out_ip) : -1;
}

int net_ping_host(const char* host, u32 timeout_ms, u32* out_rtt_ms,
                 u8 out_ip[4], u8* out_ttl) {
    prefer_wired();
    if(dns_sync())return NET_PING_RESOLVE_FAILED;
    return g_driver_bound && g_driver.ping_host ?
           g_driver.ping_host(host, timeout_ms, out_rtt_ms, out_ip, out_ttl) :
           NET_PING_NO_NIC;
}

/* A card that was found but did not start: NET DEBUG shows its reason. */
static struct NetDebugInfo failed_probe;
void net_probe_failed(const struct NetDebugInfo* debug) {if(debug->device_status[0])failed_probe=*debug;}

int net_get_debug(struct NetDebugInfo* out_debug) {
    if (!out_debug) return -1;
    for (usize i=0;i<sizeof(*out_debug);i++) ((u8*)out_debug)[i]=0;
    /* Report the actual adapter even when a legacy driver cannot apply policy. */
    (void)dns_sync();
    if(g_driver_bound && g_driver.get_debug)return g_driver.get_debug(out_debug);
    *out_debug=failed_probe;out_debug->available=0;return -1;
}

static u32 new_handle(void);
static struct TcpHandle* tcp_owned(u32 handle) {
    int owner=task_current();u32 generation=owner_generation(owner);
    if(handle)for(struct TcpHandle* t=tcp_handles[handle%TCP_HANDLE_HASH];t;t=t->next)
        if(t->handle==handle&&((t->owner==owner&&t->generation==generation)||
           (t->shared&&t->owner==kernel_api_process_task(owner)&&t->generation==owner_generation(t->owner))))return t;
    return 0;
}
static struct TcpHandle* tcp_selected(void) {
    int owner=task_current();u32 generation=owner_generation(owner);
    if(tcp_active)for(unsigned i=0;i<TCP_HANDLE_HASH;i++)for(struct TcpHandle* t=tcp_handles[i];t;t=t->next)
        if(t->selected&&t->owner==owner&&t->generation==generation)return t;
    return 0;
}
static void tcp_forget(struct TcpHandle* t) {
    struct TcpHandle** p=&tcp_handles[t->handle%TCP_HANDLE_HASH];
    while(*p&&*p!=t)p=&(*p)->next;
    if(*p)*p=t->next;
    if(t->listener)tcp_listeners--;else tcp_active--;
    kernel_api_mem_free(t);
}
/* Before another driver takes over: accept binds the port again there. */
static void tcp_detach_listeners(void) {
    if(tcp_listeners)for(unsigned i=0;i<TCP_HANDLE_HASH;i++)for(struct TcpHandle* t=tcp_handles[i];t;t=t->next)
        if(t->listener&&t->driver_socket){g_tcp_driver.close(t->driver_socket);t->driver_socket=0;}
}
static int tcp_drop(struct TcpHandle* t) {
    if(t->listener) {
        if(t->driver_socket)g_tcp_driver.close(t->driver_socket);
        tcp_forget(t);return 0;
    }
    int rc=t->driver_socket?g_tcp_driver.close(t->driver_socket):
        g_driver.tcp_close?g_driver.tcp_close():NET_TRANSPORT_UNSUPPORTED;
    tcp_forget(t);prefer_wired();return rc;
}
static struct TcpHandle* tcp_new_handle(int listener) {
    struct TcpHandle* t=kernel_api_mem_alloc(sizeof(*t));
    if(!t)return 0;
    *t=(struct TcpHandle){.owner=task_current(),.generation=owner_generation(task_current()),
        .handle=new_handle(),.listener=listener};
    struct TcpHandle** slot=&tcp_handles[t->handle%TCP_HANDLE_HASH];t->next=*slot;*slot=t;
    if(listener)tcp_listeners++;else tcp_active++;
    return t;
}
/* Threads of the program that listens may all accept. */
static struct TcpHandle* tcp_listening(u32 handle) {
    int process=kernel_api_process_task(task_current());
    if(handle)for(struct TcpHandle* t=tcp_handles[handle%TCP_HANDLE_HASH];t;t=t->next)
        if(t->handle==handle&&t->listener&&t->generation==owner_generation(t->owner)&&
           kernel_api_process_task(t->owner)==process)return t;
    return 0;
}
static int tcp_listen_owned(struct NetTransportRequest* r) {
    u32 uid=0,groups=0;
    /* Well-known ports belong to the system: a user must not pose as its servers. */
    if(r->port&&r->port<1024U&&(!users_identity(&uid,&groups)||(uid&&!(groups&1U))))return NET_TRANSPORT_PERMISSION;
    prefer_wired();
    if(!g_driver_bound||!g_tcp_driver.listen||!g_tcp_driver.accept)return NET_TRANSPORT_UNSUPPORTED;
    /* A detached listener still owns its port. */
    if(r->port)for(unsigned i=0;i<TCP_HANDLE_HASH;i++)for(struct TcpHandle* o=tcp_handles[i];o;o=o->next)
        if(o->listener&&o->port==r->port)return NET_TRANSPORT_BUSY;
    u16 port=r->port;int id=g_tcp_driver.listen(&port);
    if(id<=0)return id?id:NET_TRANSPORT_IO;
    struct TcpHandle* t=tcp_new_handle(1);
    if(!t){g_tcp_driver.close(id);return NET_TRANSPORT_LIMIT;}
    t->driver_socket=id;t->port=r->port=port;r->handle=t->handle;return 0;
}
static int tcp_accept_owned(struct NetTransportRequest* r) {
    u32 listener=r->handle,started=transport_clock();
    prefer_wired();
    for(;;) {
        /* Look it up again each time: another thread may have closed it. */
        struct TcpHandle* t=tcp_listening(listener);if(!t)return NET_TRANSPORT_OWNER;
        if(!t->driver_socket&&g_driver_bound&&g_tcp_driver.listen) {
            u16 port=t->port;int id=g_tcp_driver.listen(&port);if(id>0)t->driver_socket=id;
        }
        int rc=2,socket=0;
        if(t->driver_socket)rc=g_tcp_driver.accept(t->driver_socket,&socket,r->address,&r->port);
        if(rc==NET_TRANSPORT_OWNER){t->driver_socket=0;rc=2;} /* the driver was restarted */
        if(!rc) {
            struct TcpHandle* c=tcp_new_handle(0);
            if(!c){g_tcp_driver.close(socket);return NET_TRANSPORT_LIMIT;}
            c->accepted=1;c->driver_socket=socket;r->handle=c->handle;return 0;
        }
        if(rc<0||!r->timeout_ms||(u32)(transport_clock()-started)>=r->timeout_ms)return rc;
        task_yield();
    }
}
static int tcp_open_owned(const char* host,u16 port,u32 timeout,int async,u32* handle) {
    if(http_active)return NET_TRANSPORT_BUSY;
    prefer_wired();
    if(dns_sync())return NET_TRANSPORT_UNSUPPORTED;
    if(!g_driver_bound)return NET_TRANSPORT_UNSUPPORTED;
    if(!g_tcp_driver.start&&(async||tcp_active))return async?NET_TRANSPORT_UNSUPPORTED:NET_TRANSPORT_BUSY;
    int selected=!async&&tcp_selected()==0;
    struct TcpHandle* t=tcp_new_handle(0);
    if(!t)return NET_TRANSPORT_LIMIT;
    t->async=async;t->selected=selected;
    int rc;
    if(g_tcp_driver.start) {
        int id=g_tcp_driver.start(host,port,timeout);
        if(id<=0){tcp_forget(t);return id?id:NET_TRANSPORT_IO;}
        t->driver_socket=id;
        do {rc=g_tcp_driver.poll(id);if(!async&&rc==2)task_yield();}while(!async&&rc==2);
    } else rc=g_driver.tcp_connect?g_driver.tcp_connect(host,port,timeout):NET_TRANSPORT_UNSUPPORTED;
    if(rc<0){tcp_drop(t);return rc;}
    *handle=t->handle;return rc;
}
static int tcp_send_owned(struct TcpHandle* t,const void* data,usize length,int blocking) {
    if(!t->driver_socket)return g_driver.tcp_send?g_driver.tcp_send(data,length):NET_TRANSPORT_UNSUPPORTED;
    if(!blocking)return g_tcp_driver.send(t->driver_socket,data,length);
    const u8* bytes=data;
    while(length) {
        usize n=length>NET_TCP_SEND_MAX?NET_TCP_SEND_MAX:length;
        int rc=g_tcp_driver.send(t->driver_socket,bytes,n);
        if(rc<0)return rc;if(rc==2){task_yield();continue;}bytes+=n;length-=n;
    }
    int rc=0;
    if(t->accepted)return 0;
    while((rc=g_tcp_driver.drain(t->driver_socket))==2)task_yield();
    return rc;
}
static int tcp_recv_owned(struct TcpHandle* t,void* data,usize length,usize* got,u32 timeout) {
    if(!t->driver_socket)return g_driver.tcp_recv?
        g_driver.tcp_recv(data,length,got,timeout):NET_TRANSPORT_UNSUPPORTED;
    if(timeout>60000U)timeout=60000U;
    u32 started=transport_clock();
    for(;;) {
        /* A driver receive with a timeout spins with API preemption deferred.
           Poll once, then yield only after the driver has released its state.
           Keep kernel_depth: this call still owns the socket and app buffer. */
        int rc=g_tcp_driver.recv(t->driver_socket,data,length,got,0);
        if(rc!=2||!timeout||(u32)(transport_clock()-started)>=timeout)return rc;
        task_yield();
    }
}
int net_http_get(const char* url,char* data,usize capacity,usize* length) {
    /* Only drivers without independent sockets share one connection. */
    if((tcp_active&&!g_tcp_driver.start)||http_active)return NET_TRANSPORT_BUSY;
    prefer_wired();
    if(dns_sync())return NET_TRANSPORT_UNSUPPORTED;
    http_active=1;
    int rc=g_driver_bound&&g_driver.http_get?g_driver.http_get(url,data,capacity,length):-1;
    http_active=0;prefer_wired();return rc;
}
int net_tcp_connect(const char* host,u16 port,u32 timeout) {
    if(tcp_selected())return NET_TRANSPORT_BUSY;
    u32 handle=0;return tcp_open_owned(host,port,timeout,0,&handle);
}
int net_tcp_send(const void* data,usize length) {
    struct TcpHandle* t=tcp_selected();if(!t)return NET_TRANSPORT_OWNER;
    if(!data&&length)return NET_TRANSPORT_INVALID;
    return tcp_send_owned(t,data,length,1);
}
int net_tcp_recv(void* data,usize capacity,usize* length,u32 timeout) {
    if(length)*length=0;
    struct TcpHandle* t=tcp_selected();if(!t)return NET_TRANSPORT_OWNER;
    int rc=tcp_recv_owned(t,data,capacity,length,timeout);
    return rc==2?-1:rc;
}
int net_tcp_close(void) {
    struct TcpHandle* t=tcp_selected();return t?tcp_drop(t):NET_TRANSPORT_OWNER;
}

static void udp_drop(struct UdpHandle* u) {
    struct UdpHandle** p=&udp_handles[u->handle%UDP_HANDLE_HASH];while(*p&&*p!=u)p=&(*p)->next;
    if(*p)*p=u->next;
    udp_count--;kernel_api_mem_free(u);
}
static u32 new_handle(void) {
    if(++handle_generation==0)++handle_generation;
    return handle_generation;
}
static int valid_host(const char* host) {
    if(!host||!host[0])return 0;
    for(unsigned i=0;i<256;i++)if(!host[i])return 1;
    return 0;
}
int net_transport(u32 operation,void* request,usize size) {
    struct NetTransportRequest* r=request;
    if(!r||size!=sizeof(*r)||r->version!=NET_TRANSPORT_VERSION)return NET_TRANSPORT_INVALID;
    r->transferred=0;
    if(r->timeout_ms>60000)r->timeout_ms=60000;
    if(operation==NET_DNS_GET||operation==NET_DNS_SET||operation==NET_DNS_AUTO) {
        if(operation!=NET_DNS_GET) {
            u32 uid=0,groups=0;
            if(!users_identity(&uid,&groups)||!(groups&1U))return NET_TRANSPORT_PERMISSION;
        }
        if(operation==NET_DNS_SET&&!net_dns_address_valid(r->address))return NET_TRANSPORT_INVALID;
        prefer_wired();
        if(!g_driver_bound||!g_tcp_driver.dns_config) {
            if(operation!=NET_DNS_AUTO)return NET_TRANSPORT_UNSUPPORTED;
            /* A legacy adapter has no manual setting to undo. Still allow
               clearing a policy retained from a previously selected adapter. */
            dns_manual=0;r->handle=NET_DNS_AUTOMATIC;
            struct NetDebugInfo debug={0};
            if(g_driver_bound&&g_driver.get_debug)(void)g_driver.get_debug(&debug);
            for(unsigned i=0;i<4;i++)r->address[i]=debug.dns[i];
            return 0;
        }
        if(operation==NET_DNS_GET&&dns_sync())return NET_TRANSPORT_UNSUPPORTED;
        int rc=g_tcp_driver.dns_config(operation,r->address);
        if(rc<0)return rc;
        r->handle=(u32)rc;
        if(operation!=NET_DNS_GET) {
            dns_manual=operation==NET_DNS_SET;
            for(unsigned i=0;i<4;i++)dns_override[i]=r->address[i];
        }
        return 0;
    }
    if(operation==NET_IPV6_TEXT) {
        prefer_wired();
        if(!r->data||!r->length)return NET_TRANSPORT_INVALID;
        if(!g_driver_bound||!g_tcp_driver.ipv6)return NET_TRANSPORT_UNSUPPORTED;
        int any=0;for(unsigned i=0;i<4;i++)any|=r->address[i];
        return g_tcp_driver.ipv6(any?r->address:0,r->data,r->length);
    }
    if(operation==NET_TCP_OPEN||operation==NET_TCP_START) {
        if(!valid_host(r->host)||!r->port)return NET_TRANSPORT_INVALID;
        r->handle=0;
        return tcp_open_owned(r->host,r->port,r->timeout_ms,operation==NET_TCP_START,&r->handle);
    }
    if(operation==NET_TCP_LISTEN)return tcp_listen_owned(r);
    if(operation==NET_TCP_ACCEPT)return tcp_accept_owned(r);
    if((operation>=NET_TCP_SEND&&operation<=NET_TCP_CLOSE)||operation==NET_TCP_POLL||operation==NET_TCP_SELECT||
       (operation==NET_TCP_DRAIN||operation==NET_TCP_FINISH||(operation==NET_TCP_SHARE&&!r->port))) {
        struct TcpHandle* t=tcp_owned(r->handle);if(!t)return NET_TRANSPORT_OWNER;
        if(operation==NET_TCP_CLOSE)return tcp_drop(t);
        if(operation==NET_TCP_SHARE) {
            int process=kernel_api_process_task(task_current());
            if(!t->driver_socket)return NET_TRANSPORT_UNSUPPORTED;
            t->owner=process;t->generation=owner_generation(process);t->shared=t->async=1;t->selected=0;return 0;
        }
        if(t->listener)return NET_TRANSPORT_INVALID;
        if(operation==NET_TCP_DRAIN)return t->driver_socket?g_tcp_driver.drain(t->driver_socket):0;
        if(operation==NET_TCP_FINISH)
            return t->driver_socket&&g_tcp_driver.finish?g_tcp_driver.finish(t->driver_socket):NET_TRANSPORT_UNSUPPORTED;
        if(operation==NET_TCP_SELECT) {
            for(unsigned i=0;i<TCP_HANDLE_HASH;i++)for(struct TcpHandle* o=tcp_handles[i];o;o=o->next)
                if(o->owner==t->owner)o->selected=0;
            t->selected=1;return 0;
        }
        if(operation==NET_TCP_POLL)return t->driver_socket?g_tcp_driver.poll(t->driver_socket):0;
        if(!r->data||!r->length||r->length>16U*1024U*1024U)return NET_TRANSPORT_INVALID;
        if(operation==NET_TCP_RECV)return tcp_recv_owned(t,r->data,r->length,&r->transferred,r->timeout_ms);
        int rc=tcp_send_owned(t,r->data,r->length,!t->async);
        if(!rc)r->transferred=r->length;return rc;
    }
    if(operation==NET_UDP_OPEN) {
        if(!udp_count)prefer_wired();
        if(!g_driver_bound||!g_udp_driver.udp_open||!g_udp_driver.udp_send||!g_udp_driver.udp_recv||!g_udp_driver.udp_close)
            return NET_TRANSPORT_UNSUPPORTED;
        struct UdpHandle* u=kernel_api_mem_alloc(sizeof(*u));if(!u)return NET_TRANSPORT_LIMIT;
        int socket=g_udp_driver.udp_open(&r->port);
        if(socket<=0){kernel_api_mem_free(u);return socket?socket:NET_TRANSPORT_IO;}
        *u=(struct UdpHandle){.owner=task_current(),.driver_socket=socket,.handle=new_handle()};
        struct UdpHandle** slot=&udp_handles[u->handle%UDP_HANDLE_HASH];u->next=*slot;*slot=u;
        r->handle=u->handle;udp_count++;return 0;
    }
    /* SHARE with a port set names a UDP socket. */
    if((operation<NET_UDP_SEND||operation>NET_UDP_CLOSE)&&operation!=NET_TCP_SHARE)return NET_TRANSPORT_INVALID;
    struct UdpHandle* u=r->handle?udp_handles[r->handle%UDP_HANDLE_HASH]:0;
    while(u&&u->handle!=r->handle)u=u->next;
    if(!u||(u->owner!=task_current()&&!(u->shared&&u->owner==kernel_api_process_task(task_current()))))return NET_TRANSPORT_OWNER;
    if(operation==NET_TCP_SHARE){u->owner=kernel_api_process_task(task_current());u->shared=1;return 0;}
    int socket=u->driver_socket;
    if(operation==NET_UDP_CLOSE) {
        int rc=g_udp_driver.udp_close(socket);udp_drop(u);prefer_wired();return rc;
    }
    if(operation==NET_UDP_RECV) {
        if(!r->data)return NET_TRANSPORT_INVALID;
        u32 started=transport_clock();
        for(;;) {
            int rc=g_udp_driver.udp_recv(socket,r->data,r->length,&r->transferred,r->address,&r->port,0);
            if(rc!=2||!r->timeout_ms||(u32)(transport_clock()-started)>=r->timeout_ms)return rc;
            task_yield();
        }
    }
    if(!valid_host(r->host)||!r->port||(!r->data&&r->length)||r->length>NET_UDP_MAX_PAYLOAD)
        return NET_TRANSPORT_INVALID;
    if(net_resolve_host(r->host,r->address))return NET_TRANSPORT_IO;
    int rc=g_udp_driver.udp_send(socket,r->address,r->port,r->data,r->length);
    if(!rc)r->transferred=r->length;return rc;
}
void net_transport_release_owner(int task_id) {
    /* Called before a task's libraries/buffers are released, including kill. */
    if(tcp_active||tcp_listeners)for(unsigned i=0;i<TCP_HANDLE_HASH;i++)
        for(struct TcpHandle *t=tcp_handles[i],*next;t;t=next){next=t->next;if(t->owner==task_id)tcp_drop(t);}
    if(udp_count)for(unsigned i=0;i<UDP_HANDLE_HASH;i++)
        for(struct UdpHandle *u=udp_handles[i],*next;u;u=next){next=u->next;if(u->owner==task_id){
            if(g_udp_driver.udp_close)g_udp_driver.udp_close(u->driver_socket);
            udp_drop(u);
        }}
    hotspot_virtual_release_owner(task_id);
    prefer_wired();
}
