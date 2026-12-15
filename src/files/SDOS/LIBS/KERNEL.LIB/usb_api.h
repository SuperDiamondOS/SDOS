#ifndef SDOS_USB_API_H
#define SDOS_USB_API_H
/* KernelApi.usb_control(operation, request, size): raw access to USB devices
   on xHCI root ports that SDOS itself does not use (not the boot disk, not a
   keyboard/mouse). Opened devices belong to the opening process and are
   closed when it exits. USB serial adapters are driven by
   /SDOS/LIBS/USB/SERIAL.LIB on top of this; most apps should use that. */

#ifndef SDOS_USB_DEVICE_HOST_H
/* Same layout as DRIVERS/USB/USBSTACK.LIB/usb_device_host.h. */
struct UsbDeviceInfo {
    u32 handle, location, speed;
    u16 vendor, product;
    u8 interface_number, bulk_in, bulk_out, reserved; /* reserved: interface class */
};
#define USB_PORT_EMPTY 0U
#define USB_PORT_FREE 1U
#define USB_PORT_STORAGE 2U
#define USB_PORT_HID 3U
#define USB_PORT_OPEN 4U
#define USB_PORT_UNSUPPORTED 5U
struct UsbPortInfo {
    u32 host, port, speed, owner, handle;
    u16 vendor, product;
    u8 device_class, interface_class, comm_interface, reserved;
};
#endif

#define USB_OP_PORTS 1U     /* struct UsbPortsRequest: returns entries */
#define USB_OP_OPEN 2U      /* struct UsbOpenRequest: returns 0 */
#define USB_OP_CONTROL 3U   /* struct UsbControlRequest: returns bytes */
#define USB_OP_BULK 4U      /* struct UsbBulkRequest: returns bytes, 0 = no data yet */
#define USB_OP_CLOSE 5U     /* struct UsbCloseRequest */

/* Port speeds (UsbPortInfo.speed, UsbDeviceInfo.speed): xHCI PORTSC codes. */
#define USB_SPEED_FULL 1U
#define USB_SPEED_LOW 2U
#define USB_SPEED_HIGH 3U
#define USB_SPEED_SUPER 4U

struct UsbPortsRequest { struct UsbPortInfo* ports; u32 max; };
struct UsbOpenRequest { u32 host, port; struct UsbDeviceInfo info; };
struct UsbControlRequest {
    u32 handle;            /* UsbOpenRequest.info.handle */
    u8 type, request; u16 value, index, length;
    void* data;            /* length bytes, at most 4096 */
};
struct UsbBulkRequest {
    u32 handle;
    u32 endpoint;          /* info.bulk_in or info.bulk_out */
    u32 length;            /* at most 4096 */
    u32 wait_ms;           /* IN only: waits at most this long (<= 20) */
    void* data;
};
struct UsbCloseRequest { u32 handle; };
#endif
