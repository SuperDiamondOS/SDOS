#include "json.h"
#define DEVICE_DIR RS_DIRECTORY "/devices"
static int device_id_valid(const char* id){
    if(!id)return 0;for(u32 i=0;i<16;i++)if(!((id[i]>='0'&&id[i]<='9')||(id[i]>='a'&&id[i]<='f')))return 0;
    return !id[16];
}
int rs_inventory_resolve_id(const struct RsApp* a,const char* id,char mac[13]){
    if(!mac)return -1;mac[0]=0;if(!a||!device_id_valid(id))return -1;
    const struct RsRemembered* found=0;
    for(u32 i=0;i<a->device_count&&i<RS_DEVICE_MAX;i++)if(rs_equal(id,a->devices[i].id)){
        if(found)return -1;found=&a->devices[i];
    }
    if(!found)return -1;struct RsText t={mac,0,13,0};rs_hex(&t,found->mac,6);return 0;
}
static int device_id_new(const struct RsApp* a,const struct RsRemembered* d,char id[17]){
    for(u32 attempt=0;attempt<8;attempt++){
        u8 bytes[8];if(rs_random(bytes,sizeof(bytes))){rs_zero(bytes,sizeof(bytes));break;}
        struct RsText t={id,0,17,0};rs_hex(&t,bytes,sizeof(bytes));rs_zero(bytes,sizeof(bytes));
        int duplicate=0;for(u32 i=0;i<a->device_count&&i<RS_DEVICE_MAX;i++)
            if(&a->devices[i]!=d&&rs_equal(id,a->devices[i].id)){duplicate=1;break;}
        if(!duplicate)return 0;
    }
    id[0]=0;return -1;
}
u32 rs_wall_time(struct RsApp* a){
    struct RtcDateTime t;if(!a->api->rtc_get_time||a->api->rtc_get_time(&t)||t.year>99||!t.month||t.month>12||!t.day||t.day>31||t.hour>23||t.minute>59||t.second>59)return 0;
    static const u8 days[]={31,28,31,30,31,30,31,31,30,31,30,31};u32 d=0;
    if(t.day>days[t.month-1]+(t.month==2&&t.year%4==0))return 0;
    for(u32 y=0;y<t.year;y++)d+=y%4?365:366;
    for(u32 m=1;m<t.month;m++)d+=days[m-1]+(m==2&&t.year%4==0);
    d+=t.day-1;return (d*24+t.hour)*3600+t.minute*60+t.second;
}
static void device_path(char path[160],const u8 mac[6]){struct RsText t={path,0,160,0};rs_text(&t,DEVICE_DIR "/");rs_hex(&t,mac,6);rs_text(&t,".json");}
static int record_mac(const char* name,u8 mac[6],int temporary){
    if(rs_len(name)<17)return -1;
    const char* suffixes[]={".json",".json.prev",".policy.json",".policy.json.prev",".usage.json",".usage.json.prev",".json.next",".policy.json.next",".usage.json.next"};
    u32 i=0;while(i<(temporary?9U:6U)&&!rs_equal(name+12,suffixes[i]))i++;if(i==(temporary?9U:6U))return -1;
    char prefix[13];rs_copy(prefix,name,12);prefix[12]=0;const u8 zero[6]={0};
    return rs_unhex(prefix,mac,6)||(mac[0]&1)||rs_constant(mac,zero,6)?-1:0;
}
static int erase_record(struct RsApp* a,const u8 mac[6]){
    int failed=rs_device_policy_erase(a,mac)!=0;char path[160];device_path(path,mac);
    const char* suffixes[]={".prev",".next",""};
    for(u32 n=0;n<3;n++){
        char full[168];struct RsText t={full,0,sizeof(full),0};rs_text(&t,path);rs_text(&t,suffixes[n]);
        if(!a->api->fs_is_file||!a->api->fs_delete_file){failed=1;continue;}
        int exists=a->api->fs_is_file(full);if(exists<0||(exists&&a->api->fs_delete_file(full)))failed=1;
    }
    return failed?-1:0;
}
int rs_inventory_erase(struct RsApp* a){
    int failed=0;for(u32 i=0;i<a->device_count;i++)if(erase_record(a,a->devices[i].mac))failed=1;
    /* Include orphaned sidecars and unfinished transactions after an epoch reset. */
    if(a->api->fs_list_dir)for(usize index=0,attempt=0;attempt<4096;attempt++){
        struct FsDirEntry entry;rs_zero(&entry,sizeof(entry));int listed=a->api->fs_list_dir(DEVICE_DIR,index,&entry);
        if(listed<=0){if(listed<0)failed=1;break;}
        u8 mac[6];if(record_mac(entry.name,mac,1)){index++;continue;}
        if(erase_record(a,mac)){failed=1;index++;}
    }
    return failed?-1:0;
}
static int persist(struct RsApp* a,struct RsRemembered* d){
    char id[17];if(device_id_valid(d->id))rs_copy(id,d->id,sizeof(id));else if(device_id_new(a,d,id))return -1;
    char path[160],data[768],hex[13],ip[16];struct RsText t={data,0,sizeof(data),0},h={hex,0,sizeof(hex),0},p={ip,0,sizeof(ip),0};
    rs_hex(&h,d->mac,6);rs_ip_text(&p,d->ip);device_path(path,d->mac);
    rs_text(&t,"{\"epoch\":");rs_number(&t,a->settings.device_epoch);rs_text(&t,",\"mac\":");rs_json_string(&t,hex);
    rs_text(&t,",\"id\":");rs_json_string(&t,id);
    rs_text(&t,",\"label\":");rs_json_string(&t,d->label);rs_text(&t,",\"first_seen\":");rs_number(&t,d->first_seen);
    rs_text(&t,",\"last_seen\":");rs_number(&t,d->last_seen);rs_text(&t,",\"blocked\":");rs_number(&t,d->blocked);
    rs_text(&t,",\"address\":");rs_json_string(&t,ip);
    p.length=0;rs_ip_text(&p,d->reserved_ip);rs_text(&t,",\"reserved_address\":");rs_json_string(&t,ip);rs_text(&t,"}\n");
    /* Never expose a newly generated identity before its atomic write commits. */
    int rc=t.error?-1:rs_store_write(a->api,path,data);if(!rc){rs_copy(d->id,id,sizeof(d->id));d->dirty=0;d->last_save=a->now;}return rc;
}
static int parse(struct RsApp* a,const char* data,struct RsRemembered* d){
    struct RsJson j;char key[32],text[80];u32 seen=0,n,epoch=0;int rc;rs_zero(d,sizeof(*d));if(rs_json_begin(&j,data))return -1;
    while((rc=rs_json_next(&j,key,sizeof(key)))>0){
        static const char* names[]={"epoch","mac","label","first_seen","last_seen","blocked","address","reserved_address","id"};u32 i;
        for(i=0;i<9;i++)if(rs_equal(key,names[i]))break;if(i==9||(seen&(1U<<i)))return -1;seen|=1U<<i;
        if(i==1||i==2||i==6||i==7||i==8){if(rs_json_read_string(&j,text,sizeof(text)))return -1;
            if(i==1&&rs_unhex(text,d->mac,6))return -1;if(i==2&&rs_string(d->label,sizeof(d->label),text))return -1;if(i==6&&rs_ip_parse(text,d->ip))return -1;
            if(i==7&&rs_ip_parse(text,d->reserved_ip))return -1;
            if(i==8){if(!device_id_valid(text)||rs_string(d->id,sizeof(d->id),text))return -1;}
        }else{if(rs_json_read_number(&j,&n))return -1;
            if(i==0)epoch=n;if(i==3)d->first_seen=n;if(i==4)d->last_seen=n;if(i==5){if(n>1)return -1;d->blocked=n;}}
    }
    const u8 zero[6]={0};if(rc<0||(seen&127)!=127||rs_constant(d->mac,zero,6)||(d->mac[0]&1))return -1;return epoch==a->settings.device_epoch?0:1;
}
void rs_inventory_load(struct RsApp* a){
    a->device_count=0;rs_zero(a->devices,sizeof(a->devices));if(!a->api->fs_list_dir)return;
    /* Recovery may remove corrupt primaries, so snapshot names before reading. */
    u8* names=a->api->mem_alloc?a->api->mem_alloc(4096U*6U):0;
    if(!names){a->inventory_failed=1;return;}u32 name_count=0;
    for(usize i=0;i<4096;i++){
        struct FsDirEntry entry;rs_zero(&entry,sizeof(entry));int listed=a->api->fs_list_dir(DEVICE_DIR,i,&entry);
        if(listed<=0){if(listed<0)a->inventory_failed=1;break;}
        if(i==4095){a->inventory_failed=1;break;}
        /* A committed sidecar must not be bypassed by a missing history file. */
        if(!record_mac(entry.name,names+name_count*6,0))name_count++;
    }
    for(u32 i=0;i<name_count;i++){
        const u8* mac=names+i*6;
        int duplicate=0;for(u32 n=0;n<a->device_count;n++)if(rs_constant(a->devices[n].mac,mac,6))duplicate=1;if(duplicate)continue;
        if(a->device_count==RS_DEVICE_MAX){a->inventory_failed=1;break;}
        struct RsRemembered* d=&a->devices[a->device_count];
        char path[160],raw[768];device_path(path,mac);int parsed=-1,read=rs_store_read(a->api,path,raw,sizeof(raw));
        if(!read){parsed=parse(a,raw,d);if(!parsed&&!rs_constant(mac,d->mac,6))parsed=-1;}
        if(parsed<0){
            struct RsText t={path,(u32)rs_len(path),sizeof(path),0};rs_text(&t,".prev");
            int backup=rs_store_read(a->api,path,raw,sizeof(raw));
            if(!backup){parsed=parse(a,raw,d);if(!parsed&&!rs_constant(mac,d->mac,6))parsed=-1;}
            if(read==1&&backup==1)parsed=1;
            if(parsed==1&&read!=1)parsed=-1;
            if(parsed<0){a->inventory_failed=1;continue;}
            if(!parsed&&read!=1){device_path(path,mac);if(a->api->fs_delete_file(path)){a->inventory_failed=1;continue;}}
        }
        if(parsed==1){rs_zero(d,sizeof(*d));rs_copy(d->mac,mac,6);d->dirty=1;}
        rs_device_load(a,d);
        if(parsed==1&&!d->policy_loaded&&!d->usage.size&&!d->policy_error)continue;
        d->last_save=a->now-60000;a->device_count++;
    }
    a->api->mem_free(names);
    /* Load all committed IDs before generating migration IDs, including offline devices. */
    for(u32 i=0;i<a->device_count;i++){
        struct RsRemembered* d=&a->devices[i];
        for(u32 n=0;n<i;n++)if(*d->id&&rs_equal(d->id,a->devices[n].id)){d->id[0]=0;break;}
        if(!*d->id){d->dirty=1;if(persist(a,d)){a->inventory_failed=1;d->last_save=a->now;}}
    }
}
static void observe(struct RsApp* a,const u8 mac[6],const u8 ip[4],u32 now){
    const u8 zero[6]={0};if(rs_constant(mac,zero,6)||(mac[0]&1))return;
    struct RsRemembered* d=0;
    for(u32 i=0;i<a->device_count;i++)if(rs_constant(a->devices[i].mac,mac,6)){d=&a->devices[i];break;}
    if(!d){if(a->device_count==RS_DEVICE_MAX){a->inventory_failed=1;return;}d=&a->devices[a->device_count++];rs_zero(d,sizeof(*d));rs_copy(d->mac,mac,6);d->first_seen=now;d->last_save=a->now-60000;rs_device_load(a,d);d->dirty=1;}
    d->online=1;if(!d->first_seen&&now)d->first_seen=now;
    if(d->last_seen<now||!rs_constant(d->ip,ip,4)){if(now>d->last_seen)d->last_seen=now;rs_copy(d->ip,ip,4);d->dirty=1;}
}
void rs_inventory_poll(struct RsApp* a){
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER||!a->settings.setup_complete)return;
    if(!a->storage_ready||(u32)(a->now-a->inventory_at)<2000)return;a->inventory_at=a->now;
    for(u32 i=0;i<a->device_count;i++)a->devices[i].online=0;
    u32 now=rs_wall_time(a);
    if(a->wifi.router_status){
        if(!a->wifi.router_status(a->api,&a->router,sizeof(a->router))&&a->router.size==sizeof(a->router)&&a->router.active&&a->router.client_count<=WIFI_ROUTER_MAX_CLIENTS)
            for(u32 i=0;i<a->router.client_count;i++)if((u32)(a->now-a->router.clients[i].last_seen_ms)<120000U){
                u32 age=(u32)(a->now-a->router.clients[i].last_seen_ms)/1000U;
                observe(a,a->router.clients[i].mac,a->router.clients[i].address,now>age?now-age:0);
            }
    }
    if(a->settings.wifi_enabled&&a->wifi.status&&!a->wifi.status(a->api,&a->hotspot,sizeof(a->hotspot))&&a->hotspot.size==sizeof(a->hotspot)&&a->hotspot.active)
        for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++)if(a->hotspot.stations[i].associated)observe(a,a->hotspot.stations[i].mac,a->hotspot.stations[i].address,now);
    rs_device_poll(a);rs_device_checkpoint(a,0);
    /* History writes are also bounded; usage writes select one overdue device. */
    for(u32 i=0;i<a->device_count;i++)if(a->devices[i].dirty&&(u32)(a->now-a->devices[i].last_save)>=60000){
        if(persist(a,&a->devices[i])){a->inventory_failed=1;a->devices[i].last_save=a->now;}break;
    }
}
int rs_inventory_change(struct RsApp* a,const char* mac_text,const char* action,const char* label){
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER)return -1;
    u8 mac[6];if(rs_unhex(mac_text,mac,6))return -1;
    for(u32 i=0;i<a->device_count;i++){
        struct RsRemembered* d=&a->devices[i];if(!rs_constant(d->mac,mac,6))continue;
        if(rs_equal(action,"forget")){
            if(d->blocked||d->policy_error||(d->reserved_ip[0]|d->reserved_ip[1]|d->reserved_ip[2]|d->reserved_ip[3])||
               (d->policy.size&&(d->policy.quota_mode||d->policy.upload_kbps||d->policy.download_kbps||d->policy.priority!=1)))return -1;
            if(erase_record(a,mac))return -1;
            rs_move(d,d+1,(a->device_count-i-1)*sizeof(*d));a->device_count--;rs_zero(&a->devices[a->device_count],sizeof(*d));return 0;
        }
        char old_label[sizeof(d->label)];rs_copy(old_label,d->label,sizeof(old_label));u32 old_blocked=d->blocked;
        if(rs_equal(action,"label")){if(rs_string(d->label,sizeof(d->label),label))return -1;}
        else if(rs_equal(action,"block")||rs_equal(action,"unblock")){
            if(!a->block_client)return WIFI_HOTSPOT_UNSUPPORTED;d->blocked=rs_equal(action,"block");
        }else return -1;
        if(persist(a,d)){rs_copy(d->label,old_label,sizeof(old_label));d->blocked=old_blocked;return -1;}
        if(d->blocked!=old_blocked&&a->block_client(a,mac,d->blocked)){
            rs_copy(d->label,old_label,sizeof(old_label));d->blocked=old_blocked;if(persist(a,d))a->fatal=1;return -1;
        }
        return 0;
    }
    return -1;
}
static int reserved(const struct RsRemembered* d){return d->reserved_ip[0]|d->reserved_ip[1]|d->reserved_ip[2]|d->reserved_ip[3];}
int rs_inventory_validate(const struct RsApp* a,const struct RsSettings* s){
    if(s->router_mode!=WIFI_ROUTER_ROUTER)return 0;
    u32 count=0;
    for(u32 i=0;i<a->device_count;i++)if(reserved(&a->devices[i])){
        const u8* ip=a->devices[i].reserved_ip;
        if(++count>WIFI_ROUTER_MAX_CLIENTS||!rs_constant(ip,s->address,3)||!ip[3]||ip[3]==255||ip[3]==s->address[3])return -1;
        for(u32 j=0;j<i;j++)if(reserved(&a->devices[j])&&rs_constant(ip,a->devices[j].reserved_ip,4))return -1;
    }
    return 0;
}
int rs_inventory_apply_reservations(struct RsApp* a){
    struct WifiRouterReservations table;rs_zero(&table,sizeof(table));table.size=sizeof(table);
    if(a->settings.router_mode==WIFI_ROUTER_ROUTER){
        if(rs_inventory_validate(a,&a->settings))return -1;
        for(u32 i=0;i<a->device_count;i++)if(reserved(&a->devices[i])){
            struct WifiRouterReservation* e=&table.entries[table.count++];
            rs_copy(e->mac,a->devices[i].mac,6);rs_copy(e->address,a->devices[i].reserved_ip,4);
        }
    }
    return a->reserve_clients?a->reserve_clients(a,&table):(table.count?WIFI_HOTSPOT_UNSUPPORTED:0);
}
int rs_inventory_reserve(struct RsApp* a,const char* mac_text,const char* address){
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER)return -1;
    if(!a->reserve_clients)return WIFI_HOTSPOT_UNSUPPORTED;
    u8 mac[6],ip[4]={0};if(rs_unhex(mac_text,mac,6)||(*address&&(rs_ip_parse(address,ip)||!(ip[0]|ip[1]|ip[2]|ip[3]))))return -1;
    for(u32 i=0;i<a->device_count;i++)if(rs_constant(a->devices[i].mac,mac,6)){
        struct RsRemembered* d=&a->devices[i];u8 old[4];rs_copy(old,d->reserved_ip,4);rs_copy(d->reserved_ip,ip,4);
        if(rs_inventory_validate(a,&a->settings)){rs_copy(d->reserved_ip,old,4);return -1;}
        if(persist(a,d)){rs_copy(d->reserved_ip,old,4);return -1;}
        int rc=rs_inventory_apply_reservations(a);
        if(rc){rs_copy(d->reserved_ip,old,4);if(persist(a,d))a->fatal=1;return rc;}
        return 0;
    }
    return -1;
}
#include "ui.h"
#include "device_ui.inc"
