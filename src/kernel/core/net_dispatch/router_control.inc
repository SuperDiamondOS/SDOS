static int hotspot_router_config_valid(const struct WifiRouterConfig* c){
    if(!c||c->size!=sizeof(*c)||c->mode>WIFI_ROUTER_ROUTER||c->wifi_enabled>1||
       (c->flags&~(WIFI_ROUTER_SETUP_ONLY|WIFI_ROUTER_MANAGED|WIFI_ROUTER_GUEST))||
       (c->lan_ports&~((1U<<WIFI_ROUTER_MAX_PORTS)-1U)))return 0;
    if((c->flags&WIFI_ROUTER_GUEST)&&(c->mode!=WIFI_ROUTER_ROUTER||!c->wifi_enabled))return 0;
    if(c->mode==WIFI_ROUTER_NODE&&(!c->wifi_enabled||c->lan_ports||
       (!c->wan_port&&!(c->flags&WIFI_ROUTER_MANAGED))))return 0;
    if(!c->wifi_enabled&&!c->lan_ports)return 0;
    for(u32 i=0;i<sizeof(c->reserved);i++)if(c->reserved[i])return 0;
    const u8* ip=c->address;
    if(!(ip[0]|ip[1]|ip[2]|ip[3]))return 1;
    int private_ip=ip[0]==10||(ip[0]==172&&ip[1]>=16&&ip[1]<=31)||(ip[0]==192&&ip[1]==168);
    return private_ip&&ip[3]&&ip[3]!=255&&(ip[3]<100||ip[3]>=100+HOTSPOT_MAX_CLIENTS);
}
static int hotspot_wired_start(void){
    if(hotspot_handle||hotspot_wired_active||wifi_handle||hotspot_router)return WIFI_HOTSPOT_BUSY;
    if(hotspot_config.mode!=WIFI_ROUTER_ROUTER||hotspot_config.wifi_enabled||!hotspot_config.lan_ports)return WIFI_HOTSPOT_INVALID;
    int rc=hotspot_claim_ports();if(rc)return rc;
    hotspot_zero(&hotspot_last,sizeof(hotspot_last));
    hotspot_zero(&hotspot_route_stats,sizeof(hotspot_route_stats));hotspot_route_busy=0;
    u32 count=net_ports_info(hotspot_port_info,WIFI_ROUTER_MAX_PORTS);
    for(u32 i=0;i<count&&i<WIFI_ROUTER_MAX_PORTS;i++){
        const struct WifiRouterPort* p=&hotspot_port_info[i];
        if(!p->id||p->id>WIFI_ROUTER_MAX_PORTS||!(hotspot_config.lan_ports&(1U<<(p->id-1))))continue;
        for(u32 j=0;j<6;j++)hotspot_last.mac[j]=p->mac[j];
        break;
    }
    if(!hotspot_mac_valid(hotspot_last.mac)){rc=WIFI_HOTSPOT_UNSUPPORTED;goto failed;}
    rc=hotspot_module();if(rc)goto failed;
    hotspot_router=kernel_api_mem_alloc(sizeof(*hotspot_router));
    if(!hotspot_router){rc=-3;goto failed;}
    struct NetRouteConfig uplink={0};
    if(g_route.get_config&&g_route.get_config(&uplink))uplink=(struct NetRouteConfig){0};
    hotspot_router_reset(hotspot_router);rc=hotspot_router_start(&uplink);if(rc)goto failed;
    if(g_route.set_receive){rc=g_route.set_receive(hotspot_incoming,hotspot_router);if(rc)goto failed;hotspot_hook=1;}
    hotspot_wired_active=1;hotspot_last.active=1;hotspot_refresh=transport_clock();
    hotspot_message(uplink.ready?"Isolated router active":"LAN active; no internet uplink",0);
    hotspot_merge_router_status(1);return 0;
failed:
    if(hotspot_hook){(void)g_route.unset_receive(hotspot_router);hotspot_hook=0;}
    if(hotspot_router){hotspot_router_reset(hotspot_router);kernel_api_mem_free(hotspot_router);hotspot_router=0;}
    (void)hotspot_release_ports();hotspot_message("Ethernet router could not start",rc);return rc;
}
static int hotspot_router_control(u32 op,const void* request,void* output,usize size){
    if(op!=WIFI_ROUTER_BLOCK&&op!=WIFI_ROUTER_RESERVATIONS&&(!output||size<sizeof(struct WifiRouterStatus)))return WIFI_HOTSPOT_INVALID;
    if(op==WIFI_ROUTER_STATUS){
        if(!hotspot_busy){hotspot_busy=1;(void)hotspot_fill_status(1);hotspot_busy=0;}
        hotspot_router_snapshot(output);return 0;
    }
    u32 uid=0,groups=0;
    if(!users_identity(&uid,&groups)||!(groups&1U))return WIFI_HOTSPOT_PERMISSION;
    if(!hotspot_owner_allowed())return WIFI_HOTSPOT_PERMISSION;
    if(hotspot_busy||wifi_busy)return WIFI_HOTSPOT_BUSY;
    int rc=WIFI_HOTSPOT_INVALID;
    if(op==WIFI_ROUTER_CONFIGURE){
        if(hotspot_handle||hotspot_wired_active||hotspot_router)return WIFI_HOTSPOT_BUSY;
        const struct WifiRouterConfig* c=request;
        if(!hotspot_router_config_valid(c))return WIFI_HOTSPOT_INVALID;
        int owner=task_current();
        if((c->flags&WIFI_ROUTER_MANAGED)&&owner<0)return WIFI_HOTSPOT_PERMISSION;
        rc=net_ports_validate(c->wan_port,c->lan_ports);
        if(!rc){
            hotspot_config=*c;hotspot_configured=1;
            hotspot_zero(&hotspot_reservations,sizeof(hotspot_reservations));
            hotspot_zero(hotspot_devices,sizeof(hotspot_devices));
            hotspot_zero(hotspot_blocked,sizeof(hotspot_blocked));
            hotspot_owner=(c->flags&WIFI_ROUTER_MANAGED)?owner:-1;
            hotspot_owner_generation=(c->flags&WIFI_ROUTER_MANAGED)?owner_generation(owner):0;
            if(!(c->address[0]|c->address[1]|c->address[2]|c->address[3])){
                hotspot_config.address[0]=192;hotspot_config.address[1]=168;
                hotspot_config.address[2]=(u8)(c->mode==WIFI_ROUTER_ROUTER?8:137);hotspot_config.address[3]=1;
            }
            hotspot_message("Router configuration selected; start to apply",0);
        }
    }else if(op==WIFI_ROUTER_START){
        if(!hotspot_configured)return WIFI_HOTSPOT_INVALID;
        if(hotspot_config.wifi_enabled){
            /* Keep the large radio report off the kernel stack. */
            rc=hotspot_control(WIFI_HOTSPOT_ENABLE,request,&hotspot_sample,sizeof(hotspot_sample));
        }else{
            hotspot_busy=1;rc=hotspot_wired_start();hotspot_busy=0;
        }
    }else if(op==WIFI_ROUTER_SETUP_GUARD){
        const u32* setup_only=request;
        if(!setup_only||*setup_only>1U)return WIFI_HOTSPOT_INVALID;
        if(!hotspot_configured&&!hotspot_router)return WIFI_HOTSPOT_NOT_RUNNING;
        /* Finishing NODE setup requires a radio restart so clients discard
           isolated DHCP leases and rejoin the real upstream LAN. */
        if(!*setup_only&&hotspot_configured&&hotspot_router&&hotspot_config.mode==WIFI_ROUTER_NODE&&!hotspot_bridge_active)
            return WIFI_HOTSPOT_BUSY;
        hotspot_busy=1;
        rc=0;
        if(hotspot_router){
            /* Refresh before opening the gate; a cached pre-outage uplink
               must not allow setup completion to resume stale NAT. */
            if(!*setup_only){
                struct NetRouteConfig uplink={0};
                if(!g_route.get_config||g_route.get_config(&uplink)||!uplink.ready){
                    uplink=(struct NetRouteConfig){0};
                    if(hotspot_config.mode!=WIFI_ROUTER_ROUTER&&!(hotspot_config.flags&WIFI_ROUTER_MANAGED))rc=WIFI_HOTSPOT_NO_UPLINK;
                }
                if(!rc){
                    rc=hotspot_router_reconfigure(hotspot_router,&uplink,transport_clock());
                    if(!rc)hotspot_uplink=uplink;
                }
            }
            if(!rc)rc=hotspot_router_set_setup_only(hotspot_router,*setup_only,transport_clock());
        }
        if(!rc){
            hotspot_config.flags=(u8)((hotspot_config.flags&~WIFI_ROUTER_SETUP_ONLY)|(*setup_only?WIFI_ROUTER_SETUP_ONLY:0));
            hotspot_message(*setup_only?"Setup only; internet forwarding blocked":"Setup guard disabled",0);
            hotspot_merge_router_status(1);
        }
        hotspot_last.error=rc;hotspot_router_snapshot(output);hotspot_busy=0;return rc;
    }else if(op==WIFI_ROUTER_RESERVATIONS){
        const struct WifiRouterReservations* table=request;
        if(!table||table->size!=sizeof(*table)||table->count>WIFI_ROUTER_MAX_CLIENTS||!hotspot_configured)return WIFI_HOTSPOT_INVALID;
        /* Empty replacement is allowed in NODE so applications can clear old
           local policy; a bridge never allocates or reserves upstream IPs. */
        if(hotspot_config.mode!=WIFI_ROUTER_ROUTER&&table->count)return WIFI_HOTSPOT_INVALID;
        rc=hotspot_module();if(rc)return rc;
        rc=hotspot_router_validate_reservations(hotspot_config.address,table->entries,table->count);
        if(rc)return rc;
        hotspot_busy=1;
        if(hotspot_router&&hotspot_config.mode==WIFI_ROUTER_ROUTER)
            rc=hotspot_router_set_reservations(hotspot_router,table->entries,table->count);
        if(!rc){
            hotspot_zero(&hotspot_reservations,sizeof(hotspot_reservations));hotspot_reservations.size=sizeof(hotspot_reservations);
            hotspot_reservations.count=table->count;
            for(u32 i=0;i<table->count;i++)hotspot_reservations.entries[i]=table->entries[i];
        }
        hotspot_busy=0;return rc;
    }else if(op==WIFI_ROUTER_BLOCK){
        const struct WifiRouterBlock* b=request;
        if(!b||b->size!=sizeof(*b)||b->blocked>1||!hotspot_mac_valid(b->mac)||b->reserved[0]||b->reserved[1])return WIFI_HOTSPOT_INVALID;
        int index=-1,empty=-1;
        for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS;i++){
            if(hotspot_same(b->mac,hotspot_blocked[i],6))index=(int)i;
            if(!hotspot_mac_valid(hotspot_blocked[i])&&empty<0)empty=(int)i;
        }
        if(b->blocked&&index<0){if(empty<0)return WIFI_VDEV_LIMIT;index=empty;}
        if(index>=0){
            for(u32 j=0;j<6;j++)hotspot_blocked[index][j]=b->blocked?b->mac[j]:0;
            if(b->blocked&&hotspot_router)hotspot_router_forget_client(hotspot_router,b->mac);
        }
        return 0;
    }
    hotspot_last.error=rc;hotspot_router_snapshot(output);return rc;
}
