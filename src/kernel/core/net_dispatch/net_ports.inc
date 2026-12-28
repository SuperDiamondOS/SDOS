/* Boot-owned independent Ethernet stacks. Serialized with net_poll and routing.
 * Singleton drivers are deliberately registered only once, not cloned while
 * their DMA rings are live. A second physical NIC of that type needs instances.
 */
struct EthernetPort {
    struct NetPortInfo info;
    struct NetDriverApi driver;
    struct NetUdpDriverApi udp;
    struct NetTcpDriverApi tcp;
    struct NetRouteApi route;
    struct NetPortDriverApi raw;
    int off;                    /* DRIVER DISABLE */
};
static struct EthernetPort ethernet_ports[NET_PORT_MAX];
static u32 ethernet_count, ethernet_wan, ethernet_lan, ethernet_saved_wan;
static NetLanReceive ethernet_receive;
static void* ethernet_context;
static int ethernet_changing, ethernet_callback, ethernet_polling;
static int ethernet_bridge;

static int port_text_equal(const char* a,const char* b) {
    while (*a && *a==*b) { a++; b++; } return *a==*b;
}
static void port_text(char* dst,const char* src,usize size) {
    usize i=0; while(src && src[i] && i+1<size) {dst[i]=src[i];i++;} dst[i]=0;
}
static void port_bind(u32 id) {
    struct EthernetPort* p=id?&ethernet_ports[id-1]:0;
    g_driver=p?p->driver:(struct NetDriverApi){0};
    g_udp_driver=p?p->udp:(struct NetUdpDriverApi){0};
    g_tcp_driver=p?p->tcp:(struct NetTcpDriverApi){0};
    g_route=p?p->route:(struct NetRouteApi){0};
    g_driver_bound=p!=0;
    if(g_tcp_driver.set_clock)g_tcp_driver.set_clock(transport_clock);
    if(g_tcp_driver.set_memory)g_tcp_driver.set_memory(kernel_api_mem_alloc,kernel_api_mem_free);
    (void)dns_sync();
}
static void port_receive(void* context,const u8* frame,u32 length,u32 now) {
    struct EthernetPort* p=context; (void)now;
    if(ethernet_changing || ethernet_callback || !ethernet_receive ||
       !((p->info.role==NET_PORT_LAN && (ethernet_lan&(1U<<(p->info.id-1))))||
         (ethernet_bridge && p->info.id==ethernet_wan)))return;
    if(!frame || length<14 || length>1514)return;
    ethernet_callback=1;
    ethernet_receive(ethernet_context,p->info.id,frame,length);
    ethernet_callback=0;
}
u32 net_ports_count(void) { return ethernet_count; }
u32 net_ports_wan(void) { return ethernet_wan; }
u32 net_ports_lan_mask(void) { return ethernet_lan; }
void net_ports_snapshot(struct NetPortsSnapshot* out) {
    if(out)*out=(struct NetPortsSnapshot){ethernet_count,ethernet_wan,ethernet_lan};
}
int net_port_info(u32 index,struct NetPortInfo* out) {
    if(!out || index>=ethernet_count)return NET_ROUTE_INVALID;
    struct EthernetPort* p=&ethernet_ports[index];
    *out=p->info;
    out->available=p->driver.is_ready?p->driver.is_ready():0;
    struct NetDebugInfo debug={0};
    if(p->driver.get_debug && !p->driver.get_debug(&debug))out->link_mbps=debug.link_mbps;
    return 0;
}
u32 net_ports_info(struct WifiRouterPort* out,u32 capacity) {
    if(!out)return ethernet_count;
    u32 count=ethernet_count<capacity?ethernet_count:capacity;
    for(u32 i=0;i<count;i++) {
        struct NetPortInfo info;net_port_info(i,&info);
        out[i]=(struct WifiRouterPort){.id=info.id,.role=info.role,.available=info.available,
            .raw_capable=!!(info.capabilities&NET_PORT_RAW_CAPABLE)};
        for(unsigned j=0;j<6;j++)out[i].mac[j]=info.mac[j];
        port_text(out[i].name,info.driver,sizeof(out[i].name));
    }
    return count;
}
int net_port_register(const char* path,const struct NetDriverApi* driver,
    const struct NetUdpDriverApi* udp,const struct NetTcpDriverApi* tcp,
    const struct NetRouteApi* route,const struct NetPortDriverApi* raw) {
    if(!path || !*path || !driver || !driver->get_mac || !driver->get_debug ||
       !driver->init || !driver->poll || !driver->is_ready)return NET_ROUTE_INVALID;
    if(ethernet_count>=NET_PORT_MAX || ethernet_context || tcp_active || http_active ||
       udp_count || wifi_handle || hotspot_handle || hotspot_wired_active)return NET_ROUTE_BUSY;
    struct NetDebugInfo debug={0};driver->get_debug(&debug);
    debug.driver[sizeof(debug.driver)-1]=0;
    /* Query name before probe: reopening a singleton must not reset its DMA. */
    for(u32 i=0;i<ethernet_count;i++)
        if(driver->init==ethernet_ports[i].driver.init ||
           port_text_equal(path,ethernet_ports[i].info.path) ||
           (debug.driver[0] && port_text_equal(debug.driver,ethernet_ports[i].info.driver)))
            return NET_ROUTE_BUSY;
    if(raw && (raw->version!=NET_PORT_DRIVER_VERSION || raw->size<sizeof(*raw) ||
        !raw->probe || !raw->set_mode || !raw->send))return NET_ROUTE_INVALID;
    if(!raw && ethernet_count)return NET_TRANSPORT_UNSUPPORTED;
    struct EthernetPort* p=&ethernet_ports[ethernet_count];
    *p=(struct EthernetPort){0};p->driver=*driver;
    if(udp && udp->version==1 && udp->size>=sizeof(*udp) && udp->udp_open && udp->udp_close &&
        udp->udp_send && udp->udp_recv)p->udp=*udp;
    if(tcp && tcp->version>=1 && tcp->version<=3 && tcp->size>=NET_TCP_DRIVER_V1_SIZE &&
       tcp->set_clock && tcp->start && tcp->poll && tcp->send && tcp->recv && tcp->close && tcp->drain) {
        usize n=tcp->version==1?NET_TCP_DRIVER_V1_SIZE:tcp->version==2?NET_TCP_DRIVER_V2_SIZE:
            tcp->size<sizeof(*tcp)?NET_TCP_DRIVER_V3_SIZE:sizeof(*tcp); /* older v3: no listen/accept */
        if(tcp->size<n)return NET_ROUTE_INVALID;
        for(usize i=0;i<n;i++)((u8*)&p->tcp)[i]=((const u8*)tcp)[i];
        p->tcp.set_clock(transport_clock);
        if(p->tcp.set_memory)p->tcp.set_memory(kernel_api_mem_alloc,kernel_api_mem_free);
    }
    if(route && route->version==NET_ROUTE_VERSION && route->size>=sizeof(*route) &&
       route->get_config && route->set_receive && route->unset_receive && route->send_ipv4)p->route=*route;
    if(raw){p->raw=*raw;int rc=raw->probe();if(rc)return rc;}
    else driver->init();
    if(!driver->is_ready())return NET_ROUTE_DOWN;
    driver->get_mac(p->info.mac);
    for(u32 i=0;i<ethernet_count;i++) {
        unsigned j=0;while(j<6 && p->info.mac[j]==ethernet_ports[i].info.mac[j])j++;
        if(j==6)return NET_ROUTE_INVALID;
    }
    driver->get_debug(&debug);
    p->info.id=ethernet_count+1;p->info.available=1;
    p->info.capabilities=raw?raw->capabilities:0;
    port_text(p->info.driver,debug.driver,sizeof(p->info.driver));
    port_text(p->info.path,path,sizeof(p->info.path));
    if(!ethernet_count) {
        if(raw){int rc=raw->set_mode(NET_PORT_WAN,0,0);if(rc)return rc;}
        p->info.role=NET_PORT_WAN;ethernet_wan=p->info.id;port_bind(ethernet_wan);
    }
    ethernet_count++;
    return (int)p->info.id;
}
static u32 port_auto_wan(u32 lan,u32 capabilities) {
    u32 selected=0,score=0;
    for(u32 i=0;i<ethernet_count;i++) {
        struct EthernetPort* p=&ethernet_ports[i];
        if((lan&(1U<<i))||!p->driver.is_ready()||
           (p->info.capabilities&capabilities)!=capabilities||
           (capabilities&&!p->route.get_config)||
           (p->info.role!=NET_PORT_WAN&&!p->raw.set_mode))continue;
        struct NetRouteConfig route={0};struct NetDebugInfo debug={0};
        u32 candidate=1U+(p->info.id==ethernet_wan?2U:0U);
        if(p->route.get_config&&!p->route.get_config(&route)&&route.ready)candidate+=8U;
        if(p->driver.get_debug&&!p->driver.get_debug(&debug)&&debug.link_mbps)candidate+=4U;
        if(candidate>score){score=candidate;selected=p->info.id;}
    }
    return selected;
}
int net_ports_validate(u32 wan,u32 lan) {
    if(wan==NET_PORT_AUTO)wan=port_auto_wan(lan,0);
    if(wan>ethernet_count || (lan&~((1U<<ethernet_count)-1U)) ||
       (wan && (lan&(1U<<(wan-1)))))return NET_ROUTE_INVALID;
    for(u32 i=0;i<ethernet_count;i++) {
        struct EthernetPort* p=&ethernet_ports[i];
        u32 mode=wan==i+1?NET_PORT_WAN:(lan&(1U<<i))?NET_PORT_LAN:NET_PORT_DISABLED;
        if(mode!=NET_PORT_DISABLED && !p->driver.is_ready())return NET_ROUTE_DOWN;
        if((mode!=p->info.role && !p->raw.set_mode) ||
           (mode==NET_PORT_LAN && !(p->info.capabilities&NET_PORT_RAW_CAPABLE)))
            return NET_TRANSPORT_UNSUPPORTED;
    }
    return 0;
}
static int ports_apply(u32 wan,u32 lan,NetLanReceive receive,void* context,int bridge) {
    int rc=net_ports_validate(wan,lan);if(rc)return rc;
    if(bridge&&(!wan||lan||!receive||!(ethernet_ports[wan-1].info.capabilities&NET_PORT_BRIDGE_CAPABLE)))return NET_TRANSPORT_UNSUPPORTED;
    if(ethernet_changing || ethernet_callback || ethernet_polling)return NET_ROUTE_BUSY;
    ethernet_changing=1;
    u32 i;
    for(i=0;i<ethernet_count;i++) {
        struct EthernetPort* p=&ethernet_ports[i];
        u32 mode=wan==i+1?(bridge?NET_PORT_BRIDGE:NET_PORT_WAN):(lan&(1U<<i))?NET_PORT_LAN:NET_PORT_DISABLED;
        u32 previous=ethernet_bridge&&ethernet_wan==i+1?NET_PORT_BRIDGE:p->info.role;
        if(mode==previous)continue;
        int raw=mode==NET_PORT_LAN||mode==NET_PORT_BRIDGE;
        rc=p->raw.set_mode(mode,raw?port_receive:0,raw?p:0);
        if(rc)break;
    }
    if(rc) {
        while(i) {
            struct EthernetPort* p=&ethernet_ports[--i];
            u32 mode=ethernet_bridge&&ethernet_wan==p->info.id?NET_PORT_BRIDGE:p->info.role;
            int raw=mode==NET_PORT_LAN||mode==NET_PORT_BRIDGE;
            if(p->raw.set_mode)(void)p->raw.set_mode(mode,raw?port_receive:0,raw?p:0);
        }
        ethernet_changing=0;return rc;
    }
    ethernet_receive=receive;ethernet_context=context;ethernet_wan=wan;ethernet_lan=lan;
    ethernet_bridge=bridge;
    for(i=0;i<ethernet_count;i++)ethernet_ports[i].info.role=
        wan==i+1?NET_PORT_WAN:(lan&(1U<<i))?NET_PORT_LAN:NET_PORT_DISABLED;
    port_bind(wan);ethernet_changing=0;return 0;
}
int net_ports_configure(u32 wan,u32 lan,NetLanReceive receive,void* context) {
    if(!context || (lan && !receive))return NET_ROUTE_INVALID;
    if(tcp_active || http_active || udp_count || wifi_handle || wifi_busy || hotspot_handle ||
       hotspot_wired_active || ethernet_context)return NET_ROUTE_BUSY;
    if(wan==NET_PORT_AUTO)wan=port_auto_wan(lan,0);
    u32 previous=ethernet_wan;
    int rc=ports_apply(wan,lan,receive,context,0);
    if(!rc)ethernet_saved_wan=previous;
    return rc;
}
int net_ports_configure_bridge(u32 wan,NetLanReceive receive,void* context) {
    if(!context||!receive)return NET_ROUTE_INVALID;
    if(tcp_active||http_active||udp_count||wifi_handle||wifi_busy||hotspot_handle||
       hotspot_wired_active||ethernet_context)return NET_ROUTE_BUSY;
    if(wan==NET_PORT_AUTO)wan=port_auto_wan(0,NET_PORT_BRIDGE_CAPABLE);
    u32 previous=ethernet_wan;
    int rc=ports_apply(wan,0,receive,context,1);
    if(!rc)ethernet_saved_wan=previous;
    return rc;
}
int net_ports_release(void* context) {
    if(!ethernet_context)return 0;
    if(!context || ethernet_context!=context)return NET_ROUTE_INVALID;
    if(tcp_active || http_active || udp_count || wifi_handle)return NET_ROUTE_BUSY;
    u32 wan=ethernet_saved_wan;
    if(wan && !ethernet_ports[wan-1].driver.is_ready())wan=0;
    return ports_apply(wan,0,0,0,0);
}
int net_port_send(u32 id,const u8* frame,u32 length) {
    if(!id || id>ethernet_count || !frame || length<14 || length>1514)return NET_ROUTE_INVALID;
    struct EthernetPort* p=&ethernet_ports[id-1];
    if(ethernet_changing || (p->info.role!=NET_PORT_LAN && !(ethernet_bridge&&id==ethernet_wan)) || !p->raw.send)return NET_ROUTE_DOWN;
    return p->raw.send(frame,length);
}
int net_ports_send(u32 id,const u8* frame,u32 length) {return net_port_send(id,frame,length);}
void net_ports_poll(void) {
    static u32 cursor;
    if(ethernet_changing || ethernet_callback || ethernet_polling)return;
    ethernet_polling=1;
    u32 started=transport_clock();
    for(u32 turn=0;turn<ethernet_count;turn++) {
        if(turn && (u32)(transport_clock()-started)>=10U)break;
        u32 i=cursor++%ethernet_count;
        if(ethernet_ports[i].info.role!=NET_PORT_WAN||ethernet_bridge)ethernet_ports[i].driver.poll();
    }
    ethernet_polling=0;
}
static struct EthernetPort* port_of(const char* path) {
    for(u32 i=0;i<ethernet_count;i++)if(port_text_equal(path,ethernet_ports[i].info.path))return &ethernet_ports[i];
    return 0;
}
int net_has_driver(const char* path) {return port_of(path)!=0;}
static int net_restart(const char* path,int (*shutdown)(void),int start,char* status,usize size) {
    struct EthernetPort* p=port_of(path);
    if(!p)return DRIVER_NOT_LOADED;
    if(ethernet_changing || ethernet_callback || ethernet_polling || ethernet_context || http_active ||
       wifi_handle || wifi_busy || hotspot_handle || hotspot_wired_active)return DRIVER_BUSY;
    ethernet_changing=1;
    int wan=p->info.id==ethernet_wan;
    if(wan) {
        /* The driver forgets its sockets. TCP socket numbers are never used
           twice, UDP ones only after a long time: forget those here. */
        tcp_detach_listeners();
        for(unsigned i=0;i<UDP_HANDLE_HASH;i++)for(struct UdpHandle* u=udp_handles[i];u;u=u->next)u->driver_socket=0;
    }
    (void)shutdown();
    p->off=!start;
    if(start)p->driver.init();
    ethernet_changing=0;
    if(!start){port_text(status,"",size);return 0;}
    if(wan)(void)dns_sync();
    struct NetDebugInfo debug={0};
    (void)p->driver.get_debug(&debug);debug.device_status[sizeof(debug.device_status)-1]=0;
    port_text(status,debug.device_status,size);
    return p->driver.is_ready()?0:DRIVER_NOT_STARTED;
}
int net_reset_driver(const char* path,int (*shutdown)(void),char* status,usize size) {
    return net_restart(path,shutdown,1,status,size);
}
int net_switch_driver(const char* path,int (*shutdown)(void),int disable,char* status,usize size) {
    return net_restart(path,shutdown,!disable,status,size);
}
