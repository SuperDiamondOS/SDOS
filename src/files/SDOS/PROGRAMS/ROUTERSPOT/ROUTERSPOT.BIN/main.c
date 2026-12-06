#include "routerspot.h"

static int argument(const char** input,char* out,u32 cap){
    const char* p=*input;u32 n=0;while(*p==' '||*p=='\t')p++;
    if(!*p){*out=0;*input=p;return 0;}
    int quoted=*p=='\"';if(quoted)p++;
    while(*p&&(quoted?*p!='\"':*p!=' '&&*p!='\t')){
        char c=*p++;if(c=='\\'&&(*p=='\\'||*p=='\"'))c=*p++;
        if((u8)c<32||(u8)c>126||n+1>=cap)return -1;out[n++]=c;
    }
    if(quoted){if(*p!='\"')return -1;p++;if(*p&&*p!=' '&&*p!='\t')return -1;}
    out[n]=0;*input=p;return 1;
}
static int prompt(const struct KernelApi* api,const char* label,char* out,u32 cap,int* after_cr){
    api->print(label);u32 used=0,overflow=0;rs_zero(out,cap);
    for(;;){
        u8 ch=(u8)api->read_char();
        if(*after_cr&&ch=='\n'){*after_cr=0;continue;}*after_cr=0;
        if(ch==27){rs_zero(out,cap);api->print("\nCancelled.\n");return -1;}
        if(ch=='\r'||ch=='\n'){*after_cr=ch=='\r';api->print(overflow?"\nInput too long.\n":"\n");return overflow?-1:0;}
        if(ch==8||ch==127){if(overflow)overflow--;else if(used)out[--used]=0;continue;}
        if(ch>=32&&ch<127){if(used+1<cap&&!overflow){out[used++]=(char)ch;out[used]=0;}else overflow++;}
    }
}
static int load(struct RsApp* a,int library){
#define LOAD(field,name) do{a->wifi.field=(__typeof__(a->wifi.field))a->api->lib_get_export(library,name);if(!a->wifi.field)return -1;}while(0)
    LOAD(enable,"wifi_hotspot_enable");LOAD(status,"wifi_hotspot_status");
    LOAD(password,"wifi_hotspot_setpasswd");LOAD(mode,"wifi_hotspot_mode");LOAD(disable,"wifi_hotspot_disable");
    LOAD(create,"wifi_vdev_create");LOAD(recv,"wifi_vdev_recv");LOAD(send,"wifi_vdev_send");
    LOAD(close,"wifi_vdev_close");LOAD(vstatus,"wifi_vdev_status");
#undef LOAD
    a->wifi.router_configure=(__typeof__(a->wifi.router_configure))a->api->lib_get_export(library,"wifi_router_configure");
    a->wifi.router_status=(__typeof__(a->wifi.router_status))a->api->lib_get_export(library,"wifi_router_status");
    a->wifi.router_start=(__typeof__(a->wifi.router_start))a->api->lib_get_export(library,"wifi_router_start");
    a->wifi.router_block=(__typeof__(a->wifi.router_block))a->api->lib_get_export(library,"wifi_router_block");
    a->wifi.router_reservations=(__typeof__(a->wifi.router_reservations))a->api->lib_get_export(library,"wifi_router_reserve");
    a->wifi.device_get=(__typeof__(a->wifi.device_get))a->api->lib_get_export(library,"wifi_device_get");
    a->wifi.device_policy=(__typeof__(a->wifi.device_policy))a->api->lib_get_export(library,"wifi_device_policy");
    a->wifi.device_restore=(__typeof__(a->wifi.device_restore))a->api->lib_get_export(library,"wifi_device_restore");
    if((a->wifi.router_configure||a->wifi.router_status||a->wifi.router_start||a->wifi.router_block)&&
       !(a->wifi.router_configure&&a->wifi.router_status&&a->wifi.router_start&&a->wifi.router_block))return -1;
    return 0;
}
void app_main(const struct KernelApi* api){
    if(!api||!api->print)return;
    if(!api->user_control||!api->lib_open||!api->lib_get_export||!api->lib_close||!api->mem_alloc||!api->mem_free||
       !api->get_command_line||!api->read_char||!api->read_char_nonblock||!api->uptime_ms||!api->yield){
        api->print("ROUTERSPOT: required kernel APIs unavailable.\n");return;
    }
    struct UserInfo self;rs_zero(&self,sizeof(self));
    if(api->user_control(USER_CURRENT,0,&self,sizeof(self))||!self.superadmin){api->print("ROUTERSPOT requires root/superadmin hotspot-administration permission.\n");return;}
    struct WifiHotspotConfig initial;rs_zero(&initial,sizeof(initial));initial.size=sizeof(initial);
    char extra[8];const char* args=api->get_command_line();if(!args)args="";
    int seeded=argument(&args,initial.ssid,sizeof(initial.ssid)),wifi_given=0,after_cr=0;
    if(seeded<0||(seeded&&!wifi_valid_ssid(initial.ssid))||
       (seeded&&(wifi_given=argument(&args,initial.password,sizeof(initial.password)))<0)||argument(&args,extra,sizeof(extra))){
        api->print("ROUTERSPOT [\"stock SSID\" [\"stock Wi-Fi password\"]]\nNo arguments resumes saved settings or uses the build-generated factory defaults.\n");goto clear;
    }
    if(seeded){
        if(api->fs_is_file&&(api->fs_is_file(RS_DIRECTORY "/stock_settings.json")||api->fs_is_file(RS_DIRECTORY "/config.json"))){
            api->print("ROUTERSPOT: saved settings exist. Run with no arguments; change settings in the authenticated portal.\n");goto clear;
        }
        if(!wifi_given&&prompt(api,"Stock Wi-Fi password (hidden; empty = OPEN): ",initial.password,sizeof(initial.password),&after_cr))goto clear;
        if(*initial.password){if(!wifi_valid_password(initial.password)){api->print("Invalid WPA2 password.\n");goto clear;}initial.mode=WIFI_HOTSPOT_PASSWORD;}
        else{if(prompt(api,"OPEN exposes admin traffic. Type OPEN to accept: ",extra,sizeof(extra),&after_cr)||!rs_equal(extra,"OPEN"))goto clear;initial.mode=WIFI_HOTSPOT_OPEN;}
    }
    struct RsApp* a=api->mem_alloc(sizeof(*a));if(!a){api->print("ROUTERSPOT: allocation failed.\n");goto clear;}
    rs_zero(a,sizeof(*a));a->api=api;a->auth_slot=-1;a->now=api->uptime_ms();
    int library=api->lib_open(SDOS_WIFI_LIBRARY);
    if(library<=0||load(a,library)){api->print("ROUTERSPOT: compatible WIFI.LIB exports are required.\n");goto done;}
    if(a->wifi.router_status){
        if(a->wifi.router_status(api,&a->router,sizeof(a->router))||a->router.size!=sizeof(a->router)){api->print("ROUTERSPOT: cannot inspect router state.\n");goto done;}
        if(a->router.active){api->print("ROUTERSPOT: a router is already active; refusing to take it over. Stop it with WIFI HOTSPOT DISABLE first.\n");goto done;}
    }
    if(a->wifi.status(api,&a->hotspot,sizeof(a->hotspot))||a->hotspot.size!=sizeof(a->hotspot)){api->print("ROUTERSPOT: cannot inspect hotspot state.\n");goto done;}
    if(a->hotspot.active){api->print("ROUTERSPOT: a hotspot is already active; refusing to take it over.\n");goto done;}
    if(rs_settings_load(a,seeded?&initial:0)){api->print("ROUTERSPOT: settings/storage or secure entropy unavailable. No network started. Preserve config.json and its .prev copy for recovery.\n");goto done;}
    if(a->inventory_failed&&a->settings.router_mode==WIFI_ROUTER_ROUTER){api->print("ROUTERSPOT: remembered-device policy could not be loaded safely. Repair the device records before starting.\n");goto done;}
    if(rs_tls_init(a)){api->print("ROUTERSPOT: TLS identity/library unavailable. No network started. Preserve tls_identity.hex and its .prev copy for recovery.\n");goto done;}
    api->print("HTTPS uses a unique self-signed certificate. Verify its fingerprint before accepting the browser warning. HTTP remains available for legacy clients. Settings: " RS_DIRECTORY "/\n");
    if(rs_backend_start(a)){api->print("ROUTERSPOT: network/portal start failed. Inspect WIFI HOTSPOT STATUS and adapter roles.\n");goto done;}
    api->print("Press Q to close only the portal; WIFI HOTSPOT DISABLE stops routing.\n");
    for(;;){
        char key=api->read_char_nonblock();if(key=='q'||key=='Q')break;
        if(rs_poll(a)||a->fatal){api->print("ROUTERSPOT: portal/policy failure; stopping routing.\n");rs_device_checkpoint(a,1);a->wifi.disable(api,&a->hotspot,sizeof(a->hotspot));break;}
        api->yield();
    }
done:
    rs_cleanup(a);api->mem_free(a);if(library>0)api->lib_close(library);
clear:
    rs_zero(&initial,sizeof(initial));
}
