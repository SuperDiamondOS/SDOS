#include <assert.h>
#include <stdio.h>
#include "usb_input.h"
#include "mouse.h"
static struct UsbHidReport reports[64];
static int n,read_index,inits;
void mouse_test_outb(u16 port,u8 value){(void)port;(void)value;}
u8 mouse_test_inb(u16 port){(void)port;return 2;}
static int init(u32 mmio){assert(mmio==0);inits++;return 0;}
static int next(struct UsbHidReport* r){if(read_index==n)return 0;*r=reports[read_index++];return 1;}
static const struct UsbHidHost host={USB_HID_HOST_VERSION,sizeof(host),init,next,0};
static void motion(unsigned id,int x,int y,unsigned buttons) {
    struct UsbHidReport* r=&reports[n++];*r=(struct UsbHidReport){.id=id,.kind=USB_HID_MOUSE_RELATIVE,.length=9};
    r->data[0]=(u8)buttons;
    for(int i=0;i<4;i++){r->data[1+i]=(u8)((u32)x>>(8*i));r->data[5+i]=(u8)((u32)y>>(8*i));}
}
int main(void) {
    usb_input_bind(&host,0);usb_input_bind(&host,0);assert(inits==1);
    mouse_driver_set_bounds(1279,479);
    motion(0,700,60,1);struct MouseState s;
    assert(!mouse_driver_get_state(&s));assert(s.x==860&&s.y==160&&s.buttons==1);
    motion(1,10,-10,2);motion(1,3,4,2);
    assert(!mouse_driver_get_state(&s));assert(s.x==873&&s.y==154&&s.buttons==3);
    assert(s.dx==13&&s.dy==-6);
    reports[n++]=(struct UsbHidReport){.id=0,.kind=USB_HID_REMOVED};
    assert(!mouse_driver_get_state(&s)&&s.buttons==2);
    motion(1,0x7fffffff,-0x7fffffff,0);assert(!mouse_driver_get_state(&s));assert(s.x==1279&&s.y==0&&s.buttons==0);
    reports[n++]=(struct UsbHidReport){.id=0,.kind=USB_HID_MOUSE_RELATIVE,.length=2};
    assert(!mouse_driver_get_state(&s)&&s.x==1279&&s.y==0);
    /* A click that is over before the program looks: pressed, then released, and no movement is lost. */
    assert(!mouse_driver_get_state(&s));
    motion(1,-5,3,0);motion(1,-1,1,1);motion(1,-2,1,1);motion(1,-3,1,0);motion(1,-4,1,0);motion(1,-6,1,1);motion(1,-7,1,1);
    assert(!mouse_driver_init());assert(!mouse_driver_init());
    assert(!mouse_driver_get_state(&s)&&s.buttons==1&&s.dx==-8&&s.dy==5);
    assert(!mouse_driver_get_state(&s)&&s.buttons==0&&s.dx==-7&&s.dy==2);
    assert(!mouse_driver_get_state(&s)&&s.buttons==1&&s.dx==-13&&s.dy==2);
    assert(!mouse_driver_get_state(&s)&&s.buttons==1&&!s.dx&&!s.dy&&s.x==1279-28&&s.y==9);
    puts("PASS x86 USB mouse routing: relative axes, multi-device buttons, removal, bounds, short packets");
}
