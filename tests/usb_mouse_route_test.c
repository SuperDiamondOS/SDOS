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
static void motion(unsigned id,int x,int y,unsigned buttons);
static u32 now;
static u32 clock_us(void){return now;}
static const struct UsbHidHost host={USB_HID_HOST_VERSION,sizeof(host),init,next,clock_us};
static void keys(unsigned id,unsigned modifiers,unsigned a,unsigned b) {
    struct UsbHidReport* r=&reports[n++];*r=(struct UsbHidReport){.id=id,.kind=USB_HID_KEYBOARD,.length=8};
    r->data[0]=(u8)modifiers;r->data[2]=(u8)a;r->data[3]=(u8)b;
}
/* All that the kernel gets until nothing is left. */
static void expect(const char* bytes,int size) {
    for(int i=0;i<size;i++) {
        u8 status=0,data=0;
        assert(mouse_driver_read_input(&status,&data)==MOUSE_INPUT_KEYBOARD);
        assert(!(status&0xE0U)&&data==(u8)bytes[i]);
    }
    u8 status,data;assert(mouse_driver_read_input(&status,&data)==MOUSE_INPUT_NONE);
    assert(!mouse_driver_input_waiting(1));
}
#define EXPECT(s) expect(s,(int)sizeof(s)-1)
static void keyboard(void) {
    n=read_index=0;
    keys(2,0,4,0);keys(2,0,0,0);EXPECT("\x1e\x9e");                       /* a */
    keys(2,2,0,0);keys(2,2,30,0);keys(2,0,0,0);EXPECT("\x2a\x02\xaa\x82");  /* Shift+1 */
    keys(2,0,82,0);keys(2,0,0,0);EXPECT("\xe0\x48\xe0\xc8");              /* up arrow */
    keys(2,16,72,0);keys(2,0,0,0);EXPECT("\xe0\x1d\xe1\x1d\x45\xe1\x9d\xc5\xe0\x9d");   /* right Ctrl, Pause */
    keys(2,0,4,5);keys(2,0,5,0);keys(2,0,0,0);EXPECT("\x1e\x30\x9e\xb0"); /* two keys, order changes */
    keys(2,0,4,0);keys(2,0,1,1);EXPECT("\x1e");keys(2,0,0,0);EXPECT("\x9e"); /* rollover is no release */
    keys(2,0,200,3);keys(2,0,0,0);EXPECT("");                             /* unknown key */
    n=read_index=0;
    keys(2,0,4,0);EXPECT("\x1e");now+=499999;EXPECT("");now+=1;EXPECT("\x1e");EXPECT("");
    now+=33000;EXPECT("\x1e");keys(2,0,0,0);now+=100000;EXPECT("\x9e");now+=900000;EXPECT("");
    /* Unplugged with a key down. */
    keys(3,1,6,0);EXPECT("\x1d\x2e");reports[n++]=(struct UsbHidReport){.id=3,.kind=USB_HID_REMOVED};EXPECT("\x9d\xae");
    /* Clicks that nobody looks at do not stop the keyboard. */
    n=read_index=0;
    for(int i=0;i<50;i++)motion(1,1,0,(unsigned)i&1U);
    keys(2,0,4,0);keys(2,0,0,0);
    u8 status,data;assert(mouse_driver_read_input(&status,&data)==MOUSE_INPUT_NONE);EXPECT("\x1e\x9e");
    struct MouseState s;for(int i=0;i<40;i++)assert(!mouse_driver_get_state(&s));
    assert(s.buttons==1||s.buttons==0);
    for(int i=0;i<9;i++)assert(!mouse_driver_get_state(&s));
    /* A fast mouse and a slow picture: the click and all of the movement arrive. */
    mouse_driver_set_bounds(16000,16000);
    n=read_index=0;motion(1,-16000,-16000,0);assert(!mouse_driver_get_state(&s)&&!s.buttons&&s.x==0);
    n=read_index=0;motion(1,0,0,1);for(int i=0;i<12;i++)motion(1,2,1,1);
    motion(1,0,0,0);for(int i=0;i<40;i++)motion(1,3,1,0);
    usb_input_poll();usb_input_poll();usb_input_poll();
    assert(!mouse_driver_get_state(&s)&&s.buttons==1&&s.x==24&&s.y==12);
    assert(!mouse_driver_get_state(&s)&&s.buttons==0&&s.x==24+120&&s.y==12+40);
    assert(!mouse_driver_get_state(&s)&&s.buttons==0&&!s.dx&&!s.dy);
    /* Nobody reads for long: nothing stays pressed. */
    for(int i=0;i<40;i++) {
        n=read_index=0;
        for(int j=0;j<4;j++){keys(2,2,(unsigned)(4+j),30);keys(2,0,0,0);}
        usb_input_poll();
    }
    u8 down[128]={0};int bytes=0;
    while(mouse_driver_read_input(&status,&data)==MOUSE_INPUT_KEYBOARD){down[data&127]=!(data&128);bytes++;}
    for(int i=0;i<128;i++)assert(!down[i]);
    assert(bytes>200);
}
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
    keyboard();
    puts("PASS x86 USB keyboard: keys, modifiers, repeat, rollover, removal, full queue");
    puts("PASS x86 USB mouse routing: relative axes, multi-device buttons, removal, bounds, short packets");
}
