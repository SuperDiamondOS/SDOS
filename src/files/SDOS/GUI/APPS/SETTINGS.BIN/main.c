#include "gui_common.h"
#include "display_settings.h"

static const int modes[][2]={{320,200},{640,480},{800,600},{1024,768},{1280,720},{1280,1024},{1366,768},{1600,900},{1920,1080}};
static void number(char* out,int n){char s[12];int i=0,j=0;if(n<0){out[j++]='-';n=-n;}do{s[i++]=(char)('0'+n%10);n/=10;}while(n);while(i)out[j++]=s[--i];out[j]=0;}
static void value(struct GuiCanvas* c,int x,int y,int n){char text[16];number(text,n);gui_draw_text(c,x,y,231,text);}
static void button(struct GuiCanvas* c,int x,int y,int w,const char* label,u8 color){gui_fill_rect(c,x,y,w,20,color);gui_draw_text(c,x+6,y+6,231,label);}
static void close_box(struct GuiCanvas* c){gui_fill_rect(c,c->view_w-18,2,16,12,124);gui_draw_text(c,c->view_w-14,4,231,"X");}
static int hit(int x,int y,int bx,int by,int bw){return gui_in_rect(x,y,bx,by,bw,20);}
#include "appearance.h"
static void layout_size(const struct MonitorLayout* l,int* w,int* h){
    *w=640;*h=480;
    for(u32 i=0;i<l->count;i++){const struct MonitorPlacement* p=&l->outputs[i];if(!p->enabled||p->mirror>=0)continue;
        if(p->x+p->width>*w)*w=p->x+p->width;
        if(p->y+p->height>*h)*h=p->y+p->height;}
}
static void box(const struct MonitorLayout* l,int i,int scale_w,int scale_h,int vw,int* x,int* y,int* w,int* h){
    const struct MonitorPlacement* p=&l->outputs[i];int source=p->mirror>=0?p->mirror:i;
    *x=16+l->outputs[source].x*(vw-32)/scale_w;*y=54+l->outputs[source].y*100/scale_h;
    *w=p->width*(vw-32)/scale_w;*h=p->height*100/scale_h;
    if(*w<20)*w=20;
    if(*h<16)*h=16;
    if(p->mirror>=0){*x+=4;*y+=4;}
}
static void snap(struct MonitorLayout* l,int id){
    struct MonitorPlacement* p=&l->outputs[id];
    if(p->x<0)p->x=0;
    if(p->y<0)p->y=0;
    for(u32 i=0;i<l->count;i++)if(i!=(u32)id&&l->outputs[i].enabled&&l->outputs[i].mirror<0){
        const struct MonitorPlacement* q=&l->outputs[i];
        if(gui_abs_int(p->x-q->x-q->width)<40)p->x=q->x+q->width;
        if(gui_abs_int(p->x+p->width-q->x)<40&&q->x>=p->width)p->x=q->x-p->width;
        if(gui_abs_int(p->y-q->y-q->height)<40)p->y=q->y+q->height;
        if(gui_abs_int(p->y+p->height-q->y)<40&&q->y>=p->height)p->y=q->y-p->height;
        if(gui_abs_int(p->y-q->y)<24)p->y=q->y;
        if(gui_abs_int(p->x-q->x)<24)p->x=q->x;
    }
}
static void cycle_mode(const struct KernelApi* a,struct MonitorPlacement* p,int direction){
    int index=0;for(u32 i=0;i<sizeof(modes)/sizeof(modes[0]);i++)if(modes[i][0]==p->width&&modes[i][1]==p->height)index=(int)i;
    struct MonitorInfo m={.id=p->id};
    if(a->monitor_control(MONITOR_INFO,&m,sizeof(m)))return;
    /* Capability queries concern the physical mode, not its old placement. */
    m.x=m.y=0;m.enabled=1;
    int count=(int)(sizeof(modes)/sizeof(modes[0]));
    for(int tries=0;tries<count;tries++){index=(index+direction+count)%count;m.width=modes[index][0];m.height=modes[index][1];
        if(!a->monitor_control(MONITOR_CHECK_MODE,&m,sizeof(m))){p->width=m.width;p->height=m.height;return;}}
}
static const char* layout_error(int rc) {
    if(rc==MONITOR_ERR_BUSY)return "Display change pending. Try again when it finishes.";
    if(rc==MONITOR_ERR_UNAVAILABLE)return "Output disconnected or mode unsupported. Nothing changed.";
    if(rc==MONITOR_ERR_LAST_DISPLAY)return "Keep at least one connected display enabled.";
    return "Invalid coordinates or mirror layout. Nothing changed.";
}
static void draw(struct GuiCanvas* c,const struct MonitorLayout* l,int selected,int phase,int seconds,const char* status){
    gui_clear(c,232);gui_draw_window(c,0,0,c->view_w,c->view_h,"SETTINGS - Displays");
    close_box(c);
    struct MonitorPlacement p=l->outputs[selected];struct MonitorInfo info={.id=p.id};
    c->api->monitor_control(MONITOR_INFO,&info,sizeof(info));
    button(c,12,26,24,"<",24);button(c,c->view_w-36,26,24,">",24);
    value(c,44,32,selected);gui_draw_text(c,64,32,231,info.name);
    button(c,c->view_w-200,26,156,"Personalization",34);
    gui_fill_rect(c,12,50,c->view_w-24,110,17);
    int lw,lh;layout_size(l,&lw,&lh);
    for(u32 i=0;i<l->count;i++){
        int x,y,w,h;box(l,i,lw,lh,c->view_w,&x,&y,&w,&h);
        gui_fill_rect(c,x,y,w,h,(int)i==selected?51:245);
        gui_fill_rect(c,x+2,y+2,w-4,h-4,l->outputs[i].enabled?24:236);
        value(c,x+5,y+5,(int)i);
    }
    button(c,12,166,24,"-",24);value(c,44,172,p.width);gui_draw_text(c,84,172,231,"x");value(c,96,172,p.height);
    button(c,152,166,24,"+",24);button(c,192,166,120,p.enabled?"Enabled":"Disabled",p.enabled?28:124);
    gui_draw_text(c,324,172,info.connected?46:196,info.connected?"Connected":"Disconnected");
    button(c,12,194,40,"<",24);button(c,56,194,40,"^",24);button(c,100,194,40,"v",24);button(c,144,194,40,">",24);
    gui_draw_text(c,200,200,231,"X:");value(c,220,200,p.x);gui_draw_text(c,280,200,231,"Y:");value(c,300,200,p.y);
    button(c,12,222,180,p.mirror<0?"Extended desktop":"Mirror display:",24);if(p.mirror>=0)value(c,156,228,p.mirror);
    button(c,204,222,160,"Place right of 0",24);button(c,376,222,116,"Refresh",24);
    gui_draw_text(c,12,252,245,"Drag displays to align edges for mouse travel.");
    gui_draw_text(c,12,266,245,"Arrows: move 32px. Tab: next display. Enter: test.");
    if(!selected) {
        struct MonitorPrimaryInfo primary;
        if(!c->api->monitor_control(MONITOR_PRIMARY_INFO,&primary,sizeof(primary))&&(primary.flags&PRIMARY_CAP_INTEL_PANEL)) {
            gui_draw_text(c,12,314,245,primary.status==13?"Intel panel: quarantined; status":primary.flags&PRIMARY_CAP_NATIVE?"Intel panel: native active; status":
                primary.flags&PRIMARY_CAP_MODESET?"Intel panel: native available; status":"Intel panel: boot-only; status");
            value(c,316,314,(int)primary.status);
        }
    }
    gui_draw_text(c,12,286,phase?223:231,status);
    if(phase==2){gui_draw_text(c,12,300,223,"Reverting in:");value(c,124,300,seconds);}
    int y=c->view_h-36;
    button(c,12,y,112,phase==2?"Keep + save":"Test / Apply",34);
    button(c,136,y,100,phase?"Revert":"Save current",24);
    button(c,248,y,100,"Reset",124);button(c,360,y,100,"Close",24);
    gui_present(c);
}
static void display_settings(const struct KernelApi* api){
    int rc;
    struct GuiCanvas c;gui_canvas_init(&c,api,520,380);
    struct MonitorLayout draft,before;
    if(api->monitor_control(MONITOR_LAYOUT_GET,&draft,sizeof(draft))||!draft.count){gui_canvas_close(&c);return;}
    before=draft;int selected=0,previous=0,phase=0,dirty=1,drag=-1,dx=0,dy=0,drag_w=0,drag_h=0,seconds=15;
    u32 deadline=0,last_second=0;const char* status="Test changes before saving. Save requires root/admin.";
    for(;;){
        u32 now=api->uptime_ms?api->uptime_ms():0;
        if(phase==1){int done=api->monitor_control(MONITOR_LAYOUT_STATUS,0,0);if(done<=0){
            if(done<0){phase=0;draft=before;status="Mode failed; previous layout restored.";}
            else{phase=2;deadline=now+15000;seconds=15;status="Keep this layout? Otherwise it reverts automatically.";}dirty=1;}}
        if(phase==2){seconds=(int)(deadline-now+999)/1000;if((int)(now-deadline)>=0){
            api->monitor_control(MONITOR_LAYOUT_SET,&before,sizeof(before));draft=before;phase=0;status="Previous layout restored.";dirty=1;}
            else if(now/1000!=last_second){dirty=1;last_second=now/1000;}}
        int apply=0,save=0,revert=0,close=0,reset=0;
        char key=api->read_char_nonblock();
        if(key==27||key=='q'||key=='Q')close=1;
        if(key=='\n'||key=='\r'){if(phase==2)save=1;else if(!phase)apply=1;}
        if(!phase){
            if(key=='\t'){selected=(selected+1)%(int)draft.count;dirty=1;}
            struct MonitorPlacement* p=&draft.outputs[selected];
            if(key==KEY_LEFT){p->x-=32;dirty=1;}if(key==KEY_RIGHT){p->x+=32;dirty=1;}
            if(key==KEY_UP){p->y-=32;dirty=1;}if(key==KEY_DOWN){p->y+=32;dirty=1;}
            if(key>=KEY_UP&&key<=KEY_RIGHT){p->mirror=-1;p->x=gui_max_int(0,p->x);p->y=gui_max_int(0,p->y);}
        }
        struct GuiMouseInput m;
        if(!gui_mouse_sample(&c,api,previous,&m)){
            int x=m.view_x,y=m.view_y,by=c.view_h-36;
            if(m.left_pressed){
                if(hit(x,y,c.view_w-18,2,16)||hit(x,y,360,by,100))close=1;
                else if(hit(x,y,12,by,112)){if(phase==2)save=1;else if(!phase)apply=1;}
                else if(hit(x,y,136,by,100)){if(phase)revert=1;else save=1;}
                else if(hit(x,y,248,by,100)&&!phase)reset=1;
                else if(!phase){
                    if(hit(x,y,c.view_w-200,26,156)){desktop_settings(api,&c);dirty=1;previous=0;continue;}
                    struct MonitorPlacement* p=&draft.outputs[selected];
                    if(hit(x,y,12,26,24))selected=(selected+(int)draft.count-1)%(int)draft.count;
                    else if(hit(x,y,c.view_w-36,26,24))selected=(selected+1)%(int)draft.count;
                    else if(hit(x,y,12,166,24))cycle_mode(api,p,-1);
                    else if(hit(x,y,152,166,24))cycle_mode(api,p,1);
                    else if(hit(x,y,192,166,120))p->enabled=!p->enabled;
                    else if(hit(x,y,12,194,40)){p->x=gui_max_int(0,p->x-32);p->mirror=-1;}
                    else if(hit(x,y,56,194,40)){p->y=gui_max_int(0,p->y-32);p->mirror=-1;}
                    else if(hit(x,y,100,194,40)){p->y+=32;p->mirror=-1;}
                    else if(hit(x,y,144,194,40)){p->x+=32;p->mirror=-1;}
                    else if(hit(x,y,12,222,180)){do{p->mirror++;if(p->mirror>=(int)draft.count)p->mirror=-1;}while(p->mirror==selected);}
                    else if(hit(x,y,204,222,160)&&selected){p->mirror=-1;p->x=draft.outputs[0].x+draft.outputs[0].width;p->y=draft.outputs[0].y;}
                    else if(hit(x,y,376,222,116))api->monitor_control(MONITOR_LAYOUT_GET,&draft,sizeof(draft));
                    else if(gui_in_rect(x,y,12,50,c.view_w-24,110)){
                        layout_size(&draft,&drag_w,&drag_h);
                        for(int i=(int)draft.count-1;i>=0;i--){int bx,by,bw,bh;box(&draft,i,drag_w,drag_h,c.view_w,&bx,&by,&bw,&bh);
                            if(gui_in_rect(x,y,bx,by,bw,bh)){selected=drag=i;dx=x-bx;dy=y-by;break;}}
                    }
                    dirty=1;
                }
            }
            if(!(m.buttons&MOUSE_BTN_LEFT))drag=-1;
            if(drag>=0&&!phase){struct MonitorPlacement* p=&draft.outputs[drag];p->mirror=-1;
                p->x=(x-dx-16)*drag_w/(c.view_w-32);p->y=(y-dy-54)*drag_h/100;
                snap(&draft,drag);dirty=1;}
            previous=m.buttons;
        }
        if(close){if(phase){
            while(api->monitor_control(MONITOR_LAYOUT_STATUS,0,0)==1)gui_idle(api);
            revert=1;
        }else break;}
        if(revert){if(api->monitor_control(MONITOR_LAYOUT_STATUS,0,0)!=1){api->monitor_control(MONITOR_LAYOUT_SET,&before,sizeof(before));draft=before;phase=0;status="Previous layout restored.";dirty=1;}if(close)break;}
        if(reset){for(u32 i=0;i<draft.count;i++){draft.outputs[i].enabled=i==0;draft.outputs[i].mirror=-1;draft.outputs[i].x=i*640;draft.outputs[i].y=0;}dirty=1;status="Recovery layout selected. Test / Apply to use it.";}
        if(apply){api->monitor_control(MONITOR_LAYOUT_GET,&before,sizeof(before));
            rc=api->monitor_control(MONITOR_LAYOUT_SET,&draft,sizeof(draft));
            if(rc){status=layout_error(rc);}else{phase=1;status="Applying display layout...";}dirty=1;}
        if(save){
            status=display_settings_save(api)?"Save failed: root/admin required; check disk/pending changes.":"Layout saved to " DISPLAY_SETTINGS_PATH ".";
            if(phase==2)phase=0;
            dirty=1;
        }
        if(dirty){draw(&c,&draft,selected,phase,seconds,status);dirty=0;}gui_idle(api);
    }
    gui_canvas_close(&c);
}
void app_main(const struct KernelApi* api){
    if(!api->monitor_control||!api->desktop_start)return;
    int rc;do{rc=api->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(api);}while(rc>0);
    if(rc<0)return;
    struct GuiCanvas c;gui_canvas_init(&c,api,520,380);
    int dirty=1,previous=0,choice=0;
    /* The desktop opens a category directly: "personalization" or "display". */
    const char* wanted=api->get_command_line?api->get_command_line():"";
    if(*wanted=='p')choice=1;
    if(*wanted=='d')choice=2;
    while(api->desktop_start(DESKTOP_EXIT_PENDING)<=0){
        if(dirty&&!choice){
            gui_clear(&c,232);gui_draw_window(&c,0,0,c.view_w,c.view_h,"SETTINGS");
            close_box(&c);
            gui_draw_text(&c,24,54,231,"Make SDOS yours");
            button(&c,24,90,c.view_w-48,"1  Personalization",34);
            gui_draw_text(&c,36,124,245,"Taskbars, clock, tray icons, themes, wallpaper");
            button(&c,24,176,c.view_w-48,"2  Display",24);
            gui_draw_text(&c,36,210,245,"Resolution, monitor arrangement and mirroring");
            gui_draw_text(&c,24,c.view_h-40,245,"Choose a category. Escape closes Settings.");
            gui_present(&c);dirty=0;
        }
        int close=0;char key=api->read_char_nonblock();
        if(key=='1')choice=1;
        if(key=='2')choice=2;
        if(key==27)close=1;
        struct GuiMouseInput m;
        if(!gui_mouse_sample(&c,api,previous,&m)){
            if(m.left_pressed){
                if(hit(m.view_x,m.view_y,24,90,c.view_w-48))choice=1;
                if(hit(m.view_x,m.view_y,24,176,c.view_w-48))choice=2;
                if(hit(m.view_x,m.view_y,c.view_w-18,2,16))close=1;
            }previous=m.buttons;
        }
        if(close)break;
        if(choice){if(choice==1)desktop_settings(api,&c);else display_settings(api);
            gui_canvas_init(&c,api,520,380);dirty=1;previous=MOUSE_BTN_LEFT;choice=0;}
        gui_idle(api);
    }
    gui_canvas_close(&c);
    api->desktop_start(DESKTOP_DISCONNECT);
}
