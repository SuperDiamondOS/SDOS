/* Included after lease cleanup/index helpers; no independent runtime state. */
int hotspot_router_validate_reservations(const u8 address[4],
    const struct WifiRouterReservation* entries,u32 count) {
    if(!address||!unicast(address)||!address[3]||address[3]==255||
       (address[3]>=100&&address[3]<100+HOTSPOT_MAX_CLIENTS)||
       count>HOTSPOT_MAX_RESERVATIONS||(!entries&&count))return NET_ROUTE_INVALID;
    for(u32 i=0;i<count;i++) {
        const struct WifiRouterReservation* e=&entries[i];
        if(!mac_valid(e->mac)||e->reserved[0]||e->reserved[1]||
           !unicast(e->address)||!equal(address,e->address,3)||
           !e->address[3]||e->address[3]==255||equal(address,e->address,4))return NET_ROUTE_INVALID;
        for(u32 j=0;j<i;j++)if(equal(e->mac,entries[j].mac,6)||
            equal(e->address,entries[j].address,4))return NET_ROUTE_INVALID;
    }
    return NET_ROUTE_OK;
}
int hotspot_router_set_reservations(struct HotspotRouter* memory,
    const struct WifiRouterReservation* entries,u32 count) {
    if(!memory||count>HOTSPOT_MAX_RESERVATIONS||(!entries&&count))return NET_ROUTE_INVALID;
    struct Router* r=state(memory);
    if(r->magic!=MAGIC||r->config.bridge_mode)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    int rc=hotspot_router_validate_reservations(r->stats.ip,entries,count);if(rc)return rc;
    for(u32 i=0;i<count;i++)for(u32 j=0;j<HOTSPOT_MAX_CLIENTS;j++) {
        const struct Lease* l=&r->leases[j];if(!l->state)continue;
        int same_ip=equal(entries[i].address,l->ip,4);
        int same_mac=l->state!=3&&equal(entries[i].mac,l->mac,6);
        if((same_ip&&!same_mac)||(same_mac&&!same_ip))return HOTSPOT_ROUTER_COLLISION;
    }
    /* Serialized caller keeps entries stable; commit only after every check.
     * Do not stage the table on the small kernel stack. */
    if(count)copy(r->reservations,entries,count*sizeof(*entries));
    zero(r->reservations+count,(HOTSPOT_MAX_RESERVATIONS-count)*sizeof(*entries));
    r->reservation_count=count;
    return NET_ROUTE_OK;
}
static int reservation_index(const struct Router* r,const u8* mac) {
    for(u32 i=0;i<r->reservation_count;i++)if(equal(mac,r->reservations[i].mac,6))return (int)i;
    return -1;
}
static int address_available(const struct Router* r,const u8* mac,const u8* address) {
    int reserved=reservation_index(r,mac);
    if(reserved>=0) {
        if(!equal(address,r->reservations[reserved].address,4))return 0;
    }else if(!lan(r,address)||address[3]<100||address[3]>=100+HOTSPOT_MAX_CLIENTS)return 0;
    for(u32 i=0;i<r->reservation_count;i++)if(equal(address,r->reservations[i].address,4)&&
        !equal(mac,r->reservations[i].mac,6))return 0;
    /* Offers and declined-address quarantine occupy IPs as well as leases. */
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(r->leases[i].state&&
        equal(address,r->leases[i].ip,4))return 0;
    return 1;
}
static int lease_address(struct Router* r,const u8* mac,const u8* address) {
    if(!address_available(r,mac,address))return -1;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(!r->leases[i].state) {
        struct Lease* l=&r->leases[i];l->state=1;copy(l->mac,mac,6);copy(l->ip,address,4);
        l->since=r->now;l->generation=generation(&r->lease_generation);return (int)i;
    }
    return -1;
}
static int reserved_source(struct Router* r,const u8* mac,const u8* address) {
    int client=client_index(r,mac),reserved=reservation_index(r,mac);
    if(reserved<0||!equal(address,r->reservations[reserved].address,4))return client;
    if(client<0)client=lease_address(r,mac,address);
    if(client>=0) {
        /* Same source checks as DHCP: caller authorizes L2 identity. Static
         * clients refresh on valid traffic, DHCP leases retain their timer. */
        struct Lease* l=&r->leases[client];
        if(l->state!=2){l->state=2;l->static_client=1;}
        if(l->static_client)l->since=r->now;
    }
    return client;
}
