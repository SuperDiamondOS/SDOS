#ifndef SDOS_USB_HOST_H
#define SDOS_USB_HOST_H

#include "types.h"

#define USB_HOST_STATUS_NONE 0
#define USB_HOST_STATUS_CONTROLLER 1
#define USB_HOST_STATUS_MASS_STORAGE 2

struct UsbHostPortDebug {
    u32 port;
    u32 speed;
    u32 attempt;
    u32 completion;
    u32 residual;
    u32 event;
    u32 trb_type;
    u32 portsc_before;
    u32 portsc_after;
    u32 request_bytes;
    const char* stage;
};

int usb_host_probe_impl(void);
int usb_host_init_impl(void);
int usb_host_read_sector_impl(u32 lba, void* out_sector);
int usb_host_write_sector_impl(u32 lba, const void* in_sector);
int usb_host_get_status_impl(void);
const char* usb_host_get_name_impl(void);
const char* usb_host_get_error_stage_impl(void);
u32 usb_host_get_debug_impl(u32 index);
const struct UsbHostPortDebug* usb_host_get_port_debug_impl(u32 port);

#endif
