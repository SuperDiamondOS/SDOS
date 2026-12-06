#ifndef SDOS_USB_DEVICE_HOST_H
#define SDOS_USB_DEVICE_HOST_H
#include "types.h"
#define USB_DEVICE_HOST_VERSION 1U
/* Optional native host export. Handles are host-owned and remain pinned.
   Transfers return actual bytes, or a negative error; never assume a short
   transfer filled the requested buffer. open() never resets claimed devices
   or the host controller; it may enumerate otherwise unclaimed root ports. */
struct UsbDeviceInfo {
    u32 handle, location, speed;
    u16 vendor, product;
    u8 interface_number, bulk_in, bulk_out, reserved;
};
struct UsbDeviceHost {
    u32 version, size;
    int (*open)(u16 vendor, u16 product, u32 index, struct UsbDeviceInfo* out);
    int (*control)(u32 handle, u8 type, u8 request, u16 value, u16 index,
                   void* data, u16 bytes);
    int (*bulk)(u32 handle, u8 endpoint, void* data, u32 bytes);
    int (*present)(u32 handle);
    void (*delay_ms)(u32 milliseconds);
};
#endif
