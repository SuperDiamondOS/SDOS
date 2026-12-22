/* Persistent policy is supplied by the managed app; enforcement and live
   counters remain kernel-owned. All access is serialized by hotspot_busy. */
struct HotspotDeviceCache {
    struct WifiDevicePolicy policy;
    struct WifiDeviceUsage usage;
    u32 has_policy,has_usage;
};
static struct HotspotDeviceCache hotspot_devices[HOTSPOT_MAX_CLIENTS];
static u32 hotspot_device_clock_highwater;

static u32 hotspot_wall_clock(void){
    const struct KernelApi* api=kernel_api_get_table();
    struct RtcDateTime t;
    static const u8 md[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(!api||!api->rtc_get_time||api->rtc_get_time(&t)||t.year>99||
       !t.month||t.month>12||!t.day||t.hour>23||t.minute>59||t.second>59)return 0;
    u32 leap=t.year%4==0,days=0;
    if(t.day>md[t.month-1]+(t.month==2&&leap))return 0;
    for(u32 y=0;y<t.year;y++)days+=y%4?365:366;
    for(u32 m=1;m<t.month;m++)days+=md[m-1]+(m==2&&leap);
    return ((days+t.day-1)*24+t.hour)*3600+t.minute*60+t.second;
}
static void hotspot_device_sample_clock(void){
    u32 now=hotspot_wall_clock();
    if(!hotspot_router_set_clock(hotspot_router,now)&&now>hotspot_device_clock_highwater)
        hotspot_device_clock_highwater=now;
}
static int hotspot_device_slot(const u8 mac[6]){
    int empty=-1;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++){
        const struct HotspotDeviceCache* d=&hotspot_devices[i];
        if(d->has_policy||d->has_usage){
            const u8* saved=d->has_policy?d->policy.mac:d->usage.mac;
            if(hotspot_same(mac,saved,6))return (int)i;
        }else if(empty<0)empty=(int)i;
    }
    return empty;
}
static int hotspot_device_usage_valid(const struct WifiDeviceUsage* u){
    return u&&u->size==sizeof(*u)&&hotspot_mac_valid(u->mac)&&
        !u->reserved[0]&&!u->reserved[1]&&u->window_start_s<=u->window_end_s&&
        u->used_up<=u->upload_bytes&&u->used_down<=u->download_bytes;
}
static void hotspot_device_merge(struct HotspotDeviceCache* d,const struct WifiDeviceUsage* u){
    if(!d->has_usage){d->usage=*u;d->has_usage=1;return;}
    struct WifiDeviceUsage* saved=&d->usage;
    int same_window=u->window_start_s==saved->window_start_s&&u->window_end_s==saved->window_end_s;
    if(u->checkpoint_s>saved->checkpoint_s){
        saved->checkpoint_s=u->checkpoint_s;
        saved->window_start_s=u->window_start_s;saved->window_end_s=u->window_end_s;
        if(!same_window){saved->used_up=u->used_up;saved->used_down=u->used_down;}
    }
    /* Lifetime totals never fall; period usage belongs to its own window. */
    if(u->upload_bytes>saved->upload_bytes)saved->upload_bytes=u->upload_bytes;
    if(u->download_bytes>saved->download_bytes)saved->download_bytes=u->download_bytes;
    if(same_window){
        if(u->used_up>saved->used_up)saved->used_up=u->used_up;
        if(u->used_down>saved->used_down)saved->used_down=u->used_down;
    }
}
static void hotspot_device_capture(void){
    if(!hotspot_router||hotspot_config.mode!=WIFI_ROUTER_ROUTER)return;
    u32 now=hotspot_wall_clock();
    if(now<hotspot_device_clock_highwater)now=hotspot_device_clock_highwater;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++){
        struct WifiDeviceInfo info;
        if(hotspot_router_device_query(hotspot_router,i,&info))continue;
        int slot=hotspot_device_slot(info.mac);if(slot<0)continue;
        struct WifiDeviceUsage u={0};u.size=sizeof(u);u.checkpoint_s=now;
        if(hotspot_devices[slot].has_usage&&hotspot_devices[slot].usage.checkpoint_s>u.checkpoint_s)
            u.checkpoint_s=hotspot_devices[slot].usage.checkpoint_s;
        for(u32 j=0;j<6;j++)u.mac[j]=info.mac[j];
        u.window_start_s=info.window_start_s;u.window_end_s=info.window_end_s;
        u.upload_bytes=info.upload_bytes;u.download_bytes=info.download_bytes;
        u.used_up=info.used_up;u.used_down=info.used_down;
        /* A live query is authoritative after a legitimate calendar reset. */
        hotspot_devices[slot].usage=u;hotspot_devices[slot].has_usage=1;
    }
}
static int hotspot_device_apply(void){
    if(hotspot_config.mode!=WIFI_ROUTER_ROUTER)return 0;
    /* Only prime a newly created engine. Revalidating stale time during normal
       polling would advance conservative unknown-time rolling holds. */
    if(hotspot_device_clock_highwater)
        (void)hotspot_router_set_clock(hotspot_router,hotspot_device_clock_highwater);
    hotspot_device_sample_clock();
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++){
        const struct HotspotDeviceCache* d=&hotspot_devices[i];int rc=0;
        if(d->has_policy)rc=hotspot_router_device_policy(hotspot_router,&d->policy);
        if(!rc&&d->has_usage)rc=hotspot_router_device_restore(hotspot_router,&d->usage);
        if(rc)return rc;
    }
    return 0;
}
static int hotspot_device_control(u32 op,const void* request,void* output,usize size){
    u32 uid=0,groups=0;
    if(!users_identity(&uid,&groups)||!(groups&1U))return WIFI_HOTSPOT_PERMISSION;
    if(op!=WIFI_ROUTER_DEVICE_QUERY&&!hotspot_owner_allowed())return WIFI_HOTSPOT_PERMISSION;
    if(hotspot_busy||wifi_busy)return WIFI_HOTSPOT_BUSY;
    if(!hotspot_configured||hotspot_config.mode!=WIFI_ROUTER_ROUTER)return WIFI_HOTSPOT_INVALID;
    if(op==WIFI_ROUTER_DEVICE_QUERY){
        const struct WifiDeviceQuery* q=request;
        if(!q||q->size!=sizeof(*q)||!output||size<sizeof(struct WifiDeviceInfo))return WIFI_HOTSPOT_INVALID;
        u32 index=q->index;hotspot_zero(output,sizeof(struct WifiDeviceInfo));
        if(!hotspot_router)return WIFI_HOTSPOT_NOT_RUNNING;
        hotspot_busy=1;
        int rc=hotspot_router_device_query(hotspot_router,index,output);
        if(!rc){
            struct WifiDeviceInfo* d=output;d->flags&=~WIFI_DEVICE_ONLINE;
            int wired=hotspot_lan_index(d->mac);
            if(hotspot_last.active&&!hotspot_quarantined&&(hotspot_radio_client(d->mac)||(wired>=0&&
               (u32)(transport_clock()-hotspot_lan[wired].last_seen_ms)<120000U)))d->flags|=WIFI_DEVICE_ONLINE;
        }
        hotspot_busy=0;return rc;
    }
    if(output||size)return WIFI_HOTSPOT_INVALID;
    int slot,rc=0;
    if(op==WIFI_ROUTER_DEVICE_POLICY){
        const struct WifiDevicePolicy* p=request;
        if(hotspot_module())return WIFI_HOTSPOT_UNSUPPORTED;
        if(hotspot_router_validate_device_policy(p))return WIFI_HOTSPOT_INVALID;
        slot=hotspot_device_slot(p->mac);if(slot<0)return HOTSPOT_DEVICE_LIMIT;
        struct WifiDevicePolicy copy=*p;hotspot_busy=1;
        if(hotspot_router)rc=hotspot_router_device_policy(hotspot_router,&copy);
        if(!rc){hotspot_devices[slot].policy=copy;hotspot_devices[slot].has_policy=1;}
    }else if(op==WIFI_ROUTER_DEVICE_RESTORE){
        const struct WifiDeviceUsage* u=request;
        if(!hotspot_device_usage_valid(u))return WIFI_HOTSPOT_INVALID;
        slot=hotspot_device_slot(u->mac);if(slot<0)return HOTSPOT_DEVICE_LIMIT;
        struct WifiDeviceUsage copy=*u;hotspot_busy=1;
        if(hotspot_router)rc=hotspot_router_device_restore(hotspot_router,&copy);
        if(!rc)hotspot_device_merge(&hotspot_devices[slot],&copy);
    }else return WIFI_HOTSPOT_INVALID;
    hotspot_busy=0;return rc;
}
