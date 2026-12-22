/* The CLI owns no persistent state. Keep both radio code and routing state
   alive until verified DMA shutdown, including after the requesting task exits. */
#include "wifi_router.h"
static int hotspot_handle,hotspot_busy,hotspot_hook,hotspot_quarantined;
static struct WifiHotspotDriverApi hotspot_driver;
static struct WifiHotspotStatus hotspot_last;
/* Serialized by hotspot_busy; keep large ABI records off the kernel stack. */
static struct WifiHotspotStatus hotspot_sample;
static struct HotspotRouterStatus hotspot_route_stats;
static u8 hotspot_frame[1514],hotspot_clients[128];
static struct HotspotRouter* hotspot_router;
static struct NetRouteConfig hotspot_uplink;
static u32 hotspot_refresh,hotspot_route_busy;
#define HOTSPOT_RECEIVE_BUDGET 64U
#define HOTSPOT_RECEIVE_SLICE_MS 2U
static void hotspot_zero(void* data,usize size){u8* p=data;while(size--)*p++=0;}
static void hotspot_message(const char* s,int error){
    usize i=0;while(s[i]&&i+1<sizeof(hotspot_last.stage)){hotspot_last.stage[i]=s[i];i++;}
    hotspot_last.stage[i]=0;hotspot_last.error=error;hotspot_last.size=sizeof(hotspot_last);
}
/* The packet router is a kernel module, loaded when a hotspot first needs it. */
extern int kernel_module_load(const char* name,void (*print)(const char*)) __attribute__((weak));
static int hotspot_module(void){
    if(!kernel_module_load||!kernel_module_load("ROUTER",0))return 0;
    hotspot_message("/SDOS/MODULES/ROUTER.LIB is missing or belongs to another kernel build",WIFI_HOTSPOT_UNSUPPORTED);
    return WIFI_HOTSPOT_UNSUPPORTED;
}
static int hotspot_same(const u8* a,const u8* b,usize n){while(n--)if(*a++!=*b++)return 0;return 1;}
#include "router_ports.inc"
#include "router_devices.inc"
#include "hotspot_virtual.inc"
static int hotspot_up_send(void* context,const u8* p,u32 n){
    (void)context;if(hotspot_config.flags&WIFI_ROUTER_SETUP_ONLY)return NET_ROUTE_DOWN;
    if(hotspot_bridge_active)return net_ports_send(net_ports_wan(),p,n);
    if(!hotspot_uplink.ready)return NET_ROUTE_AGAIN;
    int rc=g_route.send_ipv4?g_route.send_ipv4(p,n):NET_ROUTE_DOWN;
    if(rc==NET_ROUTE_AGAIN)hotspot_route_busy++;
    return rc;
}
static int hotspot_down_send(void* context,const u8* p,u32 n){
    (void)context;if(!p||n<14||hotspot_is_blocked(p))return NET_ROUTE_DOWN;
    /* Guest mode has no raw bridge/fanout escape hatch. DHCP's IPv4 broadcast
       replies are already Ethernet-unicast to the requesting station. */
    if((hotspot_config.flags&WIFI_ROUTER_GUEST)&&
       (!hotspot_mac_valid(p)||!hotspot_same(p+6,hotspot_last.mac,6)||
        (p[12]!=8||(p[13]!=0&&p[13]!=6))))return NET_ROUTE_DOWN;
    if(hotspot_bridge_active&&!hotspot_radio_client(p))return net_ports_send(net_ports_wan(),p,n);
    int index=hotspot_lan_index(p);
    if(index>=0){int rc=net_ports_send(hotspot_lan[index].port,p,n);if(!rc)hotspot_lan[index].tx_packets++;return rc;}
    return hotspot_driver.send?hotspot_driver.send(p,n):NET_ROUTE_DOWN;
}
static int hotspot_incoming(void* context,const u8* p,u32 n,u32 now){
    if(hotspot_bridge_active||(!hotspot_handle&&!hotspot_wired_active)||hotspot_busy||!hotspot_last.active||!hotspot_last.uplink_ready)return 0;
    return hotspot_router_upstream(context,p,n,now);
}
static int hotspot_router_start(const struct NetRouteConfig* config){
    struct HotspotRouterConfig r={0};r.uplink=*config;
    for(int i=0;i<4;i++)r.lan_address[i]=hotspot_config.address[i];
    r.isolate_upstream=hotspot_config.mode==WIFI_ROUTER_ROUTER;
    r.setup_only=!!(hotspot_config.flags&WIFI_ROUTER_SETUP_ONLY);
    r.allow_offline=!!(hotspot_config.flags&WIFI_ROUTER_MANAGED);
    r.bridge_mode=(u32)hotspot_bridge_active;
    if(hotspot_config.flags&WIFI_ROUTER_GUEST)r.guest_client=hotspot_guest_client;
    if(r.bridge_mode)r.allow_offline=1;
    for(int i=0;i<6;i++)r.mac[i]=r.bridge_mode?config->mac[i]:hotspot_last.mac[i];
    r.send_upstream=hotspot_up_send;r.send_downstream=hotspot_down_send;
    int rc=hotspot_router_init(hotspot_router,&r,transport_clock());
    if(!rc&&hotspot_config.mode==WIFI_ROUTER_ROUTER&&hotspot_reservations.count)
        rc=hotspot_router_set_reservations(hotspot_router,hotspot_reservations.entries,hotspot_reservations.count);
    if(!rc)rc=hotspot_device_apply();
    if(!rc)hotspot_uplink=*config;
    return rc;
}
static u32 hotspot_client_hash(const struct WifiHotspotClient* client){
    u32 hash=client->session_id;
    for(u32 i=0;i<6;i++)hash=(hash*33U)^client->mac[i];
    return hash&127U;
}
static int hotspot_same_client(const struct WifiHotspotClient* a,const struct WifiHotspotClient* b){
    return b->authorized&&a->session_id==b->session_id&&hotspot_same(a->mac,b->mac,6);
}
static void hotspot_index_clients(void){
    hotspot_zero(hotspot_clients,sizeof(hotspot_clients));
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(hotspot_sample.stations[i].authorized){
        u32 slot=hotspot_client_hash(&hotspot_sample.stations[i]);
        while(hotspot_clients[slot])slot=(slot+1U)&127U;
        hotspot_clients[slot]=(u8)(i+1U);
    }
}
static int hotspot_client_live(const struct WifiHotspotClient* client){
    u32 slot=hotspot_client_hash(client);
    for(u32 i=0;i<128U&&hotspot_clients[slot];i++,slot=(slot+1U)&127U)
        if(hotspot_same_client(client,&hotspot_sample.stations[hotspot_clients[slot]-1U]))return 1;
    return 0;
}
static void hotspot_merge_router_status(int details){
    if(!hotspot_router)return;
    /* NAT/lease enumeration and per-client IP lookups are report work, not
       required on every hot-path poll. A busy STATUS caller sees the cache. */
    if(details)hotspot_router_status(hotspot_router,&hotspot_route_stats);
    const struct HotspotRouterStatus* r=&hotspot_route_stats;
    for(int i=0;i<4;i++){hotspot_last.address[i]=r->ip[i];hotspot_last.netmask[i]=r->subnet[i];hotspot_last.uplink_address[i]=hotspot_uplink.ip[i];}
    hotspot_last.uplink_ready=hotspot_uplink.ready;
    hotspot_last.router_dropped_malformed=r->dropped_malformed;
    hotspot_last.router_dropped_policy=r->dropped_policy;
    hotspot_last.router_dropped_full=r->dropped_full;
    hotspot_last.router_dropped_expired=r->dropped_expired;
    hotspot_last.router_tx_errors=r->tx_errors;
    hotspot_last.router_tx_busy=hotspot_route_busy;
    hotspot_last.router_pending=r->pending+r->downstream_pending;
    hotspot_last.router_downstream_pending=r->downstream_pending;
    hotspot_last.router_downstream_busy=r->downstream_backpressure;
    hotspot_last.router_downstream_retries=r->downstream_retries;
    hotspot_last.router_downstream_expired=r->downstream_expired;
    hotspot_last.router_downstream_full=r->downstream_full;
    hotspot_last.dropped=hotspot_last.driver_dropped+r->dropped_malformed+r->dropped_policy+r->dropped_full+r->dropped_expired;
    if(details)for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(hotspot_last.stations[i].authorized)
        (void)hotspot_router_client_ip(hotspot_router,hotspot_last.stations[i].mac,hotspot_last.stations[i].address);
}
static int hotspot_fill_status(int details){
    if(hotspot_wired_active&&!hotspot_handle){hotspot_merge_router_status(details);return 0;}
    if(!hotspot_handle||hotspot_quarantined||!hotspot_driver.status)return 0;
    hotspot_zero(&hotspot_sample,sizeof(hotspot_sample));
    int rc=hotspot_driver.status(&hotspot_sample,sizeof(hotspot_sample));
    if(rc||hotspot_sample.size!=sizeof(hotspot_sample)){
        if(hotspot_sample.size!=sizeof(hotspot_sample)&&(hotspot_sample.size||!rc))rc=WIFI_HOTSPOT_ABI_MISMATCH;
        hotspot_quarantined=1;hotspot_last.active=0;
        hotspot_message("Wi-Fi driver status invalid/unavailable; disable hotspot before retrying",rc);
        return rc;
    }
    /* Stable slots take one comparison each. Only build a bounded hash index
       when a slot moved or reauthenticated; never scan every pair of slots. */
    int indexed=0;
    if(hotspot_router)for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++){
        const struct WifiHotspotClient* old=&hotspot_last.stations[i];
        if(!old->authorized||hotspot_same_client(old,&hotspot_sample.stations[i]))continue;
        if(!indexed){hotspot_index_clients();indexed=1;}
        if(!hotspot_client_live(old))hotspot_router_forget_client(hotspot_router,old->mac);
    }
    hotspot_last=hotspot_sample;
    hotspot_last.driver_dropped=hotspot_sample.dropped;
    if(hotspot_bridge_active&&hotspot_router)for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)
        if(hotspot_last.stations[i].authorized&&!hotspot_is_blocked(hotspot_last.stations[i].mac))
            hotspot_router_bridge_station(hotspot_router,hotspot_last.stations[i].mac,transport_clock());
    hotspot_merge_router_status(details);
    return 0;
}
static void hotspot_poll(void){
    if((!hotspot_handle&&!hotspot_wired_active)||hotspot_busy||hotspot_quarantined||!hotspot_router)return;
    hotspot_busy=1;hotspot_virtual_reap();if(hotspot_driver.poll)hotspot_driver.poll();
    if(hotspot_fill_status(0)){hotspot_busy=0;return;}
    u32 now=transport_clock();
    if((u32)(now-hotspot_refresh)>=1000){
        hotspot_device_sample_clock();
        hotspot_refresh=now;struct NetRouteConfig config={0};
        if(!g_route.get_config||g_route.get_config(&config)||!config.ready){
            hotspot_uplink=(struct NetRouteConfig){0};hotspot_last.uplink_ready=0;
            if(hotspot_bridge_active||hotspot_config.mode==WIFI_ROUTER_ROUTER||(hotspot_config.flags&(WIFI_ROUTER_SETUP_ONLY|WIFI_ROUTER_MANAGED)))
                (void)hotspot_router_reconfigure(hotspot_router,&hotspot_uplink,now);
        }
        else if(!hotspot_uplink.ready||!hotspot_same(config.ip,hotspot_uplink.ip,4)||
                !hotspot_same(config.gateway,hotspot_uplink.gateway,4)||!hotspot_same(config.dns,hotspot_uplink.dns,4)||
                !hotspot_same(config.subnet,hotspot_uplink.subnet,4)||config.mtu!=hotspot_uplink.mtu||
                !hotspot_same(config.mac,hotspot_uplink.mac,6)){
            if(hotspot_router_reconfigure(hotspot_router,&config,now)){
                hotspot_uplink=(struct NetRouteConfig){0};hotspot_last.uplink_ready=0;
                if(hotspot_config.flags&WIFI_ROUTER_MANAGED)
                    (void)hotspot_router_reconfigure(hotspot_router,&hotspot_uplink,now);
            }
            else hotspot_uplink=config;
        }
        hotspot_last.uplink_ready=hotspot_uplink.ready;
    }
    if(hotspot_last.active){
        hotspot_router_poll(hotspot_router,now);
        hotspot_lan_polling=1;net_ports_poll();hotspot_lan_polling=0;
        /* Receive callbacks stamp clients during the poll. Age against a fresh
           clock, not an earlier tick that would underflow unsigned elapsed time. */
        now=transport_clock();
        for(u32 i=0;i<WIFI_ROUTER_MAX_CLIENTS;i++)if(hotspot_lan[i].port&&
            (u32)(now-hotspot_lan[i].last_seen_ms)>=3600000U){
            hotspot_router_forget_client(hotspot_router,hotspot_lan[i].mac);
            hotspot_zero(&hotspot_lan[i],sizeof(hotspot_lan[i]));
        }
        const struct KernelApi* api=kernel_api_get_table();
        u32 (*clock_ms)(void)=api&&api->uptime_ms?api->uptime_ms:transport_clock;
        u32 started=clock_ms();
        /* Check only between complete frames. A coarse clock quantizes the
           2 ms budget; the independent count bound remains mandatory. */
        for(u32 i=0;i<HOTSPOT_RECEIVE_BUDGET;i++){
            if(i&&(u32)(clock_ms()-started)>=HOTSPOT_RECEIVE_SLICE_MS)break;
            int n=hotspot_driver.receive?hotspot_driver.receive(hotspot_frame,sizeof(hotspot_frame)):0;if(n<=0)break;
            if(n>=14&&(usize)n<=sizeof(hotspot_frame)&&!hotspot_is_blocked(hotspot_frame+6)&&hotspot_lan_index(hotspot_frame+6)<0&&
               (!(hotspot_config.flags&WIFI_ROUTER_GUEST)||hotspot_radio_client(hotspot_frame+6)))
                hotspot_router_receive(hotspot_router,hotspot_frame,(u32)n);
        }
    }
    hotspot_busy=0;
}
static int hotspot_stop(void){
    if(!hotspot_handle&&!hotspot_wired_active){
        if(hotspot_release_ports())return WIFI_HOTSPOT_BUSY;
        hotspot_quarantined=0;hotspot_virtual_reset();
        hotspot_zero(&hotspot_last,sizeof(hotspot_last));
        hotspot_zero(&hotspot_route_stats,sizeof(hotspot_route_stats));hotspot_route_busy=0;
        hotspot_uplink=(struct NetRouteConfig){0};hotspot_message("Hotspot disabled",0);return 0;
    }
    if(hotspot_hook){int rc=g_route.unset_receive(hotspot_router);if(rc)return WIFI_HOTSPOT_BUSY;hotspot_hook=0;}
    int rc=hotspot_handle?(hotspot_driver.stop?hotspot_driver.stop():-19):0;
    if(rc){hotspot_quarantined=1;hotspot_last.active=0;hotspot_message("Hotspot DMA shutdown failed; driver retained until reboot",rc);return rc;}
    if(hotspot_release_ports())return WIFI_HOTSPOT_BUSY;
    if(hotspot_router){hotspot_device_capture();hotspot_router_reset(hotspot_router);kernel_api_mem_free(hotspot_router);hotspot_router=0;}
    hotspot_virtual_reset();
    if(hotspot_handle)kernel_api_lib_close(hotspot_handle);
    hotspot_handle=0;hotspot_wired_active=0;hotspot_quarantined=0;hotspot_driver=(struct WifiHotspotDriverApi){0};
    hotspot_zero(&hotspot_last,sizeof(hotspot_last));
    hotspot_zero(&hotspot_route_stats,sizeof(hotspot_route_stats));hotspot_route_busy=0;
    hotspot_uplink=(struct NetRouteConfig){0};
    hotspot_message("Hotspot disabled",0);return 0;
}
static int hotspot_control(u32 op,const void* request,void* result,usize size){
    if(op==WIFI_HOTSPOT_STATUS){
        if(!result||size<sizeof(struct WifiHotspotStatus))return WIFI_HOTSPOT_INVALID;
        int rc=0;
        if(!hotspot_busy){hotspot_busy=1;rc=hotspot_fill_status(1);hotspot_busy=0;}
        hotspot_last.size=sizeof(hotspot_last);*(struct WifiHotspotStatus*)result=hotspot_last;return rc;
    }
    u32 uid=0,groups=0;if(!users_identity(&uid,&groups)||!(groups&1U))return WIFI_HOTSPOT_PERMISSION;
    /* Post-setup OTP issuance is delegated to any superadmin, unlike mode,
       password and routing changes. During setup it remains owner-only. */
    if(op!=WIFI_HOTSPOT_DISABLE&&
       !(op==WIFI_HOTSPOT_OTP&&!(hotspot_config.flags&WIFI_ROUTER_SETUP_ONLY))&&
       !hotspot_owner_allowed())return WIFI_HOTSPOT_PERMISSION;
    if(hotspot_busy||wifi_busy)return WIFI_HOTSPOT_BUSY;
    if(op!=WIFI_HOTSPOT_OTP&&(!result||size<sizeof(struct WifiHotspotStatus)))return WIFI_HOTSPOT_INVALID;
    if(op==WIFI_HOTSPOT_OTP&&(!result||size<sizeof(struct WifiHotspotOtp)))return WIFI_HOTSPOT_INVALID;
    hotspot_busy=1;int rc=WIFI_HOTSPOT_INVALID;
    if(op==WIFI_HOTSPOT_DISABLE){rc=hotspot_stop();if(!rc)hotspot_owner_clear();goto done;}
    if(hotspot_quarantined){rc=hotspot_last.error;goto done;}
    if(op!=WIFI_HOTSPOT_ENABLE){
        if(!hotspot_handle||!hotspot_last.active)rc=WIFI_HOTSPOT_NOT_RUNNING;
        else rc=hotspot_driver.control(op,request,result,size);
        int refresh=hotspot_fill_status(1);if(!rc)rc=refresh;goto done;
    }
    if(hotspot_handle||hotspot_wired_active||wifi_handle){rc=WIFI_HOTSPOT_BUSY;hotspot_message("Disconnect Wi-Fi before enabling a hotspot; one radio cannot be client and AP together",rc);goto done;}
    const struct WifiHotspotConfig* input=request;
    if(!input||input->size!=sizeof(*input)||!input->ssid[0]||input->ssid[32]||input->password[64]||
       input->mode>WIFI_HOTSPOT_OTP_ONLY||input->channel>11||
       (input->flags&~WIFI_HOTSPOT_KNOWN_FLAGS)){rc=WIFI_HOTSPOT_INVALID;goto done;}
    rc=hotspot_claim_ports();if(rc){
        hotspot_message("NODE needs a bridge-capable Ethernet INPUT; Wi-Fi station uplinks cannot be transparently bridged",rc);goto done;
    }
    if(!g_route.get_config&&hotspot_config.mode!=WIFI_ROUTER_ROUTER&&!(hotspot_config.flags&(WIFI_ROUTER_SETUP_ONLY|WIFI_ROUTER_MANAGED))){rc=WIFI_HOTSPOT_UNSUPPORTED;hotspot_message("Default network driver has no hotspot routing API; rebuild Ethernet driver",rc);goto done;}
    struct NetRouteConfig config={0};
    if(!g_route.get_config||g_route.get_config(&config)){config=(struct NetRouteConfig){0};}
    if(!config.ready){
        if(hotspot_config.mode!=WIFI_ROUTER_ROUTER&&!(hotspot_config.flags&(WIFI_ROUTER_SETUP_ONLY|WIFI_ROUTER_MANAGED))){rc=WIFI_HOTSPOT_NO_UPLINK;hotspot_message("Default uplink has no usable IPv4 configuration; connect Ethernet and acquire DHCP first",rc);goto done;}
    }
    rc=hotspot_module();if(rc)goto done;
    hotspot_router=kernel_api_mem_alloc(sizeof(*hotspot_router));if(!hotspot_router){rc=-3;goto done;}
    hotspot_router_reset(hotspot_router);
    int h=kernel_api_lib_open("/SDOS/DRIVERS/WIFI/BCM4313.LIB");
    if(h<=0){kernel_api_mem_free(hotspot_router);hotspot_router=0;rc=WIFI_HOTSPOT_UNSUPPORTED;hotspot_message("BCM4313 Wi-Fi driver could not be loaded",rc);goto done;}
    wifi_hotspot_api_fn get=(wifi_hotspot_api_fn)kernel_api_lib_get_export(h,"wifi_hotspot_api");
    const struct WifiHotspotDriverApi* d=get?get():0;
    if(!d||d->version!=WIFI_HOTSPOT_DRIVER_VERSION||d->size<sizeof(*d)||!d->start||!d->stop||!d->control||!d->status||!d->poll||!d->send||!d->receive){
        kernel_api_lib_close(h);kernel_api_mem_free(hotspot_router);hotspot_router=0;
        rc=WIFI_HOTSPOT_UNSUPPORTED;hotspot_message("Wi-Fi driver has no compatible access-point API",rc);goto done;
    }
    hotspot_driver=*d;hotspot_handle=h;
    hotspot_zero(&hotspot_sample,sizeof(hotspot_sample));
    hotspot_zero(&hotspot_route_stats,sizeof(hotspot_route_stats));hotspot_route_busy=0;
    rc=d->start(kernel_api_get_table(),input,&hotspot_sample,sizeof(hotspot_sample));
    if(hotspot_sample.size==sizeof(hotspot_sample))hotspot_last=hotspot_sample;
    else{
        hotspot_zero(&hotspot_last,sizeof(hotspot_last));
        if(!hotspot_sample.size&&rc)hotspot_message("Wi-Fi driver could not start; no diagnostic status returned",rc);
        else{
            hotspot_message("Wi-Fi driver returned incompatible hotspot status ABI",WIFI_HOTSPOT_ABI_MISMATCH);
            if(rc!=-19)rc=WIFI_HOTSPOT_ABI_MISMATCH;
        }
    }
    if(!rc&&!hotspot_last.active)rc=WIFI_HOTSPOT_UNSUPPORTED;
    if(!rc){rc=hotspot_router_start(&config);if(rc)hotspot_message("Hotspot subnet overlaps the uplink, or routing initialization failed",WIFI_HOTSPOT_NO_UPLINK);}
    if(!rc&&!hotspot_bridge_active&&g_route.set_receive){rc=g_route.set_receive(hotspot_incoming,hotspot_router);if(!rc)hotspot_hook=1;}
    if(rc){
        hotspot_sample=hotspot_last;
        if(rc!=-19){int stop=hotspot_stop();if(stop)rc=stop;else hotspot_last=hotspot_sample;}
        else{hotspot_quarantined=1;hotspot_message("Hotspot startup left DMA active; driver retained until reboot",rc);}
        hotspot_last.active=0;hotspot_last.error=rc;
    }else{hotspot_refresh=transport_clock();rc=hotspot_fill_status(1);}
done:
    if(rc&&!hotspot_handle&&!hotspot_wired_active)(void)hotspot_release_ports();
    if(op!=WIFI_HOTSPOT_OTP){hotspot_last.error=rc;hotspot_last.size=sizeof(hotspot_last);*(struct WifiHotspotStatus*)result=hotspot_last;}
    hotspot_busy=0;return rc;
}
#include "router_control.inc"
