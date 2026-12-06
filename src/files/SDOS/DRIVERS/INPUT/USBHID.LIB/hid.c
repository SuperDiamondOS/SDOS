#include "user_api.h"
#include "usb_hid_host.h"

static const struct UsbHidHost* host;
static u8 keys[USB_HID_DEVICES][256],held[SD_KEY_COUNT],buttons[USB_HID_DEVICES];
static char chars[128];
static struct KeyboardEvent events[128];
static struct MouseState mice[64],mouse={320,240,0,0,0};
static unsigned char_read,char_write,event_read,event_write,mouse_read,mouse_write;
static int captured,caps,inside,max_x=639,max_y=479;
static unsigned repeating;static u32 repeat_due;
static unsigned modifiers(void) {
    return (held[225]?1U:0U)|(held[229]?2U:0U)|(held[224]?64U:0U)|(held[228]?128U:0U)|
           (held[226]?256U:0U)|(held[230]?512U:0U)|(held[227]?1024U:0U)|(held[231]?2048U:0U)|(caps?8192U:0U);
}
static char translate(unsigned scan) {
    int shift=held[225]||held[229];
    if(scan>=4&&scan<=29) {
        char c=(char)('a'+scan-4);
        if(held[224]||held[228])return (char)(c-'a'+1);
        return shift!=caps?(char)(c-32):c;
    }
    if(scan>=30&&scan<=39) {
        static const char normal[]="1234567890",shifted[]="!@#$%^&*()";
        return (shift?shifted:normal)[scan-30];
    }
    if(scan>=40&&scan<=56) {
        static const char normal[]="\n\033\b\t -=[]\\#;'`,./";
        static const char shifted[]="\n\033\b\t _+{}|~:\"~<>?";
        return (shift?shifted:normal)[scan-40];
    }
    if(scan==82)return 1;if(scan==81)return 2;if(scan==80)return 3;if(scan==79)return 4;
    if(scan==76)return 127;
    if(scan>=84&&scan<=88)return "/*-+\n"[scan-84];
    if(scan>=89&&scan<=97)return (char)('1'+scan-89);
    if(scan==98)return '0';if(scan==99)return '.';
    return 0;
}
static void key_event(unsigned scan,int down,int repeat) {
    char c=down?translate(scan):0;
    if(captured) {
        if(event_write-event_read==128)event_read++;
        unsigned text=(u8)c;if(scan>=74&&scan<=82)text=0;if(text=='\n')text='\r';
        events[event_write++%128]=(struct KeyboardEvent){down?SD_KEY_DOWN:SD_KEY_UP,scan,(unsigned)sd_keycode((int)scan),modifiers(),(unsigned)repeat,text};
    } else if(c) {
        if(char_write-char_read==128)char_read++;
        chars[char_write++%128]=c;
    }
}
static void update_keys(unsigned id,const u8 next[256]) {
    u8 was[256];for(unsigned i=0;i<256;i++){was[i]=held[i];keys[id][i]=next[i];}
    for(unsigned i=0;i<256;i++) {
        held[i]=0;for(unsigned d=0;d<USB_HID_DEVICES;d++)held[i]|=keys[d][i];
    }
    if(!was[57]&&held[57])caps=!caps;
    for(unsigned i=4;i<256;i++)if(was[i]!=held[i]) {
        key_event(i,held[i],0);
        if(held[i]&&i<224&&translate(i)){repeating=i;repeat_due=host->clock_us()+500000;}
        if(!held[i]&&repeating==i)repeating=0;
    }
}
static int clamp(int n,int max){return n<0?0:n>max?max:n;}
static void update_mouse(unsigned id,u8 b,int dx,int dy) {
    buttons[id]=b;u8 all=0;for(unsigned i=0;i<USB_HID_DEVICES;i++)all|=buttons[i];
    struct MouseState next={clamp(mouse.x+dx,max_x),clamp(mouse.y+dy,max_y),0,0,all};
    next.dx=next.x-mouse.x;next.dy=next.y-mouse.y;
    if(next.dx||next.dy||next.buttons!=mouse.buttons) {
        if(mouse_write-mouse_read==64)mouse_read++;
        mice[mouse_write++%64]=next;mouse=next;
    }
}
static int relative_axis(const u8* p) {
    return (int)((u32)p[0]|(u32)p[1]<<8|(u32)p[2]<<16|(u32)p[3]<<24);
}
static void poll(void) {
    if(!host||inside)return;inside=1;
    for(unsigned count=0;count<32;count++) {
        struct UsbHidReport r;
        if(host->next_report(&r)<=0)break;
        if(r.id>=USB_HID_DEVICES||r.length>64)continue;
        if(r.kind==USB_HID_KEYBOARD&&r.length>=8) {
            u8 next[256]={0};int rollover=0;
            for(unsigned i=2;i<8;i++)if(r.data[i]>=1&&r.data[i]<=3)rollover=1;
            /* ErrorRollOver is not an all-keys-up report. */
            if(rollover)continue;
            for(unsigned i=0;i<8;i++)next[224+i]=(r.data[0]>>i)&1;
            for(unsigned i=2;i<8;i++)if(r.data[i]>3)next[r.data[i]]=1;
            update_keys(r.id,next);
        } else if(r.kind==USB_HID_MOUSE&&r.length>=3) {
            update_mouse(r.id,r.data[0]&7,(signed char)r.data[1],(signed char)r.data[2]);
        } else if(r.kind==USB_HID_MOUSE_RELATIVE&&r.length==9) {
            int dx=relative_axis(r.data+1),dy=relative_axis(r.data+5);
            /* The parser accepts up to 16-bit fields. Bound untrusted hosts too. */
            if(dx>=-65535&&dx<=65535&&dy>=-65535&&dy<=65535)
                update_mouse(r.id,r.data[0],dx,dy);
        } else if(r.kind==USB_HID_REMOVED) {
            u8 empty[256]={0};update_keys(r.id,empty);update_mouse(r.id,0,0,0);
        }
    }
    u32 now=host->clock_us();
    if(repeating&&(int)(now-repeat_due)>=0) {key_event(repeating,1,1);repeat_due=now+50000;}
    inside=0;
}
int input_bind_usb(const struct UsbHidHost* api) {
    if(!api||api->version!=USB_HID_HOST_VERSION||api->size<sizeof(*api)||!api->init||!api->next_report||!api->clock_us)return -1;
    host=api;return 0;
}
int input_init(u32 mmio){return host?host->init(mmio):-1;}
char input_read_char(void){poll();return char_read==char_write?0:chars[char_read++%128];}
int input_mouse_state(struct MouseState* out) {
    if(!out)return -1;poll();if(mouse_read!=mouse_write)*out=mice[mouse_read++%64];
    else{*out=mouse;out->dx=out->dy=0;}return 0;
}
void input_set_bounds(int x,int y) {
    if(x<1||y<1||x>16383||y>16383)return;
    max_x=x;max_y=y;mouse.x=clamp(mouse.x,x);mouse.y=clamp(mouse.y,y);mouse_read=mouse_write;
}
int input_capture(int enabled){poll();captured=enabled!=0;char_read=char_write;event_read=event_write;return 0;}
int input_read_event(struct KeyboardEvent* out) {
    if(!out||!captured)return -1;poll();if(event_read==event_write)return 0;*out=events[event_read++%128];return 1;
}
int input_get_state(u8* out,usize size,u32* mods) {
    if(!out||size<SD_KEY_COUNT||!captured)return -1;poll();
    for(usize i=0;i<SD_KEY_COUNT;i++)out[i]=held[i];if(mods)*mods=modifiers();return 0;
}
