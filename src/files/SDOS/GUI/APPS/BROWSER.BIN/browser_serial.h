/* Web Serial (navigator.serial) for page scripts, over SERIAL.LIB.

   navigator.serial.requestPort() shows a native chooser over the page that
   lists the connected USB serial adapters (optionally filtered by USB vendor/
   product id); only a port the user picks is granted to the page. getPorts()
   returns granted ports that are still connected. Grants and open handles
   belong to the current page and are dropped when its scripts stop
   (navigation, reload, tab close). Reads never block: WEB.JS polls with
   serial-read from the event loop, so port.readable reads are truly async.

   Host ops (numbers in n[]):
     serial-available            -> 1 when SERIAL.LIB is usable
     serial-request  [vid,pid]*  -> token, -1 cancelled, -2 no adapters
     serial-ports                -> "token,vid,pid,name\n" per granted port
     serial-open     [token,baud]-> handle > 0
     serial-write    [handle]+bytes -> bytes written, < 0 device gone
     serial-read     [handle,max]-> ArrayBuffer (maybe empty), or number < 0
     serial-baud     [handle,baud], serial-close [handle] */
#include "serial.h"
#define JS_SERIAL_GRANTS 8U
#define JS_SERIAL_HANDLES 8U
#define JS_SERIAL_PORTS 16
static struct SdosSerial js_serial;
static int js_serial_state; /* 0 untried, 1 bound, -1 unavailable */
static u32 js_serial_grants[JS_SERIAL_GRANTS];
static unsigned js_serial_grant_count;
static int js_serial_handles[JS_SERIAL_HANDLES];
static char js_serial_reply[JS_SERIAL_GRANTS*48U];
static u8 js_serial_data[4096];

static int js_serial_ready(void) {
    if(!js_serial_state)js_serial_state=js_kernel&&!sdos_serial_bind(js_kernel,&js_serial)?1:-1;
    return js_serial_state>0;
}
static void js_serial_reset(void) {
    for(unsigned i=0;i<JS_SERIAL_HANDLES;i++)if(js_serial_handles[i]){
        if(js_serial_state>0)js_serial.close(js_serial_handles[i]);
        js_serial_handles[i]=0;
    }
    js_serial_grant_count=0;
}
static int js_serial_granted(u32 token) {
    for(unsigned i=0;i<js_serial_grant_count;i++)if(js_serial_grants[i]==token)return 1;
    return 0;
}
static int js_serial_handle_slot(int handle) {
    for(unsigned i=0;handle>0&&i<JS_SERIAL_HANDLES;i++)if(js_serial_handles[i]==handle)return (int)i;
    return -1;
}
static void js_serial_hex(char* out,usize size,unsigned value) {
    char digits[5];const char* hex="0123456789abcdef";
    for(int i=3;i>=0;i--){digits[i]=hex[value&15U];value>>=4;}
    digits[4]=0;str_append(out,size,digits);
}
/* Keys for the chooser: 1 up, 2 down, 3 pick, 4 cancel, 0 none. Reads key
   events while the browser holds the keyboard, else plain characters. */
static int js_serial_key(void) {
    if(js_keys) {
        struct KeyboardEvent e;
        while(js_kernel->keyboard_read_event(&e)>0) {
            if(e.type!=SD_KEY_DOWN)continue;
            if(e.scancode==82)return 1;
            if(e.scancode==81)return 2;
            if(e.scancode==40||e.scancode==88||e.scancode==44)return 3;
            if(e.scancode==41)return 4;
        }
        return 0;
    }
    char k=js_kernel->read_char_nonblock?js_kernel->read_char_nonblock():0;
    return k==KEY_UP?1:k==KEY_DOWN?2:(k=='\n'||k=='\r'||k==' ')?3:k==27?4:0;
}
/* Modal chooser drawn over the page: mouse, or Up/Down + Enter, Esc cancels.
   Returns the picked row or -1. */
static int js_serial_choose(const struct SerialPortInfo* ports,int count,const char* site) {
    struct GuiCanvas* c=g_ui_canvas;
    if(!c||!g_ui_wx||!g_ui_wy||!g_ui_ww||!g_ui_wh||count<=0)return -1;
    u32 started=js_kernel->uptime_ms?js_kernel->uptime_ms():0;
    int choice=-2,selected=0,mouse_x=-1,mouse_y=-1,last_x=-1,last_y=-1;
    while(choice==-2) {
        int x=*g_ui_wx+8,y=*g_ui_wy+47+browser_tab_row_height,w=*g_ui_ww-29;
        if(w>440)w=440;
        if(w<160)return -1;
        int h=16+(count+1)*14+4,hover=-1;
        struct GuiMouseInput mouse;
        if(!gui_mouse_sample(c,js_kernel,js_io_buttons,&mouse)) {
            int inside=mouse.view_x>=x&&mouse.view_x<x+w&&mouse.view_y>=y&&mouse.view_y<y+h;
            if(inside&&mouse.view_y>=y+16)hover=(mouse.view_y-y-16)/14;
            mouse_x=mouse.screen_x;mouse_y=mouse.screen_y;
            /* Moving the mouse over a row selects it; keys move from there. */
            if(hover>=0&&hover<=count&&(mouse_x!=last_x||mouse_y!=last_y))selected=hover;
            last_x=mouse_x;last_y=mouse_y;
            int left=(mouse.buttons&MOUSE_BTN_LEFT)!=0,previous=(js_io_buttons&MOUSE_BTN_LEFT)!=0;
            if(left&&!previous) {
                if(gui_window_hit_close(mouse.view_x,mouse.view_y,*g_ui_wx,*g_ui_wy,*g_ui_ww)){js_exit_requested=1;choice=-1;}
                else if(hover>=0&&hover<count)choice=hover;
                else if(hover==count||!inside)choice=-1;
            }
            js_io_buttons=mouse.buttons;
        }
        int key=js_serial_key();
        if(key==1&&selected>0)selected--;
        else if(key==2&&selected<count)selected++;
        else if(key==3&&choice==-2)choice=selected<count?selected:-1;
        else if(key==4&&choice==-2)choice=-1;
        hover=selected;
        usize fit=(usize)(w-8)/8U;
        char title[160]="Serial port for ";str_append(title,sizeof(title),site&&site[0]?site:"this page");
        if(str_len(title)>fit)title[fit]=0;
        gui_clip_rect(c,x,y,w,h);
        gui_fill_rect(c,x,y,w,h,250);
        gui_fill_rect(c,x,y,w,16,25);gui_draw_text(c,x+4,y+4,231,title);
        for(int i=0;i<=count;i++) {
            char row[96]="";
            if(i<count) {
                str_append(row,sizeof(row),ports[i].name[0]?ports[i].name:"USB serial");
                str_append(row,sizeof(row)," on ");js_append_int(row,sizeof(row),(int)ports[i].host);
                str_append(row,sizeof(row),":");js_append_int(row,sizeof(row),(int)ports[i].port);
                str_append(row,sizeof(row),"  (");js_serial_hex(row,sizeof(row),ports[i].vendor);
                str_append(row,sizeof(row),":");js_serial_hex(row,sizeof(row),ports[i].product);str_append(row,sizeof(row),")");
            } else str_copy(row,"Cancel",sizeof(row));
            if(str_len(row)>fit)row[fit]=0;
            int ry=y+16+i*14;
            gui_fill_rect(c,x+2,ry+1,w-4,13,hover==i?153:i<count?255:252);
            gui_draw_text(c,x+6,ry+3,16,row);
        }
        gui_clip_reset(c);
        if(mouse_x>=0)gui_draw_mouse(c,mouse_x,mouse_y);
        gui_present(c);
        if(js_kernel->uptime_ms&&(u32)(js_kernel->uptime_ms()-started)>=120000U)choice=-1;
        if(choice==-2&&js_kernel->yield)js_kernel->yield();
    }
    js_paint_pending|=JS_PAINT_FULL;
    browser_js_alive();
    return choice;
}
static int js_serial_host(struct JsFrame* owner,const char* op,const double* n,usize count,
                          const u8* bytes,usize size,struct WebReply* out) {
    out->kind=1;out->number=-1;
    if(ci_equal(op,"serial-available")){out->number=js_serial_ready();return 0;}
    if(!js_serial_ready())return -1;
    if(ci_equal(op,"serial-request")||ci_equal(op,"serial-ports")) {
        struct SerialPortInfo ports[JS_SERIAL_PORTS],shown[JS_SERIAL_PORTS];
        int found=js_serial.list(ports,JS_SERIAL_PORTS),visible=0;
        if(found<0)found=0;
        if(found>JS_SERIAL_PORTS)found=JS_SERIAL_PORTS;
        if(ci_equal(op,"serial-ports")) {
            js_serial_reply[0]=0;
            for(int i=0;i<found;i++) {
                u32 token=(ports[i].host<<8)|ports[i].port;
                if(ports[i].chip==SERIAL_CHIP_NONE||!js_serial_granted(token))continue;
                js_append_int(js_serial_reply,sizeof(js_serial_reply),(int)token);str_append(js_serial_reply,sizeof(js_serial_reply),",");
                js_append_int(js_serial_reply,sizeof(js_serial_reply),ports[i].vendor);str_append(js_serial_reply,sizeof(js_serial_reply),",");
                js_append_int(js_serial_reply,sizeof(js_serial_reply),ports[i].product);str_append(js_serial_reply,sizeof(js_serial_reply),",");
                str_append(js_serial_reply,sizeof(js_serial_reply),ports[i].name);str_append(js_serial_reply,sizeof(js_serial_reply),"\n");
            }
            out->kind=2;out->data=js_serial_reply;out->length=str_len(js_serial_reply);return 0;
        }
        for(int i=0;i<found;i++) {
            if(ports[i].chip==SERIAL_CHIP_NONE)continue;
            int match=count==0;
            for(usize f=0;f+1<count;f+=2)
                if((n[f]<0||n[f]==ports[i].vendor)&&(n[f+1]<0||n[f+1]==ports[i].product))match=1;
            if(match)shown[visible++]=ports[i];
        }
        if(!visible){out->number=-2;return 0;}
        const char* site=owner?js_frame_document_url(owner):g_url;
        int pick=js_serial_choose(shown,visible,site);
        if(pick<0)return 0;
        u32 token=(shown[pick].host<<8)|shown[pick].port;
        if(!js_serial_granted(token)) {
            if(js_serial_grant_count>=JS_SERIAL_GRANTS)return 0;
            js_serial_grants[js_serial_grant_count++]=token;
        }
        out->number=token;return 0;
    }
    if(ci_equal(op,"serial-open")) {
        if(count!=2||n[0]<1||n[0]>65535||!(n[1]>=50&&n[1]<=12000000))return -1;
        u32 token=(u32)n[0];
        if(!js_serial_granted(token))return -1;
        int slot=js_serial_handle_slot(0);
        for(unsigned i=0;slot<0&&i<JS_SERIAL_HANDLES;i++)if(!js_serial_handles[i])slot=(int)i;
        if(slot<0)return 0;
        int handle=js_serial.open(token>>8,token&255U,(u32)n[1]);
        if(handle>0)js_serial_handles[slot]=handle;
        out->number=handle;return 0;
    }
    int slot=count?js_serial_handle_slot((int)n[0]):-1;
    if(slot<0)return -1;
    int handle=js_serial_handles[slot];
    if(ci_equal(op,"serial-write")){out->number=size?js_serial.write(handle,bytes,(u32)size):0;return 0;}
    if(ci_equal(op,"serial-read")) {
        u32 max=count>1&&n[1]>=1&&n[1]<=sizeof(js_serial_data)?(u32)n[1]:(u32)sizeof(js_serial_data);
        int got=js_serial.read(handle,js_serial_data,max,0);
        if(got<0){out->number=got;return 0;}
        out->kind=3;out->data=js_serial_data;out->length=(usize)got;return 0;
    }
    if(ci_equal(op,"serial-baud")){out->number=count==2&&n[1]>=50?js_serial.set_baud(handle,(u32)n[1]):-1;return 0;}
    if(ci_equal(op,"serial-close")){js_serial.close(handle);js_serial_handles[slot]=0;out->number=0;return 0;}
    return -1;
}
