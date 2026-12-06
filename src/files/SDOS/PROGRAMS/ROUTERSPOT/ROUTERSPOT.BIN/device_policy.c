#include "json.h"

#define DEVICE_SIDECAR_DIR RS_DIRECTORY "/devices/"
#define SIDECAR_CAPACITY 1024U
#define DEVICE_CHECKPOINT_MS 60000U

int rs_decimal64(const char* s,u64* out){
    u64 n=0;if(!s||!*s||!out)return -1;
    while(*s){
        if(*s<'0'||*s>'9')return -1;
        u32 digit=(u32)(*s++-'0');
        if(n>1844674407370955161ULL||(n==1844674407370955161ULL&&digit>5))return -1;
        n=n*10+digit;
    }
    *out=n;return 0;
}

void rs_number64(struct RsText* t,u64 value){
    /* Decimal doubling avoids a freestanding 32-bit __udivdi3 dependency. */
    u8 digits[20]={0};char text[21];u32 length=0;
    for(int bit=63;bit>=0;bit--){
        u32 carry=(u32)((value>>bit)&1);
        for(int i=19;i>=0;i--){u32 n=digits[i]*2U+carry;carry=n>=10;digits[i]=(u8)(n-(carry?10:0));}
    }
    u32 first=0;while(first<19&&!digits[first])first++;
    while(first<20)text[length++]=(char)('0'+digits[first++]);text[length]=0;rs_text(t,text);
}

static int valid_mac(const u8 mac[6]){const u8 zero[6]={0};return !(mac[0]&1)&&!rs_constant(mac,zero,6);}
static int configured(const struct WifiDevicePolicy* p){return p->quota_mode||p->upload_kbps||p->download_kbps||p->priority!=1;}
static void default_policy(struct WifiDevicePolicy* p,const u8 mac[6]){
    rs_zero(p,sizeof(*p));p->size=sizeof(*p);rs_copy(p->mac,mac,6);p->period=WIFI_PERIOD_DAY;p->priority=1;
}
static int policy_valid(const struct WifiDevicePolicy* p){
    return p->size==sizeof(*p)&&valid_mac(p->mac)&&p->quota_mode<=WIFI_QUOTA_SEPARATE&&
        p->period>=WIFI_PERIOD_HOUR&&p->period<=WIFI_PERIOD_ROLLING&&p->priority<=2&&
        ((p->period==WIFI_PERIOD_CUSTOM||p->period==WIFI_PERIOD_ROLLING)?
            (p->interval_s&&p->interval_s<=0x7fffffffU&&(p->period==WIFI_PERIOD_CUSTOM||!p->anchor_s)):
            (!p->interval_s&&!p->anchor_s));
}
static void sidecar_path(char path[192],const u8 mac[6],int usage,const char* suffix){
    struct RsText t={path,0,192,0};rs_text(&t,DEVICE_SIDECAR_DIR);rs_hex(&t,mac,6);
    rs_text(&t,usage?".usage.json":".policy.json");rs_text(&t,suffix);
}
static void number_field(struct RsText* t,const char* key,u64 value){
    rs_text(t,",\"");rs_text(t,key);rs_text(t,"\":");rs_number64(t,value);
}
static void sidecar_start(struct RsText* t,const struct RsApp* a,const u8 mac[6]){
    rs_text(t,"{\"version\":1,\"epoch\":");rs_number(t,a->settings.device_epoch);
    rs_text(t,",\"mac\":\"");rs_hex(t,mac,6);rs_text(t,"\"");
}
static int policy_write(struct RsApp* a,const struct WifiDevicePolicy* p){
    char path[192],data[SIDECAR_CAPACITY];struct RsText t={data,0,sizeof(data),0};
    sidecar_path(path,p->mac,0,"");sidecar_start(&t,a,p->mac);
    number_field(&t,"quota_mode",p->quota_mode);number_field(&t,"period",p->period);
    number_field(&t,"interval_s",p->interval_s);number_field(&t,"anchor_s",p->anchor_s);
    number_field(&t,"limit_up",p->limit_up);number_field(&t,"limit_down",p->limit_down);number_field(&t,"limit_total",p->limit_total);
    number_field(&t,"upload_kbps",p->upload_kbps);number_field(&t,"download_kbps",p->download_kbps);number_field(&t,"priority",p->priority);
    rs_text(&t,"}\n");return t.error?-1:rs_store_write(a->api,path,data);
}
static int usage_write(struct RsApp* a,struct RsRemembered* d){
    char path[192],data[SIDECAR_CAPACITY];struct RsText t={data,0,sizeof(data),0};
    struct WifiDeviceUsage* u=&d->usage;u32 now=rs_wall_time(a);if(now>u->checkpoint_s)u->checkpoint_s=now;
    sidecar_path(path,d->mac,1,"");sidecar_start(&t,a,d->mac);
    number_field(&t,"checkpoint_s",u->checkpoint_s);number_field(&t,"window_start_s",u->window_start_s);number_field(&t,"window_end_s",u->window_end_s);
    number_field(&t,"upload_bytes",u->upload_bytes);number_field(&t,"download_bytes",u->download_bytes);
    number_field(&t,"used_up",u->used_up);number_field(&t,"used_down",u->used_down);rs_text(&t,"}\n");
    d->last_usage_save=a->now;
    int rc=t.error?-1:rs_store_write(a->api,path,data);if(!rc)d->usage_dirty=0;return rc;
}
static int read_number64(struct RsJson* j,u64* out){
    while(*j->p==' '||*j->p=='\t'||*j->p=='\r'||*j->p=='\n')j->p++;
    char text[21];u32 n=0;
    while(*j->p>='0'&&*j->p<='9'){if(n==20)return j->error=-1;text[n++]=*j->p++;}
    text[n]=0;if((n>1&&text[0]=='0')||rs_decimal64(text,out))return j->error=-1;return 0;
}
static int policy_parse(struct RsApp* a,const char* data,const u8 mac[6],struct WifiDevicePolicy* out){
    static const char* keys[]={"version","epoch","mac","quota_mode","period","interval_s","anchor_s","limit_up","limit_down","limit_total","upload_kbps","download_kbps","priority"};
    struct RsJson j;struct WifiDevicePolicy p;default_policy(&p,mac);
    char key[32],hex[13];u32 seen=0,epoch=0;int rc;if(rs_json_begin(&j,data))return -1;
    while((rc=rs_json_next(&j,key,sizeof(key)))>0){
        u32 i=0;while(i<13&&!rs_equal(key,keys[i]))i++;if(i==13||(seen&(1U<<i)))return -1;seen|=1U<<i;
        if(i==2){u8 parsed[6];if(rs_json_read_string(&j,hex,sizeof(hex))||rs_unhex(hex,parsed,6)||!rs_constant(mac,parsed,6))return -1;continue;}
        u64 n;if(read_number64(&j,&n)||((i<7||i>9)&&n>0xffffffffULL))return -1;
        switch(i){
        case 0:if(n!=1)return -1;break;case 1:epoch=(u32)n;break;
        case 3:if(n>2)return -1;p.quota_mode=(u8)n;break;case 4:if(n<1||n>6)return -1;p.period=(u8)n;break;
        case 5:p.interval_s=(u32)n;break;case 6:p.anchor_s=(u32)n;break;
        case 7:p.limit_up=n;break;case 8:p.limit_down=n;break;case 9:p.limit_total=n;break;
        case 10:p.upload_kbps=(u32)n;break;case 11:p.download_kbps=(u32)n;break;case 12:p.priority=(u32)n;break;
        }
    }
    if(rc<0||seen!=8191U||!policy_valid(&p))return -1;
    if(epoch!=a->settings.device_epoch)return 1;*out=p;return 0;
}
static int usage_parse(struct RsApp* a,const char* data,const u8 mac[6],struct WifiDeviceUsage* out){
    static const char* keys[]={"version","epoch","mac","checkpoint_s","window_start_s","window_end_s","upload_bytes","download_bytes","used_up","used_down"};
    struct RsJson j;struct WifiDeviceUsage u;rs_zero(&u,sizeof(u));u.size=sizeof(u);rs_copy(u.mac,mac,6);
    char key[32],hex[13];u32 seen=0,epoch=0;int rc;if(rs_json_begin(&j,data))return -1;
    while((rc=rs_json_next(&j,key,sizeof(key)))>0){
        u32 i=0;while(i<10&&!rs_equal(key,keys[i]))i++;if(i==10||(seen&(1U<<i)))return -1;seen|=1U<<i;
        if(i==2){u8 parsed[6];if(rs_json_read_string(&j,hex,sizeof(hex))||rs_unhex(hex,parsed,6)||!rs_constant(mac,parsed,6))return -1;continue;}
        u64 n;if(read_number64(&j,&n)||(i<6&&n>0xffffffffULL))return -1;
        switch(i){case 0:if(n!=1)return -1;break;case 1:epoch=(u32)n;break;case 3:u.checkpoint_s=(u32)n;break;
        case 4:u.window_start_s=(u32)n;break;case 5:u.window_end_s=(u32)n;break;
        case 6:u.upload_bytes=n;break;case 7:u.download_bytes=n;break;case 8:u.used_up=n;break;case 9:u.used_down=n;break;}
    }
    if(rc<0||seen!=1023U||u.used_up>u.upload_bytes||u.used_down>u.download_bytes||
       u.window_start_s>u.window_end_s)return -1;
    if(epoch!=a->settings.device_epoch)return 1;*out=u;return 0;
}
static int sidecar_load(struct RsApp* a,struct RsRemembered* d,int usage){
    char path[192],data[SIDECAR_CAPACITY];sidecar_path(path,d->mac,usage,"");
    int read=rs_store_read(a->api,path,data,sizeof(data)),rc=-1;
    if(!read)rc=usage?usage_parse(a,data,d->mac,&d->usage):policy_parse(a,data,d->mac,&d->policy);
    if(rc>=0)return rc;
    sidecar_path(path,d->mac,usage,".prev");int backup=rs_store_read(a->api,path,data,sizeof(data));
    if(read==1&&backup==1)return 1;
    if(backup)return -1;
    rc=usage?usage_parse(a,data,d->mac,&d->usage):policy_parse(a,data,d->mac,&d->policy);
    if(rc==1&&read!=1)return -1;
    if(!rc){
        /* Do not let the next atomic write rotate a corrupt primary over its good backup. */
        sidecar_path(path,d->mac,usage,"");
        if(read!=1&&(!a->api->fs_delete_file||a->api->fs_delete_file(path)))return -1;
    }
    return rc;
}
void rs_device_load(struct RsApp* a,struct RsRemembered* d){
    default_policy(&d->policy,d->mac);rs_zero(&d->usage,sizeof(d->usage));rs_zero(&d->detail,sizeof(d->detail));
    d->policy_loaded=d->policy_error=d->usage_dirty=d->detail_seen=0;d->last_usage_save=a->now-DEVICE_CHECKPOINT_MS;
    int policy=sidecar_load(a,d,0),usage=sidecar_load(a,d,1);
    if(!policy)d->policy_loaded=1;
    if(policy<0||usage<0){d->policy_error=1;a->inventory_failed=1;}
}
static struct RsRemembered* find_device(struct RsApp* a,const u8 mac[6]){
    for(u32 i=0;i<a->device_count;i++)if(rs_constant(a->devices[i].mac,mac,6))return &a->devices[i];return 0;
}
static int has_state(const struct RsRemembered* d){return d->policy_loaded||d->usage.size||d->policy_error;}
static void query_failure(struct RsApp* a){
    a->inventory_failed=1;
    for(u32 i=0;i<a->device_count;i++)if(has_state(&a->devices[i])){a->fatal=1;break;}
}
void rs_device_poll(struct RsApp* a){
    if(!a->settings.setup_complete||!a->router.active||a->router.config.mode!=WIFI_ROUTER_ROUTER||
       (a->router.config.flags&WIFI_ROUTER_SETUP_ONLY))return;
    if(!a->wifi.device_get){
        for(u32 i=0;i<a->device_count;i++)if(has_state(&a->devices[i])){query_failure(a);break;}
        return;
    }
    u32 wall=rs_wall_time(a);
    for(u32 index=0;index<WIFI_ROUTER_MAX_CLIENTS;index++){
        struct WifiDeviceInfo info;rs_zero(&info,sizeof(info));info.size=sizeof(info);
        int rc=a->wifi.device_get(a->api,index,&info,sizeof(info));
        if(rc==1)continue;
        if(rc){if(rc!=WIFI_HOTSPOT_NOT_RUNNING||a->router.active)query_failure(a);return;}
        if(info.size!=sizeof(info)||info.index!=index||(info.flags&~15U)||info.dhcp_prl_len>sizeof(info.dhcp_prl)){query_failure(a);return;}
        if(!(info.flags&WIFI_DEVICE_PRESENT))continue;
        if(!valid_mac(info.mac)||info.used_up>info.upload_bytes||info.used_down>info.download_bytes||
           info.window_start_s>info.window_end_s){query_failure(a);return;}
        struct RsRemembered* d=find_device(a,info.mac);
        if(!d){
            if(a->device_count==RS_DEVICE_MAX){a->inventory_failed=1;continue;}
            d=&a->devices[a->device_count++];rs_zero(d,sizeof(*d));rs_copy(d->mac,info.mac,6);
            rs_device_load(a,d);d->dirty=1;d->last_save=a->now-DEVICE_CHECKPOINT_MS;
        }
        if(d->policy_error){a->fatal=1;return;}
        if(!d->detail_seen&&d->policy_loaded&&(!a->wifi.device_policy||a->wifi.device_policy(a->api,&d->policy))){query_failure(a);return;}
        if(d->usage.size&&(!d->detail_seen||info.upload_bytes<d->usage.upload_bytes||info.download_bytes<d->usage.download_bytes)){
            if(!a->wifi.device_restore||a->wifi.device_restore(a->api,&d->usage)){query_failure(a);return;}
            /* Never replace newer queried consumption with an older checkpoint. */
            if(d->usage.used_up>info.used_up)info.used_up=d->usage.used_up;
            if(d->usage.used_down>info.used_down)info.used_down=d->usage.used_down;
        }
        struct WifiDeviceUsage next=d->usage;next.size=sizeof(next);rs_copy(next.mac,d->mac,6);
        if(info.upload_bytes>next.upload_bytes)next.upload_bytes=info.upload_bytes;
        if(info.download_bytes>next.download_bytes)next.download_bytes=info.download_bytes;
        if(info.window_start_s!=next.window_start_s||info.window_end_s!=next.window_end_s){next.used_up=info.used_up;next.used_down=info.used_down;}
        else{if(info.used_up>next.used_up)next.used_up=info.used_up;if(info.used_down>next.used_down)next.used_down=info.used_down;}
        next.window_start_s=info.window_start_s;next.window_end_s=info.window_end_s;
        if(!rs_constant(&next,&d->usage,sizeof(next))){d->usage=next;d->usage_dirty=1;}
        info.hostname[sizeof(info.hostname)-1]=0;info.vendor[sizeof(info.vendor)-1]=0;
        info.upload_bytes=next.upload_bytes;info.download_bytes=next.download_bytes;info.used_up=next.used_up;info.used_down=next.used_down;
        d->detail=info;d->detail_seen=1;
        if((info.flags&WIFI_DEVICE_ONLINE)&&(u32)(a->now-info.last_seen_ms)<120000U){
            d->online=1;u32 age=(u32)(a->now-info.last_seen_ms)/1000U,seen=wall>age?wall-age:0;
            if(!d->first_seen&&seen)d->first_seen=seen;
            if(seen>d->last_seen){d->last_seen=seen;d->dirty=1;}
        }
        if(!rs_constant(d->ip,info.address,4)){rs_copy(d->ip,info.address,4);d->dirty=1;}
    }
}
void rs_device_checkpoint(struct RsApp* a,int force){
    if(force)rs_device_poll(a);
    if(a->fatal)return;
    struct RsRemembered* oldest=0;u32 age=0;
    for(u32 i=0;i<a->device_count;i++){
        struct RsRemembered* d=&a->devices[i];if(!d->usage_dirty)continue;
        if(!force){u32 elapsed=a->now-d->last_usage_save;if(elapsed>=DEVICE_CHECKPOINT_MS&&(!oldest||elapsed>age)){oldest=d;age=elapsed;}continue;}
        if(!a->storage_ready||usage_write(a,d)){a->inventory_failed=1;if(force||configured(&d->policy))a->fatal=1;}
    }
    if(oldest&&(!a->storage_ready||usage_write(a,oldest))){a->inventory_failed=1;if(configured(&oldest->policy))a->fatal=1;}
}
int rs_device_restore_all(struct RsApp* a){
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER)return 0;
    u32 count=0;
    for(u32 i=0;i<a->device_count;i++){
        const struct RsRemembered* d=&a->devices[i];if(d->policy_error)return WIFI_HOTSPOT_INVALID;
        if(has_state(d)&&(!a->wifi.device_get||!a->wifi.device_policy||!a->wifi.device_restore))return WIFI_HOTSPOT_UNSUPPORTED;
        if(has_state(d)&&++count>WIFI_ROUTER_MAX_CLIENTS)return WIFI_HOTSPOT_BUSY;
    }
    /* Install limits before restoring counters, and before the backend starts forwarding. */
    for(u32 i=0;i<a->device_count;i++){
        struct RsRemembered* d=&a->devices[i];if(!has_state(d))continue;
        int rc=a->wifi.device_policy(a->api,&d->policy);if(rc){d->policy_error=1;return rc;}
        if(d->usage.size&&(rc=a->wifi.device_restore(a->api,&d->usage))){d->policy_error=1;return rc;}
    }
    return 0;
}
int rs_device_policy_save(struct RsApp* a,const struct RsForm* f){
    static const int fields[]={F_QUOTA_SCOPE,F_QUOTA_PERIOD,F_INTERVAL,F_ANCHOR,F_LIMIT_UP,F_LIMIT_DOWN,F_LIMIT_TOTAL,F_RATE_UP,F_RATE_DOWN,F_PRIORITY};
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER||!f)return WIFI_HOTSPOT_INVALID;
    u64 required=1ULL<<F_MAC,values[10];for(u32 i=0;i<10;i++)required|=1ULL<<fields[i];
    u64 allowed=required|(1ULL<<F_CSRF)|(1ULL<<F_ACTION)|(1ULL<<F_STEP);
    if((f->seen&required)!=required||(f->seen&~allowed))return WIFI_HOTSPOT_INVALID;
    u8 mac[6];if(rs_unhex(f->value[F_MAC],mac,6))return WIFI_HOTSPOT_INVALID;
    struct RsRemembered* d=find_device(a,mac);if(!d)return WIFI_HOTSPOT_INVALID;
    for(u32 i=0;i<10;i++)if(rs_decimal64(f->value[fields[i]],&values[i])||((i<4||i>6)&&values[i]>0xffffffffULL))return WIFI_HOTSPOT_INVALID;
    struct WifiDevicePolicy next;default_policy(&next,mac);
    if(values[0]>2||values[1]<1||values[1]>6)return WIFI_HOTSPOT_INVALID;
    next.quota_mode=(u8)values[0];next.period=(u8)values[1];next.interval_s=(u32)values[2];next.anchor_s=(u32)values[3];
    next.limit_up=values[4];next.limit_down=values[5];next.limit_total=values[6];next.upload_kbps=(u32)values[7];next.download_kbps=(u32)values[8];next.priority=(u32)values[9];
    if(!policy_valid(&next))return WIFI_HOTSPOT_INVALID;
    if(!a->wifi.device_policy||!a->wifi.device_restore||!a->wifi.device_get)return WIFI_HOTSPOT_UNSUPPORTED;
    rs_device_checkpoint(a,1);if(a->fatal)return -1;
    u32 count=0;for(u32 i=0;i<a->device_count;i++)if(&a->devices[i]!=d&&has_state(&a->devices[i]))count++;
    if(count>=WIFI_ROUTER_MAX_CLIENTS)return WIFI_HOTSPOT_BUSY;
    struct WifiDevicePolicy old=d->policy;if(!old.size)default_policy(&old,d->mac);
    if(!a->storage_ready||policy_write(a,&next))return -1;
    int rc=a->wifi.device_policy(a->api,&next);
    if(rc){
        if(policy_write(a,&old)||a->wifi.device_policy(a->api,&old))a->fatal=1;
        d->policy_loaded=1;return rc;
    }
    d->policy=next;d->policy_loaded=1;d->policy_error=0;return 0;
}
int rs_device_policy_erase(struct RsApp* a,const u8 mac[6]){
    struct RsRemembered* d=find_device(a,mac);
    if(d&&d->policy.size&&configured(&d->policy)){
        struct WifiDevicePolicy clear;default_policy(&clear,mac);
        if(!a->wifi.device_policy)return WIFI_HOTSPOT_UNSUPPORTED;
        int rc=a->wifi.device_policy(a->api,&clear);if(rc)return rc;
    }
    int failed=0;const char* suffixes[]={".prev",".next",""};
    for(int usage=0;usage<2;usage++)for(u32 i=0;i<3;i++){
        char path[192];sidecar_path(path,mac,usage,suffixes[i]);
        if(!a->api->fs_is_file||!a->api->fs_delete_file){failed=1;continue;}
        int exists=a->api->fs_is_file(path);if(exists<0||(exists&&a->api->fs_delete_file(path)))failed=1;
    }
    return failed?-1:0;
}
