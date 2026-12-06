/* NODE is an Ethernet/AP bridge, not a second IP router. Frames retain their
   source MAC, IP addresses, ports, checksums and TTL. Only local management
   traffic terminates here; the upstream LAN supplies DHCP/DNS/routing. */
static int bridge_peer(struct Router* r,const u8 mac[6],u32 side,const u8* ip){
    int i=client_index(r,mac);
    if(i>=0&&r->leases[i].bridge_side!=side)return -1;
    if(i<0){
        for(i=0;i<(int)HOTSPOT_MAX_CLIENTS;i++)if(!r->leases[i].state)break;
        if(i==(int)HOTSPOT_MAX_CLIENTS)return -1;
        struct Lease* l=&r->leases[i];zero(l,sizeof(*l));l->state=2;
        l->bridge_side=(u8)side;copy(l->mac,mac,6);l->generation=generation(&r->lease_generation);
    }
    struct Lease* l=&r->leases[i];l->since=r->now;
    if(ip&&unicast(ip)&&!equal(ip,r->stats.ip,4)&&!equal(l->ip,ip,4)){
        /* A changed address cannot inherit a prior portal's peer token. */
        down_purge(r,mac,-1);l->generation=generation(&r->lease_generation);copy(l->ip,ip,4);
    }
    return i;
}
static void bridge_up(struct Router* r,int client,const u8* frame,u32 n){
    if(r->config.setup_only||client<0)return;
    struct Queue* q=&r->up_queue;
    if(!q->count){
        int rc=r->config.send_upstream(r->config.upstream_context,frame,n);
        if(!rc){r->stats.tx_upstream++;return;}
        if(rc!=NET_ROUTE_AGAIN){r->stats.tx_errors++;return;}
    }
    if(q->free==NO_SLOT){r->stats.dropped_full++;return;}
    u16 i=q->free;struct Pending* p=&r->pending[i];q->free=p->next;
    p->mapping=(u16)client;p->generation=r->leases[client].generation;
    p->since=r->now;p->length=(u16)n;copy(p->packet,frame,n);
    p->previous=q->tail;p->next=NO_SLOT;
    if(q->tail!=NO_SLOT)r->pending[q->tail].next=i;else q->head=i;
    q->tail=i;q->count++;
}
static void bridge_down(struct Router* r,const u8* frame,u32 n,const u8* except){
    /* Multicast-to-unicast per station avoids partial-driver-fanout retries.
       IP/DHCP multicast/broadcast destinations remain untouched. */
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++){
        const struct Lease* l=&r->leases[i];
        if(l->state!=2||l->bridge_side!=1||(except&&equal(l->mac,except,6)))continue;
        if(!(frame[0]&1U)&&!equal(frame,l->mac,6))continue;
        copy(r->scratch,frame,n);copy(r->scratch,l->mac,6);
        (void)send_frame(r,r->scratch,n,l->mac,-1,0,0);
    }
}
static int bridge_management(struct Router* r,const u8* frame,u32 n,u32 side){
    if(!r->config.uplink.ready)return 0;
    u16 type=be16(frame+12);
    if(type==0x0806&&n>=42&&equal(frame+38,r->stats.ip,4)){
        const u8* a=frame+14;
        if(be16(a)!=1||be16(a+2)!=0x0800||a[4]!=6||a[5]!=4||be16(a+6)!=1||!equal(a+8,frame+6,6))return 1;
        if(bridge_peer(r,frame+6,side,a+14)<0)return 1;
        if(side==1)arp(r,frame,n); /* Wired ingress is answered once by host ARP. */
        return 1;
    }
    if(type==0x0800&&n>=34&&equal(frame+30,r->stats.ip,4)&&equal(frame,r->config.mac,6)){
        const u8* ip=frame+14;
        if(!valid_ip(ip,n-14))return 1;
        int client=bridge_peer(r,frame+6,side,ip+12);
        if(client>=0&&virtual_receive(r,client,ip))return 1;
        if(client>=0&&side==1&&!r->config.setup_only&&ip[9]==1&&ip[20]==8&&!ip[21]){
            u32 size=be16(ip+2);u8* out=r->scratch;
            copy(out,frame+6,6);copy(out+6,r->config.mac,6);put16(out+12,0x0800);
            copy(out+14,ip,size);copy(out+26,r->stats.ip,4);copy(out+30,ip+12,4);
            out[22]=64;out[34]=0;fix_checksums(out+14);send_frame(r,out,size+14,frame+6,-1,0,1);
        }
        /* Leave other host services to the Ethernet stack on wired ingress. */
        return 1;
    }
    return 0;
}
static void bridge_dhcp_learn(struct Router* r,const u8* frame,u32 n){
    if(n<14+20+8+240||be16(frame+12)!=0x0800||frame[14]!=0x45||frame[23]!=17)return;
    const u8* ip=frame+14;const u8* udp=ip+20;const u8* b=udp+8;
    if(be16(udp)!=67||be16(udp+2)!=68||!valid_ip(ip,n-14))return;
    u32 udp_length=be16(udp+4);
    if(udp_length<248||udp_length>be16(ip+2)-20U||udp_length>n-34U)return;
    if(b[0]!=2||b[1]!=1||b[2]!=6||be32(b+236)!=0x63825363U)return;
    int i=client_index(r,b+28);if(i<0||r->leases[i].bridge_side!=1)return;
    u32 end=udp_length-8;u8 type=0;
    for(u32 p=240;p<end;){
        u8 tag=b[p++];if(tag==255)break;if(!tag)continue;
        if(p>=end)return;
        u32 len=b[p++];if(len>end-p)return;
        if(tag==53&&len==1)type=b[p];
        p+=len;
    }
    if(type==5)(void)bridge_peer(r,b+28,1,b+16);
    else if(type==6){
        down_purge(r,b+28,-1);zero(r->leases[i].ip,4);
        r->leases[i].generation=generation(&r->lease_generation);
    }
}
static void bridge_receive(struct Router* r,const u8* frame,u32 n,u32 side){
    if(!frame||n<14||n>1514||!mac_valid(frame+6)||equal(frame+6,r->config.mac,6)){
        r->stats.dropped_malformed++;return;
    }
    /* Do not relay bridge control protocols or create an L2 reflection loop. */
    const u8 link_control[5]={1,0x80,0xc2,0,0};
    if(equal(frame,link_control,5)&&frame[5]<=15){r->stats.dropped_policy++;return;}
    int peer=client_index(r,frame+6);
    if(side==2&&peer>=0&&r->leases[peer].bridge_side==1)return;
    if(side==1){
        const u8* ip=0;
        if(n>=34&&be16(frame+12)==0x0800&&(frame[14]>>4)==4)ip=frame+26;
        else if(n>=42&&be16(frame+12)==0x0806&&equal(frame+22,frame+6,6))ip=frame+28;
        peer=bridge_peer(r,frame+6,side,ip);
        if(peer<0){r->stats.dropped_full++;return;}
    }
    if(bridge_management(r,frame,n,side))return;
    if(r->config.setup_only){r->stats.dropped_policy++;return;}
    if(side==1){
        int target=client_index(r,frame);
        if((frame[0]&1U)||target<0||r->leases[target].bridge_side!=1)bridge_up(r,peer,frame,n);
        bridge_down(r,frame,n,frame+6);
    }else{bridge_dhcp_learn(r,frame,n);bridge_down(r,frame,n,0);}
}
void hotspot_router_bridge_upstream(struct HotspotRouter* memory,const u8* frame,u32 n,u32 now){
    if(!memory)return;
    struct Router* r=state(memory);if(r->magic!=MAGIC||!r->config.bridge_mode||r->busy)return;
    r->busy=1;r->now=now;r->stats.rx_upstream++;expire(r);bridge_receive(r,frame,n,2);r->busy=0;
}
void hotspot_router_bridge_station(struct HotspotRouter* memory,const u8 mac[6],u32 now){
    if(!memory||!mac||!mac_valid(mac))return;
    struct Router* r=state(memory);if(r->magic!=MAGIC||!r->config.bridge_mode||r->busy)return;
    r->now=now;(void)bridge_peer(r,mac,1,0);
}
