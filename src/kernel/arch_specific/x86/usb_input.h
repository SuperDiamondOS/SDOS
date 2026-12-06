#ifndef SDOS_USB_INPUT_H
#define SDOS_USB_INPUT_H
#include "usb_hid_host.h"
void usb_input_bind(const struct UsbHidHost* host, int allow_controller_start);
void usb_input_poll(void);
void mouse_driver_usb_event(int dx,int dy,u8 buttons);
#endif
