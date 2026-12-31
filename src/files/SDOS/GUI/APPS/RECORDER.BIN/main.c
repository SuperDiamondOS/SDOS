#include "record.h"
#include "../../CORE/GUI.BIN/gui_common.h"
#include "ipc_api.h"
#include "user_home.h"

/* RECORDER.BIN                window with the settings
   RECORDER.BIN --toggle       starts a recording, or ends the one that runs (Ctrl+Shift+R)
   RECORDER.BIN --stop         ends it
   RECORDER.BIN --record [-o "/path/x.mp4"] [--fps n] [--quality small|normal|best] [--seconds n]
                               [--half] [--no-sound] [--overwrite]
   Only one runs: a second one hands its command line to the first through this port. */
#define PORT "recorder"
#define SETTINGS_FILE SDOS_USER_SETTINGS "/RECORDER.INI"
#define WIDTH 440
#define HEIGHT 292
#define FOLDER_MAX 256
#define POPUP_W 288
#define POPUP_H 112
static const u32 speeds[]={10,15,24,30,60};
static const char* const qualities[]={"Small files","Normal","Best"};
static const char* const quality_words[]={"small","normal","best"};
struct Settings {u32 speed,quality,half,sound,hide;char folder[FOLDER_MAX];};
static struct {
    const struct KernelApi* api;struct Settings set;struct Recorder* rec;struct RecordInfo info;
    struct GuiCanvas canvas;int window,typing,dirty,quit;u8 buttons;
    u32 tray;struct TrayItem item;u8* popup;int popup_open;u32 shown;
    char message[160],saved[520];struct IpcMessage* call;int port;
} app;

/* ---- text ---- */
static u32 length_of(const char* s){u32 n=0;while(s[n])n++;return n;}
static int same(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void add(char* out,u32 room,const char* text){u32 n=length_of(out);while(*text&&n+1<room)out[n++]=*text++;out[n]=0;}
static void set(char* out,u32 room,const char* text){out[0]=0;add(out,room,text);}
static void add_number(char* out,u32 room,u32 v,u32 digits) {
    char t[12];u32 i=11;t[i]=0;do{t[--i]=(char)('0'+v%10U);v/=10U;if(digits)digits--;}while((v||digits)&&i);
    add(out,room,t+i);
}
static void say(const char* a,const char* b){set(app.message,sizeof(app.message),a);add(app.message,sizeof(app.message),b);app.dirty=1;}
static void time_text(char* out,u32 room,u32 s) {
    if(s>=3600U){add_number(out,room,s/3600U,0);add(out,room,":");}
    add_number(out,room,s/60U%60U,2);add(out,room,":");add_number(out,room,s%60U,2);
}
static void size_text(char* out,u32 room,unsigned long long bytes) {
    u32 kib=(u32)(bytes>>10);
    if(kib<1024U){add_number(out,room,kib,0);add(out,room," KB");return;}
    add_number(out,room,kib>>10,0);add(out,room,".");add_number(out,room,(kib&1023U)*10U>>10,0);add(out,room," MB");
}

/* ---- settings ---- */
static void settings_load(void) {
    app.set=(struct Settings){3,1,0,1,1,SDOS_HOME "/videos"};
    char path[512],text[600];usize size=0;
    if(sdos_expand_home_for(app.api,SETTINGS_FILE,path,sizeof(path))||app.api->fs_read_file(path,text,sizeof(text)-1,&size))return;
    text[size<sizeof(text)?size:sizeof(text)-1]=0;
    for(char* p=text;*p;) {
        char* end=p;while(*end&&*end!='\n')end++;
        char last=*end;*end=0;char* value=p;while(*value&&*value!='=')value++;
        if(*value) {
            *value++=0;u32 cr=length_of(value);if(cr&&value[cr-1]=='\r')value[cr-1]=0;
            u32 n=(u32)(value[0]-'0');
            if(same(p,"speed")&&n<sizeof(speeds)/sizeof(speeds[0]))app.set.speed=n;
            if(same(p,"quality")&&n<3)app.set.quality=n;
            if(same(p,"half")&&n<2)app.set.half=n;
            if(same(p,"sound")&&n<2)app.set.sound=n;
            if(same(p,"hide")&&n<2)app.set.hide=n;
            if(same(p,"folder")&&value[0])set(app.set.folder,FOLDER_MAX,value);
        }
        p=last?end+1:end;
    }
}
static void settings_save(void) {
    char path[512],text[600]="";const u32 v[5]={app.set.speed,app.set.quality,app.set.half,app.set.sound,app.set.hide};
    static const char* const names[5]={"speed=","quality=","half=","sound=","hide="};
    for(int i=0;i<5;i++){add(text,sizeof(text),names[i]);add_number(text,sizeof(text),v[i],0);add(text,sizeof(text),"\n");}
    add(text,sizeof(text),"folder=");add(text,sizeof(text),app.set.folder);add(text,sizeof(text),"\n");
    sdos_ensure_home(app.api);
    if(!sdos_expand_home_for(app.api,SETTINGS_FILE,path,sizeof(path)))app.api->fs_write_file(path,text,length_of(text));
}

/* ---- tray icon ---- */
static void tray_picture(void) {
    int on=app.rec&&(app.info.seconds&1U)==0;
    for(int y=0;y<16;y++)for(int x=0;x<16;x++) {
        int dx=2*x-15,dy=2*y-15,d=dx*dx+dy*dy;
        app.item.pixels[y*16+x]=d<=81?(on?196:124):d<=196&&d>140?231:255;
    }
}
static void tray_show(void) {
    tray_picture();set(app.item.key,sizeof(app.item.key),"sdos.recorder");
    set(app.item.label,sizeof(app.item.label),"Recording ");time_text(app.item.label,sizeof(app.item.label),app.info.seconds);
    app.item.id=app.tray;if(!app.api->desktop_control(TRAY_PUT,&app.item,sizeof(app.item)))app.tray=app.item.id;
}
static void tray_hide(void) {
    if(app.tray)app.api->desktop_control(TRAY_REMOVE,&app.tray,sizeof(app.tray));
    app.tray=0;app.popup_open=0;
}
static void button(struct GuiCanvas* c,int x,int y,int w,int h,u8 color,const char* text) {
    gui_fill_rect(c,x,y,w,h,color);gui_draw_text(c,x+(w-(int)length_of(text)*8)/2,y+(h-8)/2,231,text);
}
static void popup_draw(void) {
    if(!app.popup&&!(app.popup=app.api->mem_alloc(POPUP_W*POPUP_H)))return;
    struct GuiCanvas c={.api=app.api,.fb=app.popup,.view_w=POPUP_W,.view_h=POPUP_H,.screen_w=POPUP_W,.screen_h=POPUP_H,.use_backbuffer=1};
    char line[64]="";gui_clear(&c,235);gui_draw_text(&c,12,12,231,"Recording the screen");
    time_text(line,sizeof(line),app.info.seconds);add(line,sizeof(line),"   ");size_text(line,sizeof(line),app.info.bytes);
    gui_draw_text(&c,12,34,250,line);
    button(&c,12,60,126,30,124,"Stop");button(&c,150,60,126,30,60,"Open window");
    struct TrayPopup p={app.tray,POPUP_W,POPUP_H,app.popup};app.api->desktop_control(TRAY_POPUP,&p,sizeof(p));
}

/* ---- window ---- */
static void window_open(void) {
    if(app.window)return;
    struct DeskRect size={0,0,WIDTH,HEIGHT};app.api->desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size));
    gui_canvas_init(&app.canvas,app.api,WIDTH,HEIGHT);
    if(!app.canvas.managed){gui_canvas_close(&app.canvas);return;}
    static struct DeskLabel label;set(label.name,sizeof(label.name),"Screen recorder");label.has_icon=1;
    for(int y=0;y<DESK_ICON_SIDE;y++)for(int x=0;x<DESK_ICON_SIDE;x++) {
        int dx=2*x-31,dy=2*y-31,d=dx*dx+dy*dy;
        label.icon[y*DESK_ICON_SIDE+x]=d<=300?0xffe03030U:d<=900&&d>640?0xfff0f0f0U:0;
    }
    app.api->desktop_control(DESK_LABEL,&label,sizeof(label));
    app.window=app.dirty=1;app.buttons=0xff;app.typing=0;
}
static void window_close(void) {
    if(!app.window)return;
    gui_canvas_close(&app.canvas);app.window=0;
    /* Only leaving the desktop closes a window; the tray icon goes with it. */
    app.api->desktop_start(DESKTOP_DISCONNECT);app.api->desktop_start(DESKTOP_CONNECT);
    if(app.tray){app.tray=0;app.popup_open=0;if(app.rec)tray_show();}
}
enum {ROW_SIZE,ROW_SPEED,ROW_QUALITY,ROW_SOUND,ROW_HIDE,ROW_FOLDER,ROWS};
static int row_y(int row){return 28+row*24;}
static void draw(void) {
    struct GuiCanvas* c=&app.canvas;char text[600];int busy=app.rec!=0;
    struct GuiWindowFrame w={0,0,c->view_w,c->view_h,"Screen recorder",235,24};
    static const char* const names[ROWS]={"Picture","Pictures a second","Quality","Sound of programs","This window","Folder"};
    gui_clear(c,235);gui_window_draw_frame(c,&w);
    for(int i=0;i<ROWS;i++) {
        text[0]=0;
        if(i==ROW_SIZE)add(text,sizeof(text),app.set.half?"Half the size":"Full size");
        if(i==ROW_SPEED)add_number(text,sizeof(text),speeds[app.set.speed],0);
        if(i==ROW_QUALITY)add(text,sizeof(text),qualities[app.set.quality]);
        if(i==ROW_SOUND)add(text,sizeof(text),app.set.sound?"Record":"Leave out");
        if(i==ROW_HIDE)add(text,sizeof(text),app.set.hide?"Hide while recording":"Keep open");
        gui_draw_text(c,16,row_y(i)+7,busy?244:250,names[i]);
        if(i==ROW_FOLDER) {
            int columns=(c->view_w-176-16)/8;add(text,sizeof(text),app.set.folder);if(app.typing)add(text,sizeof(text),"_");
            u32 n=length_of(text);const char* end=text+(n>(u32)columns?n-(u32)columns:0);
            gui_fill_rect(c,168,row_y(i),c->view_w-184,22,app.typing?17:232);gui_draw_text(c,176,row_y(i)+7,busy?244:231,end);
        } else button(c,168,row_y(i),c->view_w-184,22,busy?237:60,text);
    }
    int y=row_y(ROWS)+6;
    button(c,16,y,c->view_w-32,30,busy?124:28,busy?"Stop":"Record");y+=38;
    if(busy) {
        set(text,sizeof(text),"Recording  ");time_text(text,sizeof(text),app.info.seconds);add(text,sizeof(text),"  ");size_text(text,sizeof(text),app.info.bytes);
        add(text,sizeof(text),"  ");add_number(text,sizeof(text),app.info.width,0);add(text,sizeof(text),"x");add_number(text,sizeof(text),app.info.height,0);
        gui_draw_text(c,16,y,231,text);
        if(app.set.sound&&!app.info.sound)gui_draw_text(c,16,y+14,214,"Without sound: it cannot be recorded now.");
    } else {
        int columns=(c->view_w-32)/8;const char* p=app.message;
        for(int line=0;line<2&&*p;line++){int n=0;while(*p&&n<columns)text[n++]=*p++;text[n]=0;gui_draw_text(c,16,y+line*14,250,text);}
        if(app.saved[0]){button(c,16,y+30,120,22,60,"Play");button(c,144,y+30,140,22,60,"Open folder");}
    }
    gui_draw_text(c,16,c->view_h-14,244,"Ctrl+Shift+R starts and stops it anywhere.");
    gui_present(c);
}

/* ---- recording ---- */
static int file_name(char* out,u32 room) {
    char folder[512];
    if(sdos_expand_home_for(app.api,app.set.folder,folder,sizeof(folder))||folder[0]!='/')return -1;
    u32 n=length_of(folder);while(n>1&&folder[n-1]=='/')folder[--n]=0;
    sdos_ensure_home(app.api);
    if(!app.api->fs_is_dir(folder))app.api->fs_mkdir(folder);
    set(out,room,folder);if(n>1)add(out,room,"/");
    add(out,room,"recording-");
    struct RtcDateTime t;
    if(app.api->rtc_get_time&&!app.api->rtc_get_time(&t)) {
        const u8 parts[6]={t.year,t.month,t.day,t.hour,t.minute,t.second};add(out,room,"20");
        for(int i=0;i<6;i++){add_number(out,room,parts[i],2);if(i<5)add(out,room,i==2?"_":"-");}
    } else add_number(out,room,app.api->uptime_ms(),0);
    add(out,room,".mp4");return 0;
}
static void options_from_settings(struct RecordOptions* o) {
    *o=(struct RecordOptions){"",speeds[app.set.speed],app.set.quality,app.set.half,0,(int)app.set.sound,0};
}
static void stop(void) {
    if(!app.rec)return;
    const char* why;int full,failed=record_close(app.rec,&app.info,&why);full=app.info.full;app.rec=0;tray_hide();
    if(failed){say("Recording failed: ",why);if(app.info.files>1)set(app.saved,sizeof(app.saved),app.info.path);}
    else {
        set(app.saved,sizeof(app.saved),app.info.path);set(app.message,sizeof(app.message),full?"The disk is full. Saved ":"Saved ");
        if(app.info.files>1){add_number(app.message,sizeof(app.message),app.info.files,0);add(app.message,sizeof(app.message)," files, the last is ");}
        add(app.message,sizeof(app.message),app.info.path);
    }
    app.dirty=1;window_open();
}
static void start(struct RecordOptions* o) {
    const char* why="";
    if(app.rec){say("A recording runs already.","");return;}
    app.typing=0;app.saved[0]=0;
    if(!o->path[0]&&file_name(o->path,sizeof(o->path))){say("The folder needs a full path.","");window_open();return;}
    if(app.set.hide)window_close();                       /* before the first picture is taken */
    if(app.set.hide){u32 from=app.api->uptime_ms();while(app.api->uptime_ms()-from<150U)gui_idle(app.api);}
    app.rec=record_open(app.api,o,&why);
    if(!app.rec){say("Not started: ",why);window_open();return;}
    record_info(app.rec,&app.info);app.shown=~0U;app.dirty=1;tray_show();
}

/* ---- command lines ---- */
static int word(const char** in,char* out,u32 room) {
    const char* p=*in;u32 n=0;while(*p==' '||*p=='\t')p++;
    if(!*p){*in=p;return 0;}
    char quote=*p=='"'?*p++:0;
    while(*p&&(quote?*p!=quote:*p!=' '&&*p!='\t')){if(n+1<room)out[n++]=*p;p++;}
    if(quote&&*p)p++;
    out[n]=0;*in=p;return 1;
}
static int number(const char* s,u32* out){u32 v=0;if(!*s)return -1;while(*s){if(*s<'0'||*s>'9'||v>9999999U)return -1;v=v*10U+(u32)(*s++-'0');}*out=v;return 0;}
static void command(const char* line) {
    char w[512];struct RecordOptions o;options_from_settings(&o);
    if(!word(&line,w,sizeof(w))){window_open();if(app.window)app.dirty=1;return;}
    if(same(w,"--stop")){if(app.rec)stop();else app.quit=!app.window;return;}
    if(same(w,"--toggle")){if(app.rec)stop();else start(&o);return;}
    int bad=!same(w,"--record");
    while(!bad&&word(&line,w,sizeof(w))) {
        char v[512];
        if(same(w,"--half"))o.half=1;
        else if(same(w,"--no-sound"))o.sound=0;
        else if(same(w,"--overwrite"))o.overwrite=1;
        else if(!word(&line,v,sizeof(v)))bad=1;
        else if(same(w,"-o"))bad=sdos_expand_home_for(app.api,v,o.path,sizeof(o.path))!=0;
        else if(same(w,"--fps"))bad=number(v,&o.fps);
        else if(same(w,"--seconds"))bad=number(v,&o.seconds);
        else if(same(w,"--quality")){bad=1;for(u32 i=0;i<3;i++)if(same(v,quality_words[i])){o.quality=i;bad=0;}}
        else bad=1;
    }
    if(bad){say("Command line not understood: ",w);window_open();return;}
    start(&o);
}
static int hand_over(const char* line) {
    struct IpcMessage* m=app.call;u32 n=length_of(line)+1;
    if(!app.port||n>PROC_ARGS_MAX)return -1;
    m->size=sizeof(*m);m->timeout_ms=30000;m->capacity=PROC_ARGS_MAX;m->length=n;set(m->port,sizeof(m->port),PORT);
    for(u32 i=0;i<n;i++)m->data[i]=line[i];
    return app.api->ipc_control(IPC_CALL,m,sizeof(*m)+PROC_ARGS_MAX);
}
static void answer_calls(u32 me) {
    if(app.port!=2)return;
    struct IpcMessage* m=app.call;m->size=sizeof(*m);m->timeout_ms=0;m->capacity=PROC_ARGS_MAX;set(m->port,sizeof(m->port),PORT);
    if(app.api->ipc_control(IPC_RECEIVE,m,sizeof(*m)+PROC_ARGS_MAX))return;
    static char line[PROC_ARGS_MAX];u32 n=m->length<sizeof(line)?m->length:sizeof(line)-1;
    int ours=m->uid==me;                /* not for apps with fewer rights, or other people */
    for(u32 i=0;i<n;i++)line[i]=m->data[i];
    line[n]=0;m->length=1;m->data[0]=ours?'1':'0';
    app.api->ipc_control(IPC_REPLY,m,sizeof(*m)+PROC_ARGS_MAX);
    if(ours)command(line);
}

/* ---- input ---- */
static void click(int x,int y) {
    int w=app.canvas.view_w,row=-1,button_y=row_y(ROWS)+6;app.dirty=1;
    if(gui_in_rect(x,y,16,button_y,w-32,30)) {
        if(app.rec)stop();
        else{struct RecordOptions o;settings_save();options_from_settings(&o);start(&o);}
        return;
    }
    if(app.rec)return;
    if(app.saved[0]&&gui_in_rect(x,y,16,button_y+68,120,22)){
        char args[540]="\"";add(args,sizeof(args),app.saved);add(args,sizeof(args),"\"");
        app.api->proc_spawn("/SDOS/GUI/APPS/MEDIAVIEW.BIN",args,1);return;
    }
    if(app.saved[0]&&gui_in_rect(x,y,144,button_y+68,140,22)) {
        char folder[520];set(folder,sizeof(folder),app.saved);u32 n=length_of(folder);while(n>1&&folder[n-1]!='/')n--;
        folder[n>1?n-1:1]=0;app.api->proc_spawn("/SDOS/GUI/APPS/FILES.BIN",folder,1);return;
    }
    for(int i=0;i<ROWS;i++)if(gui_in_rect(x,y,168,row_y(i),w-184,22))row=i;
    if(row!=ROW_FOLDER&&app.typing){app.typing=0;settings_save();}
    if(row<0)return;
    if(row==ROW_SIZE)app.set.half^=1;
    if(row==ROW_SPEED)app.set.speed=(app.set.speed+1)%(sizeof(speeds)/sizeof(speeds[0]));
    if(row==ROW_QUALITY)app.set.quality=(app.set.quality+1)%3;
    if(row==ROW_SOUND)app.set.sound^=1;
    if(row==ROW_HIDE)app.set.hide^=1;
    if(row==ROW_FOLDER){app.typing=1;return;}
    settings_save();
}
static void leave_window(void){if(app.rec)window_close();else app.quit=1;}
static void key(char k) {
    if(!k)return;
    app.dirty=1;u32 n=length_of(app.set.folder);
    if(app.typing) {
        if(k=='\r'||k=='\n'||k==27){app.typing=0;settings_save();}
        else if(k=='\b'){if(n)app.set.folder[n-1]=0;}
        else if((u8)k>=32&&(u8)k<127&&k!='"'&&n+1<FOLDER_MAX){app.set.folder[n]=k;app.set.folder[n+1]=0;}
        return;
    }
    if(k==27||k=='q'||k=='Q')leave_window();
    else if(k=='r'||k=='R'||k=='\r'||k=='\n')click(20,row_y(ROWS)+10);
}
static void window_input(void) {
    struct GuiMouseInput m;
    for(int i=0;i<16&&app.window&&!app.quit;i++){char k=app.api->read_char_nonblock();if(!k)break;key(k);}
    if(!app.window||app.quit||gui_mouse_sample(&app.canvas,app.api,app.buttons,&m))return;
    app.buttons=m.buttons;
    if(!m.left_pressed)return;
    if(gui_window_hit_close(m.view_x,m.view_y,0,0,app.canvas.view_w))leave_window();
    else click(m.view_x,m.view_y);
}
static void tray_input(void) {
    struct TrayEvent e={.id=app.tray};
    if(!app.tray||app.api->desktop_control(TRAY_EVENT,&e,sizeof(e))!=1)return;
    if(e.type==TRAY_CLOSE){app.popup_open=0;return;}
    if(e.type==TRAY_CLICK&&gui_in_rect(e.x,e.y,12,60,126,30)){stop();return;}
    if(e.type==TRAY_CLICK&&gui_in_rect(e.x,e.y,150,60,126,30))window_open();
    app.popup_open=1;popup_draw();
}
void app_main(const struct KernelApi* a) {
    const char* line=a->get_command_line?a->get_command_line():"";if(!line)line="";
    if(!a->desktop_control||!a->desktop_start||!a->window_surface||!a->uptime_ms||!a->fs_append_file||!a->proc_spawn) {
        a->print("The screen recorder needs the desktop.\n");return;
    }
    app.api=a;struct UserInfo user={0};if(a->user_control)a->user_control(USER_CURRENT,0,&user,sizeof(user));
    app.call=a->mem_alloc(sizeof(*app.call)+PROC_ARGS_MAX);
    if(app.call&&a->ipc_control) {
        for(u32 i=0;i<sizeof(*app.call);i++)((u8*)app.call)[i]=0;
        /* Only without a port nobody records: one that is busy must not get a second one beside it. */
        app.port=1;if(hand_over(line)!=IPC_NO_PORT&&length_of(line)<PROC_ARGS_MAX){a->mem_free(app.call);return;}
        app.call->size=sizeof(*app.call);app.call->capacity=PROC_ARGS_MAX;set(app.call->port,sizeof(app.call->port),PORT);
        if(!a->ipc_control(IPC_OPEN,app.call,sizeof(*app.call)+PROC_ARGS_MAX))app.port=2;
    }
    u32 began=a->uptime_ms();int rc;
    do{rc=a->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(a);}while(rc>0&&a->uptime_ms()-began<5000U);
    if(rc){a->print("The screen recorder needs the desktop. Type GUI to start it.\n");if(app.call)a->mem_free(app.call);return;}
    a->desktop_control(DESK_DETACH_CONSOLE,0,0);
    settings_load();command(line);
    while(!app.quit&&(app.window||app.rec)&&a->desktop_start(DESKTOP_STATUS)&&a->desktop_start(DESKTOP_EXIT_PENDING)<=0) {
        int step=1;
        if(app.rec) {
            step=record_step(app.rec);if(step>=0)record_info(app.rec,&app.info);
            if(app.info.seconds!=app.shown){app.shown=app.info.seconds;app.dirty=1;tray_show();if(app.popup_open)popup_draw();}
            if(step<=0)stop();
        }
        if(app.window)window_input();
        tray_input();answer_calls(user.uid);
        if(app.window&&app.dirty){app.dirty=0;draw();}
        gui_idle(a);
    }
    if(app.rec){const char* why;record_close(app.rec,&app.info,&why);app.rec=0;}
    tray_hide();window_close();
    if(app.popup)a->mem_free(app.popup);
    if(app.port==2){app.call->size=sizeof(*app.call);set(app.call->port,sizeof(app.call->port),PORT);a->ipc_control(IPC_CLOSE,app.call,sizeof(*app.call)+PROC_ARGS_MAX);}
    if(app.call)a->mem_free(app.call);
    a->desktop_start(DESKTOP_DISCONNECT);
}
