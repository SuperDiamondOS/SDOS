#include "usb_input.h"
#define HOSTS 4
static const struct UsbHidHost* hosts[HOSTS];
static u8 buttons[HOSTS][USB_HID_DEVICES];
static unsigned count;
static int polling;
/* Buttons change at most once between two looks of the program: otherwise a click that is
   shorter than a picture would never be seen. The report with the next change waits. */
static struct UsbHidReport waiting;
static unsigned waiting_host;
static int has_waiting,changed;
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
void usb_input_poll(void) {
    if(polling||(has_waiting&&changed))return;
    polling=1;
    for(unsigned h=has_waiting?waiting_host:0;h<count;h++)for(unsigned guard=0;guard<32;guard++) {
        struct UsbHidReport r;
        if(has_waiting){r=waiting;has_waiting=0;}
        else if(hosts[h]->next_report(&r)<=0)break;
        if(r.id>=USB_HID_DEVICES||r.length>sizeof(r.data))continue;
        int dx=0,dy=0;u8 before=held_all(),own=buttons[h][r.id];
        if(r.kind==USB_HID_REMOVED)buttons[h][r.id]=0;
        else if(r.kind==USB_HID_MOUSE_RELATIVE&&r.length>=9) {
            buttons[h][r.id]=r.data[0]&7U;dx=signed32(r.data+1);dy=signed32(r.data+5);
        }else if(r.kind==USB_HID_MOUSE&&r.length>=3) {
            buttons[h][r.id]=r.data[0]&7U;dx=(signed char)r.data[1];dy=(signed char)r.data[2];
        }else continue;
        u8 held=held_all();
        if(held!=before) {
            if(changed){buttons[h][r.id]=own;waiting=r;waiting_host=h;has_waiting=1;polling=0;return;}
            changed=1;
        }
        mouse_driver_usb_event(dx,dy,held);
    }
    polling=0;
}
