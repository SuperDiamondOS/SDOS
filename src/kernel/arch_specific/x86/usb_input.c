#include "usb_input.h"
#define HOSTS 4
static const struct UsbHidHost* hosts[HOSTS];
static u8 buttons[HOSTS][USB_HID_DEVICES];
static unsigned count;
static int polling;
/* Buttons change at most once between two looks of the program: otherwise a click that is
   shorter than a picture would never be seen. The report with the next change waits, and all
   mouse reports after it. Keyboard reports pass them: a program that never looks at the mouse
   must not lose the keyboard. */
#define WAITING 32
static struct {struct UsbHidReport report;unsigned host;} waiting[WAITING];
static unsigned waiting_read,waiting_count;
static int changed;

/* Keyboards: boot reports list the keys that are down; the difference to the report before
   becomes Set-1 bytes, so the kernel has one keyboard path for PS/2 and USB. */
#define KEY_BYTES 256
#define REPORT_BYTES 48             /* the most that one report can turn into */
#define REPEAT_FIRST_US 500000U
#define REPEAT_NEXT_US 33000U
static u8 key_bytes[KEY_BYTES];
static unsigned key_read,key_count;
static struct {u8 now[8],sent[8];} keyboards[HOSTS][USB_HID_DEVICES];
static u8 repeat_usage;
static unsigned repeat_host,repeat_id;
static u32 repeat_due;
/* USB usage -> Set-1 code; 0x80 is added for codes that follow an 0xE0 byte. */
static const u8 set1[102]={
    0,0,0,0,0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,
    0x32,0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c,0x02,0x03,
    0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x1c,0x01,0x0e,0x0f,0x39,0x0c,0x0d,0x1a,
    0x1b,0x2b,0x2b,0x27,0x28,0x29,0x33,0x34,0x35,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,0x40,
    0x41,0x42,0x43,0x44,0x57,0x58,0xb7,0x46,0,0xd2,0xc7,0xc9,0xd3,0xcf,0xd1,0xcd,
    0xcb,0xd0,0xc8,0x45,0xb5,0x37,0x4a,0x4e,0x9c,0x4f,0x50,0x51,0x4b,0x4c,0x4d,0x47,
    0x48,0x49,0x52,0x53,0x56,0xdd};
static const u8 set1_modifiers[8]={0x1d,0x2a,0x38,0xdb,0x9d,0x36,0xb8,0xdc};
static void key_byte(u8 byte) {
    if(key_count<KEY_BYTES)key_bytes[(key_read+key_count++)%KEY_BYTES]=byte;
}
static void key_code(u8 code,int up) {
    if(!code)return;
    if(code&0x80U)key_byte(0xe0);
    key_byte((u8)((code&0x7fU)|(up?0x80U:0U)));
}
static void key_usage(u8 usage,int up) {
    static const u8 pause[6]={0xe1,0x1d,0x45,0xe1,0x9d,0xc5};
    if(usage==72){if(!up)for(unsigned i=0;i<6;i++)key_byte(pause[i]);}
    else if(usage<sizeof(set1))key_code(set1[usage],up);
}
static int listed(const u8* keys,u8 usage) {
    for(unsigned i=2;i<8;i++)if(keys[i]==usage)return 1;
    return 0;
}
/* Without room for all bytes the report waits, so that no release is lost. */
static void keyboard_send(unsigned h,unsigned id) {
    u8* now=keyboards[h][id].now;u8* sent=keyboards[h][id].sent;
    if(KEY_BYTES-key_count<REPORT_BYTES)return;
    for(unsigned i=0;i<8;i++)if((now[0]^sent[0])&(1U<<i))key_code(set1_modifiers[i],!(now[0]&(1U<<i)));
    for(unsigned i=2;i<8;i++)if(sent[i]>3&&!listed(now,sent[i])) {
        key_usage(sent[i],1);
        if(repeat_usage==sent[i]&&repeat_host==h&&repeat_id==id)repeat_usage=0;
    }
    for(unsigned i=2;i<8;i++)if(now[i]>3&&!listed(sent,now[i])) {
        key_usage(now[i],0);
        repeat_usage=0;
        if(now[i]!=72&&hosts[h]->clock_us) {
            repeat_usage=now[i];repeat_host=h;repeat_id=id;repeat_due=hosts[h]->clock_us()+REPEAT_FIRST_US;
        }
    }
    for(unsigned i=0;i<8;i++)sent[i]=now[i];
}
static void keyboard_report(unsigned h,const struct UsbHidReport* r) {
    /* Too many keys at once: not a report of all keys up. */
    for(unsigned i=2;i<8;i++)if(r->data[i]>=1&&r->data[i]<=3)return;
    for(unsigned i=0;i<8;i++)keyboards[h][r->id].now[i]=r->data[i];
    keyboard_send(h,r->id);
}
static void keyboards_poll(void) {
    for(unsigned h=0;h<count;h++)for(unsigned id=0;id<USB_HID_DEVICES;id++)
        for(unsigned i=0;i<8;i++)if(keyboards[h][id].now[i]!=keyboards[h][id].sent[i]){keyboard_send(h,id);break;}
    if(!repeat_usage)return;
    u32 time=hosts[repeat_host]->clock_us();
    if((int)(time-repeat_due)<0)return;
    /* Repeats never fill the queue: they stop as soon as nobody reads them. */
    if(!key_count)key_usage(repeat_usage,0);
    repeat_due=time+REPEAT_NEXT_US;
}
int usb_input_key_waiting(void) {return key_count!=0;}
int usb_input_key(u8* out) {
    if(!key_count)return 0;
    *out=key_bytes[key_read];key_read=(key_read+1)%KEY_BYTES;key_count--;return 1;
}
static u8 held_all(void) {
    u8 held=0;for(unsigned i=0;i<count;i++)for(unsigned j=0;j<USB_HID_DEVICES;j++)held|=buttons[i][j];return held;
}
void usb_input_taken(void) {changed=0;}
static int signed32(const u8* p) {
    u32 n=(u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);
    return (int)n;
}
void usb_input_bind(const struct UsbHidHost* h,int allow_controller_start) {
    if(!h||h->version!=USB_HID_HOST_VERSION||h->size<sizeof(*h)||!h->init||!h->next_report)return;
    for(unsigned i=0;i<count;i++)if(hosts[i]==h)return;
    if(count==HOSTS||h->init(allow_controller_start?USB_HID_XHCI_COLD_START:0))return;
    hosts[count++]=h;
}
/* 0: the report changes the buttons a second time and must wait. */
static int mouse_report(unsigned h,const struct UsbHidReport* r,int must) {
    int dx=0,dy=0;u8 before=held_all(),own=buttons[h][r->id];
    if(r->kind==USB_HID_REMOVED)buttons[h][r->id]=0;
    else if(r->kind==USB_HID_MOUSE_RELATIVE&&r->length>=9) {
        buttons[h][r->id]=r->data[0]&7U;dx=signed32(r->data+1);dy=signed32(r->data+5);
    }else if(r->kind==USB_HID_MOUSE&&r->length>=3) {
        buttons[h][r->id]=r->data[0]&7U;dx=(signed char)r->data[1];dy=(signed char)r->data[2];
    }else return 1;
    u8 held=held_all();
    if(held!=before) {
        if(changed&&!must){buttons[h][r->id]=own;return 0;}
        changed=1;
    }
    mouse_driver_usb_event(dx,dy,held);
    return 1;
}
static int waiting_send(int must) {
    if(!mouse_report(waiting[waiting_read].host,&waiting[waiting_read].report,must))return 0;
    waiting_read=(waiting_read+1)%WAITING;waiting_count--;return 1;
}
static void put32(u8* p,u32 n) {for(unsigned i=0;i<4;i++)p[i]=(u8)(n>>(8*i));}
/* Movement with the same buttons becomes one report, so only clicks need places: a mouse
   reports up to 1000 times a second. */
static void waiting_add(unsigned h,const struct UsbHidReport* r) {
    struct UsbHidReport next=*r;
    if(r->kind==USB_HID_MOUSE&&r->length>=3) {
        next.kind=USB_HID_MOUSE_RELATIVE;next.length=9;
        put32(next.data+1,(u32)(int)(signed char)r->data[1]);put32(next.data+5,(u32)(int)(signed char)r->data[2]);
    }
    if(waiting_count) {
        unsigned at=(waiting_read+waiting_count-1)%WAITING;struct UsbHidReport* last=&waiting[at].report;
        if(waiting[at].host==h&&last->id==next.id&&last->kind==USB_HID_MOUSE_RELATIVE&&last->length>=9&&
           next.kind==USB_HID_MOUSE_RELATIVE&&next.length>=9&&!((last->data[0]^next.data[0])&7U)) {
            put32(last->data+1,(u32)signed32(last->data+1)+(u32)signed32(next.data+1));
            put32(last->data+5,(u32)signed32(last->data+5)+(u32)signed32(next.data+5));
            return;
        }
    }
    /* Nobody looks at the mouse: the oldest report makes room. */
    if(waiting_count==WAITING)(void)waiting_send(1);
    unsigned at=(waiting_read+waiting_count++)%WAITING;
    waiting[at].report=next;waiting[at].host=h;
}
void usb_input_poll(void) {
    if(polling)return;
    polling=1;
    while(waiting_count&&waiting_send(0)) {}
    for(unsigned h=0;h<count;h++)for(unsigned guard=0;guard<32;guard++) {
        struct UsbHidReport r;
        if(hosts[h]->next_report(&r)<=0)break;
        if(r.id>=USB_HID_DEVICES||r.length>sizeof(r.data))continue;
        if(r.kind==USB_HID_KEYBOARD) {
            if(r.length>=8)keyboard_report(h,&r);
            continue;
        }
        if(r.kind==USB_HID_REMOVED) {
            for(unsigned i=0;i<8;i++)keyboards[h][r.id].now[i]=0;
            keyboard_send(h,r.id);
        }
        if(!waiting_count&&mouse_report(h,&r,0))continue;
        waiting_add(h,&r);
    }
    keyboards_poll();
    polling=0;
}
