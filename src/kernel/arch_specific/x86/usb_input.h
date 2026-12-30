#ifndef SDOS_USB_INPUT_H
#define SDOS_USB_INPUT_H
#include "usb_hid_host.h"
void usb_input_bind(const struct UsbHidHost* host, int allow_controller_start);
void usb_input_poll(void);
/* Next Set-1 byte of the USB keyboards, as a PS/2 keyboard would send it; 0: none. */
int usb_input_key(u8* out);
int usb_input_key_waiting(void);
void usb_input_taken(void);     /* the program has seen the buttons as they are */
void mouse_driver_usb_event(int dx,int dy,u8 buttons);
#endif
