#include "json.h"
#define SETTINGS_FILE RS_DIRECTORY "/config.json"
#define STOCK_FILE RS_DIRECTORY "/stock_settings.json"
#define SETUP_FILE RS_DIRECTORY "/setup.json"
#define SETTINGS_LIMIT 4096U

static int path_suffix(char out[256],const char* path,const char* suffix){struct RsText t={out,0,256,0};rs_text(&t,path);rs_text(&t,suffix);return t.error?-1:0;}
int rs_store_read(const struct KernelApi* api,const char* path,char* out,u32 cap){
    usize size=0,got=0;out[0]=0;
    if(!api->fs_is_file||!api->fs_get_file_size||!api->fs_read_file)return -1;
    int exists=api->fs_is_file(path);if(exists<0)return -1;if(!exists)return 1;
    if(api->fs_get_file_size(path,&size)||!size||size>=cap||api->fs_read_file(path,out,cap-1,&got)||got!=size)return -1;
    for(usize i=0;i<got;i++)if(!out[i])return -1;out[got]=0;return 0;
}
/* Never overwrite the only committed copy. The temporary file is read back
   before either rename; boot recovery ignores uncommitted .next files. */
int rs_store_write(const struct KernelApi* api,const char* path,const char* data){
    char next[256],prev[256];usize n=rs_len(data);
    if(!api->fs_write_file||!api->fs_rename||!api->fs_delete_file||!api->mem_alloc||!api->mem_free||
       path_suffix(next,path,".next")||path_suffix(prev,path,".prev"))return -1;
    char* check=api->mem_alloc(n+1);if(!check)return -1;int result=-1;
    if(api->fs_write_file(next,data,n)||rs_store_read(api,next,check,(u32)n+1)||!rs_constant(check,data,n))goto done;
    if(api->fs_is_file(path)){
        if(api->fs_is_file(prev)&&api->fs_delete_file(prev))goto done;
        if(api->fs_rename(path,prev))goto done;
    }
    if(api->fs_rename(next,path))goto done;
    result=0;
done:
    rs_zero(check,n+1);api->mem_free(check);return result;
}
static void field_number(struct RsText* t,const char* name,u32 n){rs_text(t,",\n  \"");rs_text(t,name);rs_text(t,"\": ");rs_number(t,n);}
static void field_string(struct RsText* t,const char* name,const char* s){rs_text(t,",\n  \"");rs_text(t,name);rs_text(t,"\": ");rs_json_string(t,s);}
static int encode(const struct RsSettings* s,char* out){
    struct RsText t={out,0,SETTINGS_LIMIT,0};char text[128];struct RsText h={text,0,sizeof(text),0};
    rs_text(&t,"{\n  \"version\": 1");
    field_number(&t,"setup_complete",s->setup_complete);field_number(&t,"kdf_rounds",s->kdf_rounds);field_number(&t,"device_epoch",s->device_epoch);
    field_string(&t,"router_mode",s->router_mode==WIFI_ROUTER_ROUTER?"ROUTER":"NODE");
    field_number(&t,"wan_port",s->wan_port);field_number(&t,"lan_ports",s->lan_ports);field_number(&t,"wifi_enabled",s->wifi_enabled);
    rs_ip_text(&h,s->address);field_string(&t,"address",text);
    field_string(&t,"ssid",s->wifi.ssid);field_string(&t,"wifi_password",s->wifi.password);
    field_number(&t,"wifi_mode",s->wifi.mode);field_number(&t,"channel",s->wifi.channel);
    field_number(&t,"wifi_hidden",!!(s->wifi.flags&WIFI_HOTSPOT_HIDDEN_SSID));field_number(&t,"guest_mode",s->guest_mode);
    h.length=0;rs_hex(&h,s->salt,16);field_string(&t,"admin_salt",text);
    h.length=0;rs_hex(&h,s->hash,32);field_string(&t,"admin_pbkdf2_sha256",text);
    h.length=0;rs_hex(&h,(const u8*)s->port_mac,48);field_string(&t,"port_macs",text);
    field_number(&t,"mode_locked",s->mode_locked);field_number(&t,"ethernet_locked",s->ethernet_locked);
    if(s->setup_stage){field_number(&t,"setup_stage",s->setup_stage);field_number(&t,"setup_revision",s->setup_revision);}
    for(u32 i=0;i<RS_ADMINS;i++)if(*s->admins[i].name){
        char key[]="admin1_name";key[5]=(char)('1'+i);field_string(&t,key,s->admins[i].name);
        key[7]='s';key[8]='a';key[9]='l';key[10]='t';h.length=0;rs_hex(&h,s->admins[i].salt,16);field_string(&t,key,text);
        key[7]='h';key[8]='a';key[9]='s';key[10]='h';h.length=0;rs_hex(&h,s->admins[i].hash,32);field_string(&t,key,text);
    }
    rs_text(&t,"\n}\n");rs_zero(text,sizeof(text));return t.error?-1:0;
}
int rs_admin_name(const char* name){
    usize n=rs_len(name);if(!n||n>24)return 0;
    for(usize i=0;i<n;i++)if(!((name[i]>='a'&&name[i]<='z')||(name[i]>='0'&&name[i]<='9')||name[i]=='_'||name[i]=='-'))return 0;
    return 1;
}
int rs_admin_index(const struct RsSettings* s,const char* name){
    if(rs_equal(name,"admin"))return 0;
    for(int i=0;i<RS_ADMINS;i++)if(*s->admins[i].name&&rs_equal(s->admins[i].name,name))return i+1;
    return -1;
}
int rs_factory_allows(const struct RsApp* a,const struct RsSettings* s){
    if(a->stock.mode_locked&&s->router_mode!=a->stock.router_mode)return 0;
    if(a->stock.ethernet_locked&&(s->wan_port!=a->stock.wan_port||s->lan_ports!=a->stock.lan_ports||
       !rs_constant(s->port_mac,a->stock.port_mac,sizeof(s->port_mac))))return 0;
    return 1;
}
static int settings_valid(const struct RsSettings* s,int partial){
    if(s->setup_complete>1||s->kdf_rounds!=RS_KDF_ROUNDS||!s->device_epoch||s->router_mode>WIFI_ROUTER_ROUTER||s->wifi_enabled>1||
       s->mode_locked>1||s->ethernet_locked>1||(s->wan_port>8&&s->wan_port!=WIFI_ROUTER_AUTO_PORT)||s->lan_ports>255||
       (s->wan_port>=1&&s->wan_port<=8&&(s->lan_ports&(1U<<(s->wan_port-1))))||
       !s->address[0]||s->address[0]>=224||s->address[0]==127||s->address[3]==0||s->address[3]==255||
       !wifi_valid_ssid(s->wifi.ssid)||s->wifi.mode>WIFI_HOTSPOT_OTP_ONLY||s->wifi.channel>11||
       (s->wifi.flags&~WIFI_HOTSPOT_HIDDEN_SSID)||s->guest_mode>1||(s->guest_mode&&s->router_mode!=WIFI_ROUTER_ROUTER)||
       (*s->wifi.password&&!wifi_valid_password(s->wifi.password))||
       (s->wifi.mode==WIFI_HOTSPOT_PASSWORD&&!wifi_valid_password(s->wifi.password)))return 0;
    if(partial){if(s->setup_complete||s->setup_stage<1||s->setup_stage>5||!s->setup_revision)return 0;}
    else if(s->setup_stage||s->setup_revision)return 0;
    if(!partial&&s->router_mode==WIFI_ROUTER_NODE&&(!s->wifi_enabled||s->lan_ports||!s->wan_port))return 0;
    if(!partial&&s->router_mode==WIFI_ROUTER_ROUTER&&!s->wifi_enabled&&!s->lan_ports)return 0;
    if(s->router_mode==WIFI_ROUTER_ROUTER&&
       (!(s->address[0]==10||(s->address[0]==172&&s->address[1]>=16&&s->address[1]<=31)||(s->address[0]==192&&s->address[1]==168))||
        (s->address[3]>=100&&s->address[3]<=163)))return 0;
    u8 nonzero=0;for(u32 i=0;i<32;i++)nonzero|=s->hash[i];if((s->setup_complete||(partial&&s->setup_stage>=2))&&!nonzero)return 0;
    for(int i=0;i<RS_ADMINS;i++)if(*s->admins[i].name){
        if(!s->setup_complete||!rs_admin_name(s->admins[i].name)||rs_equal(s->admins[i].name,"admin"))return 0;
        nonzero=0;for(u32 j=0;j<32;j++)nonzero|=s->admins[i].hash[j];if(!nonzero)return 0;
        for(int j=0;j<i;j++)if(rs_equal(s->admins[i].name,s->admins[j].name))return 0;
    }
    return 1;
}
int rs_settings_valid(const struct RsSettings* s){return settings_valid(s,0);}
static int decode_settings(const char* raw,struct RsSettings* s,int partial){
    struct RsJson j;char key[40],value[128];u32 seen=0,admin_seen=0,n;rs_zero(s,sizeof(*s));s->wifi.size=sizeof(s->wifi);
    if(rs_json_begin(&j,raw))return -1;int rc;
    while((rc=rs_json_next(&j,key,sizeof(key)))>0){
        if(rs_len(key)==11&&rs_constant(key,"admin",5)&&key[5]>='1'&&key[5]<='7'&&key[6]=='_'){
            u32 slot=(u32)(key[5]-'1'),part;
            if(rs_equal(key+7,"name"))part=0;else if(rs_equal(key+7,"salt"))part=1;else if(rs_equal(key+7,"hash"))part=2;else return -1;
            u32 bit=1U<<(slot*3+part);if(admin_seen&bit||rs_json_read_string(&j,value,sizeof(value)))return -1;admin_seen|=bit;
            if(part==0){if(!rs_admin_name(value)||rs_string(s->admins[slot].name,sizeof(s->admins[slot].name),value))return -1;}
            else if(rs_unhex(value,part==1?s->admins[slot].salt:s->admins[slot].hash,part==1?16:32))return -1;
            continue;
        }
        static const char* names[]={"version","setup_complete","kdf_rounds","device_epoch","router_mode","wan_port","lan_ports","wifi_enabled","address","ssid","wifi_password","wifi_mode","channel","admin_salt","admin_pbkdf2_sha256","port_macs","mode_locked","ethernet_locked","setup_stage","setup_revision","wifi_hidden","guest_mode"};
        u32 i;for(i=0;i<22;i++)if(rs_equal(key,names[i]))break;
        if(i==22||(seen&(1U<<i)))return -1;seen|=1U<<i;
        if(i==4||i==8||i==9||i==10||(i>=13&&i<=15)){
            if(rs_json_read_string(&j,value,sizeof(value)))return -1;
            if(i==4){if(!rs_equal(value,"NODE")&&!rs_equal(value,"ROUTER"))return -1;s->router_mode=rs_equal(value,"ROUTER");}
            if(i==8&&rs_ip_parse(value,s->address))return -1;
            if(i==9&&rs_string(s->wifi.ssid,sizeof(s->wifi.ssid),value))return -1;
            if(i==10&&rs_string(s->wifi.password,sizeof(s->wifi.password),value))return -1;
            if(i==13&&rs_unhex(value,s->salt,16))return -1;
            if(i==14&&rs_unhex(value,s->hash,32))return -1;
            if(i==15&&rs_unhex(value,(u8*)s->port_mac,48))return -1;
        }else{
            if(rs_json_read_number(&j,&n))return -1;
            switch(i){case 0:if(n!=1)return -1;break;case 1:s->setup_complete=n;break;case 2:s->kdf_rounds=n;break;case 3:s->device_epoch=n;break;
                case 5:s->wan_port=n;break;case 6:s->lan_ports=n;break;case 7:s->wifi_enabled=n;break;case 11:s->wifi.mode=n;break;case 12:s->wifi.channel=n;break;case 16:s->mode_locked=n;break;case 17:s->ethernet_locked=n;break;case 18:s->setup_stage=n;break;case 19:s->setup_revision=n;break;
                case 20:if(n>1)return -1;s->wifi.flags=n?WIFI_HOTSPOT_HIDDEN_SSID:0;break;case 21:s->guest_mode=n;break;}
        }
    }
    for(u32 i=0;i<RS_ADMINS;i++){u32 fields=(admin_seen>>(i*3))&7;if(fields&&fields!=7)return -1;}
    rs_zero(value,sizeof(value));return rc<0||(seen&65535U)!=65535U||!settings_valid(s,partial)?-1:0;
}
static int read_settings(struct RsApp* a,const char* path,struct RsSettings* s){
    char raw[SETTINGS_LIMIT],prev[256];int read=rs_store_read(a->api,path,raw,sizeof(raw));
    int partial=rs_equal(path,SETUP_FILE);
    if(!read&&!decode_settings(raw,s,partial)){rs_zero(raw,sizeof(raw));return 0;}
    if(path_suffix(prev,path,".prev")){rs_zero(raw,sizeof(raw));return -1;}
    int backup=rs_store_read(a->api,prev,raw,sizeof(raw));
    if(!backup&&!decode_settings(raw,s,partial)){
        /* Keep the only valid copy from being replaced by a corrupt primary on the next save. */
        if(a->api->fs_is_file(path)&&a->api->fs_delete_file(path)){rs_zero(raw,sizeof(raw));return -1;}
        a->api->print("ROUTERSPOT: recovering the previous committed settings.\n");rs_zero(raw,sizeof(raw));return 0;
    }
    rs_zero(raw,sizeof(raw));return read==1&&backup==1?1:-1;
}
static int save_settings(struct RsApp* a,const char* path,const struct RsSettings* s){
    char raw[SETTINGS_LIMIT];if(!settings_valid(s,rs_equal(path,SETUP_FILE))||encode(s,raw))return -1;
    int rc=rs_store_write(a->api,path,raw);rs_zero(raw,sizeof(raw));return rc;
}
void rs_address(struct RsApp* a){
    const u8 alias[4]={192,168,8,1};rs_copy(a->address,a->settings.router_mode? a->settings.address:alias,4);
    struct RsText t={a->host,0,sizeof(a->host),0};rs_ip_text(&t,a->address);
    t.data=a->origin;t.length=0;t.capacity=sizeof(a->origin);rs_text(&t,"http://");rs_text(&t,a->host);
}
int rs_settings_save(struct RsApp* a,const struct RsSettings* s){return a->storage_ready?save_settings(a,SETTINGS_FILE,s):-1;}
int rs_settings_install(struct RsApp* a,const struct RsSettings* s){
    if(!rs_factory_allows(a,s)||rs_settings_save(a,s))return -1;a->settings=*s;rs_copy(a->salt,s->salt,16);rs_copy(a->password_hash,s->hash,32);return 0;
}
void rs_setup_sync(struct RsApp* a,struct RsSession* pre){
    pre->draft=a->setup_loaded?a->setup:a->settings;
    pre->wizard_stage=a->setup_loaded?a->setup.setup_stage:0;
    u8 hash=0;for(u32 i=0;i<32;i++)hash|=pre->draft.hash[i];
    if(!pre->setup_authorized&&hash)pre->wizard_stage=6;
}
int rs_setup_save(struct RsApp* a,struct RsSession* pre,const struct RsSettings* draft,u32 stage){
    struct RsSettings s=*draft;s.setup_complete=0;s.setup_stage=stage;
    u32 revision=a->setup_loaded?a->setup.setup_revision:0;
    if(revision==0xffffffffU)return -1;
    s.setup_revision=revision+1;s.device_epoch=a->settings.device_epoch;
    if(!rs_factory_allows(a,&s)||save_settings(a,SETUP_FILE,&s)){rs_zero(&s,sizeof(s));return -1;}
    a->setup=s;a->setup_loaded=1;pre->draft=s;pre->wizard_stage=stage;pre->created=a->now;
    pre->has_form=0;rs_zero(&pre->form,sizeof(pre->form));pre->error[0]=0;
    rs_zero(&s,sizeof(s));return 0;
}
int rs_settings_load(struct RsApp* a,const struct WifiHotspotConfig* initial){
    const struct KernelApi* api=a->api;
    if(!api->fs_is_dir||!api->fs_mkdir||!api->fs_get_file_size||!api->fs_is_file||!api->fs_read_file||!api->fs_write_file||!api->fs_rename||!api->fs_delete_file)return -1;
    const char* dirs[]={"/home/_system/AppData",RS_DIRECTORY,RS_DIRECTORY "/devices"};
    for(u32 i=0;i<3;i++)if(!api->fs_is_dir(dirs[i])&&api->fs_mkdir(dirs[i]))return -1;
    int have=read_settings(a,SETTINGS_FILE,&a->settings),stock=read_settings(a,STOCK_FILE,&a->stock);
    if(have<0||stock<0||(!have&&stock))return -1;
    if(stock){
        if(!initial){api->print("ROUTERSPOT: factory stock_settings.json is missing. Rebuild/install the factory settings before starting.\n");return -1;}
        struct RsSettings* s=&a->stock;rs_zero(s,sizeof(*s));s->kdf_rounds=RS_KDF_ROUNDS;s->device_epoch=1;
        s->wan_port=WIFI_ROUTER_AUTO_PORT;s->wifi_enabled=1;s->address[0]=192;s->address[1]=168;s->address[2]=137;s->address[3]=1;
        if(!initial){s->router_mode=WIFI_ROUTER_ROUTER;s->address[2]=8;}
        s->wifi.size=sizeof(s->wifi);s->wifi.mode=WIFI_HOTSPOT_PASSWORD;
        rs_string(s->wifi.ssid,sizeof(s->wifi.ssid),"SDOS Router");
        if(initial)s->wifi=*initial;
        if(save_settings(a,STOCK_FILE,s))return -1;
        api->print("ROUTERSPOT stock SSID: ");api->print(s->wifi.ssid);api->print("\nStock Wi-Fi password: ");
        api->print(s->wifi.mode==WIFI_HOTSPOT_OPEN?"(OPEN)":s->wifi.password);api->print("\nStored only in the protected system home; not encrypted at rest.\n");
    }
    if(a->stock.setup_complete)return -1;
    a->storage_ready=1;
    if(have){
        if(rs_backend_factory_bind(a,&a->stock)||save_settings(a,STOCK_FILE,&a->stock))return -1;
        a->settings=a->stock;if(rs_settings_save(a,&a->settings))return -1;
    }
    if(!rs_factory_allows(a,&a->settings))return -1;
    rs_copy(a->salt,a->settings.salt,16);rs_copy(a->password_hash,a->settings.hash,32);rs_address(a);
    a->setup_loaded=0;rs_zero(&a->setup,sizeof(a->setup));
    if(!a->settings.setup_complete){
        int checkpoint=read_settings(a,SETUP_FILE,&a->setup);
        if(checkpoint<0)return -1;
        if(!checkpoint&&a->setup.device_epoch==a->settings.device_epoch){
            if(!rs_factory_allows(a,&a->setup))return -1;
            a->setup_loaded=1;
        }else rs_zero(&a->setup,sizeof(a->setup));
    }
    if(!a->settings.setup_complete)rs_setup_rotate(a);rs_inventory_load(a);return 0;
}
int rs_setup_rotate(struct RsApp* a){
    rs_zero(a->preauth,sizeof(a->preauth));
    a->api->print("ROUTERSPOT is not set up. Open the local portal to create the admin account. No setup secret is required.\n");return 0;
}
int rs_reset_stock(struct RsApp* a){
    struct RsSettings s=a->stock;u32 epoch;
    if(rs_random((u8*)&epoch,sizeof(epoch)))return -1;if(!epoch||epoch==a->settings.device_epoch)epoch=a->settings.device_epoch+1;if(!epoch)epoch=1;
    s.device_epoch=epoch;s.setup_complete=0;rs_zero(s.hash,sizeof(s.hash));rs_zero(s.salt,sizeof(s.salt));rs_zero(s.admins,sizeof(s.admins));
    u32 old_guard=!a->settings.setup_complete;
    /* Stop forwarding before persistence, not three seconds later at restart. */
    if(rs_backend_setup_guard(a,1)){a->api->print("Reset refused: could not isolate the setup network.\n");return -1;}
    /* The kernel keeps blocks across stop/start. Remove each policy explicitly,
       and restore it if durable reset fails; never leave a forgotten live block. */
    u32 unblocked=0;
    for(u32 i=0;i<a->device_count;i++)if(a->devices[i].blocked){
        if(!a->block_client||a->block_client(a,a->devices[i].mac,0))goto restore_blocks;
        unblocked=i+1;
    }
    if(rs_settings_install(a,&s))goto restore_blocks;
    /* Replace the previous verifier as well. A failed cleanup cannot reactivate
       history: its epoch differs from the newly committed reset settings. */
    if(rs_settings_save(a,&s))a->api->print("Reset committed; previous settings backup cleanup failed.\n");
    if(rs_inventory_erase(a))a->api->print("Reset committed; old device files could not all be deleted (ignored by epoch).\n");
    rs_zero(a->sessions,sizeof(a->sessions));rs_zero(a->preauth,sizeof(a->preauth));rs_zero(a->devices,sizeof(a->devices));a->device_count=0;a->inventory_failed=0;
    a->setup_loaded=0;rs_zero(&a->setup,sizeof(a->setup));
    const char* checkpoints[]={SETUP_FILE,SETUP_FILE ".prev",SETUP_FILE ".next"};
    for(u32 i=0;i<3;i++)if(a->api->fs_is_file(checkpoints[i]))(void)a->api->fs_delete_file(checkpoints[i]);
    /* A new epoch makes old device files inert, including after a power loss. */
    rs_setup_rotate(a);
    a->restart_pending=1;a->restart_at=a->now+3000;return 0;
restore_blocks:
    for(u32 i=0;i<unblocked;i++)if(a->devices[i].blocked&&a->block_client(a,a->devices[i].mac,1))a->fatal=1;
    if(rs_backend_setup_guard(a,old_guard))a->fatal=1;
    if(a->fatal){
        if(a->wifi.disable)a->wifi.disable(a->api,&a->hotspot,sizeof(a->hotspot));
        a->api->print("Reset rollback failed; routing stopped for safety.\n");
    }
    return -1;
}
