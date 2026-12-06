/* Kernel-owned LAN policy. Application exit cannot leave callbacks into app
   code; only copied packets cross the WIFI.LIB virtual-device interface. */
static int hotspot_wired_active,hotspot_ports_claimed,hotspot_configured,hotspot_lan_polling;
static int hotspot_bridge_active;
static struct WifiRouterConfig hotspot_config={sizeof(struct WifiRouterConfig),WIFI_ROUTER_NODE,WIFI_ROUTER_AUTO_PORT,0,1,{192,168,137,1},0,{0}};
static int hotspot_owner=-1;
static u32 hotspot_owner_generation;
static int hotspot_owner_allowed(void){
    if(!(hotspot_config.flags&WIFI_ROUTER_MANAGED))return 1;
    int owner=task_current();
    return owner>=0&&owner==hotspot_owner&&owner_generation(owner)==hotspot_owner_generation;
}
static void hotspot_owner_clear(void){
    hotspot_config.flags&=(u8)~WIFI_ROUTER_MANAGED;
    hotspot_owner=-1;hotspot_owner_generation=0;
}
static struct WifiRouterClient hotspot_lan[WIFI_ROUTER_MAX_CLIENTS];
static u8 hotspot_blocked[WIFI_ROUTER_MAX_CLIENTS][6];
static struct WifiRouterReservations hotspot_reservations;
static struct WifiRouterPort hotspot_port_info[WIFI_ROUTER_MAX_PORTS];
static int hotspot_mac_valid(const u8* m){return !(m[0]&1U)&&(m[0]|m[1]|m[2]|m[3]|m[4]|m[5]);}
static int hotspot_is_blocked(const u8* mac){
    if(hotspot_configured&&hotspot_config.mode==WIFI_ROUTER_NODE)return 0;
    for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS;i++)if(hotspot_mac_valid(hotspot_blocked[i])&&hotspot_same(mac,hotspot_blocked[i],6))return 1;
    return 0;
}
static int hotspot_lan_index(const u8* mac){
    for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS;i++)if(hotspot_lan[i].port&&hotspot_same(mac,hotspot_lan[i].mac,6))return (int)i;
    return -1;
}
static int hotspot_guest_client(const u8* mac){
    return hotspot_lan_index(mac)<0;
}
static int hotspot_radio_client(const u8* mac){
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(hotspot_last.stations[i].authorized&&
        hotspot_same(mac,hotspot_last.stations[i].mac,6))return 1;
    return 0;
}
static void hotspot_lan_receive(void* context,u32 port,const u8* frame,u32 length){
    if(hotspot_bridge_active){
        if(context!=&hotspot_config||!hotspot_router||!hotspot_last.active||hotspot_quarantined||
           port!=net_ports_wan()||(hotspot_busy&&!hotspot_lan_polling)||!frame||length<14||length>1514)return;
        int owned=hotspot_busy;hotspot_busy=1;
        hotspot_router_bridge_upstream(hotspot_router,frame,length,transport_clock());
        hotspot_busy=owned;return;
    }
    if(context!=&hotspot_config||!hotspot_router||!hotspot_last.active||hotspot_quarantined||
       !port||port>WIFI_ROUTER_MAX_PORTS||!(hotspot_config.lan_ports&(1U<<(port-1U)))||
       !frame||length<14||length>1514||!hotspot_mac_valid(frame+6)||
       hotspot_is_blocked(frame+6)||hotspot_radio_client(frame+6)||
       (hotspot_busy&&!hotspot_lan_polling))return;
    int owned=hotspot_busy;hotspot_busy=1;
    int index=hotspot_lan_index(frame+6);
    if(index>=0&&hotspot_lan[index].port!=port)goto done;
    if(index<0){
        for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS;i++)if(!hotspot_lan[i].port){index=(int)i;break;}
        if(index<0)goto done;
        /* An offline station may reappear on Ethernet. Never transfer its
           guest lease, NAT mappings or queued portal replies to a wired MAC. */
        if(hotspot_config.flags&WIFI_ROUTER_GUEST)hotspot_router_forget_client(hotspot_router,frame+6);
        hotspot_lan[index].port=port;
        for(u32 i=0;i<6;i++)hotspot_lan[index].mac[i]=frame[6+i];
    }
    hotspot_lan[index].last_seen_ms=transport_clock();hotspot_lan[index].rx_packets++;
    hotspot_router_receive(hotspot_router,frame,length);
done:
    hotspot_busy=owned;
}
static int hotspot_claim_ports(void){
    int bridge=hotspot_configured&&hotspot_config.mode==WIFI_ROUTER_NODE&&!(hotspot_config.flags&WIFI_ROUTER_SETUP_ONLY);
    if(!hotspot_configured&&!bridge)return 0;
    int rc=bridge?net_ports_configure_bridge(hotspot_config.wan_port,hotspot_lan_receive,&hotspot_config):
        net_ports_configure(hotspot_config.wan_port,hotspot_config.lan_ports,hotspot_lan_receive,&hotspot_config);
    if(!rc){hotspot_ports_claimed=1;hotspot_bridge_active=bridge;}
    return rc;
}
static int hotspot_release_ports(void){
    if(!hotspot_ports_claimed)return 0;
    int rc=net_ports_release(&hotspot_config);
    if(!rc){hotspot_ports_claimed=0;hotspot_bridge_active=0;hotspot_zero(hotspot_lan,sizeof(hotspot_lan));}
    return rc;
}
static void hotspot_router_snapshot(struct WifiRouterStatus* out){
    hotspot_zero(out,sizeof(*out));out->size=sizeof(*out);out->config=hotspot_config;
    if(hotspot_bridge_active)for(u32 i=0;i<4;i++)out->config.address[i]=hotspot_uplink.ready?hotspot_uplink.ip[i]:0;
    out->active=hotspot_last.active;out->uplink_ready=hotspot_uplink.ready;out->error=hotspot_last.error;
    for(u32 i=0;i<sizeof(out->stage);i++)out->stage[i]=hotspot_last.stage[i];
    if(hotspot_bridge_active&&hotspot_last.active){
        const char* stage=(hotspot_config.flags&WIFI_ROUTER_SETUP_ONLY)?"NODE setup guard active; bridge forwarding blocked":
            hotspot_uplink.ready?"NODE bridge active; clients use upstream LAN DHCP":
            "NODE bridge active; waiting for management IP from Ethernet DHCP";
        u32 n=0;for(;stage[n]&&n+1<sizeof(out->stage);n++)out->stage[n]=stage[n];out->stage[n]=0;
    }
    out->port_count=net_ports_info(out->ports,WIFI_ROUTER_MAX_PORTS);
    if(out->port_count>WIFI_ROUTER_MAX_PORTS)out->port_count=WIFI_ROUTER_MAX_PORTS;
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS&&out->client_count<WIFI_ROUTER_MAX_CLIENTS;i++){
        const struct WifiHotspotClient* s=&hotspot_last.stations[i];if(!s->associated)continue;
        struct WifiRouterClient* c=&out->clients[out->client_count++];
        for(u32 j=0;j<6;j++)c->mac[j]=s->mac[j];
        for(u32 j=0;j<4;j++)c->address[j]=s->address[j];
        c->blocked=(u32)hotspot_is_blocked(s->mac);c->rx_packets=s->rx_packets;c->tx_packets=s->tx_packets;
        c->last_seen_ms=transport_clock();
    }
    for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS&&out->client_count<WIFI_ROUTER_MAX_CLIENTS;i++)if(hotspot_lan[i].port){
        struct WifiRouterClient* c=&out->clients[out->client_count++];*c=hotspot_lan[i];
        c->blocked=(u32)hotspot_is_blocked(c->mac);
        if(hotspot_router)(void)hotspot_router_client_ip(hotspot_router,c->mac,c->address);
    }
}
