#include "display_settings.h"
#include "kernel_call_report.h"
static void number(const struct KernelApi* a,u32 n){char s[12];int i=0;do{s[i++]=(char)('0'+n%10);n/=10;}while(n);while(i)a->put_char(s[--i]);}
static int eq(const char* a,const char* b){while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return !*a&&!*b;}
static int integer(const char* s,int* value){int n=0;if(!*s)return 0;for(;*s;s++){if(*s<'0'||*s>'9'||n>6553)return 0;n=n*10+*s-'0';}*value=n;return 1;}
static void help(const struct KernelApi* a){a->print(
    "GUIEDIT LIST | DEBUG | REFRESH | RESET | SAVE | LOAD\n"
    "GUIEDIT ENABLE <id> | DISABLE <id>\n"
    "GUIEDIT MODE <id> <width> <height>  (alias RESOLUTION)\n"
    "GUIEDIT MOVE <id> <x> <y>          (alias POSITION)\n"
    "GUIEDIT LEFT|RIGHT|ABOVE|BELOW <id> <other-id>\n"
    "GUIEDIT MIRROR <id> <source-id> | EXTEND <id>\n"
    "GUIEDIT MODES <id>\n"
    "Changes apply live in GUI, or on next GUI launch.\n"
    "SAVE persists to " DISPLAY_SETTINGS_PATH ".\n"
    "SAVE/LOAD require root/admin. RESET is live recovery.\n"
    "Admin LOAD migrates legacy settings only if the new file is missing.\n");}
static void error(const struct KernelApi* a,int rc){
    if(rc==MONITOR_ERR_BUSY)a->print("Display change pending; retry after WM applies it.\n");
    else if(rc==MONITOR_ERR_LAST_DISPLAY)a->print("Cannot disable the last connected display.\n");
    else if(rc==MONITOR_ERR_UNAVAILABLE)a->print("Disconnected display, fixed/unsupported mode, or modeset failed.\n");
    else a->print("Invalid layout (no mirror chains; source must be enabled).\n");
}
static void list(const struct KernelApi* a,int debug){
    struct MonitorLayout l;
    if(a->monitor_control(MONITOR_LAYOUT_GET,&l,sizeof(l)))return;
    a->print("DISPLAYS (IDs are not GPU driver indexes)\n");
    for(u32 i=0;i<l.count;i++){
        struct MonitorInfo m={.id=i};if(a->monitor_control(MONITOR_INFO,&m,sizeof(m)))continue;
        number(a,i);a->print(": ");a->print(m.name);
        if(m.flags&MONITOR_PRIMARY)a->print(" [primary]");
        if(m.flags&MONITOR_FIXED_MODE)a->print(" [fixed mode]");
        if(m.flags&MONITOR_HOTPLUG)a->print(" [hotplug]");
        if(m.flags&MONITOR_UNAVAILABLE)a->print(" [scanout unavailable]");
        if(m.flags&MONITOR_MODE_FAILED)a->print(" [mode failed]");
        a->print(m.connected?" connected":" disconnected");a->print(m.enabled?" enabled\n":" disabled\n");
        a->print("   ");number(a,m.width);a->put_char('x');number(a,m.height);
        a->print(" at ");number(a,m.x);a->put_char(',');number(a,m.y);
        if(l.outputs[i].mirror>=0){a->print(" mirrors ");number(a,l.outputs[i].mirror);}else a->print(" extended");
        a->put_char('\n');
        if(debug){struct MonitorDriverInfo d={.id=i};if(!a->monitor_control(MONITOR_DRIVER_INFO,&d,sizeof(d))){
            a->print("   Driver status: ");number(a,d.status);a->print("  Scanout: ");number(a,d.width);a->put_char('x');number(a,d.height);a->print("  Pitch: ");number(a,d.pitch);a->put_char('\n');}}
    }
    if(debug){
        struct MonitorPrimaryInfo primary;
        if(!a->monitor_control(MONITOR_PRIMARY_INFO,&primary,sizeof(primary))&&(primary.flags&PRIMARY_CAP_INTEL_PANEL)) {
            a->print("Intel panel: boot ");number(a,primary.boot_width);a->put_char('x');number(a,primary.boot_height);
            a->print(" source ");number(a,primary.source_width);a->put_char('x');number(a,primary.source_height);
            a->print(" native ");number(a,primary.native_width);a->put_char('x');number(a,primary.native_height);
            a->print(" status ");number(a,primary.status);a->print(" pipe ");number(a,primary.pipe);
            a->print(primary.status==13?" [quarantined]\n":primary.flags&PRIMARY_CAP_NATIVE?" [native active]\n":primary.flags&PRIMARY_CAP_MODESET?" [native available]\n":" [boot-only]\n");
            a->print("   Raw PIPESRC/HTOTAL/VTOTAL/PFIT (decimal): ");number(a,primary.pipesrc);a->put_char('/');
            number(a,primary.htotal);a->put_char('/');number(a,primary.vtotal);a->put_char('/');number(a,primary.fitter);a->put_char('\n');
            a->print("Panel: 0=boot-only 1=ready 2=native 3=device 4=BAR 5=link\n6=timing 7=plane 8=boot mismatch 9=power features 10=GTT\n11=memory 12=frame timeout 13=quarantined\n");
        }
        struct MonitorPollInfo p;
        if(!a->monitor_control(MONITOR_POLL_INFO,&p,sizeof(p))){
            a->print("Monitor probes: ");number(a,p.samples);a->print(" slow: ");number(a,p.slow_samples);
            a->print(" last/max ms: ");number(a,p.last_ms);a->put_char('/');number(a,p.max_ms);
            a->print(" completed at ms: ");number(a,p.completed_ms);a->put_char('\n');
            a->print(p.automatic_paused?"Automatic hotplug paused after slow probe; GUIEDIT REFRESH retries once.\n":"Automatic hotplug polling active.\n");
        }
        a->print("Intel HDMI: 0=ready 1=no EDID 2=DDC 3=bad EDID 4=busy\n5=power 6=memory 7=GTT 8=clock 9=pipe 10=frame 11=stop 12=mode\n");
        kernel_call_report(a);
    }
}
void app_main(const struct KernelApi* a){
    if(!a->monitor_control){a->print("Monitor API unavailable.\n");return;}
    display_settings_bootstrap(a);
    const char* p=a->get_command_line?a->get_command_line():"";if(!p)p="";
    char v[5][24];int n=0;
    while(*p){while(*p==' '||*p=='\t')p++;if(!*p)break;if(n==5){help(a);return;}
        int j=0;while(*p&&*p!=' '&&*p!='\t'){if(j==23){help(a);return;}v[n][j++]=*p++;}v[n++][j]=0;}
    if(!n||(n==1&&(eq(v[0],"LIST")||eq(v[0],"DEBUG")))){list(a,n&&eq(v[0],"DEBUG"));return;}
    if(n==1&&eq(v[0],"REFRESH")){int rc=a->monitor_control(MONITOR_REFRESH,0,0);if(rc<0)error(a,rc);else list(a,0);return;}
    if(n==1&&(eq(v[0],"SAVE")||eq(v[0],"LOAD"))){int rc=eq(v[0],"SAVE")?display_settings_save(a):display_settings_load(a);a->print(rc?"Display settings operation failed (root/admin required; check disk/pending changes).\n":"Display settings updated.\n");return;}
    struct MonitorLayout l;if(a->monitor_control(MONITOR_LAYOUT_GET,&l,sizeof(l)))return;
    if(n==1&&eq(v[0],"RESET")){
        for(u32 i=0;i<l.count;i++){l.outputs[i].enabled=i==0;l.outputs[i].mirror=-1;l.outputs[i].x=i*640;l.outputs[i].y=0;}
    }else{
        int id=0,x=0,y=0;if(n<2||!integer(v[1],&id)||(u32)id>=l.count){help(a);return;}
        struct MonitorPlacement* m=&l.outputs[id];
        if(n==2&&eq(v[0],"MODES")){
            static const int modes[][2]={{320,200},{640,480},{800,600},{1024,768},{1280,720},{1280,1024},{1366,768},{1600,900},{1920,1080}};
            struct MonitorInfo info={.id=(u32)id};a->monitor_control(MONITOR_INFO,&info,sizeof(info));
            for(u32 i=0;i<sizeof(modes)/sizeof(modes[0]);i++){info.width=modes[i][0];info.height=modes[i][1];
                if(!a->monitor_control(MONITOR_CHECK_MODE,&info,sizeof(info))){number(a,info.width);a->put_char('x');number(a,info.height);a->put_char('\n');}}return;
        }
        if(n==2&&eq(v[0],"ENABLE"))m->enabled=1;
        else if(n==2&&eq(v[0],"DISABLE"))m->enabled=0;
        else if(n==2&&eq(v[0],"EXTEND")){
            m->mirror=-1;m->x=m->y=0;for(u32 i=0;i<l.count;i++)if(i!=(u32)id&&l.outputs[i].enabled&&l.outputs[i].mirror<0&&l.outputs[i].x+l.outputs[i].width>m->x)m->x=l.outputs[i].x+l.outputs[i].width;
        }else if(n==4&&integer(v[2],&x)&&integer(v[3],&y)&&(eq(v[0],"MODE")||eq(v[0],"RESOLUTION"))){m->width=x;m->height=y;}
        else if(n==4&&integer(v[2],&x)&&integer(v[3],&y)&&(eq(v[0],"MOVE")||eq(v[0],"POSITION"))){m->x=x;m->y=y;m->mirror=-1;}
        else if(n==3&&integer(v[2],&x)&&(u32)x<l.count&&x!=id){
            struct MonitorPlacement* other=&l.outputs[x];
            if(eq(v[0],"MIRROR"))m->mirror=x;
            else{
                m->mirror=-1;m->x=other->x;m->y=other->y;
                if(eq(v[0],"RIGHT"))m->x+=other->width;
                else if(eq(v[0],"LEFT"))m->x-=m->width;
                else if(eq(v[0],"BELOW"))m->y+=other->height;
                else if(eq(v[0],"ABOVE"))m->y-=m->height;
                else{help(a);return;}
                int dx=m->x<0?-m->x:0,dy=m->y<0?-m->y:0;
                for(u32 i=0;i<l.count;i++){l.outputs[i].x+=dx;l.outputs[i].y+=dy;}
            }
        }else{help(a);return;}
    }
    int rc=a->monitor_control(MONITOR_LAYOUT_SET,&l,sizeof(l));
    if(rc)error(a,rc);else a->print("Display configuration updated (WM applies live). Use SAVE to persist.\n");
}
