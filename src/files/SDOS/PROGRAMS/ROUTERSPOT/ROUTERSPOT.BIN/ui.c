#include "ui.h"

#define RS_PAGE_CAPACITY RS_UI_CAPACITY

static void hidden(struct RsText* t,const char* name,const char* value){
    rs_text(t,"<input type=hidden name='");rs_html(t,name,32);
    rs_text(t,"' value='");rs_html(t,value,128);rs_text(t,"'>");
}

static void form_start(struct RsText* t,const char* action,const char* csrf){
    rs_text(t,"<form method=post action='");rs_html(t,action,32);rs_text(t,"'>");
    hidden(t,"csrf",csrf);
}

static const char* field(const struct RsForm* f,const char* name,const char* fallback){
    int i=rs_form_field(name);return f&&i>=0&&(f->seen&(1ULL<<i))?f->value[i]:fallback;
}
static int selected(const struct RsForm* f,const char* name,const char* value,int fallback){
    const char* v=field(f,name,0);return v?rs_equal(v,value):fallback;
}
static void input_form(struct RsText* t,const char* label,const char* name,const char* value,const char* type,u32 limit,const char* attributes,const struct RsForm* f){
    value=field(f,name,value);
    rs_text(t,"<label>");rs_html(t,label,160);rs_text(t,"<input type='");rs_html(t,type,16);
    rs_text(t,"' name='");rs_html(t,name,32);rs_text(t,"' maxlength='");rs_number(t,limit);
    rs_text(t,"' value='");rs_html(t,value,128);rs_text(t,"' ");rs_text(t,attributes);rs_text(t,"></label>");
}
#define input(t,label,name,value,type,limit,attributes) input_form(t,label,name,value,type,limit,attributes,0)

static void option(struct RsText* t,const char* value,const char* label,int selected){
    rs_text(t,"<option value='");rs_html(t,value,32);rs_text(t,"'");
    if(selected)rs_text(t," selected");
    rs_text(t,">");rs_html(t,label,64);rs_text(t,"</option>");
}
static void unavailable(struct RsText* t,const char* value,const char* label){
    rs_text(t,"<option disabled value='");rs_html(t,value,32);rs_text(t,"'>");rs_html(t,label,128);rs_text(t," (unavailable)</option>");
}
static void check(struct RsText* t,const char* name,const char* label,int value,int disabled){
    rs_text(t,"<label><input type=checkbox name='");rs_text(t,name);rs_text(t,"' value=yes");
    if(value)rs_text(t," checked");if(disabled)rs_text(t," disabled");rs_text(t,">");rs_text(t,label);rs_text(t,"</label>");
}

static const char* route_name(u32 mode){return mode==WIFI_ROUTER_ROUTER?"ROUTER":"NODE";}
static const char* wifi_name(u32 mode){return mode==WIFI_HOTSPOT_PASSWORD?"PASSWORD":mode==WIFI_HOTSPOT_OTP_ONLY?"OTP":"OPEN";}
static const char* role_name(u32 role){return role==1?"INPUT":role==2?"OUTPUT":"OFF";}

static void page_start(struct RsText* t,const char* section){
    rs_text(t,"<!doctype html><html lang=en><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>");
    rs_html(t,section,64);
    rs_text(t," | ROUTERSPOT</title><style>"
        ":root{--ink:#153c35;--paper:#eee9dd;--card:#faf7ee;--line:#b8c4b4;--muted:#50665d}"
        "*{box-sizing:border-box}[hidden]{display:none!important}body{margin:0;background:radial-gradient(ellipse at top right,#d9e0cc,transparent 65%),var(--paper);color:var(--ink);font:17px/1.5 Georgia,serif}"
        ".shell{max-width:1200px;margin:auto}.public{max-width:820px}main{min-width:0;padding:32px 24px}header{border-bottom:3px solid var(--ink);padding-bottom:18px;margin-bottom:24px}"
        ".eyebrow{font:12px/1.4 'Courier New',monospace;letter-spacing:.16em;text-transform:uppercase}h1{font-size:clamp(32px,7vw,52px);line-height:1.1;margin:8px 0}h2{font-size:28px;line-height:1.2}h3{font-size:21px}"
        "p{margin:12px 0}a{color:inherit;text-underline-offset:3px}nav{display:flex;gap:10px 20px;flex-wrap:wrap;margin:18px 0}"
        "section,fieldset{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:22px;margin:24px 0;min-width:0}legend{font-size:23px;font-weight:bold;padding:0 8px}"
        "label{display:block;margin:16px 0;font-weight:bold}input,select,button{font:inherit;padding:11px 12px;max-width:100%;border:1px solid var(--muted);border-radius:4px}"
        "input:not([type=checkbox]):not([type=hidden]),select{display:block;width:100%;margin-top:5px;background:#fffdf8;color:var(--ink)}input[type=checkbox]{margin-right:8px}"
        "button{background:var(--ink);color:#fffdf8;cursor:pointer;margin:10px 0;min-height:46px}button:hover{background:#28594b}button.secondary{background:transparent;color:var(--ink)}"
        "input:focus-visible,select:focus-visible,button:focus-visible,a:focus-visible{outline:3px solid #ae6b2f;outline-offset:3px}"
        "aside,.note{background:#f5e9bf;border-left:4px solid #9c743c;padding:14px 18px;margin:18px 0}.muted,small{color:var(--muted)}"
        ".locked{display:inline-block;border:1px solid var(--line);border-radius:3px;padding:1px 7px;font:12px/1.6 'Courier New',monospace;margin-left:8px}"
        ".steps{padding:0;list-style:none;display:flex;gap:8px 18px;flex-wrap:wrap;font-size:14px}.steps li{color:var(--muted)}.steps [aria-current=step]{color:var(--ink);font-weight:bold;border-bottom:2px solid var(--ink)}"
        "dl{display:grid;grid-template-columns:minmax(100px,1fr) 2fr;gap:10px 20px}dt{color:var(--muted)}dd{margin:0;overflow-wrap:anywhere}.port{padding:12px 0;border-top:1px solid var(--line);overflow-wrap:anywhere}"
        ".accounts{padding-left:22px;overflow-wrap:anywhere}.accounts li{padding:8px 0}.danger{border-color:#a77a60}footer{border-top:1px solid var(--line);margin-top:32px;padding-top:16px;font-size:14px}"
        ".managed{display:grid;grid-template-columns:210px minmax(0,1fr)}.sidebar{padding:32px 18px;border-right:1px solid var(--line);background:#e1e5d7}.brand{font:bold 19px/1.4 'Courier New',monospace}.sidebar nav{display:grid;gap:5px}.sidebar nav a{padding:10px 12px;border-radius:4px;text-decoration:none}.sidebar [aria-current=page]{background:var(--ink);color:var(--card)}.sidebar form{margin-top:24px}.sidebar button{width:100%}.skip{position:absolute;left:-9999px}.skip:focus{left:16px;top:8px;background:var(--card);padding:10px;z-index:1}.cards{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:16px}.cards section{margin:0}.cards h2{margin-top:0}.device h2{overflow-wrap:anywhere}summary{cursor:pointer;font-weight:bold}progress{max-width:100%}"
        "@media(max-width:760px){.managed{display:block}.sidebar{padding:18px 16px;border-right:0;border-bottom:1px solid var(--line)}.sidebar nav{grid-template-columns:repeat(3,minmax(0,1fr));font-size:15px}.sidebar form{margin:0}.sidebar button{width:auto}.sidebar .muted{margin:4px 0}}"
        "@media(max-width:540px){main{padding:24px 16px}section,fieldset{padding:16px}dl{grid-template-columns:1fr;gap:4px}dd{margin-bottom:10px}button{width:100%}.cards{grid-template-columns:1fr}}"
        "</style></head><body>");
}

static void nav_link(struct RsText* t,const char* path,const char* href,const char* label){
    rs_text(t,"<a href='");rs_text(t,href);rs_text(t,"'");
    if(rs_equal(path,href)||(rs_equal(href,"/network")&&rs_equal(path,"/settings"))||
       (rs_equal(href,"/")&&rs_equal(path,"/overview")))rs_text(t," aria-current=page");
    rs_text(t,">");rs_text(t,label);rs_text(t,"</a>");
}

void rs_ui_start(const struct RsApp* a,struct RsText* t,const struct RsSession* session,const char* path,const char* title){
    page_start(t,title);
    rs_text(t,"<a class=skip href='#content'>Skip to content</a><div class='");
    rs_text(t,session?"shell managed":"shell public");rs_text(t,"'>");
    if(session){
        rs_text(t,"<div class=sidebar><a class=brand href='/'>ROUTERSPOT</a><p class=muted>");
        rs_text(t,route_name(a->settings.router_mode));rs_text(t," / local administration</p><nav aria-label='Administration'>");
        nav_link(t,path,"/","Overview");nav_link(t,path,"/network","Network");nav_link(t,path,"/wifi","Wi-Fi");
        nav_link(t,path,"/ethernet","Ethernet");nav_link(t,path,"/admins","Administrators");
        if(a->settings.router_mode==WIFI_ROUTER_ROUTER)nav_link(t,path,"/devices","Devices");
        rs_text(t,"</nav>");form_start(t,"/logout",session->csrf);rs_text(t,"<button class=secondary>Sign out</button></form></div>");
    }
    rs_text(t,"<main id=content><header><div class=eyebrow>Local network / web administration</div><h1>");
    rs_html(t,session?title:"ROUTERSPOT",64);rs_text(t,"</h1></header>");
    if(session&&session->error[0]){rs_text(t,"<aside role=alert class=danger>");rs_html(t,session->error,sizeof(session->error));rs_text(t,"</aside>");}
}

void rs_ui_end(struct RsText* t){
    rs_text(t,"<footer>Local administration. Sessions expire after 10 minutes.</footer></main></div></body></html>");
}

static void page_finish(struct RsApp* a,struct RsClient* c,struct RsText* t,const char* headers){
    rs_ui_end(t);
    rs_reply(c,t->error?503:200,t->error?"text/plain":"text/html; charset=utf-8",t->error?"Page capacity exceeded.\n":t->data,headers);
    rs_zero(t->data,RS_PAGE_CAPACITY);a->api->mem_free(t->data);
}

static void mode_fields(struct RsApp* a,struct RsText* t,const struct RsSettings* s,const struct RsForm* f,int setup){
    u32 mode=a->stock.mode_locked?a->stock.router_mode:s->router_mode;
    if(!a->stock.mode_locked&&field(f,"router_mode",0))mode=selected(f,"router_mode","ROUTER",0)?WIFI_ROUTER_ROUTER:WIFI_ROUTER_NODE;
    if(a->stock.mode_locked){
        rs_text(t,"<p>Routing mode: <strong>");rs_text(t,route_name(a->stock.router_mode));
        rs_text(t,"</strong><span class=locked>Factory locked</span></p>");
    }else{
        rs_text(t,"<label>Routing mode<select name=router_mode>");
        option(t,"NODE","NODE",selected(f,"router_mode","NODE",s->router_mode==0));
        option(t,"ROUTER","ROUTER",selected(f,"router_mode","ROUTER",s->router_mode==WIFI_ROUTER_ROUTER));rs_text(t,"</select></label>");
    }
    rs_text(t,"<p class=muted>NODE bridges Wi-Fi clients onto the Ethernet uplink LAN; the upstream router assigns their addresses. ROUTER creates its own isolated LAN and can operate without an INPUT port.</p>");
    if(mode!=WIFI_ROUTER_ROUTER&&!setup){
        rs_text(t,"<p class=note>The uplink router owns this LAN. Manage client addresses, DHCP reservations and access policies there. To create a local LAN, choose ROUTER and save; its default gateway is 192.168.8.1.</p>");return;
    }
    char address[16];struct RsText ip={address,0,sizeof(address),0};rs_ip_text(&ip,s->address);
    input_form(t,setup?"ROUTER LAN gateway (/24; ignored in NODE)":"ROUTER LAN gateway (/24)","address",address,"text",15,"inputmode=decimal autocomplete=off",f);
    rs_text(t,"<p class=muted>Leave blank for 192.168.8.1. Use a private address outside the DHCP pool .100-.163. Changing subnet also requires compatible device reservations.</p>");
}

static void wifi_fields(struct RsText* t,const struct RsSettings* s,const struct RsForm* f){
    rs_text(t,"<label>Wi-Fi hotspot<select name=wifi_enabled>");
    option(t,"1","Enabled",selected(f,"wifi_enabled","1",s->wifi_enabled==1));option(t,"0","Off",selected(f,"wifi_enabled","0",s->wifi_enabled==0));rs_text(t,"</select></label>");
    input_form(t,"Network name (SSID)","ssid",s->wifi.ssid,"text",32,"required autocomplete=off",f);
    check(t,"hidden_ssid","Hide the network name (connect by entering the exact SSID)",selected(f,"hidden_ssid","yes",!f&&(s->wifi.flags&WIFI_HOTSPOT_HIDDEN_SSID)),0);
    rs_text(t,"<p class=muted>Hidden SSIDs are not a security feature.</p><label>Wi-Fi authentication<select name=mode data-current='");
    rs_text(t,wifi_name(s->wifi.mode));rs_text(t,"'>");
    option(t,"PASSWORD","WPA2-Personal (AES/CCMP)",selected(f,"mode","PASSWORD",s->wifi.mode==WIFI_HOTSPOT_PASSWORD));
    option(t,"OPEN","OPEN - no encryption",selected(f,"mode","OPEN",s->wifi.mode==WIFI_HOTSPOT_OPEN));
    option(t,"OTP","WPA2-Personal - one-time passwords only",selected(f,"mode","OTP",s->wifi.mode==WIFI_HOTSPOT_OTP_ONLY));
    unavailable(t,"OWE","OWE / Enhanced Open");unavailable(t,"WEP","WEP - obsolete and insecure");
    unavailable(t,"WPA","WPA-Personal / TKIP - legacy");unavailable(t,"WPA_ENTERPRISE","WPA-Enterprise");
    unavailable(t,"WPA2_ENTERPRISE","WPA2-Enterprise (802.1X)");unavailable(t,"WPA3","WPA3-Personal / SAE");
    unavailable(t,"WPA3_ENTERPRISE","WPA3-Enterprise");rs_text(t,"</select></label>");
    rs_text(t,"<label id=owe-transition hidden><input type=checkbox disabled>Broadcast a non-OWE network alongside for older devices (requires OWE and multiple SSIDs)</label>");
    input_form(t,"New Wi-Fi password (optional)","wifi_password","","password",64,"autocomplete=new-password",f);
    input_form(t,"Confirm new Wi-Fi password","confirm","","password",64,"autocomplete=new-password",f);
    rs_text(t,"<p class=muted>Leave password fields blank to keep the saved password. New passwords need 8-63 printable characters or 64 hexadecimal digits.</p>");
    if(f&&selected(f,"mode","OPEN",0)&&s->wifi.mode!=WIFI_HOTSPOT_OPEN){
        rs_text(t,"<section class=danger><p>Warning: Open Wi-Fi is not encrypted. Nearby listeners can read unencrypted HTTP traffic. Use WPA2-Personal; Enhanced Open is not implemented yet.</p><button name=ack_open value=yes>Confirm open network and continue</button></section>");
    }
    check(t,"guest_mode","Guest Wi-Fi: block access to other devices and private networks",selected(f,"guest_mode","yes",!f&&s->guest_mode),s->router_mode!=WIFI_ROUTER_ROUTER);
    rs_text(t,"<p class=muted>Guest mode requires ROUTER. It isolates this SSID from LAN devices and other guests. DHCP, DNS and this password-protected portal remain reachable. Switching to NODE turns guest mode off.</p>");
    rs_text(t,"<details><summary>Radio capabilities and additional networks</summary><label>Band<select><option>2.4 GHz</option>");
    unavailable(t,"5","5 GHz - unsupported by BCM4313");unavailable(t,"6","6 GHz - unsupported by BCM4313");
    rs_text(t,"</select></label><label>Wireless standard<select><option>802.11b/g/n - automatic negotiation</option>");
    unavailable(t,"ac","Wi-Fi 5 / 802.11ac");unavailable(t,"ax","Wi-Fi 6 / 6E / 802.11ax");unavailable(t,"be","Wi-Fi 7 / 802.11be");
    rs_text(t,"</select></label><button type=button disabled>Add another SSID (not implemented)</button><p class=muted>The current BCM4313 driver supports one 2.4 GHz SSID, Open or WPA2-Personal. Grey choices are not implemented or require a different radio, not settings that silently fall back.</p></details>");
    char channel[12];struct RsText num={channel,0,sizeof(channel),0};rs_number(&num,s->wifi.channel);
    input_form(t,"Wi-Fi channel (0 = automatic)","channel",channel,"number",2,"min=0 max=11 required",f);
    rs_text(t,"<p class=note>Wi-Fi may be turned off in this draft. To finish or save with Wi-Fi off, use ROUTER mode and at least one available Ethernet adapter set to OUTPUT. Connect through that OUTPUT to keep access to this portal.</p>");
    rs_text(t,"<details><summary>Administration security</summary><p>HTTP is unencrypted. HTTPS uses this router's self-signed certificate; verify its fingerprint through a trusted channel. Saved Wi-Fi passwords are not encrypted at rest.</p></details><script src='/wifi.js' defer></script>");
}

static u32 port_role(const struct RsSettings* s,const struct WifiRouterPort* p){
    u32 role=0;
    for(u32 i=0;i<8;i++)if(rs_constant(s->port_mac[i],p->mac,6)){
        if(s->wan_port==i+1)role=1;
        if(s->lan_ports&(1U<<i))role=2;
    }
    if(s->wan_port==WIFI_ROUTER_AUTO_PORT&&p->role==WIFI_ROUTER_PORT_INPUT)role=1;
    return role;
}

static void saved_roles(struct RsText* t,const struct RsSettings* s){
    if(s->wan_port==WIFI_ROUTER_AUTO_PORT)rs_text(t,"<p>INPUT: automatic uplink.</p>");
    u32 count=0;
    for(u32 i=0;i<8;i++){
        u32 role=s->wan_port==i+1?1:(s->lan_ports&(1U<<i))?2:0;
        if(!role)continue;
        rs_text(t,"<p>Saved adapter ");rs_hex(t,s->port_mac[i],6);rs_text(t,": <strong>");
        rs_text(t,role_name(role));rs_text(t,"</strong></p>");count++;
    }
    if(!count)rs_text(t,"<p>No explicit Ethernet roles saved.</p>");
}

static void ethernet_fields(struct RsApp* a,struct RsText* t,const struct RsSettings* settings,int editable,const struct RsForm* f){
    int locked=a->stock.ethernet_locked!=0;
    const struct RsSettings* s=locked?&a->stock:settings;
    if(locked)rs_text(t,"<p><span class=locked>Factory locked</span> Ethernet roles are fixed by the factory policy.</p>");
    if(editable&&!locked){
        rs_text(t,"<label>Internet uplink<select name=uplink>");
        option(t,"AUTO","Automatic / existing internet connection",selected(f,"uplink","AUTO",s->wan_port==WIFI_ROUTER_AUTO_PORT));
        option(t,"PORT","Use an adapter marked INPUT below",selected(f,"uplink","PORT",s->wan_port>=1&&s->wan_port<=8));
        if(s->router_mode==WIFI_ROUTER_ROUTER)option(t,"NONE","No internet (local network only)",selected(f,"uplink","NONE",!s->wan_port));
        rs_text(t,"</select></label><p class=muted>Automatic keeps the current internet connection. Select an INPUT below to choose a particular Ethernet adapter.</p>");
    }
    rs_text(t,s->router_mode==WIFI_ROUTER_ROUTER?
        "<p class=muted>INPUT is the internet uplink; OUTPUT serves wired clients; OFF does not route traffic. Choose at most one INPUT. One adapter cannot be both INPUT and OUTPUT, so wired internet plus wired clients needs two adapters.</p>":
        "<p class=muted>Choose at most one Ethernet INPUT, or Automatic uplink. NODE bridges Wi-Fi to this uplink; the upstream router manages the LAN. OFF leaves an adapter unused.</p>");
    if(!a->wifi.router_status||a->wifi.router_status(a->api,&a->router,sizeof(a->router))||
        a->router.size!=sizeof(a->router)||a->router.port_count>8){
        rs_text(t,"<p class=note>Ethernet status is unavailable. Adapter roles cannot be edited here, and a Wi-Fi-off configuration cannot be confirmed reachable.</p>");
        saved_roles(t,s);return;
    }
    u32 count=0;
    for(u32 i=0;i<a->router.port_count;i++){
        const struct WifiRouterPort* p=&a->router.ports[i];if(!p->id||p->id>8)continue;
        u32 role=port_role(s,p);count++;
        rs_text(t,"<div class=port><strong>");rs_html(t,p->name,sizeof(p->name));rs_text(t,"</strong><br><small>");
        rs_hex(t,p->mac,6);rs_text(t,p->available?" / available":" / not available");rs_text(t,"</small>");
        if(editable&&!locked&&p->raw_capable){
            rs_text(t,"<label>Role for adapter ");rs_number(t,p->id);rs_text(t,"<select name=port");rs_number(t,p->id);rs_text(t,">");
            char name[8]="port0";name[4]=(char)('0'+p->id);
            option(t,"OFF","OFF",selected(f,name,"OFF",role==0));option(t,"INPUT","INPUT",selected(f,name,"INPUT",role==1));
            if(s->router_mode==WIFI_ROUTER_ROUTER)option(t,"OUTPUT","OUTPUT",selected(f,name,"OUTPUT",role==2));
            rs_text(t,"</select></label>");
        }else{
            rs_text(t,"<p>Role: <strong>");rs_text(t,role_name(role));rs_text(t,"</strong></p>");
        }
        if(!p->raw_capable)rs_text(t,"<p class=muted>Port routing is unsupported on this adapter.</p>");
        rs_text(t,"</div>");
    }
    if(!count)rs_text(t,"<p>No Ethernet adapters reported. Keep Wi-Fi enabled to retain portal access.</p>");
    if(!editable||locked)saved_roles(t,s);
}

static void network_form(struct RsApp* a,struct RsText* t,const struct RsForm* f){
    struct RsSettings view=a->settings;
    const char* mode=field(f,"router_mode",0);
    if(mode&&(rs_equal(mode,"NODE")||rs_equal(mode,"ROUTER"))&&!a->stock.mode_locked)view.router_mode=rs_equal(mode,"ROUTER");
    const struct RsSettings* s=&view;
    rs_text(t,"<fieldset><legend>Routing mode</legend>");mode_fields(a,t,s,f,0);rs_text(t,"</fieldset>");
    rs_text(t,"<fieldset><legend>Wi-Fi</legend>");wifi_fields(t,s,f);rs_text(t,"</fieldset>");
    rs_text(t,"<fieldset><legend>Ethernet adapters</legend>");ethernet_fields(a,t,s,1,f);rs_text(t,"</fieldset>");
}

static void progress_item(struct RsText* t,const char* label,u32 stage,u32 current){
    rs_text(t,stage==current?"<li aria-current=step>":"<li>");rs_text(t,label);rs_text(t,"</li>");
}

static void wizard_progress(struct RsApp* a,struct RsText* t,u32 stage){
    rs_text(t,"<ol class=steps aria-label='Setup progress'>");
    progress_item(t,"1. Administrator",1,stage);
    if(!a->stock.mode_locked)progress_item(t,"1.1. Mode",2,stage);
    progress_item(t,"2. Wi-Fi",3,stage);
    if(!a->stock.ethernet_locked)progress_item(t,"3. Ethernet",4,stage);
    progress_item(t,"Review",5,stage);rs_text(t,"</ol>");
}

static void wizard_form(struct RsText* t,const struct RsSession* pre,const char* step){
    form_start(t,"/setup",pre->csrf);hidden(t,"step",step);
    char revision[12];struct RsText n={revision,0,sizeof(revision),0};rs_number(&n,pre->draft.setup_revision);hidden(t,"revision",revision);
}

static void wizard_back(struct RsText* t,const struct RsSession* pre){
    wizard_form(t,pre,"back");rs_text(t,"<button class=secondary>Back</button></form>");
}

static void admin_passwords(struct RsText* t,const struct RsForm* f){
    input_form(t,"Administrator password (12-96 characters)","password","","password",96,"required minlength=12 autocomplete=new-password",f);
    input_form(t,"Confirm administrator password","admin_confirm","","password",96,"required minlength=12 autocomplete=new-password",f);
}

static void wizard_review(struct RsApp* a,struct RsText* t,const struct RsSettings* s){
    rs_text(t,"<dl><dt>Administrator</dt><dd>admin</dd><dt>Routing mode</dt><dd>");
    rs_text(t,route_name(a->stock.mode_locked?a->stock.router_mode:s->router_mode));
    if(a->stock.mode_locked)rs_text(t," <span class=locked>Factory locked</span>");
    if((a->stock.mode_locked?a->stock.router_mode:s->router_mode)==WIFI_ROUTER_ROUTER){
        rs_text(t,"</dd><dt>LAN gateway</dt><dd>");rs_ip_text(t,s->address);rs_text(t,"/24");
    }else rs_text(t,"</dd><dt>LAN management</dt><dd>Upstream router");
    rs_text(t,"</dd><dt>Wi-Fi</dt><dd>");rs_text(t,s->wifi_enabled?"Enabled":"Off");
    rs_text(t,"</dd><dt>Network name</dt><dd>");rs_html(t,s->wifi.ssid,sizeof(s->wifi.ssid));
    rs_text(t,"</dd><dt>Authentication</dt><dd>");rs_text(t,wifi_name(s->wifi.mode));
    rs_text(t,"</dd><dt>Channel</dt><dd>");if(s->wifi.channel)rs_number(t,s->wifi.channel);else rs_text(t,"Automatic");
    rs_text(t,"</dd></dl><p class=muted>Passwords are not displayed in this summary.</p><h3>Ethernet roles</h3>");
    ethernet_fields(a,t,s,0,0);
    if(!s->wifi_enabled)rs_text(t,"<p class=note>Wi-Fi will be off. Finish requires an available OUTPUT adapter in ROUTER mode. Reconnect through that OUTPUT after the network restarts.</p>");
}

static void wizard(struct RsApp* a,struct RsText* t,struct RsSession* pre){
    const struct RsSettings* s=&pre->draft;
    const struct RsForm* f=pre->has_form?&pre->form:0;
    if(rs_setup_busy(a,pre)){
        rs_text(t,"<meta http-equiv=refresh content='1;url=/'><section><h2>");rs_text(t,a->auth_kind==3?"Checking your saved setup password":"Saving your administrator password");
        rs_text(t,"</h2><p>This page will continue automatically when ready. You do not need to submit again.</p><progress aria-label='Checking password'></progress><p><a href='/'>Check progress</a></p></section>");return;
    }
    if(pre->error[0]){rs_text(t,"<aside role=alert class=danger>");rs_html(t,pre->error,sizeof(pre->error));rs_text(t,"</aside>");}
    if(pre->wizard_stage==6){
        rs_text(t,"<section><h2>Resume saved setup</h2><p>Your completed steps are saved. Enter the administrator password you chose to continue.</p>");
        wizard_form(t,pre,"resume");input_form(t,"Administrator password","password","","password",96,"required autocomplete=current-password",f);
        rs_text(t,"<button>Next</button></form></section>");return;
    }
    if(pre->wizard_stage==0){
        rs_text(t,"<section><div class=eyebrow>Welcome</div><h2>This router has not been set up yet.</h2><p>Choose an administrator password, then make this network your own. We will review everything before applying it.</p><p class=muted>Internet access is blocked until setup finishes. Wi-Fi and Ethernet OUTPUT clients can use this setup portal only.</p>");
        if(a->stock.mode_locked||a->stock.ethernet_locked)rs_text(t,"<p class=muted>Factory-locked choices are kept as supplied and skipped during setup.</p>");
        wizard_form(t,pre,"start");rs_text(t,"<button>Let's start!</button></form></section>");return;
    }
    wizard_progress(a,t,pre->wizard_stage);
    rs_text(t,"<p class=muted>Each successful Next saves this step to disk. The setup network stays available until Finish activates your saved settings.</p><section>");
    switch(pre->wizard_stage){
    case 1:
        rs_text(t,"<h2>1. Create your administrator</h2><p>Your fixed administrator username is <strong>admin</strong>. Choose a separate password for this web portal. You can add more full administrators after setup.</p>");
        wizard_form(t,pre,"admin");hidden(t,"username","admin");
        u8 hash=0;for(u32 i=0;i<32;i++)hash|=s->hash[i];
        input_form(t,"Administrator password (12-96 characters)","password","","password",96,hash?"minlength=12 autocomplete=new-password":"required minlength=12 autocomplete=new-password",f);
        input_form(t,"Confirm administrator password","admin_confirm","","password",96,hash?"minlength=12 autocomplete=new-password":"required minlength=12 autocomplete=new-password",f);
        if(hash)rs_text(t,"<p class=muted>Leave both blank to keep your saved administrator password.</p>");
        rs_text(t,"<button>Next</button></form>");break;
    case 2:
        rs_text(t,"<h2>1.1. Choose the routing mode</h2>");wizard_form(t,pre,"mode");mode_fields(a,t,s,f,1);
        rs_text(t,"<button>Next</button></form>");break;
    case 3:
        rs_text(t,"<h2>2. Set up Wi-Fi</h2>");wizard_form(t,pre,"wifi");wifi_fields(t,s,f);
        rs_text(t,"<button>Next</button></form>");break;
    case 4:
        rs_text(t,"<h2>3. Assign Ethernet roles</h2>");wizard_form(t,pre,"ethernet");ethernet_fields(a,t,s,1,f);
        rs_text(t,"<button>Next</button></form>");break;
    case 5:
        rs_text(t,"<h2>Review your setup</h2>");wizard_review(a,t,s);
        rs_text(t,"<p>Finish saves your administrator and network settings, then restarts the network. Reconnect using your chosen settings and sign in as <strong>admin</strong>.</p>");
        wizard_form(t,pre,"finish");rs_text(t,"<button>Finish setup and restart network</button></form>");break;
    default:
        rs_text(t,"<h2>Setup state unavailable</h2><p>Reload the portal to obtain a valid setup session.</p>");break;
    }
    if(pre->wizard_stage>1&&pre->wizard_stage<=5)wizard_back(t,pre);
    rs_text(t,"</section>");
}

static void overview(struct RsApp* a,struct RsText* t,const struct RsSession* session){
    const struct RsSettings* s=&a->settings;
    rs_text(t,"<p class=muted>Saved configuration. Choose a page to change one part of your network.</p><div class=cards><section><h2>Network</h2><dl><dt>Mode</dt><dd>");
    rs_text(t,route_name(s->router_mode));
    if(s->router_mode==WIFI_ROUTER_ROUTER){
        rs_text(t,"</dd><dt>LAN gateway</dt><dd>");rs_ip_text(t,s->address);rs_text(t,"/24");
    }else rs_text(t,"</dd><dt>LAN owner</dt><dd>Upstream router");
    rs_text(t,"</dd><dt>Portal address</dt><dd>");rs_html(t,a->origin,sizeof(a->origin));
    rs_text(t,"</dd></dl><a href='/network'>Network settings</a></section><section><h2>Wi-Fi</h2><dl><dt>Hotspot</dt><dd>");
    rs_text(t,s->wifi_enabled?"Enabled":"Off");rs_text(t,"</dd><dt>Network name</dt><dd>");rs_html(t,s->wifi.ssid,sizeof(s->wifi.ssid));
    rs_text(t,"</dd><dt>Authentication</dt><dd>");rs_text(t,wifi_name(s->wifi.mode));
    rs_text(t,"</dd></dl><a href='/wifi'>Wi-Fi settings</a></section></div>");
    if(s->router_mode==WIFI_ROUTER_ROUTER){
        rs_text(t,"<section><h2>Devices</h2><p>");rs_number(t,a->device_count);
        rs_text(t," remembered devices. Manage local labels, network access and DHCP reservations.</p><a href='/devices'>Manage devices</a></section>");
    }else rs_text(t,"<section><h2>Bridged to your uplink</h2><p>NODE does not manage a separate LAN. Use the upstream router for device lists, address assignments, DHCP reservations and access policies.</p><a href='/ethernet'>Configure Ethernet uplink</a></section>");
    rs_text(t,"<p><a href='/status'>Status JSON</a></p><section class=danger><details><summary>Restore factory settings</summary><p>This restores the factory Wi-Fi name, Wi-Fi password and network policy. It removes portal administrators and remembered-device policies, then reopens setup.</p><p>Reconnect using the factory Wi-Fi settings and complete setup in your browser.</p>");
    form_start(t,"/reset",session->csrf);input(t,"Type RESET to confirm","reset","","text",5,"required pattern=RESET autocomplete=off");
    rs_text(t,"<button>Restore factory settings</button></form></details></section>");
}

void rs_page_at(struct RsApp* a,struct RsClient* c,struct RsSession* session,const char* path){
    if(rs_equal(path,"/admins")){rs_admin_page(a,c,session);return;}
    if(!session&&!rs_equal(path,"/")){rs_reply(c,401,"text/plain","Sign in first.\n",0);return;}
    const char* title=0;
    if(rs_equal(path,"/")||rs_equal(path,"/overview"))title="Overview";
    else if(rs_equal(path,"/network"))title="Network";
    else if(rs_equal(path,"/wifi"))title="Wi-Fi";
    else if(rs_equal(path,"/ethernet"))title="Ethernet";
    else if(rs_equal(path,"/settings"))title="All network settings";
    if(!title){rs_reply(c,404,"text/plain","Not found.\n",0);return;}
    char* body=a->api->mem_alloc(RS_PAGE_CAPACITY);
    if(!body){rs_reply(c,503,"text/plain","Page memory unavailable.\n",0);return;}
    char headers[256];struct RsText t={body,0,RS_PAGE_CAPACITY,0},h={headers,0,sizeof(headers),0};headers[0]=0;
    rs_ui_start(a,&t,session,path,session?title:a->settings.setup_complete?"Sign in":"Setup");
    if(!session){
        struct RsSession* pre=rs_preauth_issue(a,c);
        if(!pre){
            rs_reply(c,503,"text/plain","Login form capacity/entropy unavailable. Retry later.\n",0);
            rs_zero(body,RS_PAGE_CAPACITY);a->api->mem_free(body);return;
        }
        rs_cookie_header(&h,c,1,pre->token,600);
        if(!a->settings.setup_complete)wizard(a,&t,pre);
        else{
            rs_text(&t,"<section><h2>Administrator sign-in</h2><p>Use your portal administrator account, not the Wi-Fi password.</p>");
            form_start(&t,"/login",pre->csrf);
            input(&t,"Username","username","admin","text",24,"required autocomplete=username autocapitalize=none spellcheck=false");
            input(&t,"Administrator password","password","","password",96,"required autocomplete=current-password");
            rs_text(&t,"<button>Sign in</button></form></section>");
        }
    }else if(rs_equal(path,"/")||rs_equal(path,"/overview"))overview(a,&t,session);
    else{
        const struct RsForm* f=session->has_form?&session->form:0;
        rs_text(&t,"<p class=muted>Saving restarts the network and may disconnect this browser. Reconnect using the saved settings.</p>");
        form_start(&t,path,session->csrf);
        if(rs_equal(path,"/settings"))network_form(a,&t,f);
        else{
            rs_text(&t,"<fieldset><legend>");rs_text(&t,title);rs_text(&t," settings</legend>");
            if(rs_equal(path,"/network"))mode_fields(a,&t,&a->settings,f,0);
            else if(rs_equal(path,"/wifi"))wifi_fields(&t,&a->settings,f);
            else ethernet_fields(a,&t,&a->settings,1,f);
            rs_text(&t,"</fieldset>");
        }
        rs_text(&t,"<button>Save and restart network</button></form>");
    }
    if(h.error)t.error=1;
    page_finish(a,c,&t,headers);
}
void rs_page(struct RsApp* a,struct RsClient* c,struct RsSession* session){
    rs_page_at(a,c,session,session?"/settings":"/");
}
void rs_form_error_at(struct RsApp* a,struct RsClient* c,struct RsSession* session,const struct RsForm* f,const char* message,const char* path){
    if(!session)session=rs_preauth_issue(a,c);
    if(!session){rs_reply(c,503,"text/plain","Unable to open a form session. Reload the portal.\n",0);return;}
    rs_string(session->error,sizeof(session->error),message);
    if(f){session->form=*f;session->has_form=1;}
    rs_page_at(a,c,a->settings.setup_complete?session:0,a->settings.setup_complete?path:"/");
}
void rs_form_error(struct RsApp* a,struct RsClient* c,struct RsSession* session,const struct RsForm* f,const char* message){
    rs_form_error_at(a,c,session,f,message,"/settings");
}

static void admin_select(struct RsText* t,const struct RsSettings* s,int include_default,const struct RsForm* f){
    rs_text(t,"<label>Administrator username<select name=username required>");
    if(include_default)option(t,"admin","admin",selected(f,"username","admin",1));
    for(u32 i=0;i<RS_ADMINS;i++)if(s->admins[i].name[0])option(t,s->admins[i].name,s->admins[i].name,selected(f,"username",s->admins[i].name,0));
    rs_text(t,"</select></label>");
}

void rs_admin_page(struct RsApp* a,struct RsClient* c,struct RsSession* session){
    if(!session){rs_reply(c,401,"text/plain","Sign in first.\n",0);return;}
    char* body=a->api->mem_alloc(RS_PAGE_CAPACITY);
    if(!body){rs_reply(c,503,"text/plain","Page memory unavailable.\n",0);return;}
    struct RsText t={body,0,RS_PAGE_CAPACITY,0};rs_ui_start(a,&t,session,"/admins","Administrators");
    const struct RsForm* f=session->has_form?&session->form:0;
    const struct RsForm* create=f&&rs_equal(field(f,"action",""),"create")?f:0;
    const struct RsForm* password=f&&rs_equal(field(f,"action",""),"password")?f:0;
    const struct RsForm* remove=f&&rs_equal(field(f,"action",""),"delete")?f:0;
    rs_text(&t,"<p>Every portal account is a full administrator, with access to all available settings and factory reset. Only add people you trust.</p><section><h2>Portal accounts</h2><ul class=accounts><li><strong>admin</strong> <span class=locked>Default / cannot delete</span></li>");
    u32 count=0;
    for(u32 i=0;i<RS_ADMINS;i++)if(a->settings.admins[i].name[0]){
        rs_text(&t,"<li><strong>");rs_html(&t,a->settings.admins[i].name,sizeof(a->settings.admins[i].name));
        rs_text(&t,"</strong> <span class=muted>Full administrator</span></li>");count++;
    }
    rs_text(&t,"</ul></section>");
    if(count<RS_ADMINS){
        rs_text(&t,"<section><h3>Add an administrator</h3><p class=muted>Up to seven additional accounts can be created. Use 1-24 lowercase letters, digits, underscores, or hyphens for the username.</p>");
        form_start(&t,"/admin",session->csrf);hidden(&t,"action","create");
        input_form(&t,"New username","username","","text",24,"required pattern='[a-z0-9_\\-]{1,24}' autocomplete=off autocapitalize=none spellcheck=false",create);
        admin_passwords(&t,create);rs_text(&t,"<button>Create administrator</button></form></section>");
    }else rs_text(&t,"<p class=note>All seven additional administrator slots are in use. Delete an account before adding another.</p>");
    rs_text(&t,"<section><h3>Change an administrator password</h3>");
    form_start(&t,"/admin",session->csrf);hidden(&t,"action","password");admin_select(&t,&a->settings,1,password);
    admin_passwords(&t,password);rs_text(&t,"<button>Change password</button></form></section>");
    if(count){
        rs_text(&t,"<section class=danger><h3>Delete an administrator</h3><p>The selected account will lose portal access. The default <strong>admin</strong> account cannot be deleted.</p>");
        form_start(&t,"/admin",session->csrf);hidden(&t,"action","delete");admin_select(&t,&a->settings,0,remove);
        rs_text(&t,"<button>Delete selected administrator</button></form></section>");
    }
    page_finish(a,c,&t,0);
}
