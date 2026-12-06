/* Per-MAC state deliberately survives lease/NAT removal. All callers serialize. */
typedef char policy_abi_check[sizeof(struct WifiDevicePolicy)==56&&
    sizeof(struct WifiDeviceInfo)==304&&sizeof(struct WifiDeviceUsage)==56?1:-1];
static u64 policy_add(u64 a,u64 b){return ~(u64)0-a<b?~(u64)0:a+b;}
static void policy_inc(u32* value){if(*value!=0xffffffffU)++*value;}
static u32 policy_seconds(u64 value){return value>0xffffffffU?0xffffffffU:(u32)value;}
static int policy_find(const struct Router* r,const u8* mac) {
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(r->policy.devices[i].present&&
        equal(r->policy.devices[i].policy.mac,mac,6))return (int)i;
    return -1;
}
static int policy_tracking(const struct Router* r) {
    return !r->config.bridge_mode&&(r->config.isolate_upstream||r->policy.configured);
}
static struct PolicyDevice* policy_get(struct Router* r,const u8* mac) {
    int index=policy_find(r,mac);if(index>=0)return &r->policy.devices[index];
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(!r->policy.devices[i].present) {
        struct PolicyDevice* d=&r->policy.devices[i];zero(d,sizeof(*d));d->present=1;
        d->policy.size=sizeof(d->policy);d->policy.priority=1;copy(d->policy.mac,mac,6);
        d->tokens[0]=d->tokens[1]=POLICY_TOKEN_BITS;d->token_ms[0]=d->token_ms[1]=r->now;
        return d;
    }
    return 0;
}
static int policy_clock_ready(const struct Router* r) {
    return r->policy.clock_valid&&(u32)(r->now-r->policy.clock_ms)<=POLICY_CLOCK_TTL_MS;
}
static int policy_leap(u32 year){return !(year%4U)&&(year%100U||!(year%400U));}
static int policy_window(const struct WifiDevicePolicy* p,u32 now,u32* start,u32* end) {
    u32 span=0;
    if(!p->period){*start=*end=0;return 1;}
    if(p->period==WIFI_PERIOD_HOUR)span=3600;
    else if(p->period==WIFI_PERIOD_DAY)span=86400;
    if(span){*start=now-now%span;*end=policy_seconds((u64)*start+span);return 1;}
    if(p->period==WIFI_PERIOD_WEEK) {
        u32 week=(now/86400U+5U)/7U;
        *start=week?(week*7U-5U)*86400U:0;
        *end=policy_seconds((u64)(week*7U+2U)*86400U);return 1;
    }
    if(p->period==WIFI_PERIOD_MONTH) {
        static const u8 months[12]={31,28,31,30,31,30,31,31,30,31,30,31};
        u32 days=now/86400U,year=2000,month=0;
        while(days>=365U+(u32)policy_leap(year)){days-=365U+(u32)policy_leap(year);year++;}
        for(;;){span=months[month]+(month==1?(u32)policy_leap(year):0);if(days<span)break;days-=span;month++;}
        *start=now-now%86400U-days*86400U;
        *end=policy_seconds((u64)*start+(u64)span*86400U);return 1;
    }
    if(p->period==WIFI_PERIOD_CUSTOM) {
        if(now<p->anchor_s){*start=p->anchor_s;*end=policy_seconds((u64)*start+p->interval_s);return 0;}
        *start=now-(now-p->anchor_s)%p->interval_s;
        *end=policy_seconds((u64)*start+p->interval_s);return 1;
    }
    *start=now>p->interval_s?now-p->interval_s:0;*end=now;return 1;
}
static void policy_advance(struct PolicyDevice* d,u32 now) {
    if(now<d->not_before)return;
    if(d->policy.period==WIFI_PERIOD_ROLLING) {
        if(d->uncertain){d->hold_since=now;d->hold_duration=d->policy.interval_s;d->uncertain=0;}
        if(now>=d->hold_since&&now-d->hold_since>=d->hold_duration)d->hold[0]=d->hold[1]=0;
        d->used[0]=d->hold[0];d->used[1]=d->hold[1];
        for(u32 i=0;i<POLICY_BUCKETS;i++) {
            struct PolicyBucket* b=&d->buckets[i];if(!b->active)continue;
            if(now>=b->start&&(u64)(now-b->start)>=(u64)d->policy.interval_s+d->resolution){zero(b,sizeof(*b));continue;}
            for(u32 dir=0;dir<2;dir++)d->used[dir]=policy_add(d->used[dir],b->bytes[dir]);
        }
        policy_window(&d->policy,now,&d->window_start,&d->window_end);d->window_valid=1;return;
    }
    u32 start,end;int valid=policy_window(&d->policy,now,&start,&end);
    if(valid&&d->window_valid&&d->policy.period&&start!=d->window_start&&
        now>=d->window_end&&!d->uncertain)d->used[0]=d->used[1]=0;
    d->window_start=start;d->window_end=end;d->window_valid=(u32)valid;d->uncertain=0;
}
static void policy_refill(struct PolicyDevice* d,u32 dir,u32 now) {
    u32 rate=dir?d->policy.download_kbps:d->policy.upload_kbps;
    u32 elapsed=now-d->token_ms[dir];d->token_ms[dir]=now;
    if(!rate||!elapsed)return;
    u32 missing=POLICY_TOKEN_BITS-d->tokens[dir];
    if(elapsed>=missing/rate+(missing%rate!=0))d->tokens[dir]=POLICY_TOKEN_BITS;
    else d->tokens[dir]+=elapsed*rate;
}
int hotspot_router_validate_device_policy(const struct WifiDevicePolicy* p) {
    if(!p||p->size!=sizeof(*p)||!mac_valid(p->mac)||p->quota_mode>WIFI_QUOTA_SEPARATE||
       p->period>WIFI_PERIOD_ROLLING||p->priority>2||(!p->period&&p->quota_mode))return NET_ROUTE_INVALID;
    if(p->period==WIFI_PERIOD_CUSTOM||p->period==WIFI_PERIOD_ROLLING) {
        if(!p->interval_s||p->interval_s>HOTSPOT_POLICY_MAX_INTERVAL||
           (p->period==WIFI_PERIOD_ROLLING&&p->anchor_s))return NET_ROUTE_INVALID;
    }else if(p->interval_s||p->anchor_s)return NET_ROUTE_INVALID;
    return NET_ROUTE_OK;
}
int hotspot_router_device_policy(struct HotspotRouter* memory,const struct WifiDevicePolicy* p) {
    if(!memory||hotspot_router_validate_device_policy(p))return NET_ROUTE_INVALID;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->config.bridge_mode)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    struct PolicyDevice* d=policy_get(r,p->mac);if(!d)return HOTSPOT_DEVICE_LIMIT;
    if(policy_clock_ready(r))policy_advance(d,r->policy.clock);
    policy_refill(d,0,r->now);policy_refill(d,1,r->now);
    int changed=d->policy.period!=p->period||d->policy.interval_s!=p->interval_s||d->policy.anchor_s!=p->anchor_s;
    if(!d->configured){d->configured=1;r->policy.configured++;}
    copy(&d->policy,p,sizeof(*p));
    if(changed) {
        zero(d->buckets,sizeof(d->buckets));d->window_valid=0;
        d->resolution=p->period==WIFI_PERIOD_ROLLING?p->interval_s/64U+(p->interval_s%64U!=0):0;
        d->hold[0]=d->used[0];d->hold[1]=d->used[1];
        d->hold_since=r->policy.clock>d->not_before?r->policy.clock:d->not_before;
        d->hold_duration=p->interval_s;
        d->uncertain=!policy_clock_ready(r);
        if(policy_clock_ready(r))policy_advance(d,r->policy.clock);
    }
    /* An edit does not refill tokens or reset scheduler credit/usage. */
    return NET_ROUTE_OK;
}
int hotspot_router_set_clock(struct HotspotRouter* memory,u32 seconds) {
    if(!memory)return NET_ROUTE_INVALID;
    struct Router* r=state(memory);if(r->magic!=MAGIC)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    r->policy.clock_ms=r->now;
    if(!seconds||seconds<r->policy.clock){r->policy.clock_valid=0;return NET_ROUTE_INVALID;}
    r->policy.clock=seconds;r->policy.clock_valid=1;
    for(u32 i=0;i<HOTSPOT_MAX_CLIENTS;i++)if(r->policy.devices[i].present)policy_advance(&r->policy.devices[i],seconds);
    return NET_ROUTE_OK;
}
static int policy_quota_ok(const struct Router* r,const struct PolicyDevice* d,u32 dir,u32 length) {
    const struct WifiDevicePolicy* p=&d->policy;
    if(!p->quota_mode)return 1;
    if(!policy_clock_ready(r)||!d->window_valid||r->policy.clock<d->not_before)return 0;
    if(p->quota_mode==WIFI_QUOTA_COMBINED) {
        if(d->used[0]>p->limit_total||d->used[1]>p->limit_total-d->used[0])return 0;
        return length<=p->limit_total-d->used[0]-d->used[1];
    }
    u64 limit=dir?p->limit_down:p->limit_up;
    return d->used[dir]<=limit&&length<=limit-d->used[dir];
}
int hotspot_router_device_query(const struct HotspotRouter* memory,u32 index,struct WifiDeviceInfo* out) {
    if(!out)return NET_ROUTE_INVALID;
    zero(out,sizeof(*out));if(!memory)return NET_ROUTE_INVALID;
    const struct Router* r=cstate(memory);if(r->magic!=MAGIC)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    if(index>=HOTSPOT_MAX_CLIENTS||!r->policy.devices[index].present)return HOTSPOT_DEVICE_EOF;
    const struct PolicyDevice* d=&r->policy.devices[index];
    out->size=sizeof(*out);out->index=index;out->flags=WIFI_DEVICE_PRESENT;
    if(d->policy.mac[0]&2U)out->flags|=WIFI_DEVICE_RANDOM_MAC;
    if(!policy_quota_ok(r,d,0,1)||!policy_quota_ok(r,d,1,1))out->flags|=WIFI_DEVICE_QUOTA_BLOCKED;
    int client=client_index(r,d->policy.mac);
    if(client>=0&&r->leases[client].state==2)out->flags|=WIFI_DEVICE_ONLINE;
    copy(out->mac,d->policy.mac,6);copy(out->address,d->address,4);
    out->last_seen_ms=d->last_seen_ms;out->initial_ttl=d->initial_ttl;out->dhcp_prl_len=d->prl_len;
    out->upload_bytes=d->total[0];out->download_bytes=d->total[1];out->used_up=d->used[0];out->used_down=d->used[1];
    out->window_start_s=d->window_start;out->window_end_s=d->window_end;out->rolling_resolution_s=d->resolution;
    out->dropped_quota=d->dropped_quota;out->rate_delays=d->rate_delays;
    copy(out->hostname,d->hostname,sizeof(out->hostname));copy(out->vendor,d->vendor,sizeof(out->vendor));
    copy(out->dhcp_prl,d->prl,sizeof(out->dhcp_prl));copy(&out->policy,&d->policy,sizeof(out->policy));return NET_ROUTE_OK;
}
int hotspot_router_device_restore(struct HotspotRouter* memory,const struct WifiDeviceUsage* u) {
    if(!memory||!u||u->size!=sizeof(*u)||!mac_valid(u->mac)||u->reserved[0]||u->reserved[1]||
       u->window_start_s>u->window_end_s||u->used_up>u->upload_bytes||u->used_down>u->download_bytes)return NET_ROUTE_INVALID;
    struct Router* r=state(memory);if(r->magic!=MAGIC||r->config.bridge_mode)return NET_ROUTE_INVALID;
    if(r->busy)return NET_ROUTE_BUSY;
    struct PolicyDevice* d=policy_get(r,u->mac);if(!d)return HOTSPOT_DEVICE_LIMIT;
    if(policy_clock_ready(r))policy_advance(d,r->policy.clock);
    int expired=0;
    if(policy_clock_ready(r)&&d->policy.period&&d->policy.period!=WIFI_PERIOD_ROLLING&&
       u->checkpoint_s&&u->checkpoint_s<=r->policy.clock) {
        u32 saved_start,saved_end,current_start,current_end;
        if(policy_window(&d->policy,u->checkpoint_s,&saved_start,&saved_end)&&
           policy_window(&d->policy,r->policy.clock,&current_start,&current_end)&&
           saved_start==u->window_start_s&&saved_end==u->window_end_s&&
           saved_start!=current_start&&saved_end<=r->policy.clock)expired=1;
    }
    const u64 totals[2]={u->upload_bytes,u->download_bytes},used[2]={u->used_up,u->used_down};
    for(u32 dir=0;dir<2;dir++) {
        if(totals[dir]>d->total[dir])d->total[dir]=totals[dir];
        if(!expired&&used[dir]>d->used[dir]) {
            if(d->policy.period==WIFI_PERIOD_ROLLING)d->hold[dir]=policy_add(d->hold[dir],used[dir]-d->used[dir]);
            d->used[dir]=used[dir];
        }
    }
    if(u->checkpoint_s>d->not_before)d->not_before=u->checkpoint_s;
    if(d->policy.period==WIFI_PERIOD_ROLLING) {
        u32 since=u->checkpoint_s>r->policy.clock?u->checkpoint_s:r->policy.clock;
        if(since>d->hold_since)d->hold_since=since;
        d->hold_duration=d->policy.interval_s;
        if(!policy_clock_ready(r)||!u->checkpoint_s)d->uncertain=1;
    }else {
        /* Unknown/mismatched windows carry conservatively; only a proven
         * expired fixed window may omit its saved period usage. */
        d->window_valid=0;
        if(policy_clock_ready(r)||d->not_before) {
            u32 at=r->policy.clock>d->not_before?r->policy.clock:d->not_before;
            policy_advance(d,at);
        }
    }
    return NET_ROUTE_OK;
}
static struct PolicyDevice* policy_observe(struct Router* r,const u8* mac,const u8* address,u8 ttl) {
    if(!policy_tracking(r))return 0;
    struct PolicyDevice* d=policy_get(r,mac);if(!d)return 0;
    d->last_seen_ms=r->now;
    if(address&&!ip_zero(address))copy(d->address,address,4);
    if(ttl&&!d->initial_ttl)d->initial_ttl=ttl;
    return d;
}
static void policy_text(char* out,const u8* input,u32 length) {
    u32 n=length<63?length:63;zero(out,64);
    for(u32 i=0;i<n;i++) {
        u8 c=input[i];out[i]=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||
            c==' '||c=='-'||c=='_'||c=='.'||c==':'||c=='/')?(char)c:'_';
    }
}
static void policy_dhcp(struct Router* r,const u8* mac,const u8* address,const u8* b,u32 length,u8 ttl) {
    struct PolicyDevice* d=policy_observe(r,mac,address,ttl);if(!d)return;
    /* Only called after the complete BOOTP/options stream passed validation. */
    for(u32 p=240;p<length;) {
        u8 tag=b[p++];if(tag==255)break;if(!tag)continue;
        if(p>=length)return;
        u32 n=b[p++];if(n>length-p)return;
        if(tag==12)policy_text(d->hostname,b+p,n);
        else if(tag==60)policy_text(d->vendor,b+p,n);
        else if(tag==55){d->prl_len=(u8)(n<32?n:32);zero(d->prl,32);copy(d->prl,b+p,d->prl_len);}
        p+=n;
    }
}
/* 1 = ready, 0 = paced, -1 = quota denied, -2 = keeper capacity. */
static int policy_gate(struct Router* r,const u8* mac,u32 dir,u32 length) {
    if(!policy_tracking(r))return 1;
    struct PolicyDevice* d=policy_get(r,mac);if(!d)return -2;
    if(!policy_quota_ok(r,d,dir,length))return -1;
    policy_refill(d,dir,r->now);
    u32 rate=dir?d->policy.download_kbps:d->policy.upload_kbps;
    if(rate&&d->tokens[dir]<length*8U){policy_inc(&d->rate_delays);return 0;}
    return 1;
}
static void policy_reject(struct Router* r,const u8* mac,int reason) {
    if(reason==-2){r->stats.dropped_full++;return;}
    int i=policy_find(r,mac);if(i>=0)policy_inc(&r->policy.devices[i].dropped_quota);
    r->stats.dropped_policy++;
}
static void policy_commit(struct Router* r,const u8* mac,u32 dir,u32 length) {
    int index=policy_find(r,mac);if(index<0)return;
    struct PolicyDevice* d=&r->policy.devices[index];
    u32 rate=dir?d->policy.download_kbps:d->policy.upload_kbps;
    if(rate)d->tokens[dir]-=length*8U;
    d->total[dir]=policy_add(d->total[dir],length);d->used[dir]=policy_add(d->used[dir],length);
    if(d->policy.period==WIFI_PERIOD_ROLLING) {
        if(policy_clock_ready(r)) {
            u32 bucket=r->policy.clock/d->resolution;
            struct PolicyBucket* b=&d->buckets[bucket%POLICY_BUCKETS];
            u32 start=r->policy.clock-r->policy.clock%d->resolution;
            if(!b->active||b->start!=start){zero(b,sizeof(*b));b->active=1;b->start=start;}
            b->bytes[dir]=policy_add(b->bytes[dir],length);
        }else{d->hold[dir]=policy_add(d->hold[dir],length);d->uncertain=1;}
    }else if(d->policy.period&&!policy_clock_ready(r))d->uncertain=1;
}
static u32 policy_queue_ttl(const struct Router* r,const u8* mac,u32 dir) {
    int i=policy_find(r,mac);if(i<0)return HOTSPOT_QUEUE_TTL_MS;
    const struct WifiDevicePolicy* p=&r->policy.devices[i].policy;
    return (dir?p->download_kbps:p->upload_kbps)?POLICY_QUEUE_TTL_MS:HOTSPOT_QUEUE_TTL_MS;
}
static void policy_scheduled(struct Router* r,const u8* mac,u32 dir) {
    if(!r->policy.configured)return;
    int index=policy_find(r,mac);if(index<0)return;
    struct PolicySchedule* s=&r->policy.schedule[dir];
    if(s->cursor==(u32)index&&s->credit&&!--s->credit)s->cursor=(s->cursor+1U)%HOTSPOT_MAX_CLIENTS;
}
