#ifndef SDOS_USB_SERIAL_H
#define SDOS_USB_SERIAL_H
/* USB serial ports for apps (SERIAL.LIB, ring 3).

   Supported adapters on xHCI root ports: FTDI FT232/FT2232/FT4232/FT232H/
   FT-X, Silicon Labs CP210x, WCH CH340/CH341, Prolific PL2303 and any
   CDC-ACM device (Arduino-style boards, USB gadget serial, modems).
   Always 8 data bits, no parity, 1 stop bit, no flow control; DTR/RTS on.

   Usage:
     struct SdosSerial s;
     if (!sdos_serial_bind(api, &s)) {
         struct SerialPortInfo ports[16];
         int n = s.list(ports, 16);
         int h = n > 0 ? s.open(ports[0].host, ports[0].port, 115200) : -1;
         if (h > 0) { s.write(h, "hi\r\n", 4); char b[64]; int got = s.read(h, b, 64, 500); s.close(h); }
     }
   read() waits up to timeout_ms (0 = just check) and yields the CPU while
   waiting; it returns bytes read, 0 on timeout, or < 0 if the device is gone. */
#include "user_api.h"
#include "usb_api.h"

#define SDOS_SERIAL_PATH "/SDOS/LIBS/USB/SERIAL.LIB"
#define SDOS_SERIAL_ABI 1

#define SERIAL_CHIP_NONE 0U
#define SERIAL_CHIP_FTDI 1U
#define SERIAL_CHIP_CP210X 2U
#define SERIAL_CHIP_CH34X 3U
#define SERIAL_CHIP_PL2303 4U
#define SERIAL_CHIP_CDC_ACM 5U

#define SERIAL_ERROR_ARGUMENT (-1)
#define SERIAL_ERROR_UNSUPPORTED (-2)
#define SERIAL_ERROR_OPEN (-3)
#define SERIAL_ERROR_SETUP (-4)
#define SERIAL_ERROR_GONE (-5)
#define SERIAL_ERROR_FULL (-6)

struct SerialPortInfo {
    u32 host, port, speed, owner;   /* owner: USB_PORT_* (usb_api.h) */
    u16 vendor, product;
    u32 chip;                       /* SERIAL_CHIP_*, NONE if not a serial port */
    char name[24];                  /* "FTDI", "CP210x", "CH34x", "PL2303", "CDC-ACM" */
};

struct SdosSerial {
    int (*list)(struct SerialPortInfo* out, int max);
    int (*open)(u32 host, u32 port, u32 baud);
    int (*set_baud)(int handle, u32 baud);
    int (*write)(int handle, const void* data, u32 bytes);
    int (*read)(int handle, void* data, u32 bytes, u32 timeout_ms);
    int (*close)(int handle);
    const char* (*error_text)(int error);
};

#ifndef SDOS_SERIAL_IMPLEMENTATION
static inline int sdos_serial_bind(const struct KernelApi* api, struct SdosSerial* out) {
    if (!api || !out || !api->lib_open || !api->lib_get_export) return -1;
    int handle = api->lib_open(SDOS_SERIAL_PATH);
    if (handle <= 0) return -1;
    int (*abi)(void) = (int (*)(void))api->lib_get_export(handle, "serial_abi");
    int (*init)(const struct KernelApi*) = (int (*)(const struct KernelApi*))api->lib_get_export(handle, "serial_init");
    if (!abi || abi() != SDOS_SERIAL_ABI || !init || init(api)) return -1;
#define SDOS_SERIAL_GET(field, name) if (!(*(void**)&out->field = api->lib_get_export(handle, name))) return -1
    SDOS_SERIAL_GET(list, "serial_list"); SDOS_SERIAL_GET(open, "serial_open");
    SDOS_SERIAL_GET(set_baud, "serial_set_baud"); SDOS_SERIAL_GET(write, "serial_write");
    SDOS_SERIAL_GET(read, "serial_read"); SDOS_SERIAL_GET(close, "serial_close");
    SDOS_SERIAL_GET(error_text, "serial_error_text");
#undef SDOS_SERIAL_GET
    return 0;
}
#endif
#endif
