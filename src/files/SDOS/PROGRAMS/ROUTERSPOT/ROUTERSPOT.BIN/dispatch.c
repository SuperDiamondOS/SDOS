#include "http.h"
#include "ui.h"
static int content_type(const char* s){return rs_fold(s,"application/x-www-form-urlencoded")||rs_fold(s,"application/x-www-form-urlencoded; charset=UTF-8")||rs_fold(s,"application/x-www-form-urlencoded;charset=UTF-8");}
static const char* wifi_settings(struct RsForm* f,struct RsSettings* s){
    if(!wifi_valid_ssid(f->value[F_SSID])||rs_string(s->wifi.ssid,sizeof(s->wifi.ssid),f->value[F_SSID]))return "Enter a network name containing 1-32 printable characters.";
    if(!rs_equal(f->value[F_WIFI],f->value[F_CONFIRM]))return "The Wi-Fi passwords do not match. Correct the confirmation below.";
    if(*f->value[F_WIFI]){if(!wifi_valid_password(f->value[F_WIFI]))return "Use an 8-63 character Wi-Fi password, or exactly 64 hexadecimal digits.";rs_string(s->wifi.password,sizeof(s->wifi.password),f->value[F_WIFI]);}
    if(rs_equal(f->value[F_MODE],"PASSWORD"))s->wifi.mode=WIFI_HOTSPOT_PASSWORD;
    else if(rs_equal(f->value[F_MODE],"OPEN")){
        if(s->wifi.mode!=WIFI_HOTSPOT_OPEN&&!rs_equal(f->value[F_OPEN],"yes"))
            return "Open Wi-Fi does not encrypt wireless traffic. Confirm below to continue, or choose WPA2-Personal.";
        s->wifi.mode=WIFI_HOTSPOT_OPEN;
    }
    else if(rs_equal(f->value[F_MODE],"OTP"))s->wifi.mode=WIFI_HOTSPOT_OTP_ONLY;
    else return "This security mode is not implemented by the current radio driver. Choose WPA2-Personal, OTP, or Open.";
    if((*f->value[F_HIDDEN]&&!rs_equal(f->value[F_HIDDEN],"yes"))||(*f->value[F_GUEST]&&!rs_equal(f->value[F_GUEST],"yes")))return "Invalid hidden-network or guest-mode selection.";
    s->wifi.flags=rs_equal(f->value[F_HIDDEN],"yes")?WIFI_HOTSPOT_HIDDEN_SSID:0;
    s->guest_mode=rs_equal(f->value[F_GUEST],"yes");
    if(s->guest_mode&&s->router_mode!=WIFI_ROUTER_ROUTER)return "Guest isolation requires ROUTER mode. NODE joins the upstream LAN and cannot provide this isolated network.";
    if(rs_decimal(f->value[F_ENABLED],&s->wifi_enabled)||s->wifi_enabled>1)return "Choose whether the Wi-Fi hotspot is enabled.";
    if(rs_decimal(f->value[F_CHANNEL],&s->wifi.channel)||s->wifi.channel>11)return "Wi-Fi channel must be 0 (automatic) or 1-11.";
    if(s->router_mode==WIFI_ROUTER_NODE&&!s->wifi_enabled)return "NODE requires Wi-Fi enabled. Use ROUTER for an Ethernet-only network.";
    if(s->wifi.mode==WIFI_HOTSPOT_PASSWORD&&!wifi_valid_password(s->wifi.password))return "Enter and confirm a Wi-Fi password for PASSWORD mode.";
    return 0;
}
static int mode_settings(struct RsApp* a,struct RsForm* f,struct RsSettings* s){
    u32 previous=s->router_mode;
    if(a->stock.mode_locked){
        if(*f->value[F_ROUTE]&&!rs_equal(f->value[F_ROUTE],a->stock.router_mode?"ROUTER":"NODE"))return -1;
        s->router_mode=a->stock.router_mode;
    }else if(rs_equal(f->value[F_ROUTE],"ROUTER"))s->router_mode=WIFI_ROUTER_ROUTER;else if(rs_equal(f->value[F_ROUTE],"NODE"))s->router_mode=0;else return -1;
    if(s->router_mode==WIFI_ROUTER_NODE){
        const u8 base[4]={192,168,137,1};rs_copy(s->address,base,4);s->wifi_enabled=1;s->lan_ports=0;s->guest_mode=0;
        if(previous!=s->router_mode||!s->wan_port){s->wan_port=WIFI_ROUTER_AUTO_PORT;rs_zero(s->port_mac,sizeof(s->port_mac));}
    }else if(*f->value[F_ADDRESS]){if(rs_ip_parse(f->value[F_ADDRESS],s->address))return -1;}
    else{const u8 base[4]={192,168,8,1};rs_copy(s->address,base,4);}
    const u8* ip=s->address;
    if(!(ip[0]==10||(ip[0]==172&&ip[1]>=16&&ip[1]<=31)||(ip[0]==192&&ip[1]==168))||!ip[3]||ip[3]==255||(ip[3]>=100&&ip[3]<=163))return -1;
    if(!rs_factory_allows(a,s))return -1;
    return 0;
}
static int ethernet_settings(struct RsApp* a,struct RsForm* f,struct RsSettings* s){
    if(a->stock.ethernet_locked){
        if(f->seen&(((1U<<8)-1)<<F_PORT1)){
            struct RsSettings check=*s;const char* roles[8];for(u32 i=0;i<8;i++)roles[i]=f->value[F_PORT1+i];
            if(rs_backend_roles(a,&check,roles)||!rs_factory_allows(a,&check))return -1;
        }
        s->wan_port=a->stock.wan_port;s->lan_ports=a->stock.lan_ports;rs_copy(s->port_mac,a->stock.port_mac,sizeof(s->port_mac));return 0;
    }
    if(a->wifi.router_status){
        const char* uplink=f->value[F_UPLINK];
        if(*uplink){if(rs_equal(uplink,"AUTO"))s->wan_port=WIFI_ROUTER_AUTO_PORT;
            else if(rs_equal(uplink,"NONE")||rs_equal(uplink,"PORT"))s->wan_port=0;else return -1;}
        const char* roles[8];for(u32 i=0;i<8;i++)roles[i]=f->value[F_PORT1+i];if(rs_backend_roles(a,s,roles))return -1;
        if((rs_equal(uplink,"PORT")&&(!s->wan_port||s->wan_port==WIFI_ROUTER_AUTO_PORT))||
           (rs_equal(uplink,"NONE")&&s->wan_port)||(s->router_mode==WIFI_ROUTER_NODE&&!s->wan_port))return -1;
    }
    else if(s->router_mode||!s->wifi_enabled)return -1;
    return 0;
}
static const char* network_settings(struct RsApp* a,struct RsForm* f,struct RsSettings* s){
    *s=a->settings;
    if(mode_settings(a,f,s))return "Use a private ROUTER gateway outside .100-.163, and keep factory-locked choices unchanged.";
    const char* error=wifi_settings(f,s);if(error)return error;
    if(ethernet_settings(a,f,s))return "Check the Ethernet roles: select one INPUT or Automatic uplink; OUTPUTs require ROUTER mode.";
    if(rs_inventory_validate(a,s))return "Saved static IP reservations do not fit this LAN. Remove or update them before changing the ROUTER subnet.";
    if(!rs_factory_allows(a,s)||!rs_settings_valid(s)||rs_backend_reachable(a,s))return s->router_mode==WIFI_ROUTER_NODE?
        "NODE requires Wi-Fi and an available Ethernet INPUT (or Automatic Ethernet uplink).":
        "These settings would lose portal access. Keep Wi-Fi enabled or select an available Ethernet OUTPUT in ROUTER mode.";
    return 0;
}
static void saved_reply(struct RsApp* a,struct RsClient* c){
    a->restart_pending=1;a->restart_at=a->now+3000;
    rs_reply(c,200,"text/html; charset=utf-8","<!doctype html><title>Settings saved</title><h1>Settings saved</h1><p>Network restarting in three seconds. Reconnect and sign in again. ROUTER uses its configured LAN gateway. NODE joins the upstream LAN and uses SDOS's own upstream address, not the upstream router's address. Check the ROUTERSPOT ready message for the portal URL.</p>",0);
}
static void setup_step(struct RsApp* a,struct RsClient* c,struct RsSession* pre,struct RsForm* f){
    if(a->settings.setup_complete){rs_reply(c,403,"text/plain","Setup is already complete. Sign in as an administrator.\n",0);return;}
    rs_setup_sync(a,pre);
    u32 revision;
    if(rs_decimal(f->value[F_REVISION],&revision)||revision!=pre->draft.setup_revision){
        pre->error[0]=0;pre->has_form=0;rs_reply(c,303,"text/plain","Showing the latest saved step.\n","Location: /\r\n");return;
    }
    const char* step=f->value[F_STEP];struct RsSettings s=pre->draft;const char* error=0;u32 stage=pre->wizard_stage;
    if(rs_setup_busy(a,pre)){rs_reply(c,303,"text/plain","Checking progress.\n","Location: /\r\n");return;}
    if(a->auth_slot>=0){rs_form_error(a,c,pre,f,"Another password request is finishing. Please wait a moment, then click Next again.");return;}
    if(stage==6){
        if(!rs_equal(step,"resume")){rs_reply(c,303,"text/plain","Resume saved setup first.\n","Location: /\r\n");return;}
        pre->form=*f;pre->has_form=1;pre->error[0]=0;
        if(!*f->value[F_PASSWORD]||rs_setup_resume(a,c,pre,f->value[F_PASSWORD]))rs_form_error(a,c,pre,f,"Enter your saved administrator password. If you just retried several times, wait a minute and try again.");
        return;
    }
    if(rs_equal(step,"back")&&stage>1){
        if(stage==5)stage=a->stock.ethernet_locked?3:4;
        else if(stage==3)stage=a->stock.mode_locked?1:2;
        else stage--;
    }else if(stage==0&&rs_equal(step,"start")){s=a->settings;stage=1;}
    else if(stage==1&&rs_equal(step,"admin")){
        u8 hash=0;for(u32 i=0;i<32;i++)hash|=s.hash[i];
        if(!*f->value[F_PASSWORD]&&!*f->value[F_ADMIN_CONFIRM]&&hash){stage=a->stock.mode_locked?3:2;goto save;}
        if(rs_len(f->value[F_PASSWORD])<12||rs_len(f->value[F_PASSWORD])>96){rs_form_error(a,c,pre,f,"Use an administrator password with 12-96 characters.");return;}
        if(!rs_equal(f->value[F_PASSWORD],f->value[F_ADMIN_CONFIRM])){rs_form_error(a,c,pre,f,"The administrator passwords do not match. Correct the confirmation below.");return;}
        pre->form=*f;pre->has_form=1;pre->error[0]=0;
        a->auth_pre=(int)(pre-a->preauth);
        if(rs_setup_start(a,c,&s,f->value[F_PASSWORD]))rs_form_error(a,c,pre,f,"Password saving could not start. Please wait a minute and try Next again. Your entries are kept here.");
        rs_zero(&s,sizeof(s));return;
    }else if(stage==2&&rs_equal(step,"mode")){if(mode_settings(a,f,&s))error="Choose a valid private ROUTER gateway outside .100-.163, and keep factory-locked choices unchanged.";stage=3;}
    else if(stage==3&&rs_equal(step,"wifi")){error=wifi_settings(f,&s);stage=a->stock.ethernet_locked?5:4;}
    else if(stage==4&&rs_equal(step,"ethernet")){
        if(ethernet_settings(a,f,&s))error="Select Automatic uplink or one available INPUT. NODE needs Wi-Fi and an uplink; Ethernet OUTPUTs require ROUTER.";
        else if(rs_backend_reachable(a,&s))error=s.router_mode==WIFI_ROUTER_NODE?
            "NODE needs an available Ethernet INPUT and Wi-Fi enabled. A Wi-Fi uplink cannot be used as a transparent bridge.":
            "Keep Wi-Fi enabled or choose an available Ethernet OUTPUT so this portal remains reachable.";
        stage=5;
    }
    else if(stage==5&&rs_equal(step,"finish")){
        s.setup_complete=1;s.setup_stage=s.setup_revision=0;s.mode_locked=a->stock.mode_locked;s.ethernet_locked=a->stock.ethernet_locked;
        if(!rs_factory_allows(a,&s)||!rs_settings_valid(&s)||rs_backend_reachable(a,&s)){
            rs_form_error(a,c,pre,f,s.router_mode==WIFI_ROUTER_NODE?
                "NODE cannot be activated without Wi-Fi and an available Ethernet INPUT. Use Back to choose another adapter or ROUTER mode.":
                "The saved network cannot be activated. Keep Wi-Fi enabled or use an available ROUTER Ethernet OUTPUT; use Back to correct it.");
        }else if(rs_settings_install(a,&s))rs_form_error(a,c,pre,f,"Setup could not be activated on disk. Your completed steps are still saved; check storage and retry Finish.");
        else{
            rs_zero(a->preauth,sizeof(a->preauth));rs_zero(a->sessions,sizeof(a->sessions));saved_reply(a,c);
        }
        rs_zero(&s,sizeof(s));return;
    }else{rs_reply(c,303,"text/plain","Showing the current saved step.\n","Location: /\r\n");rs_zero(&s,sizeof(s));return;}
save:
    if(!error&&rs_setup_save(a,pre,&s,stage))error="This step could not be saved to disk. Your entries are kept below; check storage and click Next again.";
    if(error)rs_form_error(a,c,pre,f,error);
    else rs_reply(c,303,"text/plain","Step saved.\n","Location: /\r\n");
    rs_zero(&s,sizeof(s));
}
void rs_dispatch(struct RsApp* a,struct RsClient* c,struct RsRequest* r,const char* body){
    int post=rs_equal(r->method,"POST");
    if(!rs_equal(r->method,"GET")&&!post){rs_reply(c,405,"text/plain","GET or POST required.\n",0);return;}
    /* no-referrer pages (including already-open old setup pages) submit an
       opaque Origin:null. Like absent Origin, it still needs the client-bound
       cookie and CSRF token below. An explicit foreign origin never passes. */
    if(!(r->seen&1)||!rs_host_ok(a,c,r->host)){rs_reply(c,403,"text/plain","Unknown portal host. Open the numeric local portal address directly.\n",0);return;}
    if(((r->seen&2)&&!rs_equal(r->origin,"null")&&!rs_origin_ok(a,c,r->origin,0))||((r->seen&64)&&!rs_origin_ok(a,c,r->referer,1))||
       ((r->seen&16)&&!rs_equal(r->site,"same-origin")&&!rs_equal(r->site,"none"))){rs_reply(c,403,"text/plain","Cross-site request rejected. Reload the local portal and submit its form directly.\n",0);return;}
    if((!post&&r->length)||(post&&(!(r->seen&32)||!content_type(r->type)))){rs_reply(c,400,"text/plain","Invalid body framing or form content type.\n",0);return;}
    char token[65],pretoken[65];if(rs_cookie(token,r->cookie,rs_cookie_name(c,0))||rs_cookie(pretoken,r->cookie,rs_cookie_name(c,1))){rs_reply(c,400,"text/plain","Invalid session cookie.\n",0);return;}
    struct RsSession* session=rs_session(a,c,token);struct RsSession* pre=rs_preauth(a,c,pretoken);rs_zero(token,sizeof(token));rs_zero(pretoken,sizeof(pretoken));
    if(!a->settings.setup_complete)session=0;
    if(!post){
        if(rs_equal(r->path,"/wifi.js")){rs_wifi_script(c);return;}
        if(rs_equal(r->path,"/")){rs_page_at(a,c,session,"/");return;}
        if(!session){rs_reply(c,401,"text/plain","Sign in first.\n",0);return;}
        if(rs_equal(r->path,"/overview")||rs_equal(r->path,"/network")||rs_equal(r->path,"/wifi")||rs_equal(r->path,"/ethernet")||rs_equal(r->path,"/settings")){
            session->has_form=0;session->error[0]=0;rs_zero(&session->form,sizeof(session->form));
            rs_page_at(a,c,session,r->path);return;
        }
        if(rs_equal(r->path,"/admins")){rs_admin_page(a,c,session);return;}
        if(a->settings.router_mode==WIFI_ROUTER_ROUTER){
            if(rs_equal(r->path,"/devices.js")){rs_device_script(c);return;}
            if(rs_equal(r->path,"/devices.json")){rs_device_json(a,c,0);return;}
            const u32 json_prefix=sizeof("/devices.json?p=")-1;
            if(rs_len(r->path)>json_prefix&&rs_constant(r->path,"/devices.json?p=",json_prefix)){
                u32 n;if(!rs_decimal(r->path+json_prefix,&n)&&n<=RS_DEVICE_MAX/6){rs_device_json(a,c,n);return;}
            }
            const u32 detail_prefix=sizeof("/device?m=")-1;
            if(rs_len(r->path)==detail_prefix+12&&rs_constant(r->path,"/device?m=",detail_prefix)){
                session->has_form=0;session->error[0]=0;rs_zero(&session->form,sizeof(session->form));
                rs_device_page(a,c,session,r->path+detail_prefix);return;
            }
            const u32 id_prefix=sizeof("/device?id=")-1;
            if(rs_len(r->path)==id_prefix+16&&rs_constant(r->path,"/device?id=",id_prefix)){
                session->has_form=0;session->error[0]=0;rs_zero(&session->form,sizeof(session->form));
                rs_device_page(a,c,session,r->path+id_prefix);return;
            }
            if(rs_equal(r->path,"/devices")){rs_inventory_page(a,c,session,0);return;}
            const u32 prefix=sizeof("/devices?p=")-1;
            if(rs_len(r->path)>prefix&&rs_constant(r->path,"/devices?p=",prefix)){u32 n;if(!rs_decimal(r->path+prefix,&n)&&n<=RS_DEVICE_MAX/6){rs_inventory_page(a,c,session,n);return;}}
        }
        if(!rs_equal(r->path,"/status")){rs_reply(c,404,"text/plain","Not found.\n",0);return;}
        char json[256];struct RsText t={json,0,sizeof(json),0};rs_text(&t,"{\"setup_complete\":true,\"router_mode\":");rs_number(&t,a->settings.router_mode);
        if(a->settings.router_mode==WIFI_ROUTER_ROUTER){rs_text(&t,",\"remembered_devices\":");rs_number(&t,a->device_count);}
        rs_text(&t,",\"wifi_mode\":");rs_number(&t,a->settings.wifi.mode);rs_text(&t,"}\n");rs_reply(c,200,"application/json",json,0);return;
    }
    struct RsForm f;rs_zero(&f,sizeof(f));
    if(rs_form_parse(&f,body,r->length)){rs_reply(c,400,"text/plain","Invalid or duplicate form fields.\n",0);goto done;}
    int unauth=rs_equal(r->path,"/login")||rs_equal(r->path,"/setup");struct RsSession* csrf_session=unauth?pre:session;
    if(!csrf_session){rs_reply(c,unauth?403:401,"text/plain",unauth?"Reload the form to obtain a client-bound CSRF cookie.\n":"Sign in first.\n",0);goto done;}
    if(rs_len(f.value[F_CSRF])!=64||!rs_constant(f.value[F_CSRF],csrf_session->csrf,64)){rs_reply(c,403,"text/plain","CSRF token rejected.\n",0);goto done;}
    if(a->restart_pending){rs_reply(c,503,"text/plain","Network restart pending. Reconnect shortly.\n",0);goto done;}
    if(a->auth_slot>=0&&!rs_equal(r->path,"/setup")){rs_reply(c,429,"text/plain","Password operation in progress. Retry shortly.\n",0);goto done;}
    if(rs_equal(r->path,"/login")){
        if(!a->settings.setup_complete||(f.seen&~(3ULL|(1ULL<<F_USERNAME)))||!*f.value[F_PASSWORD]||rs_len(f.value[F_PASSWORD])>96){rs_reply(c,400,"text/plain","Invalid login form.\n",0);goto done;}
        rs_zero(pre,sizeof(*pre));rs_auth_named(a,c,*f.value[F_USERNAME]?f.value[F_USERNAME]:"admin",f.value[F_PASSWORD]);goto done;
    }
    if(rs_equal(r->path,"/setup")){
        setup_step(a,c,pre,&f);goto done;
    }
    if(rs_equal(r->path,"/logout")){
        char header[256];struct RsText t={header,0,sizeof(header),0};rs_text(&t,"Location: /\r\n");rs_cookie_header(&t,c,0,"",0);
        rs_zero(session,sizeof(*session));rs_reply(c,303,"text/plain","Signed out.\n",header);goto done;
    }
    if(rs_equal(r->path,"/reset")){
        if(!rs_equal(f.value[F_RESET],"RESET")){rs_reply(c,400,"text/plain","Type RESET to confirm.\n",0);goto done;}
        if(rs_reset_stock(a))rs_reply(c,503,"text/plain","Reset could not be committed. Check storage/policy errors on the console.\n",0);else saved_reply(a,c);goto done;
    }
    if(rs_equal(r->path,"/device")){
        if(a->settings.router_mode!=WIFI_ROUTER_ROUTER){rs_reply(c,404,"text/plain","NODE devices and addresses are managed by the upstream LAN.\n",0);goto done;}
        if(f.seen&(1ULL<<F_DEVICE_ID)){
            char mac[13];
            if((f.seen&(1ULL<<F_MAC))||rs_inventory_resolve_id(a,f.value[F_DEVICE_ID],mac)){
                rs_reply(c,400,"text/plain","Unknown or conflicting device identity.\n",0);goto done;
            }
            rs_string(f.value[F_MAC],sizeof(f.value[F_MAC]),mac);f.seen=(f.seen&~(1ULL<<F_DEVICE_ID))|(1ULL<<F_MAC);
        }else{
            u8 mac[6];if(!rs_unhex(f.value[F_MAC],mac,6))for(u32 i=0;i<a->device_count&&i<RS_DEVICE_MAX;i++)
                if(rs_constant(mac,a->devices[i].mac,6)){rs_string(f.value[F_DEVICE_ID],sizeof(f.value[F_DEVICE_ID]),a->devices[i].id);break;}
        }
        u32 page=0;if(*f.value[F_STEP]&&(rs_decimal(f.value[F_STEP],&page)||page>RS_DEVICE_MAX/6))page=0;
        int policy=rs_equal(f.value[F_ACTION],"policy");
        int reservation=rs_equal(f.value[F_ACTION],"reserve")||rs_equal(f.value[F_ACTION],"unreserve");
        u64 policy_fields=((1ULL<<(F_PRIORITY+1))-1)^((1ULL<<F_QUOTA_SCOPE)-1);
        u64 required=policy_fields|(1ULL<<F_MAC)|(1ULL<<F_ACTION)|(1ULL<<F_CSRF);
        int rc=policy?((f.seen&required)!=required||(f.seen&~(required|(1ULL<<F_STEP)))?-1:rs_device_policy_save(a,&f)):
            reservation?(rs_equal(f.value[F_ACTION],"reserve")&&!*f.value[F_ADDRESS]?-1:
            rs_inventory_reserve(a,f.value[F_MAC],rs_equal(f.value[F_ACTION],"unreserve")?"":f.value[F_ADDRESS])):
            rs_inventory_change(a,f.value[F_MAC],f.value[F_ACTION],f.value[F_LABEL]);
        if(rc){
            session->form=f;session->has_form=1;
            rs_string(session->error,sizeof(session->error),policy?
                "Policy was not saved. Check the numeric fields, interval and current router API/storage support. Your submitted values remain below.":reservation?
                "Reservation was not saved. Use an unused IP in this LAN (not its gateway, .0 or .255). A conflicting lease must be released first. Check storage and updated WIFI.LIB.":
                "Device change failed. Remove its reservation and unblock before forgetting. Check storage and router policy support.");
            rs_device_page(a,c,session,*f.value[F_DEVICE_ID]?f.value[F_DEVICE_ID]:f.value[F_MAC]);
        }else{
            session->has_form=0;rs_zero(&session->form,sizeof(session->form));session->error[0]=0;
            char header[64];struct RsText t={header,0,sizeof(header),0};
            if(rs_equal(f.value[F_ACTION],"forget")){rs_text(&t,"Location: /devices?p=");rs_number(&t,page);}
            else if(*f.value[F_DEVICE_ID]){rs_text(&t,"Location: /device?id=");rs_text(&t,f.value[F_DEVICE_ID]);}
            else{rs_text(&t,"Location: /devices?p=");rs_number(&t,page);}
            rs_text(&t,"\r\n");
            rs_reply(c,303,"text/plain","Device updated. Reconnect it to renew its DHCP address if the reservation changed.\n",header);
        }
        goto done;
    }
    struct RsSettings s=a->settings;
    if(rs_equal(r->path,"/admin")){
        const char* name=f.value[F_USERNAME];int id=rs_admin_index(&s,name);
        if(!rs_admin_name(name)){rs_reply(c,400,"text/plain","Use a 1-24 character lowercase username (letters, digits, _ or -).\n",0);goto done;}
        if(rs_equal(f.value[F_ACTION],"delete")){
            if(id<=0){rs_reply(c,400,"text/plain","The default admin cannot be deleted. Select an existing additional administrator.\n",0);goto done;}
            rs_zero(&s.admins[id-1],sizeof(s.admins[id-1]));
            if(rs_settings_install(a,&s))rs_reply(c,503,"text/plain","Administrator deletion was not saved.\n",0);
            else{for(int i=0;i<RS_SESSIONS;i++)if(a->sessions[i].admin_id==(u32)id)rs_zero(&a->sessions[i],sizeof(a->sessions[i]));rs_reply(c,303,"text/plain","Administrator removed.\n","Location: /admins\r\n");}
        }else{
            if(rs_equal(f.value[F_ACTION],"create")){
                if(id>=0){rs_reply(c,400,"text/plain","Administrator already exists.\n",0);goto done;}
                for(int i=0;i<RS_ADMINS;i++)if(!*s.admins[i].name){id=i+1;break;}
            }else if(!rs_equal(f.value[F_ACTION],"password")){rs_reply(c,400,"text/plain","Unknown administrator action.\n",0);goto done;}
            if(id<0||rs_len(f.value[F_PASSWORD])<12||rs_len(f.value[F_PASSWORD])>96||!rs_equal(f.value[F_PASSWORD],f.value[F_ADMIN_CONFIRM])){
                rs_reply(c,400,"text/plain","Select an existing account, or a free administrator slot; passwords must match (12-96 characters).\n",0);goto done;
            }
            if(rs_admin_start(a,c,id,name,f.value[F_PASSWORD]))rs_reply(c,429,"text/plain","Password operation busy or entropy unavailable.\n",0);
        }
        rs_zero(&s,sizeof(s));goto done;
    }
    const char* settings_page="/settings";
    if(rs_equal(r->path,"/network")||rs_equal(r->path,"/wifi")||rs_equal(r->path,"/ethernet")){
        settings_page=r->path;const char* error=0;
        if(rs_equal(r->path,"/network")){
            if(mode_settings(a,&f,&s))error="Choose a private ROUTER gateway outside .100-.163. Factory-locked settings cannot be changed.";
        }else if(rs_equal(r->path,"/wifi"))error=wifi_settings(&f,&s);
        else if(ethernet_settings(a,&f,&s))error="Select Automatic uplink or one INPUT. OUTPUT ports require ROUTER mode.";
        if(!error&&rs_inventory_validate(a,&s))error="Saved reservations do not fit the new LAN. Remove or update them before changing the subnet.";
        if(!error&&(!rs_factory_allows(a,&s)||!rs_settings_valid(&s)||rs_backend_reachable(a,&s)))
            error="These settings would lose portal access. NODE needs Wi-Fi and an Ethernet uplink. ROUTER needs Wi-Fi or an available Ethernet OUTPUT.";
        if(error){rs_form_error_at(a,c,session,&f,error,settings_page);goto done;}
    }
    else if(rs_equal(r->path,"/settings")){const char* error=network_settings(a,&f,&s);if(error){rs_form_error(a,c,session,&f,error);goto done;}}
    else if(rs_equal(r->path,"/password")){
        if(!wifi_valid_password(f.value[F_WIFI])||!rs_equal(f.value[F_WIFI],f.value[F_CONFIRM])){rs_reply(c,400,"text/plain","Wi-Fi passwords must match and satisfy WPA2 format.\n",0);goto done;}
        rs_string(s.wifi.password,sizeof(s.wifi.password),f.value[F_WIFI]);
    }else if(rs_equal(r->path,"/mode")){
        if(rs_equal(f.value[F_MODE],"PASSWORD"))s.wifi.mode=1;else if(rs_equal(f.value[F_MODE],"OPEN")&&rs_equal(f.value[F_OPEN],"yes"))s.wifi.mode=0;else if(rs_equal(f.value[F_MODE],"OTP"))s.wifi.mode=2;
        else{rs_reply(c,400,"text/plain","Select PASSWORD, OTP, or explicitly confirm OPEN.\n",0);goto done;}
    }else{rs_reply(c,404,"text/plain","Not found.\n",0);goto done;}
    if(rs_settings_install(a,&s))rs_form_error_at(a,c,session,&f,"Settings could not be saved to disk. No network restart was scheduled. Your entries are kept below.",settings_page);
    else{session->has_form=0;rs_zero(&session->form,sizeof(session->form));session->error[0]=0;saved_reply(a,c);}rs_zero(&s,sizeof(s));
done:
    rs_zero(&f,sizeof(f));rs_zero(c->request,sizeof(c->request));
}
