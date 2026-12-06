#ifndef SDOS_USB_HID_HOST_H
#define SDOS_USB_HID_HOST_H
#include "types.h"
#define USB_HID_HOST_VERSION 1
#define USB_HID_DEVICES 8
#define USB_HID_KEYBOARD 1
#define USB_HID_MOUSE 2
#define USB_HID_REMOVED 3
/* Additive private host report kind: buttons, then LE signed 32-bit X and Y.
   The host ABI and KernelApi MouseState layout remain unchanged. */
#define USB_HID_MOUSE_RELATIVE 4
/* xHCI only: caller has completed USB storage selection and confirms that no
   USB disk is selected. init(0) remains attach-only and never changes routing. */
#define USB_HID_XHCI_COLD_START 0xffffffffU
struct UsbHidReport {u32 id,kind,length;u8 data[64];};
struct UsbHidHost {
    u32 version,size;
    int (*init)(u32 mmio);
    int (*next_report)(struct UsbHidReport* report);
    u32 (*clock_us)(void);
};
#endif
