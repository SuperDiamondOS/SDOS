#include "wifi_session.h"
#include "battery.h"
static struct WifiConnectionStatus wifi;
static struct NetDebugInfo net_debug;
static struct NetInfo net_info;
static struct BatteryInfo battery;
static int battery_handle,volume=100,net_field,connect_pending;
static battery_read_fn battery_reader;
static struct TrayItem builtin[3];
static char net_ssid[33],net_password[65];
static void network_text_key(char key){
    char* value=net_field?net_password:net_ssid;
    int cap=net_field?65:33,n=0;while(value[n])n++;
    if(key=='\t')net_field=!net_field;
    else if(key==8&&n)value[n-1]=0;
    else if((u8)key>=32&&(u8)key<127&&n+1<cap){value[n]=key;value[n+1]=0;}
    /* Submission is deliberately mouse-only: typing never connects. */
}
static struct WifiNetworkList networks;
static int wifi_enabled,scan_pending,net_form,net_page,net_selected=-1;
static const char* network_message="Ethernet is selected automatically at boot.";
static void number_text(char* out,u32 value){char reverse[12];int n=0,i=0;do{reverse[n++]='0'+value%10;value/=10;}while(value);while(n)out[i++]=reverse[--n];out[i]=0;}
static void append(char* out,const char* s,usize n){usize i=0;while(i<n&&out[i])i++;if(i<n)desk_copy(out+i,s,n-i);}
static void percentage(char* out,u32 value){number_text(out,value);append(out,"%",64);}
#include "icons.h"
/* Last scan entry for the associated BSSID gives the bar count; 4 if unknown. */
static int wifi_bars(void){
    for(u32 i=0;i<networks.count&&i<WIFI_VISIBLE_MAX;i++){const struct WifiVisibleNetwork* n=&networks.networks[i];int same=1;
        for(int b=0;b<6;b++)if(n->bssid[b]!=wifi.bssid[b])same=0;
        if(same&&n->signal_valid)return n->signal_dbm>=-50?4:n->signal_dbm>=-65?3:n->signal_dbm>=-75?2:1;}
    return 4;
}
static void status_update(const struct KernelApi* a,int read_battery){
    if(a->wifi_control)a->wifi_control(WIFI_CONTROL_STATUS,0,&wifi,sizeof(wifi));
    if(wifi.connected)wifi_enabled=1;
    if(a->net_get_info)a->net_get_info(&net_info);
    if(a->net_get_debug)a->net_get_debug(&net_debug);
    int v=-1;if(!a->desktop_control(DESK_VOLUME,&v,sizeof(v)))volume=v;
    if(read_battery&&battery_reader){battery=(struct BatteryInfo){0};battery.percentage=BATTERY_UNKNOWN;
        if(battery_reader(a,0,&battery,sizeof(battery)))battery.present=0;}
    for(int i=0;i<3;i++){
        struct TrayItem t={0};t.id=builtin[i].id;for(int p=0;p<256;p++)t.pixels[p]=255;
        desk_copy(t.key,i==0?"sdos.network":i==1?"sdos.sound":"sdos.battery",sizeof(t.key));
        if(i==0){
            int wireless=wifi.connected&&net_debug.driver[0]=='B'&&net_debug.driver[1]=='C';
            desk_copy(t.label,wireless?wifi.ssid:net_info.available?"Ethernet":"None",sizeof(t.label));
            if(wireless)wifi_icon(&t,wifi_bars());
            else if(!net_info.available&&wifi_enabled)wifi_icon(&t,-1);
            else{irect(&t,2,2,12,9,231);irect(&t,3,3,10,7,24);irect(&t,7,11,2,3,231);irect(&t,4,14,8,1,231);
                if(!net_info.available)for(int p=0;p<7;p++){ipixel(&t,5+p,4+p,196);ipixel(&t,11-p,4+p,196);}}
        }else if(i==1){
            percentage(t.label,volume);irect(&t,1,6,3,5,231);
            for(int x=4;x<8;x++)irect(&t,x,8-(x-3),1,1+2*(x-3),231);
            for(int n=0;n<3;n++)irect(&t,9+n*2,6-n,1,5+n*2,volume>(n*33)?231:240);
        }else{
            if(!battery.present)desk_copy(t.label,"No battery detected",64);
            else if(battery.percentage==BATTERY_UNKNOWN)desk_copy(t.label,"Battery percentage unavailable",64);
            else percentage(t.label,battery.percentage);
            /* _BST state is BATTERY_UNKNOWN (all bits set) when the method failed. */
            int charging=battery.present&&battery.state!=BATTERY_UNKNOWN&&(battery.state&2);
            battery_icon(&t,battery.present?battery.percentage:BATTERY_UNKNOWN,battery.ac_online==1||charging,charging);
        }
        int changed=!builtin[i].id;
        for(usize j=0;j<sizeof(t.label);j++)if(t.label[j]!=builtin[i].label[j])changed=1;
        for(int j=0;j<256;j++)if(t.pixels[j]!=builtin[i].pixels[j])changed=1;
        if(changed&&!a->desktop_control(TRAY_PUT,&t,sizeof(t)))builtin[i]=t;
    }
}
static void status_init(const struct KernelApi* a){
    battery.percentage=BATTERY_UNKNOWN;battery_handle=a->lib_open("/SDOS/LIBS/BATTERY.LIB");
    if(battery_handle>0){battery_api_fn version=(void*)a->lib_get_export(battery_handle,"battery_api");
        if(version&&version()==BATTERY_ABI)battery_reader=(void*)a->lib_get_export(battery_handle,"battery_read");}
    status_update(a,1);
    wifi_enabled=wifi.connected!=0;
}
static int builtin_kind(u32 id){for(int i=0;i<3;i++)if(id==builtin[i].id)return i;return -1;}
static void status_button(struct GuiCanvas* c,int x,int y,int w,const char* label){gui_fill_rect(c,x,y,w,24,appearance.button);gui_draw_text(c,x+6,y+8,appearance.text,label);}
static void ip_text(char* text,const char* label,const u8 ip[4]){
    desk_copy(text,label,64);for(int i=0;i<4;i++){char n[12];number_text(n,ip[i]);if(i)append(text,".",64);append(text,n,64);}
}
static void next_hidden_ap(void){
    if(!networks.count){net_selected=-1;return;}
    int start=net_selected;
    for(u32 i=1;i<=networks.count;i++){
        int n=(start+(int)i)%(int)networks.count;
        if(!networks.networks[n].ssid[0]){net_selected=n;return;}
    }
    net_selected=-1;
}
static void network_click(const struct KernelApi* a,int x,int y,int w){
    if(y>=102&&y<126){
        if(x<200){
            if(wifi_enabled){int was_live=wifi.connected||wifi.error==-19;
                int rc=a->wifi_control?a->wifi_control(WIFI_CONTROL_DISCONNECT,0,&wifi,sizeof(wifi)):-1;
                if(!was_live&&rc==-1)rc=0;
                if(!rc){wifi_enabled=0;scan_pending=connect_pending=net_form=0;networks.count=0;net_password[0]=0;network_message="Wi-Fi disabled. Ethernet remains automatic.";}
                else network_message="Could not stop Wi-Fi; check WIFI STATUS.";
            }else{wifi_enabled=1;scan_pending=1;net_form=0;}
        }else if(wifi_enabled){if(wifi.connected)network_message="Disconnect before rescanning (single radio).";else scan_pending=1;}
    }
    if(!wifi_enabled)return;
    if(net_form){
        if(y>=158&&y<180)net_field=0;
        if(y>=204&&y<226)net_field=1;
        if(y>=242&&y<266){if(x<w/2)connect_pending=1;else{net_form=0;net_password[0]=0;}}
        if(y>=304&&y<328&&(net_selected<0||!networks.networks[net_selected].ssid[0]))next_hidden_ap();
    }else{
        if(y>=146&&y<274){int n=net_page*4+(y-146)/32;if(n<(int)networks.count){
            net_selected=n;desk_copy(net_ssid,networks.networks[n].ssid,33);net_password[0]=0;net_field=net_ssid[0]?1:0;net_form=1;
        }}
        if(y>=282&&y<306){if(x<w/2&&net_page)net_page--;else if(x>=w/2&&(net_page+1)*4<(int)networks.count)net_page++;}
        if(y>=314&&y<338){net_form=1;net_field=0;net_selected=-1;net_ssid[0]=net_password[0]=0;next_hidden_ap();
            network_message=net_selected<0?"No hidden AP in scan. Try Scan again.":"Enter SSID/password for this hidden AP.";}
        if(y>=342&&y<366&&wifi.connected){
            int rc=a->wifi_control(WIFI_CONTROL_DISCONNECT,0,&wifi,sizeof(wifi));network_message=rc?"Disconnect failed.":"Disconnected. Choose a network or Scan.";
        }
    }
}
static void network_draw(struct GuiCanvas* c,int x,int y,int w){
    char text[64],n[16];
    gui_draw_text(c,x+12,y+12,231,"Network / current connection");
    desk_copy(text,builtin[0].label,64);append(text,"  ",64);append(text,net_debug.driver,64);
    gui_draw_text(c,x+12,y+30,231,text);
    ip_text(text,"IPv4: ",net_debug.ip);gui_draw_text(c,x+12,y+46,231,text);
    ip_text(text,"Gateway: ",net_debug.gateway);gui_draw_text(c,x+12,y+62,245,text);
    desk_copy(text,net_debug.link_mbps?"Link: ":"Link: disconnected / unknown",64);
    if(net_debug.link_mbps){number_text(n,net_debug.link_mbps);append(text,n,64);append(text," Mbps",64);}
    append(text,net_debug.ipv4_configuration==2?"  DHCP":net_debug.ipv4_configuration==1?"  Static IP":"  No lease",64);
    gui_draw_text(c,x+12,y+78,245,text);
    status_button(c,x+12,y+102,184,wifi_enabled?"[x] Enable Wi-Fi":"[ ] Enable Wi-Fi");
    status_button(c,x+204,y+102,w-216,"Scan");
    if(!wifi_enabled)gui_draw_text(c,x+12,y+150,245,"Enable Wi-Fi to scan for networks.");
    else if(net_form){
        gui_draw_text(c,x+12,y+140,245,net_selected<0?"Hidden network SSID":"Network SSID");
        gui_fill_rect(c,x+12,y+158,w-24,22,net_field==0?238:236);gui_draw_text(c,x+16,y+165,231,net_ssid);
        gui_draw_text(c,x+12,y+188,245,"Password (blank for open network)");
        gui_fill_rect(c,x+12,y+204,w-24,22,net_field==1?238:236);
        int len=0;while(net_password[len]&&len<40){text[len]='*';len++;}text[len]=0;gui_draw_text(c,x+16,y+211,231,text);
        status_button(c,x+12,y+242,w/2-18,"Connect");status_button(c,x+w/2,y+242,w/2-12,"Back");
        if(net_selected>=0&&!networks.networks[net_selected].ssid[0]){
            desk_copy(text,"Hidden AP: ",64);const char* hex="0123456789ABCDEF";
            for(int i=0;i<6;i++){u8 b=networks.networks[net_selected].bssid[i];char part[4]={hex[b>>4],hex[b&15],i<5?':':0,0};append(text,part,64);}
            gui_draw_text(c,x+12,y+284,245,text);status_button(c,x+12,y+304,w-24,"Next hidden access point");
        }else gui_draw_text(c,x+12,y+280,245,"Tab: switch fields. Click Connect to join.");
    }else{
        if(!networks.count)gui_draw_text(c,x+12,y+150,245,scan_pending?"Scanning...":"No scan results. Click Scan to retry.");
        for(int row=0;row<4;row++){int i=net_page*4+row;if(i>=(int)networks.count)break;
            const struct WifiVisibleNetwork* item=&networks.networks[i];int yy=y+146+row*32;
            gui_fill_rect(c,x+12,yy,w-24,30,appearance.button);
            desk_copy(text,item->ssid[0]?item->ssid:"<hidden network>",26);gui_draw_text(c,x+18,yy+3,231,text);
            desk_copy(text,item->security==3?"WPA2":item->security==2?"WPA":item->security?"WEP/privacy":"Open",64);
            append(text,"  CH ",64);number_text(n,item->channel);append(text,n,64);gui_draw_text(c,x+18,yy+17,245,text);
            int bars=item->signal_valid?(item->signal_dbm>=-50?4:item->signal_dbm>=-65?3:item->signal_dbm>=-75?2:1):0;
            for(int b=0;b<4;b++)gui_fill_rect(c,x+w-66+b*8,yy+23-b*4,5,5+b*4,b<bars?82:240);
            if(!item->signal_valid)gui_draw_text(c,x+w-100,yy+4,245,"?");
            else{desk_copy(text,"-",64);number_text(n,(u32)-item->signal_dbm);append(text,n,64);append(text," dBm",64);gui_draw_text(c,x+w-132,yy+4,245,text);}
        }
        status_button(c,x+12,y+282,w/2-18,"Previous");status_button(c,x+w/2,y+282,w/2-12,"Next");
        status_button(c,x+12,y+314,w-24,"Connect to hidden network");
        if(wifi.connected)status_button(c,x+12,y+342,w-24,"Disconnect Wi-Fi");
    }
    desk_copy(text,network_message,sizeof(text));text[gui_min_int(63,(w-24)/8)]=0;gui_draw_text(c,x+12,y+380,231,text);
}
static void status_popup(struct GuiCanvas* c,int kind,int x,int y,int w,int h){
    gui_fill_rect(c,x,y,w,h,appearance.panel);gui_fill_rect(c,x,y,w,1,appearance.border);
    char text[64];
    if(kind==0){
        network_draw(c,x,y,w);
    }else if(kind==1){
        gui_draw_text(c,x+12,y+12,231,"Sound / Master volume");percentage(text,volume);gui_draw_text(c,x+12,y+34,231,text);
        gui_fill_rect(c,x+16,y+60,w-32,8,238);gui_fill_rect(c,x+16,y+60,(w-32)*volume/100,8,82);
        gui_fill_rect(c,x+13+(w-32)*volume/100,y+55,6,18,231);
        gui_draw_text(c,x+12,y+88,245,"Default output (next playback)");
        usize count=c->api->audio_get_count?c->api->audio_get_count():0;
        if(!count)gui_draw_text(c,x+12,y+110,231,"No compatible audio device");
        for(usize i=0;i<count&&i<4;i++){struct AudioInfo info;if(c->api->audio_get_info(i,&info))continue;
            char label[64]={0};desk_copy(label,info.active?"* ":"  ",64);append(label,info.name,64);if(!info.available)append(label," (unavailable)",64);
            status_button(c,x+12,y+108+(int)i*26,w-24,label);}
    }else{
        gui_draw_text(c,x+12,y+12,231,"Battery");
        if(!battery.present){gui_draw_text(c,x+12,y+44,231,"No battery detected");return;}
        if(battery.percentage<=100)percentage(text,battery.percentage);else desk_copy(text,"Unknown",64);
        /* Scale the font pixels without changing global display/font state. */
        gui_draw_text(c,x+12,y+38,231,text);
        int chars=0;while(text[chars])chars++;
        for(int yy=15;yy>=0;yy--)for(int xx=chars*8-1;xx>=0;xx--){u8 p=c->fb[(y+38+yy)*c->screen_w+x+12+xx];
            gui_fill_rect(c,x+12+xx*2,y+38+yy*2,2,2,p);}
        const char* state=battery.state==BATTERY_UNKNOWN?"State unknown":(battery.state&2)?"Charging":(battery.state&1)?"Discharging":"Not charging";
        gui_draw_text(c,x+12,y+82,231,state);gui_draw_text(c,x+12,y+102,231,battery.ac_online==1?"AC power connected":battery.ac_online==0?"On battery":"AC adapter state unknown");
        desk_copy(text,"Remaining: ",64);char value[16];number_text(value,battery.remaining);append(text,value,64);append(text,battery.power_unit?" mAh":" mWh",64);gui_draw_text(c,x+12,y+128,231,text);
        desk_copy(text,"Voltage: ",64);number_text(value,battery.voltage);append(text,value,64);append(text," mV",64);gui_draw_text(c,x+12,y+148,231,text);
        desk_copy(text,battery.model,34);gui_draw_text(c,x+12,y+174,245,text);
    }
}
