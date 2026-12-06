#include "routerspot.h"
static int node_waiting;
static u32 node_poll_at;
static int block(struct RsApp* a,const u8 mac[6],u32 blocked){return a->wifi.router_block?a->wifi.router_block(a->api,mac,blocked):WIFI_HOTSPOT_UNSUPPORTED;}
static int reserve(struct RsApp* a,const struct WifiRouterReservations* table){return a->wifi.router_reservations?a->wifi.router_reservations(a->api,table):WIFI_HOTSPOT_UNSUPPORTED;}
static int status(struct RsApp* a){
    rs_zero(&a->router,sizeof(a->router));
    return !a->wifi.router_status||a->wifi.router_status(a->api,&a->router,sizeof(a->router))||
        a->router.size!=sizeof(a->router)||a->router.port_count>8;
}
static const struct WifiRouterPort* by_id(struct RsApp* a,u32 id){for(u32 i=0;i<a->router.port_count;i++)if(a->router.ports[i].id==id)return &a->router.ports[i];return 0;}
static u32 by_mac(struct RsApp* a,const u8 mac[6]){
    const u8 zero[6]={0};if(rs_constant(mac,zero,6))return 0;
    for(u32 i=0;i<a->router.port_count;i++)if(rs_constant(a->router.ports[i].mac,mac,6))return a->router.ports[i].id;return 0;
}
int rs_backend_roles(struct RsApp* a,struct RsSettings* s,const char* const roles[8]){
    if(status(a))return -1;u32 wan=0,lan=0;
    u8 macs[8][6];rs_zero(macs,sizeof(macs));
    for(u32 i=0;i<8;i++){
        if(!roles[i]||!roles[i][0]||rs_equal(roles[i],"OFF"))continue;
        const struct WifiRouterPort* p=by_id(a,i+1);if(!p||!p->raw_capable||!p->available)return -1;
        if(rs_equal(roles[i],"INPUT")){if(wan)return -1;wan=i+1;}
        else if(rs_equal(roles[i],"OUTPUT")){if(s->router_mode!=WIFI_ROUTER_ROUTER)return -1;lan|=1U<<i;}
        else return -1;rs_copy(macs[i],p->mac,6);
    }
    /* AUTO is a policy, not an explicit INPUT radio button. An all-OFF
       snapshot must not silently replace it with the distinct NONE policy. */
    if(!wan&&s->wan_port==WIFI_ROUTER_AUTO_PORT)wan=WIFI_ROUTER_AUTO_PORT;
    s->wan_port=wan;s->lan_ports=lan;rs_copy(s->port_mac,macs,sizeof(macs));return 0;
}
int rs_backend_factory_bind(struct RsApp* a,struct RsSettings* s){
    if(!s->lan_ports&&(!s->wan_port||s->wan_port==WIFI_ROUTER_AUTO_PORT))return 0;
    if(status(a))return -1;
    const u8 zero[6]={0};
    for(u32 i=0;i<8;i++)if(s->wan_port==i+1||(s->lan_ports&(1U<<i))){
        if(!rs_constant(s->port_mac[i],zero,6))continue;
        const struct WifiRouterPort* p=by_id(a,i+1);if(!p||!p->available||!p->raw_capable)return -1;
        rs_copy(s->port_mac[i],p->mac,6);
    }
    return 0;
}
int rs_backend_reachable(struct RsApp* a,const struct RsSettings* s){
    if(s->router_mode==WIFI_ROUTER_NODE){
        if(!s->wifi_enabled||s->lan_ports||!s->wan_port||status(a))return -1;
        u32 wanted=s->wan_port==WIFI_ROUTER_AUTO_PORT?WIFI_ROUTER_AUTO_PORT:
            s->wan_port<=8?by_mac(a,s->port_mac[s->wan_port-1]):0;
        for(u32 i=0;i<a->router.port_count;i++){
            const struct WifiRouterPort* p=&a->router.ports[i];
            if(p->available&&p->raw_capable&&(wanted==WIFI_ROUTER_AUTO_PORT||wanted==p->id))return 0;
        }
        return -1;
    }
    if(s->wifi_enabled)return 0;
    if(s->router_mode!=WIFI_ROUTER_ROUTER||!s->lan_ports||status(a))return -1;
    for(u32 i=0;i<8;i++)if(s->lan_ports&(1U<<i)){
        u32 id=by_mac(a,s->port_mac[i]);const struct WifiRouterPort* p=by_id(a,id);
        if(p&&p->available&&p->raw_capable)return 0;
    }
    return -1;
}
static int configure(struct RsApp* a,const struct RsSettings* s){
    rs_device_checkpoint(a,1);
    if(a->fatal)return -1;
    if(!a->wifi.router_configure||status(a))return -1;
    struct WifiRouterConfig c;rs_zero(&c,sizeof(c));c.size=sizeof(c);c.mode=s->router_mode;c.wifi_enabled=s->wifi_enabled;
    c.flags=WIFI_ROUTER_MANAGED|(s->setup_complete?0:WIFI_ROUTER_SETUP_ONLY)|(s->guest_mode?WIFI_ROUTER_GUEST:0);
    rs_copy(c.address,s->address,4);c.wan_port=s->wan_port;
    if(s->wan_port>=1&&s->wan_port<=8){c.wan_port=by_mac(a,s->port_mac[s->wan_port-1]);if(!c.wan_port)return -1;}
    for(u32 i=0;i<8;i++)if(s->lan_ports&(1U<<i)){u32 id=by_mac(a,s->port_mac[i]);if(!id||id>8)return -1;c.lan_ports|=1U<<(id-1);}
    rs_zero(&a->router,sizeof(a->router));
    int rc=a->wifi.router_configure(a->api,&c,&a->router,sizeof(a->router));
    return rc||a->router.size!=sizeof(a->router)||a->router.config.flags!=c.flags?-1:0;
}
int rs_backend_setup_guard(struct RsApp* a,u32 enabled){
    if(!a->api->wifi_control||enabled>1)return -1;
    rs_zero(&a->router,sizeof(a->router));
    int rc=a->api->wifi_control(WIFI_ROUTER_SETUP_GUARD,&enabled,&a->router,sizeof(a->router));
    return rc||a->router.size!=sizeof(a->router)||!!(a->router.config.flags&WIFI_ROUTER_SETUP_ONLY)!=enabled?-1:0;
}
static int node_mode(const struct RsApp* a){return a->settings.setup_complete&&a->settings.router_mode==WIFI_ROUTER_NODE;}
static void node_address(struct RsApp* a){
    rs_copy(a->address,a->router.config.address,4);
    struct RsText t={a->host,0,sizeof(a->host),0};rs_ip_text(&t,a->address);
    t.data=a->origin;t.length=0;t.capacity=sizeof(a->origin);rs_text(&t,"http://");rs_text(&t,a->host);
}
static int open_portal(struct RsApp* a){
    if(rs_tls_address(a))return -1;
    struct WifiVirtualConfig v;struct WifiVirtualDevice d;rs_zero(&v,sizeof(v));rs_zero(&d,sizeof(d));
    v.size=sizeof(v);v.flags=WIFI_VDEV_HTTP_ONLY;rs_copy(v.address,a->address,4);
    int rc=a->wifi.create(a->api,&v,&d,sizeof(d));
    if(rc)return rc;
    if(d.size!=sizeof(d)||!d.handle||!rs_constant(d.address,a->address,4))return -1;
    a->handle=d.handle;a->last_check=a->now;
    a->api->print("ROUTERSPOT ready: ");a->api->print(a->origin);a->api->print("/\n");
    if(a->tls){a->api->print("HTTPS: https://");a->api->print(a->host);a->api->print("/ (self-signed certificate warning expected)\n");}return 0;
}
static void wait_for_management(struct RsApp* a){
    node_waiting=1;a->restart_pending=1;a->restart_at=a->now+1000;
    a->api->print("NODE bridge active; waiting for SDOS management IP from upstream Ethernet DHCP. Clients use upstream DHCP.\n");
}
int rs_backend_start(struct RsApp* a){
    const struct RsSettings* s=&a->settings;int rc;
    if(a->fatal)return -1;
    node_waiting=0;node_poll_at=a->now;
    if(a->wifi.router_start){
        a->apply_router=configure;a->block_client=block;
        a->reserve_clients=a->wifi.router_reservations?reserve:0;
        if(configure(a,s)){a->api->print("ROUTERSPOT: saved adapter roles could not be resolved/configured. No stale port IDs applied.\n");return -1;}
        for(u32 i=0;i<a->device_count;i++)if(s->router_mode==WIFI_ROUTER_ROUTER&&a->devices[i].blocked&&a->block_client(a,a->devices[i].mac,1)){
            a->api->print("ROUTERSPOT: cannot restore blocked-device policy. Routing not started.\n");return -1;
        }
        if(rs_inventory_apply_reservations(a)){a->api->print("ROUTERSPOT: cannot restore DHCP reservations; check LAN addresses and WIFI.LIB.\n");return -1;}
        if(rs_device_restore_all(a)||a->fatal){a->api->print("ROUTERSPOT: cannot restore device limits. Routing not started.\n");return -1;}
        rc=a->wifi.router_start(a->api,s->wifi_enabled?&s->wifi:0,&a->router,sizeof(a->router));
        if(rc||a->router.size!=sizeof(a->router)||!a->router.active){a->api->print("ROUTERSPOT router start failed: ");a->api->print(a->router.stage);a->api->print("\n");return -1;}
    }else{
        if(s->router_mode==WIFI_ROUTER_NODE){a->api->print("NODE needs the updated Ethernet bridge/router API; legacy NAT fallback is disabled.\n");return -1;}
        if(!s->setup_complete){a->api->print("ROUTERSPOT: setup isolation requires an updated kernel/router API. Routing not started.\n");return -1;}
        if(s->router_mode||!s->wifi_enabled||s->lan_ports||s->wan_port!=WIFI_ROUTER_AUTO_PORT)return -1;
        for(u32 i=0;i<a->device_count;i++)if(a->devices[i].blocked)return -1;
        rc=a->wifi.enable(a->api,&s->wifi,&a->hotspot,sizeof(a->hotspot));
        if(rc||a->hotspot.size!=sizeof(a->hotspot)||!a->hotspot.active)return -1;
    }
    rs_address(a);
    if(node_mode(a)){
        node_address(a);
        if(!a->router.uplink_ready||!(a->address[0]|a->address[1]|a->address[2]|a->address[3])){
            wait_for_management(a);return 0;
        }
    }
    if(open_portal(a)){
        rs_device_checkpoint(a,1);
        if(a->wifi.disable)a->wifi.disable(a->api,&a->hotspot,sizeof(a->hotspot));return -1;
    }
    return 0;
}
void rs_backend_poll(struct RsApp* a){
    if(node_waiting){
        if((int)(a->now-a->restart_at)<0)return;
        a->restart_at=a->now+1000;
        if(status(a))return;
        if(!a->router.active){a->fatal=1;return;}
        if(!a->router.uplink_ready)return;
        node_address(a);
        if(!(a->address[0]|a->address[1]|a->address[2]|a->address[3]))return;
        int rc=open_portal(a);if(rc==WIFI_HOTSPOT_BUSY)return;
        if(rc){a->fatal=1;return;}
        node_waiting=0;a->restart_pending=0;node_poll_at=a->now;return;
    }
    if(!a->restart_pending&&node_mode(a)&&(u32)(a->now-node_poll_at)>=1000){
        node_poll_at=a->now;
        if(status(a))return;
        if(!a->router.active){a->fatal=1;return;}
        if(!a->router.uplink_ready||!rs_constant(a->address,a->router.config.address,4)){
            if(a->handle){int rc=a->wifi.close(a->api,a->handle);if(rc==WIFI_HOTSPOT_BUSY)return;if(rc){a->fatal=1;return;}a->handle=0;}
            rs_device_checkpoint(a,1);rs_clients_reset(a);rs_zero(a->sessions,sizeof(a->sessions));rs_zero(a->preauth,sizeof(a->preauth));
            rs_kdf_clear();a->auth_slot=-1;wait_for_management(a);return;
        }
    }
    if(!a->restart_pending||(int)(a->now-a->restart_at)<0)return;
    a->restart_pending=0;
    if(!a->wifi.disable){a->fatal=1;a->api->print("Saved settings require a restart; stop the hotspot and rerun ROUTERSPOT.\n");return;}
    if(a->handle){int rc=a->wifi.close(a->api,a->handle);if(rc==WIFI_HOTSPOT_BUSY){a->restart_pending=1;a->restart_at=a->now+100;return;}a->handle=0;}
    rs_device_checkpoint(a,1);
    if(a->fatal)return;
    int rc=a->wifi.disable(a->api,&a->hotspot,sizeof(a->hotspot));
    if(rc==WIFI_HOTSPOT_BUSY){a->restart_pending=1;a->restart_at=a->now+100;return;}
    if(rc){a->fatal=1;return;}
    rs_clients_reset(a);rs_zero(a->sessions,sizeof(a->sessions));rs_zero(a->preauth,sizeof(a->preauth));rs_kdf_clear();a->auth_slot=-1;
    if(rs_backend_start(a)){a->fatal=1;a->api->print("Saved settings could not be activated. Inspect the console and restart ROUTERSPOT after correcting hardware/configuration.\n");}
}
