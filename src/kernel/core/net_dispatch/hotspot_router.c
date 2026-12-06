#include "hotspot_router.h"
#include "hotspot_policy.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
#define MAGIC 0x48535231U
#define LEASE_MS 3600000U
#define OFFER_MS 30000U
#define PORT_HOLD_MS 60000U
#define PORT_COUNT (NET_ROUTE_NAT_PORT_LAST - NET_ROUTE_NAT_PORT_FIRST + 1U)
#define QUEUE_COUNT HOTSPOT_UPSTREAM_QUEUE
#define NO_SLOT 65535U
#define VIRTUAL_COUNT 8U
#define VIRTUAL_QUEUE 16U
#define CONTROL_RESERVE 8U
#define CONTROL_BURST 4U

struct VirtualPacket { u32 length,peer; u16 client; u8 data[1500]; };
struct VirtualDevice {
    u32 handle,flags,head,count,dropped,sent;
    u8 address[4];
    struct VirtualPacket packets[VIRTUAL_QUEUE];
};

struct Lease {
    u8 state, mac[6], ip[4];
    u8 bridge_side, static_client;
    u32 since,generation;
};
struct Mapping {
    u8 used, protocol, client, closing;
    u8 remote[4];
    u16 local_port, remote_port, public_port;
    u32 last,generation;
};
struct Pending {
    u16 length, mapping, next, previous;
    u32 since,generation;
    u8 packet[1514];
};
struct Downstream {
    u16 length, client, mapping, next, previous;
    u8 lease_state, dhcp_type, control;
    u32 since,lease_generation,mapping_generation;
    u32 virtual_handle;
    u8 owner[6],frame[1514];
};
struct Queue {u16 head,tail,free,count;};
/* Alias-safe view of the public, aligned opaque storage. */
struct __attribute__((__may_alias__)) Router {
    u32 magic, now, port_cursor, lease_generation, mapping_generation, expired_at;
    int busy, expired_valid, downstream_blocked;
    u32 downstream_busy_at;
    u32 control_streak;
    struct HotspotRouterConfig config;
    struct HotspotRouterStatus stats;
    u32 reservation_count;
    struct WifiRouterReservation reservations[HOTSPOT_MAX_RESERVATIONS];
    struct Lease leases[HOTSPOT_MAX_CLIENTS];
    struct Mapping maps[HOTSPOT_MAX_NAT];
    struct Pending pending[QUEUE_COUNT];
    struct Downstream downstream[HOTSPOT_DOWNSTREAM_QUEUE];
    struct Queue up_queue,down_queue;
    u32 port_last[PORT_COUNT];
    u8 port_seen[PORT_COUNT];
    u16 port_mapping[PORT_COUNT];
    /* One synchronous callback chain at a time; avoid stacking MTU buffers. */
    u8 scratch[1514];
    struct VirtualDevice devices[VIRTUAL_COUNT];
    struct PolicyState policy;
};
typedef char router_size_check[sizeof(struct Router) <= sizeof(struct HotspotRouter) ? 1 : -1];
static struct Router* state(struct HotspotRouter* r) { return (struct Router*)(void*)r; }
static const struct Router* cstate(const struct HotspotRouter* r) { return (const struct Router*)(const void*)r; }
static void zero(void* p, u32 n) { u8* b=p; while(n--) *b++=0; }
static void copy(void* d, const void* s, u32 n) { u8* a=d; const u8* b=s; while(n--) *a++=*b++; }
static int equal(const void* a, const void* b, u32 n) {
    const u8 *x=a,*y=b; while(n--) if(*x++!=*y++) return 0; return 1;
}
static u16 be16(const u8* p) { return (u16)((u16)p[0]*256U+p[1]); }
static u32 be32(const u8* p) { return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3]; }
static void put16(u8* p,u16 n) { p[0]=(u8)(n>>8);p[1]=(u8)n; }
static void put32(u8* p,u32 n) { p[0]=(u8)(n>>24);p[1]=(u8)(n>>16);p[2]=(u8)(n>>8);p[3]=(u8)n; }
static u32 sum(const u8* p,u32 n,u32 s) {
    while(n>1) {s+=be16(p);p+=2;n-=2;} if(n) s+=(u32)*p<<8; return s;
}
static u16 finish(u32 s) { while(s>>16)s=(s&65535U)+(s>>16);return (u16)~s; }
static u16 checksum(const u8* p,u32 n) { return finish(sum(p,n,0)); }
static u16 transport_checksum(const u8* ip) {
    u32 n=be16(ip+2)-20U;
    return finish(sum(ip+20,n,sum(ip+12,8,n+ip[9])));
}
static int ip_zero(const u8* ip) { return !(ip[0]|ip[1]|ip[2]|ip[3]); }
static int unicast(const u8* ip) { return ip[0] && ip[0]!=127 && ip[0]<224; }
static int mac_valid(const u8* mac) {
    return !(mac[0]&1U) && (mac[0]|mac[1]|mac[2]|mac[3]|mac[4]|mac[5]);
}
static int broadcast_mac(const u8* p) {
    return p[0]==255&&p[1]==255&&p[2]==255&&p[3]==255&&p[4]==255&&p[5]==255;
}
static int lan(const struct Router* r,const u8* ip) { return equal(ip,r->stats.ip,3); }
static int internet_address(const u8* ip) {
    if(!unicast(ip)||ip[0]==10||ip[0]>=224||ip[0]==0)return 0;
    if(ip[0]==100&&ip[1]>=64&&ip[1]<=127)return 0;
    if(ip[0]==169&&ip[1]==254)return 0;
    if(ip[0]==172&&ip[1]>=16&&ip[1]<=31)return 0;
    if(ip[0]==192&&(ip[1]==168||(ip[1]==0&&(ip[2]==0||ip[2]==2))))return 0;
    if(ip[0]==198&&(ip[1]==18||ip[1]==19||(ip[1]==51&&ip[2]==100)))return 0;
    if(ip[0]==203&&ip[1]==0&&ip[2]==113)return 0;
    return 1;
}
static int client_index(const struct Router* r,const u8* mac);
static int guest_client(const struct Router* r,const u8* mac) {
    return r->config.guest_client&&r->config.guest_client(mac);
}
static int guest_destination(const struct Router* r,const u8* ip) {
    if(!internet_address(ip)||lan(r,ip)||equal(ip,r->config.uplink.gateway,4))return 0;
    /* Publicly addressed upstream LANs are still local, including their host,
       network and directed-broadcast addresses. Never use NAT to enter them. */
    u32 mask=be32(r->config.uplink.subnet);
    return !mask||(be32(ip)&mask)!=(be32(r->config.uplink.ip)&mask);
}
#include "hotspot_policy.inc"
static struct VirtualDevice* virtual_find(struct Router* r,u32 handle) {
    if(handle)for(u32 i=0;i<VIRTUAL_COUNT;i++)if(r->devices[i].handle==handle)return &r->devices[i];
    return 0;
}
static int virtual_receive(struct Router* r,int client,const u8* ip) {
    for(u32 i=0;i<VIRTUAL_COUNT;i++) {
        struct VirtualDevice* d=&r->devices[i];
        if(!d->handle||!equal(d->address,ip+16,4))continue;
        if(guest_client(r,r->leases[client].mac)&&
           (d->flags!=1U||!equal(d->address,r->stats.ip,4)||
            ip[9]!=6||(be16(ip+22)!=80&&be16(ip+22)!=443))) {
            d->dropped++;r->stats.dropped_policy++;return 1;
        }
        if(r->config.setup_only&&d->flags!=1U){d->dropped++;r->stats.dropped_policy++;return 1;}
        if(d->flags==1U&&(ip[9]!=6||(be16(ip+22)!=80&&be16(ip+22)!=443)))continue;
        if(d->count==VIRTUAL_QUEUE){d->dropped++;return 1;}
        struct VirtualPacket* p=&d->packets[(d->head+d->count)%VIRTUAL_QUEUE];
        p->length=be16(ip+2);p->peer=r->leases[client].generation;p->client=(u16)client;
        copy(p->data,ip,p->length);d->count++;return 1;
    }
    return 0;
}
static u32 generation(u32* next) { if(!++*next)++*next;return *next; }
static int valid_ip(const u8* ip,u32 size) {
    if(size<20 || ip[0]!=0x45 || be16(ip+2)<20 || be16(ip+2)>size ||
       be16(ip+2)>1500 || (be16(ip+6)&0xbfffU) || !ip[8] || checksum(ip,20)) return 0;
    u32 n=be16(ip+2)-20U;const u8* p=ip+20;
    if(ip[9]==17) return n>=8 && be16(p+4)==n && (!be16(p+6)||!transport_checksum(ip));
    if(ip[9]==6) return n>=20 && (p[12]>>4)>=5 && (u32)(p[12]>>4)*4U<=n && !transport_checksum(ip);
    if(ip[9]==1) return n>=8 && !checksum(p,n);
    return 0;
}
static void fix_checksums(u8* ip) {
    u8* p=ip+20;u16 c;
    ip[10]=ip[11]=0;put16(ip+10,checksum(ip,20));
    if(ip[9]==1) {p[2]=p[3]=0;put16(p+2,checksum(p,be16(ip+2)-20U));}
    else {
        u32 offset=ip[9]==6?16:6;p[offset]=p[offset+1]=0;c=transport_checksum(ip);
        if(ip[9]==17&&!c)c=65535;
        put16(p+offset,c);
    }
}
static void ip_header(u8* ip,u32 n,u8 proto,const u8* src,const u8* dst) {
    zero(ip,20);ip[0]=0x45;put16(ip+2,(u16)n);ip[8]=64;ip[9]=proto;
    copy(ip+12,src,4);copy(ip+16,dst,4);
}
static void queue_init(struct Router* r) {
    r->up_queue.head=r->up_queue.tail=r->down_queue.head=r->down_queue.tail=NO_SLOT;
    r->up_queue.free=r->down_queue.free=0;
    for(u32 i=0;i<QUEUE_COUNT;i++)r->pending[i].next=(u16)(i+1<QUEUE_COUNT?i+1:NO_SLOT);
    for(u32 i=0;i<HOTSPOT_DOWNSTREAM_QUEUE;i++)
        r->downstream[i].next=(u16)(i+1<HOTSPOT_DOWNSTREAM_QUEUE?i+1:NO_SLOT);
}
static void up_remove(struct Router* r,u16 i) {
    struct Queue* q=&r->up_queue;struct Pending* p=&r->pending[i];
    if(p->previous!=NO_SLOT)r->pending[p->previous].next=p->next;else q->head=p->next;
    if(p->next!=NO_SLOT)r->pending[p->next].previous=p->previous;else q->tail=p->previous;
    p->length=0;p->next=q->free;q->free=i;q->count--;
}
static void down_remove(struct Router* r,u16 i) {
    struct Queue* q=&r->down_queue;struct Downstream* p=&r->downstream[i];
    if(p->previous!=NO_SLOT)r->downstream[p->previous].next=p->next;else q->head=p->next;
    if(p->next!=NO_SLOT)r->downstream[p->next].previous=p->previous;else q->tail=p->previous;
    p->length=0;p->next=q->free;q->free=i;q->count--;
    if(!q->count){r->downstream_blocked=0;r->control_streak=0;}
}
static void down_purge(struct Router* r,const u8* owner,int mapping) {
    for(u16 i=r->down_queue.head;i!=NO_SLOT;) {
        struct Downstream* p=&r->downstream[i];u16 next=p->next;
        if((owner&&equal(p->owner,owner,6))||(!owner&&(mapping<0||p->mapping==mapping))) {
            down_remove(r,i);r->stats.downstream_purged++;
        }
        i=next;
    }
}
static int down_setup_allowed(struct Router* r,const struct Downstream* p) {
    if(p->mapping!=NO_SLOT)return 0;
    if(p->virtual_handle){
        struct VirtualDevice* d=virtual_find(r,p->virtual_handle);
        return d&&d->flags==1U;
    }
    if(r->config.bridge_mode)return p->length>=42&&be16(p->frame+12)==0x0806&&
        be16(p->frame+20)==2&&equal(p->frame+22,r->config.mac,6)&&equal(p->frame+28,r->stats.ip,4);
    return p->dhcp_type||be16(p->frame+12)==0x0806;
}
static int down_valid(struct Router* r,const struct Downstream* p) {
    if(r->config.setup_only&&!down_setup_allowed(r,p))return 0;
    if(p->virtual_handle) {
        int found=0;
        for(u32 i=0;i<VIRTUAL_COUNT;i++)if(r->devices[i].handle==p->virtual_handle)found=1;
        if(!found)return 0;
    }
    if(p->client==NO_SLOT)return client_index(r,p->owner)<0;
    const struct Lease* l=&r->leases[p->client];
    if(l->state!=p->lease_state||l->generation!=p->lease_generation||!equal(l->mac,p->owner,6))return 0;
    if(p->mapping!=NO_SLOT) {
        const struct Mapping* m=&r->maps[p->mapping];
        if(!m->used||m->generation!=p->mapping_generation||m->client!=p->client)return 0;
    }
    return 1;
}
static const u8* policy_queue_owner(const struct Router* r,u32 dir,u16 slot) {
    if(dir) {
        const struct Downstream* p=&r->downstream[slot];
        if(p->control||p->mapping==NO_SLOT)return 0;
        return p->owner;
    }
    const struct Pending* p=&r->pending[slot];
    if(p->mapping>=HOTSPOT_MAX_NAT)return 0;
    const struct Mapping* m=&r->maps[p->mapping];
    if(!m->used||m->generation!=p->generation)return 0;
    return r->leases[m->client].mac;
}
static int policy_queued(const struct Router* r,u32 dir,const u8* mac) {
    const struct Queue* q=dir?&r->down_queue:&r->up_queue;
    for(u16 i=q->head;i!=NO_SLOT;i=dir?r->downstream[i].next:r->pending[i].next) {
        const u8* owner=policy_queue_owner(r,dir,i);if(owner&&equal(owner,mac,6))return 1;
    }
    return 0;
}
static int policy_admit(const struct Router* r,u32 dir,const u8* mac,u32 capacity) {
    const struct Queue* q=dir?&r->down_queue:&r->up_queue;
    if(!r->policy.configured||r->config.bridge_mode)return 1;
    if(q->count>=capacity)return 0;
    u32 spare=capacity-q->count-1U,missing=0;
    if(spare>=HOTSPOT_MAX_CLIENTS-1U)return 1;
    /* Reserve one opportunity for each active, currently unqueued MAC. A
     * continuous producer cannot refill every freed slot ahead of its peers. */
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++) {
        const struct Lease* l=&r->leases[i];
        if(l->state!=2||equal(l->mac,mac,6)||policy_find(r,l->mac)<0)continue;
        if(!policy_queued(r,dir,l->mac)&&++missing>spare)return 0;
    }
    return 1;
}
static u16 policy_pick(struct Router* r,u32 dir) {
    struct Queue* q=dir?&r->down_queue:&r->up_queue;
    struct PolicySchedule* s=&r->policy.schedule[dir];
    for(u32 visits=0;visits<HOTSPOT_MAX_CLIENTS;visits++) {
        struct PolicyDevice* d=&r->policy.devices[s->cursor];
        if(!s->credit)s->credit=1U<<d->policy.priority;
        if(d->present)for(u16 i=q->head;i!=NO_SLOT;i=dir?r->downstream[i].next:r->pending[i].next) {
            if(dir&&r->downstream[i].control)continue;
            const u8* mac=policy_queue_owner(r,dir,i);
            if(!mac)return i;
            if(!equal(mac,d->policy.mac,6))continue;
            u32 length=dir?be16(r->downstream[i].frame+16):r->pending[i].length;
            if(policy_gate(r,mac,dir,length))return i;
            break; /* Never let a smaller later packet overtake this MAC. */
        }
        s->credit=0;s->cursor=(s->cursor+1U)%HOTSPOT_MAX_CLIENTS;
    }
    return NO_SLOT;
}
static void frame_sent(struct Router* r,u8 type) {
    r->stats.tx_downstream++;
    if(type==2)r->stats.dhcp_offers++;
    else if(type==5)r->stats.dhcp_acks++;
    else if(type==6)r->stats.dhcp_naks++;
}
static int send_frame(struct Router* r,u8* frame,u32 n,const u8* owner,int mapping,u8 dhcp_type,int control) {
    if(n<60) {zero(frame+n,60-n);n=60;}
    struct Queue* q=&r->down_queue;
    int gate=mapping>=0?policy_gate(r,owner,1,be16(frame+16)):1;
    if(gate<0){policy_reject(r,owner,gate);return NET_ROUTE_AGAIN;}
    /* Preserve FIFO within bulk/control classes. Reserve local reply slots
       while a portal exists: WAN-first polling must not starve the app. */
    if(!q->count&&gate) {
        if(!r->config.send_downstream(r->config.downstream_context,frame,n)) {
            if(mapping>=0){policy_commit(r,owner,1,be16(frame+16));policy_scheduled(r,owner,1);}
            frame_sent(r,dhcp_type);return 0;
        }
        r->stats.downstream_backpressure++;
        r->downstream_blocked=1;r->downstream_busy_at=r->now;
    }
    u32 capacity=HOTSPOT_DOWNSTREAM_QUEUE;
    if(!control)for(u32 d=0;d<VIRTUAL_COUNT;d++)if(r->devices[d].handle){capacity-=CONTROL_RESERVE;break;}
    if(q->free==NO_SLOT||q->count>=capacity||(!control&&!policy_admit(r,1,owner,capacity))) {
        r->stats.dropped_full++;r->stats.downstream_full++;return NET_ROUTE_AGAIN;
    }
    u16 i=q->free;struct Downstream* p=&r->downstream[i];q->free=p->next;
    p->next=NO_SLOT;p->previous=q->tail;
    if(q->tail!=NO_SLOT)r->downstream[q->tail].next=i;else q->head=i;
    q->tail=i;q->count++;
    int client=mapping>=0?r->maps[mapping].client:client_index(r,owner);
    p->client=client<0?NO_SLOT:(u16)client;p->mapping=mapping<0?NO_SLOT:(u16)mapping;
    p->lease_state=client<0?0:r->leases[client].state;
    p->lease_generation=client<0?0:r->leases[client].generation;
    p->mapping_generation=mapping<0?0:r->maps[mapping].generation;
    p->dhcp_type=dhcp_type;p->control=(u8)!!control;p->since=r->now;p->length=(u16)n;
    p->virtual_handle=0;
    copy(p->owner,owner,6);copy(p->frame,frame,n);r->stats.downstream_queued++;
    if(q->count>r->stats.downstream_peak)r->stats.downstream_peak=q->count;
    return 0;
}
static u16 down_next(struct Router* r){
    u16 local=NO_SLOT,bulk=NO_SLOT;
    for(u16 i=r->down_queue.head;i!=NO_SLOT;i=r->downstream[i].next){
        if(r->downstream[i].control){if(local==NO_SLOT)local=i;}
        else if(bulk==NO_SLOT)bulk=i;
        if(local!=NO_SLOT&&bulk!=NO_SLOT)break;
    }
    if(bulk!=NO_SLOT&&r->policy.configured&&!r->config.bridge_mode)bulk=policy_pick(r,1);
    /* Priority is bounded and the streak survives poll boundaries. Neither
       continuous local requests nor continuous downloads can starve peers. */
    return local!=NO_SLOT&&(bulk==NO_SLOT||r->control_streak<CONTROL_BURST)?local:bulk;
}
static void down_poll(struct Router* r) {
    /* Many callers poll in the same tick. After a busy result, give DMA/radio
       one millisecond to progress instead of rebuilding the same frame in a
       CPU-speed retry loop. Successful bursts keep the full polling budget. */
    if(r->downstream_blocked&&(u32)(r->now-r->downstream_busy_at)<1U)return;
    r->downstream_blocked=0;
    for(u32 work=0;work<HOTSPOT_TX_POLL_BUDGET&&r->down_queue.head!=NO_SLOT;work++) {
        u16 i=down_next(r);if(i==NO_SLOT)break;
        struct Downstream* p=&r->downstream[i];
        if(!down_valid(r,p)) {down_remove(r,i);r->stats.downstream_purged++;continue;}
        if(p->mapping!=NO_SLOT) {
            int gate=policy_gate(r,p->owner,1,be16(p->frame+16));
            if(gate<0){policy_reject(r,p->owner,gate);down_remove(r,i);r->stats.downstream_purged++;continue;}
            if(!gate)break;
        }
        r->stats.downstream_retries++;
        if(r->config.send_downstream(r->config.downstream_context,p->frame,p->length)) {
            r->stats.downstream_backpressure++;
            r->downstream_blocked=1;r->downstream_busy_at=r->now;break;
        }
        if(p->control){if(r->control_streak<CONTROL_BURST)r->control_streak++;}else r->control_streak=0;
        if(p->mapping!=NO_SLOT){policy_commit(r,p->owner,1,be16(p->frame+16));policy_scheduled(r,p->owner,1);}
        frame_sent(r,p->dhcp_type);down_remove(r,i);
    }
}
static void drop_mapping(struct Router* r,u32 i) {
    struct Mapping* m=&r->maps[i];
    if(!m->used)return;
    u32 p=m->public_port-NET_ROUTE_NAT_PORT_FIRST;
    r->port_seen[p]=1;r->port_last[p]=r->now;r->port_mapping[p]=0;
    zero(m,sizeof(*m));
    for(u16 q=r->up_queue.head;q!=NO_SLOT;) {
        u16 next=r->pending[q].next;if(r->pending[q].mapping==i)up_remove(r,q);q=next;
    }
    down_purge(r,0,(int)i);
}
static void clear_client(struct Router* r,u32 i) {
    down_purge(r,r->leases[i].mac,-1);
    if(r->config.bridge_mode)for(u16 q=r->up_queue.head;q!=NO_SLOT;){
        u16 next=r->pending[q].next;if(r->pending[q].mapping==i)up_remove(r,q);q=next;
    }
    for(u32 m=0;m<HOTSPOT_MAX_NAT;m++)if(r->maps[m].used&&r->maps[m].client==i)drop_mapping(r,m);
    zero(&r->leases[i],sizeof(r->leases[i]));
}
static void expire(struct Router* r) {
    /* A receive batch often shares one millisecond; do not scan 1024 mappings
     * for every frame in that batch. Direct lifecycle purges are never deferred. */
    if(r->expired_valid&&r->expired_at==r->now)return;
    r->expired_valid=1;r->expired_at=r->now;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++) {
        struct Lease* l=&r->leases[i];
        if(l->state && (u32)(r->now-l->since)>=(l->state==2?LEASE_MS:OFFER_MS)) {
            clear_client(r,i);r->stats.dropped_expired++;
        }
    }
    for(u32 i=0;i<HOTSPOT_MAX_NAT;i++) {
        struct Mapping* m=&r->maps[i];
        u32 timeout=m->closing?10000U:(m->protocol==6?300000U:(m->protocol==17?60000U:30000U));
        if(m->used&&(u32)(r->now-m->last)>=timeout) {drop_mapping(r,i);r->stats.dropped_expired++;}
    }
    for(u16 i=r->up_queue.head;i!=NO_SLOT;) {
        u16 next=r->pending[i].next;
        const u8* owner=r->config.bridge_mode?0:policy_queue_owner(r,0,i);
        u32 ttl=owner?policy_queue_ttl(r,owner,0):HOTSPOT_QUEUE_TTL_MS;
        if((u32)(r->now-r->pending[i].since)>=ttl) {
            up_remove(r,i);r->stats.dropped_expired++;
        }
        i=next;
    }
    for(u16 i=r->down_queue.head;i!=NO_SLOT;) {
        struct Downstream* p=&r->downstream[i];u16 next=p->next;
        u32 ttl=p->mapping!=NO_SLOT?policy_queue_ttl(r,p->owner,1):HOTSPOT_QUEUE_TTL_MS;
        if((u32)(r->now-p->since)>=ttl) {
            down_remove(r,i);r->stats.dropped_expired++;r->stats.downstream_expired++;
        }else if(!down_valid(r,p)) {down_remove(r,i);r->stats.downstream_purged++;}
        i=next;
    }
}
static int client_index(const struct Router* r,const u8* mac) {
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)
        if(r->leases[i].state && r->leases[i].state!=3 && equal(mac,r->leases[i].mac,6))return (int)i;
    return -1;
}
#include "hotspot_reservations.inc"
static int lease_slot(struct Router* r,const u8* mac) {
    int i=client_index(r,mac);if(i>=0)return i;
    i=reservation_index(r,mac);
    if(i>=0)return lease_address(r,mac,r->reservations[i].address);
    u8 address[4];copy(address,r->stats.ip,4);
    for(u32 host=100;host<100+HOTSPOT_MAX_CLIENTS;host++) {
        address[3]=(u8)host;
        if(!address_available(r,mac,address))continue;
        return lease_address(r,mac,address);
    }
    return -1;
}
static void dhcp_reply(struct Router* r,const u8* request,int index,u8 type) {
    u8* frame=r->scratch;zero(frame,600);
    u8* ip=frame+14;u8* udp=ip+20;u8* b=udp+8;
    int broadcast=(be16(request+10)&0x8000U)||ip_zero(request+12)||type==6;
    /* This is an AP, not a shared Ethernet segment: deliver to the validated
     * requesting station only, keeping IPv4 broadcast for unconfigured clients.
     * Retrying partial driver broadcast fanout would duplicate earlier peers. */
    copy(frame,request+28,6);
    copy(frame+6,r->config.mac,6);put16(frame+12,0x0800);
    b[0]=2;b[1]=1;b[2]=6;copy(b+4,request+4,4);copy(b+10,request+10,2);
    if(type!=6&&index>=0) {
        copy(b+12,request+12,4);copy(b+16,r->leases[index].ip,4);
    }
    copy(b+20,r->stats.ip,4);copy(b+28,request+28,6);put32(b+236,0x63825363U);
    u32 n=240;b[n++]=53;b[n++]=1;b[n++]=type;
    b[n++]=54;b[n++]=4;copy(b+n,r->stats.ip,4);n+=4;
    if(type!=6) {
        b[n++]=1;b[n++]=4;copy(b+n,r->stats.subnet,4);n+=4;
        b[n++]=3;b[n++]=4;copy(b+n,r->stats.ip,4);n+=4;
        if(unicast(r->stats.dns)) {b[n++]=6;b[n++]=4;copy(b+n,r->stats.dns,4);n+=4;}
        b[n++]=51;b[n++]=4;put32(b+n,LEASE_MS/1000);n+=4;
        b[n++]=58;b[n++]=4;put32(b+n,1800);n+=4;
        b[n++]=59;b[n++]=4;put32(b+n,3150);n+=4;
    }
    b[n++]=255;if(n<300)n=300;
    const u8 all[4]={255,255,255,255};
    ip_header(ip,28+n,17,r->stats.ip,broadcast?all:request+12);
    put16(udp,67);put16(udp+2,68);put16(udp+4,(u16)(8+n));fix_checksums(ip);
    send_frame(r,frame,42+n,request+28,-1,type,1);
}
static void dhcp(struct Router* r,const u8* frame,const u8* ip) {
    const u8* b=ip+28;u32 n=be16(ip+2)-28U;
    if(n<240 || b[0]!=1 || b[1]!=1 || b[2]!=6 || b[3] || !ip_zero(b+24) ||
       !equal(b+28,frame+6,6) || be32(b+236)!=0x63825363U ||
       (!ip_zero(ip+12)&&!equal(ip+12,b+12,4))) {r->stats.dropped_malformed++;return;}
    u8 type=0,requested[4]={0},server[4]={0};int has_request=0,has_server=0,ended=0;
    for(u32 p=240;p<n;) {
        u8 tag=b[p++];if(tag==255){ended=1;break;}if(!tag)continue;
        if(p>=n)goto malformed;
        u32 len=b[p++];if(len>n-p)goto malformed;
        if(tag==53) {if(len!=1||type)goto malformed;type=b[p];}
        else if(tag==50) {if(len!=4||has_request)goto malformed;copy(requested,b+p,4);has_request=1;}
        else if(tag==54) {if(len!=4||has_server)goto malformed;copy(server,b+p,4);has_server=1;}
        else if(tag==52)goto malformed; /* No overloaded option fields. */
        p+=len;
    }
    if(!ended||!type)goto malformed;
    int i=client_index(r,frame+6);
    if(has_server&&!equal(server,r->stats.ip,4)) {
        if(i>=0&&r->leases[i].state==1)clear_client(r,(u32)i);
        return;
    }
    if(type==1) {
        if(!ip_zero(b+12))goto malformed;
        i=lease_slot(r,frame+6);if(i<0){r->stats.dropped_full++;return;}
        policy_dhcp(r,frame+6,r->leases[i].ip,b,n,ip[8]);
        if(r->leases[i].state==1)r->leases[i].since=r->now;
        dhcp_reply(r,b,i,2);return;
    }
    if(type==3) {
        if(has_request&&!ip_zero(b+12))goto malformed;
        if(has_server&&!has_request)goto malformed;
        const u8* wanted=has_request?requested:b+12;
        if(i<0&&!has_server)i=lease_address(r,frame+6,wanted);
        if(i<0||!equal(wanted,r->leases[i].ip,4)) {dhcp_reply(r,b,-1,6);return;}
        policy_dhcp(r,frame+6,r->leases[i].ip,b,n,ip[8]);
        r->leases[i].state=2;r->leases[i].static_client=0;
        r->leases[i].since=r->now;dhcp_reply(r,b,i,5);return;
    }
    if(type==7) {
        if(i>=0&&has_server&&equal(b+12,r->leases[i].ip,4))clear_client(r,(u32)i);
    } else if(type==4) {
        if(i>=0&&has_server&&has_request&&equal(requested,r->leases[i].ip,4)) {
            u8 declined[4];copy(declined,r->leases[i].ip,4);
            clear_client(r,(u32)i);r->leases[i].state=3;r->leases[i].since=r->now;
            copy(r->leases[i].ip,declined,4);
        }
    } else r->stats.dropped_policy++;
    return;
malformed:
    r->stats.dropped_malformed++;
}
static void arp(struct Router* r,const u8* frame,u32 n) {
    const u8* a=frame+14;
    if(n<42||be16(a)!=1||be16(a+2)!=0x0800||a[4]!=6||a[5]!=4||
       !equal(a+8,frame+6,6)||(be16(a+6)!=1&&be16(a+6)!=2)) {r->stats.dropped_malformed++;return;}
    if(be16(a+6)!=1||!equal(a+24,r->stats.ip,4))return;
    int i=client_index(r,frame+6);
    if(!ip_zero(a+14))i=reserved_source(r,frame+6,a+14);
    if(!ip_zero(a+14)&&(i<0||r->leases[i].state!=2||!equal(a+14,r->leases[i].ip,4))) {
        r->stats.dropped_policy++;return;
    }
    if(i>=0&&r->leases[i].state==2)policy_observe(r,frame+6,a+14,0);
    u8* out=r->scratch;zero(out,60);copy(out,frame+6,6);copy(out+6,r->config.mac,6);put16(out+12,0x0806);
    u8* p=out+14;copy(p,a,8);put16(p+6,2);copy(p+8,r->config.mac,6);copy(p+14,r->stats.ip,4);
    copy(p+18,frame+6,6);copy(p+24,a+14,4);send_frame(r,out,60,frame+6,-1,0,1);
}
static int destination_allowed(struct Router* r,const u8* ip) {
    if(!unicast(ip)||lan(r,ip)||equal(ip,r->config.uplink.ip,4))return 0;
    if(r->config.isolate_upstream&&!internet_address(ip))return 0;
    int broadcast=1,network=1;
    for(u32 i=0;i<4;i++) {
        if(ip[i]!=(u8)(r->config.uplink.ip[i]|(u8)~r->config.uplink.subnet[i]))broadcast=0;
        if(ip[i]!=(u8)(r->config.uplink.ip[i]&r->config.uplink.subnet[i]))network=0;
    }
    return !broadcast&&!network;
}
static int allocate_port(struct Router* r) {
    for(u32 n=0;n<PORT_COUNT;n++) {
        u32 p=r->port_cursor++%PORT_COUNT;
        if(r->port_seen[p]&&(u32)(r->now-r->port_last[p])<PORT_HOLD_MS)continue;
        if(!r->port_mapping[p])return (int)(NET_ROUTE_NAT_PORT_FIRST+p);
    }
    return -1;
}
static void outbound(struct Router* r,int client,const u8* ip) {
    const u8* p=ip+20;u8 proto=ip[9];
    if(r->config.setup_only||!r->config.uplink.ready||ip[8]<=1||!destination_allowed(r,ip+16)||
       (guest_client(r,r->leases[client].mac)&&!guest_destination(r,ip+16))||(proto==1&&(p[0]!=8||p[1]))) {
        r->stats.dropped_policy++;return;
    }
    u16 local=be16(p+(proto==1?4:0)),remote=proto==1?0:be16(p+2);
    if(proto!=1&&(!local||!remote)) {r->stats.dropped_policy++;return;}
    int gate=policy_gate(r,r->leases[client].mac,0,be16(ip+2));
    if(gate<0){policy_reject(r,r->leases[client].mac,gate);return;}
    int index=-1,free_slot=-1;
    for(u32 i=0;i<HOTSPOT_MAX_NAT;i++) {
        struct Mapping* m=&r->maps[i];
        if(!m->used) {if(free_slot<0)free_slot=(int)i;continue;}
        if(m->client==client&&m->protocol==proto&&m->local_port==local&&m->remote_port==remote&&
           equal(m->remote,ip+16,4)) {index=(int)i;break;}
    }
    if(index<0) {
        if(proto==6&&(p[13]&0x17U)!=2U){r->stats.dropped_policy++;return;}
        int port=free_slot<0?-1:allocate_port(r);
        if(port<0){r->stats.dropped_full++;return;}
        index=free_slot;struct Mapping* m=&r->maps[index];zero(m,sizeof(*m));
        m->used=1;m->client=(u8)client;m->protocol=proto;m->local_port=local;m->remote_port=remote;
        m->public_port=(u16)port;copy(m->remote,ip+16,4);
        m->generation=generation(&r->mapping_generation);
        r->port_mapping[port-NET_ROUTE_NAT_PORT_FIRST]=(u16)(index+1);
    }
    struct Mapping* m=&r->maps[index];m->last=r->now;
    if(proto==6&&(p[13]&5U))m->closing=1;
    u8* packet=r->scratch;u32 n=be16(ip+2);copy(packet,ip,n);packet[8]--;
    copy(packet+12,r->config.uplink.ip,4);put16(packet+20+(proto==1?4:0),m->public_port);fix_checksums(packet);
    struct Queue* q=&r->up_queue;
    if(!q->count&&gate) {
        int result=r->config.send_upstream(r->config.upstream_context,packet,n);
        if(result==NET_ROUTE_OK){policy_commit(r,r->leases[client].mac,0,n);policy_scheduled(r,r->leases[client].mac,0);r->stats.tx_upstream++;return;}
        if(result!=NET_ROUTE_AGAIN){r->stats.tx_errors++;return;}
    }
    if(q->free==NO_SLOT||!policy_admit(r,0,r->leases[client].mac,QUEUE_COUNT)){r->stats.dropped_full++;return;}
    u16 slot=q->free;struct Pending* wait=&r->pending[slot];q->free=wait->next;
    wait->length=(u16)n;wait->mapping=(u16)index;wait->generation=m->generation;
    wait->since=r->now;copy(wait->packet,packet,n);
    wait->next=NO_SLOT;wait->previous=q->tail;
    if(q->tail!=NO_SLOT)r->pending[q->tail].next=slot;else q->head=slot;
    q->tail=slot;q->count++;
}

static int validate_uplink(const struct NetRouteConfig* u,const u8 address[4],u32 isolated,u32 offline) {
    if((isolated||offline)&&!u->ready)return NET_ROUTE_OK;
    if(u->version!=NET_ROUTE_VERSION||u->size<sizeof(*u)||!u->ready||u->mtu<1500||!unicast(u->ip))return NET_ROUTE_DOWN;
    u32 mask=be32(u->subnet),inverse=~mask;
    if(!mask||(inverse&(inverse+1U)))return NET_ROUTE_INVALID;
    /* Check interval overlap, not only whether the LAN gateway is on-link. */
    u32 low=be32(u->ip)&mask,high=low|inverse;
    u32 base=be32(address)&0xffffff00U;
    if(!isolated&&low<=(base|255U)&&high>=base)return HOTSPOT_ROUTER_COLLISION;
    return NET_ROUTE_OK;
}
static void update_dns(struct Router* r,const struct NetRouteConfig* u) {
    zero(r->stats.dns,4);
    const u8* dns=ip_zero(r->config.dns_address)?u->dns:r->config.dns_address;
    if(unicast(dns)&&!lan(r,dns)&&(!r->config.isolate_upstream||internet_address(dns))&&
       (!r->config.guest_client||guest_destination(r,dns)))copy(r->stats.dns,dns,4);
    else if(r->config.isolate_upstream){
        const u8 fallback[][4]={{1,1,1,1},{8,8,8,8},{9,9,9,9}};
        for(u32 i=0;i<sizeof(fallback)/sizeof(fallback[0]);i++)
            if(!r->config.guest_client||guest_destination(r,fallback[i])){copy(r->stats.dns,fallback[i],4);break;}
    }
}
int hotspot_router_init(struct HotspotRouter* memory,const struct HotspotRouterConfig* config,u32 now) {
    if(!memory||!config||!config->send_upstream||!config->send_downstream||!mac_valid(config->mac))return NET_ROUTE_INVALID;
    const u8 default_lan[4]={192,168,137,1};
    const u8* address=ip_zero(config->lan_address)?default_lan:config->lan_address;
    if(config->isolate_upstream>1U||config->setup_only>1U||config->allow_offline>1U||config->bridge_mode>1U)return NET_ROUTE_INVALID;
    if(config->guest_client&&(!config->isolate_upstream||config->bridge_mode))return NET_ROUTE_INVALID;
    if(!config->bridge_mode&&(!unicast(address)||!address[3]||address[3]==255||
       (address[3]>=100&&address[3]<100+HOTSPOT_MAX_CLIENTS)))return NET_ROUTE_INVALID;
    int rc=validate_uplink(&config->uplink,address,config->isolate_upstream||config->bridge_mode,config->setup_only||config->allow_offline);if(rc)return rc;
    zero(memory,sizeof(*memory));struct Router* r=state(memory);r->magic=MAGIC;r->now=now;
    queue_init(r);
    copy(&r->config,config,sizeof(*config));
    copy(r->stats.ip,address,4);
    r->stats.subnet[0]=r->stats.subnet[1]=r->stats.subnet[2]=255;
    update_dns(r,&config->uplink);
    if(config->bridge_mode){
        zero(r->stats.ip,4);zero(r->stats.subnet,4);
        if(config->uplink.ready){copy(r->stats.ip,config->uplink.ip,4);copy(r->stats.subnet,config->uplink.subnet,4);}
    }
    return NET_ROUTE_OK;
}
int hotspot_router_reconfigure(struct HotspotRouter* memory,const struct NetRouteConfig* u,u32 now) {
    if(!memory||!u)return NET_ROUTE_INVALID;
    struct Router* r=state(memory);
    if(r->magic!=MAGIC)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    int rc=validate_uplink(u,r->stats.ip,r->config.isolate_upstream||r->config.bridge_mode,r->config.setup_only||r->config.allow_offline);if(rc)return rc;
    const struct NetRouteConfig* old=&r->config.uplink;
    int changed=!equal(old->ip,u->ip,4)||!equal(old->subnet,u->subnet,4)||
        !equal(old->gateway,u->gateway,4)||!equal(old->dns,u->dns,4)||
        old->mtu!=u->mtu||(!old->ready)!=(!u->ready)||!equal(old->mac,u->mac,6);
    r->now=now;
    if(changed) {
        /* Do not reset the port cursor/quarantine: late replies must not match
         * a newly allocated tuple, even when the public IPv4 address is reused. */
        for(u32 i=0;i<HOTSPOT_MAX_NAT;i++)drop_mapping(r,i);
        while(r->up_queue.head!=NO_SLOT)up_remove(r,r->up_queue.head);
        down_purge(r,0,-1);
    }
    copy(&r->config.uplink,u,sizeof(*u));
    update_dns(r,u);
    if(r->config.bridge_mode){
        zero(r->stats.ip,4);zero(r->stats.subnet,4);
        if(u->ready){copy(r->stats.ip,u->ip,4);copy(r->stats.subnet,u->subnet,4);copy(r->config.mac,u->mac,6);}
    }
    expire(r);
    return NET_ROUTE_OK;
}
int hotspot_router_set_setup_only(struct HotspotRouter* memory,u32 setup_only,u32 now) {
    if(!memory||setup_only>1U)return NET_ROUTE_INVALID;
    struct Router* r=state(memory);
    if(r->magic!=MAGIC)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    if(!setup_only){
        int rc=validate_uplink(&r->config.uplink,r->stats.ip,r->config.isolate_upstream||r->config.bridge_mode,r->config.allow_offline);
        if(rc)return rc;
    }
    r->busy=1;r->now=now;r->config.setup_only=setup_only;
    if(setup_only){
        /* Keep leases and portal sessions; quarantine old NAT ports so late
           responses cannot attach to a new mapping after setup completes. */
        for(u32 i=0;i<HOTSPOT_MAX_NAT;i++)drop_mapping(r,i);
        while(r->up_queue.head!=NO_SLOT)up_remove(r,r->up_queue.head);
        for(u16 i=r->down_queue.head;i!=NO_SLOT;){
            u16 next=r->downstream[i].next;
            if(!down_setup_allowed(r,&r->downstream[i])){down_remove(r,i);r->stats.downstream_purged++;}
            i=next;
        }
        for(u32 i=0;i<VIRTUAL_COUNT;i++){
            struct VirtualDevice* d=&r->devices[i];
            if(d->handle&&d->flags!=1U){
                d->dropped+=d->count;d->head=d->count=0;zero(d->packets,sizeof(d->packets));
            }
        }
    }
    r->busy=0;return NET_ROUTE_OK;
}
#include "hotspot_bridge.inc"
void hotspot_router_poll(struct HotspotRouter* memory,u32 now) {
    if(!memory)return;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->busy)return;
    r->busy=1;r->now=now;expire(r);
    for(u32 work=0;work<HOTSPOT_TX_POLL_BUDGET&&r->up_queue.head!=NO_SLOT;work++) {
        u16 q=r->policy.configured&&!r->config.bridge_mode?policy_pick(r,0):r->up_queue.head;
        if(q==NO_SLOT)break;
        struct Pending* p=&r->pending[q];
        if(r->config.setup_only||(!r->config.bridge_mode&&!r->config.uplink.ready)){up_remove(r,q);continue;}
        if(r->config.bridge_mode){
            if(p->mapping>=HOTSPOT_MAX_CLIENTS||r->leases[p->mapping].bridge_side!=1||
               r->leases[p->mapping].generation!=p->generation){up_remove(r,q);continue;}
        }else{
            struct Mapping* m=&r->maps[p->mapping];
            if(!m->used||m->generation!=p->generation){up_remove(r,q);continue;}
            int gate=policy_gate(r,r->leases[m->client].mac,0,p->length);
            if(gate<0){policy_reject(r,r->leases[m->client].mac,gate);up_remove(r,q);continue;}
            if(!gate)break;
        }
        int result=r->config.send_upstream(r->config.upstream_context,p->packet,p->length);
        if(result==NET_ROUTE_AGAIN)break;
        if(result==NET_ROUTE_OK) {
            if(!r->config.bridge_mode){const u8* mac=r->leases[r->maps[p->mapping].client].mac;policy_commit(r,mac,0,p->length);policy_scheduled(r,mac,0);}
            r->stats.tx_upstream++;
        }else r->stats.tx_errors++;
        up_remove(r,q);
    }
    down_poll(r);
    r->busy=0;
}
void hotspot_router_receive(struct HotspotRouter* memory,const u8* frame,u32 n) {
    if(!memory)return;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->busy)return;
    r->busy=1;r->stats.rx_downstream++;expire(r);
    if(r->config.bridge_mode){bridge_receive(r,frame,n,1);goto done;}
    if(!frame||n<14||n>1518){r->stats.dropped_malformed++;goto done;}
    if(!mac_valid(frame+6)||equal(frame+6,r->config.mac,6)||
       (!equal(frame,r->config.mac,6)&&!broadcast_mac(frame))) {r->stats.dropped_policy++;goto done;}
    if(be16(frame+12)==0x0806) {arp(r,frame,n);goto done;}
    if(be16(frame+12)!=0x0800){r->stats.dropped_policy++;goto done;}
    const u8* ip=frame+14;
    if(!valid_ip(ip,n-14)){r->stats.dropped_malformed++;goto done;}
    if(ip[9]==17&&be16(ip+20)==68&&be16(ip+22)==67&&
       (equal(ip+16,r->stats.ip,4)||be32(ip+16)==0xffffffffU)) {dhcp(r,frame,ip);goto done;}
    int client=equal(frame,r->config.mac,6)?reserved_source(r,frame+6,ip+12):-1;
    if(client<0||r->leases[client].state!=2||!equal(ip+12,r->leases[client].ip,4)||
       !equal(frame,r->config.mac,6)) {r->stats.dropped_policy++;goto done;}
    policy_observe(r,frame+6,ip+12,ip[8]);
    if(virtual_receive(r,client,ip))goto done;
    if(r->config.setup_only){r->stats.dropped_policy++;goto done;}
    if(!guest_client(r,frame+6)&&equal(ip+16,r->stats.ip,4)&&ip[9]==1&&ip[20]==8&&!ip[21]) {
        u8* reply=r->scratch;u32 size=be16(ip+2);copy(reply,frame+6,6);copy(reply+6,r->config.mac,6);
        put16(reply+12,0x0800);copy(reply+14,ip,size);u8* out=reply+14;
        copy(out+16,ip+12,4);copy(out+12,r->stats.ip,4);out[8]=64;out[20]=0;
        fix_checksums(out);send_frame(r,reply,size+14,frame+6,-1,0,1);goto done;
    }
    outbound(r,client,ip);
done:
    r->busy=0;
}
int hotspot_router_upstream(void* memory,const u8* ip,u32 length,u32 now) {
    if(!memory)return 0;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->busy||r->config.bridge_mode)return 0;
    r->now=now;expire(r);
    /* Identify a complete tuple before claiming ownership. Non-initial fragments
     * cannot be identified and must not be confused with host traffic. */
    if(!ip||length<28||(ip[0]>>4)!=4||!equal(ip+16,r->config.uplink.ip,4)||
       (be16(ip+6)&0x1fffU))return 0;
    u32 ihl=(ip[0]&15U)*4U;if(ihl<20||ihl+8>length)return 0;
    const u8* p=ip+ihl;u8 proto=ip[9];
    if(proto!=1&&proto!=6&&proto!=17)return 0;
    if(proto==1&&(p[0]!=0||p[1]))return 0;
    u16 public_port=be16(p+(proto==1?4:2)),remote=proto==1?0:be16(p);
    if(public_port<NET_ROUTE_NAT_PORT_FIRST||public_port>NET_ROUTE_NAT_PORT_LAST)return 0;
    if(r->config.setup_only||!r->config.uplink.ready){r->stats.dropped_policy++;return 1;}
    unsigned slot=r->port_mapping[public_port-NET_ROUTE_NAT_PORT_FIRST];
    if(!slot)return 0;
    int index=(int)slot-1;const struct Mapping* match=&r->maps[index];
    if(!match->used||match->protocol!=proto||match->remote_port!=remote||!equal(match->remote,ip+12,4))return 0;
    r->stats.rx_upstream++;
    if(!valid_ip(ip,length)){r->stats.dropped_malformed++;return 1;}
    if(ip[8]<=1){r->stats.dropped_policy++;return 1;}
    r->busy=1;struct Mapping* m=&r->maps[index];struct Lease* l=&r->leases[m->client];
    m->last=now;if(proto==6&&(p[13]&5U))m->closing=1;
    u8* frame=r->scratch;u32 size=be16(ip+2);copy(frame,l->mac,6);copy(frame+6,r->config.mac,6);put16(frame+12,0x0800);
    copy(frame+14,ip,size);u8* out=frame+14;copy(out+16,l->ip,4);out[8]--;
    put16(out+20+(proto==1?4:2),m->local_port);fix_checksums(out);send_frame(r,frame,size+14,l->mac,index,0,0);
    r->busy=0;return 1;
}
void hotspot_router_status(const struct HotspotRouter* memory,struct HotspotRouterStatus* out) {
    if(!out)return;
    zero(out,sizeof(*out));if(!memory)return;
    const struct Router* r=cstate(memory);if(r->magic!=MAGIC)return;
    copy(out,&r->stats,sizeof(*out));
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(r->leases[i].state==2)out->leases++;
    for(u32 i=0;i<HOTSPOT_MAX_NAT;i++)if(r->maps[i].used)out->mappings++;
    out->pending=r->up_queue.count;out->downstream_pending=r->down_queue.count;
}
int hotspot_router_client_ip(const struct HotspotRouter* memory,const u8 mac[6],u8 ip[4]) {
    if(!memory||!mac||!ip)return 0;
    const struct Router* r=cstate(memory);
    if(r->magic!=MAGIC)return 0;
    int i=client_index(r,mac);
    if(i<0||r->leases[i].state!=2)return 0;
    copy(ip,r->leases[i].ip,4);return 1;
}
void hotspot_router_forget_client(struct HotspotRouter* memory,const u8 mac[6]) {
    if(!memory||!mac)return;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->busy)return;
    down_purge(r,mac,-1);
    int i=client_index(r,mac);if(i>=0)clear_client(r,(u32)i);
}
int hotspot_router_virtual_add(struct HotspotRouter* memory,u32 handle,const u8 address[4],u32 flags) {
    if(!memory||!handle||!address||!unicast(address)||flags>1U||
       address[3]==0||address[3]==255||(address[0]==169&&address[1]==254))return NET_ROUTE_INVALID;
    struct Router* r=state(memory);
    if(r->magic!=MAGIC)return NET_ROUTE_DOWN;
    if(r->busy)return NET_ROUTE_BUSY;
    if(r->config.bridge_mode&&(!r->config.uplink.ready||flags!=1U||!equal(address,r->stats.ip,4)))return NET_ROUTE_INVALID;
    /* The router's own HTTP endpoint may share its LAN gateway address, but
       aliases must never steal a client's lease or other on-link address. */
    if(lan(r,address)&&(!equal(address,r->stats.ip,4)||flags!=1U))return NET_ROUTE_INVALID;
    struct VirtualDevice* free=0;
    for(u32 i=0;i<VIRTUAL_COUNT;i++) {
        struct VirtualDevice* d=&r->devices[i];
        if(d->handle&&(d->handle==handle||equal(d->address,address,4)))return HOTSPOT_VIRTUAL_EXISTS;
        if(!d->handle&&!free)free=d;
    }
    if(!free)return HOTSPOT_VIRTUAL_LIMIT;
    /* Late packets for older NAT transactions must not bypass a new alias. */
    for(u32 i=0;i<HOTSPOT_MAX_NAT;i++)if(r->maps[i].used&&equal(r->maps[i].remote,address,4)&&
       (!flags||(r->maps[i].protocol==6&&(r->maps[i].remote_port==80||r->maps[i].remote_port==443))))drop_mapping(r,i);
    zero(free,sizeof(*free));free->handle=handle;free->flags=flags;copy(free->address,address,4);
    return 0;
}
int hotspot_router_virtual_remove(struct HotspotRouter* memory,u32 handle) {
    if(!memory)return NET_ROUTE_DOWN;
    struct Router* r=state(memory);if(r->magic!=MAGIC)return NET_ROUTE_DOWN;
    if(r->busy)return NET_ROUTE_BUSY;
    struct VirtualDevice* d=virtual_find(r,handle);if(!d)return NET_ROUTE_INVALID;
    for(u16 i=r->down_queue.head;i!=NO_SLOT;) {
        u16 next=r->downstream[i].next;
        if(r->downstream[i].virtual_handle==handle)down_remove(r,i);
        i=next;
    }
    zero(d,sizeof(*d));return 0;
}
int hotspot_router_virtual_recv(struct HotspotRouter* memory,u32 handle,u8 packet[1500],u32* length,u32* peer) {
    if(!memory||!packet||!length||!peer)return NET_ROUTE_INVALID;
    *length=*peer=0;
    struct Router* r=state(memory);if(r->magic!=MAGIC)return NET_ROUTE_DOWN;
    if(r->busy)return NET_ROUTE_BUSY;
    struct VirtualDevice* d=virtual_find(r,handle);if(!d)return NET_ROUTE_INVALID;
    if(r->config.bridge_mode&&(!r->config.uplink.ready||!equal(d->address,r->stats.ip,4)))return NET_ROUTE_AGAIN;
    if(r->config.setup_only&&d->flags!=1U)return NET_ROUTE_DOWN;
    while(d->count) {
        struct VirtualPacket* p=&d->packets[d->head];
        d->head=(d->head+1U)%VIRTUAL_QUEUE;d->count--;
        const struct Lease* l=&r->leases[p->client];
        if(l->state!=2||l->generation!=p->peer||!equal(l->ip,p->data+12,4)){d->dropped++;zero(p,sizeof(*p));continue;}
        *length=p->length;*peer=p->peer;copy(packet,p->data,p->length);zero(p,sizeof(*p));return 0;
    }
    return NET_ROUTE_AGAIN;
}
int hotspot_router_virtual_send(struct HotspotRouter* memory,u32 handle,const u8* packet,u32 length,u32 peer) {
    if(!memory||!packet||!peer||length>1500||!valid_ip(packet,length)||be16(packet+2)!=length)return NET_ROUTE_INVALID;
    struct Router* r=state(memory);if(r->magic!=MAGIC)return NET_ROUTE_DOWN;
    if(r->busy)return NET_ROUTE_BUSY;
    struct VirtualDevice* d=virtual_find(r,handle);
    if(d&&r->config.bridge_mode&&(!r->config.uplink.ready||!equal(d->address,r->stats.ip,4)))return NET_ROUTE_AGAIN;
    if(d&&r->config.setup_only&&d->flags!=1U)return NET_ROUTE_DOWN;
    if(!d||!equal(packet+12,d->address,4)||
       (d->flags==1U&&(packet[9]!=6||(be16(packet+20)!=80&&be16(packet+20)!=443))))return NET_ROUTE_INVALID;
    int client=-1;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(r->leases[i].state==2&&r->leases[i].generation==peer&&
        equal(r->leases[i].ip,packet+16,4)){client=(int)i;break;}
    if(client<0)return NET_ROUTE_INVALID;
    if(guest_client(r,r->leases[client].mac)&&(d->flags!=1U||!equal(d->address,r->stats.ip,4)))return NET_ROUTE_INVALID;
    /* Unlike forwarded NAT traffic, the application can retain and retry its
       packet. Backpressure is not a drop and must not consume queue state. */
    if(r->down_queue.free==NO_SLOT)return NET_ROUTE_AGAIN;
    r->busy=1;
    u8* frame=r->scratch;copy(frame,r->leases[client].mac,6);copy(frame+6,r->config.mac,6);
    put16(frame+12,0x0800);copy(frame+14,packet,length);
    u16 count=r->down_queue.count;
    int rc=send_frame(r,frame,length+14,r->leases[client].mac,-1,0,1);
    if(!rc){d->sent++;if(r->down_queue.count>count)r->downstream[r->down_queue.tail].virtual_handle=handle;}
    r->busy=0;return rc;
}
int hotspot_router_virtual_status(const struct HotspotRouter* memory,u32 handle,u32* pending,u32* dropped,u32* sent) {
    if(!memory||!pending||!dropped||!sent)return NET_ROUTE_INVALID;
    const struct Router* r=cstate(memory);if(r->magic!=MAGIC)return NET_ROUTE_DOWN;
    for(u32 i=0;i<VIRTUAL_COUNT;i++)if(handle&&r->devices[i].handle==handle) {
        const struct VirtualDevice* d=&r->devices[i];*pending=d->count;*dropped=d->dropped;*sent=d->sent;return 0;
    }
    return NET_ROUTE_INVALID;
}
void hotspot_router_reset(struct HotspotRouter* memory) { if(memory)zero(memory,sizeof(*memory)); }
