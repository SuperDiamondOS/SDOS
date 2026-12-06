/* Included by inventory.c: UI-only helpers, no device or policy mutations. */
static u32 du_count(const struct RsApp* a){return a->device_count>RS_DEVICE_MAX?RS_DEVICE_MAX:a->device_count;}
static u32 du_page(const struct RsApp* a,u32 page){u32 n=du_count(a),last=n?(n-1)/6:0;return page>last?last:page;}
static void du_stamp(struct RsText* t,u32 seconds){
    if(!seconds){rs_text(t,"Unknown (RTC unavailable)");return;}
    u32 days=seconds/86400,year=2000,month=1;static const u8 md[]={31,28,31,30,31,30,31,31,30,31,30,31};
    while(days>=(year%4?365U:366U)){days-=year%4?365:366;year++;}
    while(month<12){u32 n=md[month-1]+(month==2&&year%4==0);if(days<n)break;days-=n;month++;}
    rs_number(t,year);rs_text(t,"-");rs_number(t,month);rs_text(t,"-");rs_number(t,days+1);rs_text(t," ");
    u32 parts[]={seconds/3600%24,seconds/60%60,seconds%60};
    for(u32 i=0;i<3;i++){if(i)rs_text(t,":");if(parts[i]<10)rs_text(t,"0");rs_number(t,parts[i]);}
}
static void du_raw(struct RsText* t,const char* s,u32 cap){
    if(!*s){rs_text(t,"Unknown");return;}
    for(u32 i=0;i<cap&&s[i];i++){char ch[2]={(u8)s[i]<32||(u8)s[i]>126?'?':s[i],0};rs_text(t,ch);}
}
static void du_name(struct RsText* t,const struct RsRemembered* d){
    if(*d->label){du_raw(t,d->label,sizeof(d->label));return;}
    const char* s=d->detail.hostname;u32 first=0,last=0;int visible=0;
    if(d->detail_seen)while(last<sizeof(d->detail.hostname)&&s[last]){
        if((u8)s[last]>32&&(u8)s[last]<127)visible=1;last++;
    }
    if(!visible){rs_text(t,"Unknown device");return;}
    while(first<last&&(u8)s[first]<=32)first++;
    while(last>first&&(u8)s[last-1]<=32)last--;
    for(u32 i=first;i<last;i++){char ch[2]={(u8)s[i]<32||(u8)s[i]>126?'?':s[i],0};rs_text(t,ch);}
}
static const char* du_os(const struct RsRemembered* d){
    const char* v=d->detail.vendor;
    if(d->detail_seen&&rs_constant(v,"MSFT ",5))return "Estimated: Windows-like DHCP client (unverified)";
    if(d->detail_seen&&rs_constant(v,"android-",8))return "Estimated: Android-like DHCP client (unverified)";
    return "Unknown (DHCP/TTL alone do not identify an OS)";
}
static const char* du_fields[]={"label","state","ip","first","last","up","down","quota","rate","priority","hostname","vendor","prl","ttl","os","notice","window","resolution","checkpoint"};
static void du_value(struct RsText* t,const struct RsRemembered* d,u32 field){
    const struct WifiDeviceInfo* x=&d->detail;const struct WifiDevicePolicy* p=&d->policy;
    switch(field){
    case 0:du_name(t,d);break;
    case 1:rs_text(t,d->online?"Online":"Offline");if(d->blocked)rs_text(t," / network blocked");
        if(d->detail_seen&&(x->flags&WIFI_DEVICE_QUOTA_BLOCKED))rs_text(t," / quota blocked");
        if(d->policy_error)rs_text(t," / policy error");break;
    case 2:rs_ip_text(t,d->ip);break;
    case 3:du_stamp(t,d->first_seen);break;case 4:du_stamp(t,d->last_seen);break;
    case 5:rs_number64(t,d->detail_seen?x->upload_bytes:d->usage.upload_bytes);rs_text(t," B");break;
    case 6:rs_number64(t,d->detail_seen?x->download_bytes:d->usage.download_bytes);rs_text(t," B");break;
    case 7:rs_text(t,p->quota_mode==WIFI_QUOTA_COMBINED?"Combined":p->quota_mode==WIFI_QUOTA_SEPARATE?"Separate":"Disabled");
        rs_text(t,"; used up ");rs_number64(t,d->detail_seen?x->used_up:d->usage.used_up);
        rs_text(t," B / down ");rs_number64(t,d->detail_seen?x->used_down:d->usage.used_down);rs_text(t," B");break;
    case 8:rs_text(t,"Up ");rs_number(t,p->upload_kbps);rs_text(t," / down ");rs_number(t,p->download_kbps);rs_text(t," kbit/s (0 unlimited)");break;
    case 9:rs_text(t,!d->policy_loaded||p->priority==1?"Normal":p->priority==2?"High":"Low");break;
    case 10:if(d->detail_seen)du_raw(t,x->hostname,sizeof(x->hostname));else rs_text(t,"Unknown");break;
    case 11:if(d->detail_seen)du_raw(t,x->vendor,sizeof(x->vendor));else rs_text(t,"Unknown");break;
    case 12:if(!d->detail_seen||!x->dhcp_prl_len)rs_text(t,"Unknown");
        else for(u32 i=0;i<x->dhcp_prl_len&&i<sizeof(x->dhcp_prl);i++){if(i)rs_text(t,",");rs_number(t,x->dhcp_prl[i]);}break;
    case 13:if(d->detail_seen&&x->initial_ttl)rs_number(t,x->initial_ttl);else rs_text(t,"Unknown");break;
    case 14:rs_text(t,du_os(d));break;
    case 15:rs_text(t,(d->mac[0]&2)||(d->detail_seen&&(x->flags&WIFI_DEVICE_RANDOM_MAC))?
        "Locally administered MAC: may be randomized; this is not a stable identity.":"MAC and DHCP values can be spoofed; identity is unverified.");break;
    case 16:if(d->detail_seen&&x->window_end_s){du_stamp(t,x->window_start_s);rs_text(t," to ");du_stamp(t,x->window_end_s);}else rs_text(t,"Unknown / quota inactive");break;
    case 17:if(d->detail_seen&&x->rolling_resolution_s){rs_number(t,x->rolling_resolution_s);rs_text(t," seconds per bucket");}else rs_text(t,"Not reported");break;
    case 18:du_stamp(t,d->usage.checkpoint_s);break;
    }
}
static void du_span(struct RsText* t,const struct RsRemembered* d,u32 field){
    char value[256];struct RsText v={value,0,sizeof(value),0};if(d)du_value(&v,d,field);else value[0]=0;
    rs_text(t,"<span data-field='");rs_text(t,du_fields[field]);rs_text(t,"'>");rs_html(t,value,sizeof(value));rs_text(t,"</span>");
}
static void du_term(struct RsText* t,const struct RsRemembered* d,const char* name,u32 field){
    rs_text(t,"<dt>");rs_text(t,name);rs_text(t,"</dt><dd>");du_span(t,d,field);rs_text(t,"</dd>");
}
static const struct RsForm* du_form(const struct RsSession* s,const struct RsRemembered* d){
    if(!s->has_form||!device_id_valid(d->id))return 0;
    u8 mac[6];return rs_equal(s->form.value[F_DEVICE_ID],d->id)||
        (!rs_unhex(s->form.value[F_MAC],mac,6)&&rs_constant(mac,d->mac,6))?&s->form:0;
}
static void du_form_start(struct RsText* t,const struct RsSession* s,const struct RsRemembered* d,u32 page){
    rs_text(t,"<form method=post action='/device'><input type=hidden name=csrf value='");rs_html(t,s->csrf,65);
    rs_text(t,"'><input type=hidden name=device_id value='");rs_text(t,d->id);
    rs_text(t,"'><input type=hidden name=step value='");rs_number(t,page);rs_text(t,"'>");
}
static void du_input(struct RsText* t,const struct RsForm* f,u32 field,const char* name,const char* label,const char* value,u32 limit,int numeric){
    if(f&&(f->seen&(1ULL<<field)))value=f->value[field];
    rs_text(t,"<label>");rs_text(t,label);rs_text(t,"<input name='");rs_text(t,name);rs_text(t,"' maxlength='");rs_number(t,limit);
    rs_text(t,"' value='");rs_html(t,value,128);rs_text(t,"' autocomplete=off");
    if(numeric)rs_text(t," inputmode=numeric required");rs_text(t,"></label>");
}
static void du_number_input(struct RsText* t,const struct RsForm* f,u32 field,const char* name,const char* label,u64 value,u32 limit){
    char text[21];struct RsText n={text,0,sizeof(text),0};rs_number64(&n,value);du_input(t,f,field,name,label,text,limit,1);
}
static void du_select(struct RsText* t,const struct RsForm* f,u32 field,const char* name,const char* label,u32 value,u32 first,u32 count,const char* const* labels){
    char fallback[11];struct RsText n={fallback,0,sizeof(fallback),0};rs_number(&n,value);
    const char* chosen=f&&(f->seen&(1ULL<<field))?f->value[field]:fallback;u32 parsed=0;
    int valid=!rs_decimal(chosen,&parsed)&&parsed>=first&&parsed<first+count;
    rs_text(t,"<label>");rs_text(t,label);rs_text(t,"<select name='");rs_text(t,name);rs_text(t,"'>");
    if(!valid){rs_text(t,"<option selected value='");rs_html(t,chosen,128);rs_text(t,"'>Invalid submitted value: ");rs_html(t,chosen,128);rs_text(t,"</option>");}
    for(u32 i=0;i<count;i++){rs_text(t,"<option value='");rs_number(t,first+i);rs_text(t,"'");if(valid&&parsed==first+i)rs_text(t," selected");rs_text(t,">");rs_text(t,labels[i]);rs_text(t,"</option>");}
    rs_text(t,"</select></label>");
}
void rs_device_policy_form(struct RsText* t,const struct RsSession* s,const struct RsRemembered* d,u32 page){
    const struct RsForm* f=du_form(s,d);if(f&&!rs_equal(f->value[F_ACTION],"policy"))f=0;
    const struct WifiDevicePolicy* p=&d->policy;
    static const char* scopes[]={"Disabled","Combined upload + download","Separate upload / download"};
    static const char* periods[]={"Fixed hour","Fixed day","Fixed week","Calendar month","Fixed custom interval","Rolling interval"};
    static const char* priorities[]={"0 - Low","1 - Normal","2 - High"};
    rs_text(t,"<section><h2>Traffic policy</h2><p>Forwarded IPv4 bytes only; DHCP, ARP and administration are excluded. An enabled byte cap of 0 blocks that direction. Rates are decimal kbit/s; 0 is unlimited.</p>");
    du_form_start(t,s,d,page);rs_text(t,"<input type=hidden name=action value=policy>");
    du_select(t,f,F_QUOTA_SCOPE,"quota_scope","Quota accounting",p->quota_mode,0,3,scopes);
    du_select(t,f,F_QUOTA_PERIOD,"quota_period","Period",p->period?p->period:WIFI_PERIOD_DAY,1,6,periods);
    du_number_input(t,f,F_INTERVAL,"interval","Custom / rolling interval (seconds)",p->interval_s?p->interval_s:86400,10);
    du_number_input(t,f,F_ANCHOR,"anchor","Fixed-window anchor (seconds since 2000-01-01)",p->anchor_s,10);
    du_number_input(t,f,F_LIMIT_TOTAL,"limit_total","Combined byte cap",p->limit_total,20);
    du_number_input(t,f,F_LIMIT_UP,"limit_up","Separate upload byte cap",p->limit_up,20);
    du_number_input(t,f,F_LIMIT_DOWN,"limit_down","Separate download byte cap",p->limit_down,20);
    du_number_input(t,f,F_RATE_UP,"rate_up","Upload limit (kbit/s)",p->upload_kbps,10);
    du_number_input(t,f,F_RATE_DOWN,"rate_down","Download limit (kbit/s)",p->download_kbps,10);
    du_select(t,f,F_PRIORITY,"priority","Traffic priority",d->policy_loaded?p->priority:1,0,3,priorities);
    rs_text(t,"<button>Save policy</button></form><p class=muted>Fixed periods use the system RTC; custom periods use the anchor and interval. Rolling windows are bucketed, not exact sliding counters. Resolution: ");du_span(t,d,17);
    rs_text(t,". Usage is checkpointed, not written per packet; a crash or power loss can lose usage since the last checkpoint. Policy cannot override network blocking or upstream isolation.</p></section>");
}
void rs_device_details(struct RsText* t,const struct RsRemembered* d){
    rs_text(t,"<section><h2>Observed details</h2><dl>");du_term(t,d,"State",1);du_term(t,d,"Last address",2);
    du_term(t,d,"First seen (RTC)",3);du_term(t,d,"Last seen (RTC)",4);du_term(t,d,"Uploaded",5);du_term(t,d,"Downloaded",6);
    du_term(t,d,"Quota usage",7);du_term(t,d,"Configured rates",8);du_term(t,d,"Priority",9);du_term(t,d,"Quota window (RTC)",16);du_term(t,d,"Usage checkpoint (RTC)",18);
    du_term(t,d,"Raw DHCP hostname",10);du_term(t,d,"Raw DHCP vendor class",11);du_term(t,d,"Raw DHCP parameter request list",12);
    du_term(t,d,"Observed initial IPv4 TTL",13);du_term(t,d,"OS estimate",14);rs_text(t,"</dl><p class=note>");du_span(t,d,15);
    rs_text(t,"</p><p class=muted>DHCP strings are client claims, not a verified manufacturer or operating system. Control/non-printable bytes are shown as ?. TTL is a weak hint, not proof.</p></section>");
}
static void du_controls(struct RsText* t,const struct RsApp* a,const struct RsSession* s,const struct RsRemembered* d,u32 page){
    const struct RsForm* f=du_form(s,d);char address[16]={0},label[50];
    rs_copy(label,d->label,sizeof(d->label));label[sizeof(d->label)]=0;
    struct RsText ip={address,0,sizeof(address),0};if(reserved(d))rs_ip_text(&ip,d->reserved_ip);
    rs_text(t,"<section><h2>Name and access</h2>");du_form_start(t,s,d,page);
    du_input(t,f&&rs_equal(f->value[F_ACTION],"label")?f:0,F_LABEL,"label","Local device name",label,48,0);
    rs_text(t,"<button name=action value=label>Rename</button> ");
    if(a->block_client)rs_text(t,d->blocked?"<button name=action value=unblock>Unblock network access</button> ":"<button name=action value=block>Block network access</button> ");
    if(!d->blocked&&!reserved(d))rs_text(t,"<button class=secondary name=action value=forget>Forget history</button>");
    rs_text(t,"</form><p class=muted>Leave the local name empty to use the DHCP hostname, or Unknown device when unavailable. Blocking denies routed access, not direct traffic on an external switch. Unblock and remove reservations before forgetting.</p></section>");
    if(!a->reserve_clients){rs_text(t,"<p class=note>DHCP reservation changes are unavailable with this router API.</p>");return;}
    rs_text(t,"<section><h2>DHCP reservation</h2><p>Keep the device on automatic DHCP. Use an unused address in this LAN /24, excluding its gateway, .0 and .255. The automatic pool is .100-.163. Renew its DHCP lease after a change.</p>");
    du_form_start(t,s,d,page);du_input(t,f&&rs_equal(f->value[F_ACTION],"reserve")?f:0,F_ADDRESS,"address","Reserved address (use Remove to clear)",address,15,0);
    rs_text(t,"<button name=action value=reserve>Save reservation</button> <button class=secondary name=action value=unreserve>Remove reservation</button></form></section>");
}
static void du_finish(struct RsApp* a,struct RsClient* c,struct RsText* t){
    rs_text(t,"</div><script src='/devices.js' defer></script>");rs_ui_end(t);
    rs_reply(c,t->error?503:200,t->error?"text/plain":"text/html; charset=utf-8",t->error?"Device page capacity exceeded.\n":t->data,0);
    rs_zero(t->data,RS_UI_CAPACITY);a->api->mem_free(t->data);
}
static char* du_begin(struct RsApp* a,struct RsClient* c,const struct RsSession* s){
    if(!s){rs_reply(c,401,"text/plain","Sign in first.\n",0);return 0;}
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER){rs_reply(c,404,"text/plain","Not found.\n",0);return 0;}
    char* body=a->api->mem_alloc(RS_UI_CAPACITY);if(!body)rs_reply(c,503,"text/plain","Page memory unavailable.\n",0);return body;
}
static void du_live(struct RsText* t,u32 page,const struct RsRemembered* d){
    rs_text(t,"<div id=devices-live class=device data-page='");rs_number(t,page);rs_text(t,"'");
    if(d){rs_text(t," data-detail='");rs_text(t,d->id);rs_text(t,"'");}
    rs_text(t,"><p id=devices-live-status role=status>Live data refreshes about every 2 seconds; hidden tabs pause.</p>");
}
void rs_inventory_page(struct RsApp* a,struct RsClient* c,struct RsSession* s,u32 page){
    char* body=du_begin(a,c,s);if(!body)return;page=du_page(a,page);u32 count=du_count(a),last=count?(count-1)/6:0;
    struct RsText t={body,0,RS_UI_CAPACITY,0};rs_ui_start(a,&t,s,"/devices","Devices");du_live(&t,page,0);
    rs_text(&t,"<p>Choose a device for identity hints, access controls, reservations and traffic policy. Labels are local; MAC addresses may change or be spoofed.</p>");
    if(a->inventory_failed)rs_text(&t,"<p class=note>Some history could not be loaded/saved, or the 256-device limit was reached. Devices without a persistent identity have no controls.</p>");
    rs_text(&t,"<p id=devices-empty");if(count)rs_text(&t," hidden");rs_text(&t,">No remembered devices yet. Devices appear after connecting to this ROUTER LAN.</p><div class=cards>");
    for(u32 slot=0;slot<6;slot++){
        u32 index=page*6+slot;const struct RsRemembered* d=index<count?&a->devices[index]:0;
        rs_text(&t,"<section class=device data-slot");if(!d)rs_text(&t," hidden");rs_text(&t,"><h2><a data-link");
        if(d&&device_id_valid(d->id)){rs_text(&t," href='/device?id=");rs_text(&t,d->id);rs_text(&t,"'");}
        rs_text(&t,">");du_span(&t,d,0);rs_text(&t,"</a></h2><p><span data-mac>");if(d)rs_hex(&t,d->mac,6);
        rs_text(&t,"</span><br>");du_span(&t,d,1);rs_text(&t,"</p><dl>");du_term(&t,d,"Address",2);du_term(&t,d,"Uploaded",5);du_term(&t,d,"Downloaded",6);du_term(&t,d,"Quota",7);du_term(&t,d,"Last seen",4);
        rs_text(&t,"</dl></section>");
    }
    rs_text(&t,"</div><nav aria-label='Device pages'><a data-prev href='/devices?p=");rs_number(&t,page?page-1:0);rs_text(&t,"'");if(!page)rs_text(&t," hidden");
    rs_text(&t,">Previous</a><span data-pages>Page ");rs_number(&t,page+1);rs_text(&t," of ");rs_number(&t,last+1);
    rs_text(&t,"</span><a data-next href='/devices?p=");rs_number(&t,page+1);rs_text(&t,"'");if(page==last)rs_text(&t," hidden");rs_text(&t,">Next</a></nav>");du_finish(a,c,&t);
}
void rs_device_page(struct RsApp* a,struct RsClient* c,struct RsSession* s,const char* text){
    if(!s){rs_reply(c,401,"text/plain","Sign in first.\n",0);return;}
    char mac_text[13];u8 mac[6];u32 i=0,count=du_count(a);
    int legacy=!rs_unhex(text,mac,6);
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER||(!legacy&&rs_inventory_resolve_id(a,text,mac_text))){rs_reply(c,404,"text/plain","Device not found.\n",0);return;}
    while(i<count&&!(legacy?rs_constant(a->devices[i].mac,mac,6):rs_equal(a->devices[i].id,text)))i++;
    if(i==count){rs_reply(c,404,"text/plain","Device not found.\n",0);return;}
    if(legacy&&rs_inventory_resolve_id(a,a->devices[i].id,mac_text)){rs_reply(c,503,"text/plain","Device controls are unavailable until a persistent identity can be saved.\n",0);return;}
    const struct RsRemembered* d=&a->devices[i];char* body=du_begin(a,c,s);if(!body)return;
    struct RsText t={body,0,RS_UI_CAPACITY,0};rs_ui_start(a,&t,s,"/devices","Device details");du_live(&t,i/6,d);
    rs_text(&t,"<p><a href='/devices?p=");rs_number(&t,i/6);rs_text(&t,"'>Back to devices</a></p><h2>");du_span(&t,d,0);
    rs_text(&t,"</h2><p>MAC: ");rs_hex(&t,d->mac,6);rs_text(&t,"</p>");
    const struct RsForm* f=du_form(s,d);int policy_error=f&&rs_equal(f->value[F_ACTION],"policy");
    /* Keep long rejected policy values on the same form without duplicating
       the read-only details and unrelated forms in this bounded response. */
    if(!policy_error){rs_device_details(&t,d);du_controls(&t,a,s,d,i/6);}
    rs_device_policy_form(&t,s,d,i/6);du_finish(a,c,&t);
}
void rs_device_json(struct RsApp* a,struct RsClient* c,u32 page){
    if(a->settings.router_mode!=WIFI_ROUTER_ROUTER){rs_reply(c,404,"text/plain","Not found.\n",0);return;}
    char* body=a->api->mem_alloc(RS_UI_CAPACITY);if(!body){rs_reply(c,503,"text/plain","Data memory unavailable.\n",0);return;}
    page=du_page(a,page);u32 count=du_count(a);struct RsText t={body,0,RS_UI_CAPACITY,0};
    rs_text(&t,"{\"page\":");rs_number(&t,page);rs_text(&t,",\"pages\":");rs_number(&t,count?(count-1)/6+1:1);rs_text(&t,",\"count\":");rs_number(&t,count);rs_text(&t,",\"devices\":[");
    for(u32 i=page*6;i<count&&i<page*6+6;i++){
        const struct RsRemembered* d=&a->devices[i];if(i>page*6)rs_text(&t,",");rs_text(&t,"{\"id\":");rs_json_string(&t,device_id_valid(d->id)?d->id:"");
        rs_text(&t,",\"mac\":\"");rs_hex(&t,d->mac,6);rs_text(&t,"\"");
        for(u32 field=0;field<sizeof(du_fields)/sizeof(*du_fields);field++){
            char value[256];struct RsText v={value,0,sizeof(value),0};du_value(&v,d,field);if(v.error)t.error=1;
            rs_text(&t,",");rs_json_string(&t,du_fields[field]);rs_text(&t,":");rs_json_string(&t,value);
        }rs_text(&t,"}");
    }
    rs_text(&t,"]}\n");rs_reply(c,t.error?503:200,t.error?"text/plain":"application/json; charset=utf-8",t.error?"Device data capacity exceeded.\n":body,0);
    rs_zero(body,RS_UI_CAPACITY);a->api->mem_free(body);
}
void rs_device_script(struct RsClient* c){
    rs_reply(c,200,"application/javascript; charset=utf-8",
    "'use strict';(()=>{const root=document.getElementById('devices-live');if(!root)return;"
    "const status=document.getElementById('devices-live-status');let timer=0,busy=false,stopped=false,delay=2000,controller=null;"
    "const say=s=>{status.textContent=s;};const schedule=ms=>{clearTimeout(timer);if(!document.hidden&&!stopped)timer=setTimeout(poll,ms);};"
    "function fill(node,d){node.querySelectorAll('[data-field]').forEach(el=>{const v=d[el.dataset.field];if(typeof v==='string')el.textContent=v;});}"
    "function render(data){if(!Number.isInteger(data.page)||data.page<0||data.page>42||!Number.isInteger(data.pages)||data.pages<1||data.pages>43||!Array.isArray(data.devices)||data.devices.length>6)throw Error('Invalid data');"
    "const ids=new Set();for(const d of data.devices){if(!d||typeof d.id!=='string'||(d.id!==''&&!(/^[0-9a-f]{16}$/).test(d.id))||typeof d.mac!=='string'||!(/^[0-9a-f]{12}$/).test(d.mac)||d.id&&ids.has(d.id))throw Error('Invalid device');if(d.id)ids.add(d.id);}"
    "if(root.dataset.detail){const d=data.devices.find(d=>d.id===root.dataset.detail);if(!d){say('Device moved or was removed. Reload this page.');return;}fill(root,d);}"
    "else{root.dataset.page=String(data.page);root.querySelectorAll('[data-slot]').forEach((node,i)=>{const d=data.devices[i];node.hidden=!d;if(!d)return;fill(node,d);node.querySelector('[data-mac]').textContent=d.mac;const link=node.querySelector('[data-link]');if(d.id)link.href='/device?id='+d.id;else link.removeAttribute('href');});"
    "document.getElementById('devices-empty').hidden=data.count!==0;const prev=root.querySelector('[data-prev]'),next=root.querySelector('[data-next]');prev.hidden=data.page===0;prev.href='/devices?p='+Math.max(0,data.page-1);next.hidden=data.page+1>=data.pages;next.href='/devices?p='+(data.page+1);root.querySelector('[data-pages]').textContent='Page '+(data.page+1)+' of '+data.pages;}say('Live data updated. Form entries are not changed.');}"
    "async function poll(){if(busy||document.hidden||stopped)return;busy=true;controller=new AbortController();const timeout=setTimeout(()=>controller.abort(),8000);"
    "try{const response=await fetch('/devices.json?p='+root.dataset.page,{credentials:'same-origin',cache:'no-store',redirect:'error',signal:controller.signal});"
    "if(response.status===401||response.status===403){stopped=true;say('Session expired. Sign in again to resume live data.');return;}if(!response.ok)throw Error('Request failed');render(await response.json());delay=2000;}"
    "catch(error){if(!document.hidden){delay=Math.min(30000,delay*2);say('Live data unavailable; retrying. Your form entries are unchanged.');}}"
    "finally{clearTimeout(timeout);controller=null;busy=false;schedule(delay);}}"
    "document.addEventListener('visibilitychange',()=>{clearTimeout(timer);if(document.hidden){if(controller)controller.abort();}else schedule(0);});"
    "window.addEventListener('pagehide',()=>{stopped=true;clearTimeout(timer);if(controller)controller.abort();});"
    "window.addEventListener('pageshow',event=>{if(event.persisted){stopped=false;schedule(0);}});schedule(2000);})();",0);
}
