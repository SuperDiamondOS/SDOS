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

/* Root port listing (UsbDeviceHost.ports). */
#define USB_PORT_EMPTY 0U      /* nothing connected */
#define USB_PORT_FREE 1U       /* connected, not used by SDOS */
#define USB_PORT_STORAGE 2U    /* boot/mass-storage disk */
#define USB_PORT_HID 3U        /* keyboard/mouse */
#define USB_PORT_OPEN 4U       /* opened through this transport */
#define USB_PORT_UNSUPPORTED 5U/* low/super speed or enumeration failed */
struct UsbPortInfo {
    u32 host, port, speed, owner, handle;
    u16 vendor, product;
    u8 device_class, interface_class, comm_interface, reserved;
};

struct UsbDeviceHost {
    u32 version, size;
    int (*open)(u16 vendor, u16 product, u32 index, struct UsbDeviceInfo* out);
    int (*control)(u32 handle, u8 type, u8 request, u16 value, u16 index,
                   void* data, u16 bytes);
    int (*bulk)(u32 handle, u8 endpoint, void* data, u32 bytes);
    int (*present)(u32 handle);
    void (*delay_ms)(u32 milliseconds);
    /* Appended (may be null): root port list; returns entries written. */
    int (*ports)(struct UsbPortInfo* out, u32 max);
    /* Opens the vendor-class (FF) or CDC data (0A) interface on a root port.
       info.reserved holds the selected interface class. Returns 1 or <= 0. */
    int (*open_port)(u32 port, struct UsbDeviceInfo* out);
    /* Bulk IN that never stalls the system: waits at most wait_ms (<= 20),
       returns 0 when no data arrived yet (the request stays queued), bytes
       received, or < 0. OUT endpoints behave like bulk(). */
    int (*bulk_poll)(u32 handle, u8 endpoint, void* data, u32 bytes, u32 wait_ms);
    void (*close)(u32 handle);
    /* For the disk driver of the kernel only (DRIVERS/DISK/USBDISK.LIB): opens
       the bulk-only SCSI interface (08/06/50) on a root port. Programs cannot
       reach it through open_port. Returns 1, 0 (no such device there), or -1
       (failed, or busy). A bulk transfer that such a device refuses with a
       STALL returns USB_BULK_STALL; the endpoint is usable again by then. */
    int (*open_storage)(u32 port, struct UsbDeviceInfo* out);
    /* Only looks at the port: 1 something is connected, 0 not, -1 no such port. */
    int (*connected)(u32 port);
};
#define USB_BULK_STALL (-2)
/* Hosts built before the appended calls stop here; check each pointer. */
#define USB_DEVICE_HOST_V1_SIZE __builtin_offsetof(struct UsbDeviceHost, ports)
#endif
