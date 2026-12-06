#ifndef SDOS_USB_STACK_H
#define SDOS_USB_STACK_H

#include "types.h"

#define USB_BOOT_MODULE_COUNT 4U

#define USB_HOST_XHCI 0U
#define USB_HOST_EHCI 1U
#define USB_HOST_UHCI 2U
#define USB_HOST_OHCI 3U

struct UsbBootModule {
    void* address;
    usize size;
};

struct UsbBootModules {
    struct UsbBootModule xhci;
    struct UsbBootModule ehci;
    struct UsbBootModule uhci;
    struct UsbBootModule ohci;
    u8 order[USB_BOOT_MODULE_COUNT];
};

int usbstack_init_impl(const struct UsbBootModules* modules);
int usbstack_read_sector_impl(u32 lba, void* out_sector);
int usbstack_write_sector_impl(u32 lba, const void* in_sector);
int usbstack_get_status_impl(void);
const char* usbstack_get_controller_impl(void);
int usbstack_get_last_error_impl(void);
const char* usbstack_get_error_stage_impl(void);
int usbstack_get_attempt_result_impl(u32 index);
const char* usbstack_get_attempt_stage_impl(u32 index);

#endif
