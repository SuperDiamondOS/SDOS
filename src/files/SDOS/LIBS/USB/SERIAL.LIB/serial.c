/* SERIAL.LIB: USB serial adapters over KernelApi.usb_control (usb_api.h).
   Chip setup follows the published protocols used by the Linux drivers
   (ftdi_sio, cp210x, ch341, pl2303, cdc-acm). */
#define SDOS_SERIAL_IMPLEMENTATION
#include "serial.h"

#define SERIAL_PORTS 8
#define SERIAL_RX 4096U
struct SerialPort {
    int used;
    u32 usb, chip, packet, multi_port, comm_interface;
    struct UsbDeviceInfo info;
    u8 rx[SERIAL_RX];
    u32 rx_head, rx_tail;
};
static const struct KernelApi* g_api;
static struct SerialPort g_ports[SERIAL_PORTS];
static u8 g_packet[4096];

int serial_close(int handle);
int serial_abi(void) {return SDOS_SERIAL_ABI;}
int serial_init(const struct KernelApi* api) {
    if (!api || !api->usb_control) return -1;
    g_api = api;
    return 0;
}

static void copy_name(char* out, const char* text) {
    unsigned i = 0;
    while (text[i] && i + 1 < 24) { out[i] = text[i]; i++; }
    out[i] = 0;
}
static u32 chip_for(u16 vendor, u16 product, u8 interface_class) {
    if (vendor == 0x0403 && (product == 0x6001 || product == 0x6010 || product == 0x6011 ||
                             product == 0x6014 || product == 0x6015)) return SERIAL_CHIP_FTDI;
    if (vendor == 0x10c4 && (product == 0xea60 || product == 0xea70 || product == 0xea71 ||
                             product == 0xea63 || product == 0xea7a || product == 0xea7b)) return SERIAL_CHIP_CP210X;
    if (vendor == 0x1a86 && (product == 0x7523 || product == 0x5523 || product == 0x7522)) return SERIAL_CHIP_CH34X;
    if (vendor == 0x067b && (product == 0x2303 || product == 0x23a3 || product == 0x23b3 ||
                             product == 0x23c3 || product == 0x23d3 || product == 0x23e3 ||
                             product == 0x23f3)) return SERIAL_CHIP_PL2303;
    if (interface_class == 0x0a) return SERIAL_CHIP_CDC_ACM;
    return SERIAL_CHIP_NONE;
}
static const char* chip_name(u32 chip) {
    switch (chip) {
    case SERIAL_CHIP_FTDI: return "FTDI";
    case SERIAL_CHIP_CP210X: return "CP210x";
    case SERIAL_CHIP_CH34X: return "CH34x";
    case SERIAL_CHIP_PL2303: return "PL2303";
    case SERIAL_CHIP_CDC_ACM: return "CDC-ACM";
    default: return "";
    }
}
const char* serial_error_text(int error) {
    switch (error) {
    case SERIAL_ERROR_ARGUMENT: return "invalid argument";
    case SERIAL_ERROR_UNSUPPORTED: return "not a supported USB serial adapter";
    case SERIAL_ERROR_OPEN: return "the USB device could not be opened";
    case SERIAL_ERROR_SETUP: return "the adapter rejected its configuration";
    case SERIAL_ERROR_GONE: return "the device was unplugged or stopped responding";
    case SERIAL_ERROR_FULL: return "too many open serial ports";
    default: return error < 0 ? "USB error" : "ok";
    }
}

int serial_list(struct SerialPortInfo* out, int max) {
    static struct UsbPortInfo ports[64];
    if (!g_api || !out || max <= 0) return SERIAL_ERROR_ARGUMENT;
    struct UsbPortsRequest request = {ports, 64};
    int n = g_api->usb_control(USB_OP_PORTS, &request, sizeof(request));
    int count = 0;
    for (int i = 0; i < n && count < max; i++) {
        struct UsbPortInfo* p = &ports[i];
        if (p->owner != USB_PORT_FREE && p->owner != USB_PORT_OPEN) continue;
        u32 chip = chip_for(p->vendor, p->product, p->interface_class);
        if (!chip) continue;
        struct SerialPortInfo* s = &out[count++];
        s->host = p->host; s->port = p->port; s->speed = p->speed; s->owner = p->owner;
        s->vendor = p->vendor; s->product = p->product; s->chip = chip;
        copy_name(s->name, chip_name(chip));
    }
    return count;
}

static struct SerialPort* port_of(int handle) {
    if (handle < 1 || handle > SERIAL_PORTS || !g_ports[handle - 1].used) return 0;
    return &g_ports[handle - 1];
}
static int control(struct SerialPort* p, u8 type, u8 request, u16 value, u16 index, void* data, u16 length) {
    struct UsbControlRequest r = {p->usb, type, request, value, index, length, data};
    return g_api->usb_control(USB_OP_CONTROL, &r, sizeof(r));
}
static int vendor_out(struct SerialPort* p, u8 request, u16 value, u16 index) {
    return control(p, 0x40, request, value, index, 0, 0) < 0 ? -1 : 0;
}
static int vendor_in(struct SerialPort* p, u8 request, u16 value, u16 index, u16 length) {
    u8 scratch[8];
    return control(p, 0xc0, request, value, index, scratch, length) < 0 ? -1 : 0;
}
static int cdc_line_coding(struct SerialPort* p, u16 interface, u32 baud) {
    u8 coding[7] = {(u8)baud, (u8)(baud >> 8), (u8)(baud >> 16), (u8)(baud >> 24), 0, 0, 8};
    if (control(p, 0x21, 0x20, 0, interface, coding, 7) < 0) return -1;
    return control(p, 0x21, 0x22, 3, interface, 0, 0) < 0 ? -1 : 0;  /* DTR | RTS */
}

/* ---- FTDI ---- */
static u16 ftdi_index(struct SerialPort* p) {return p->multi_port ? (u16)(p->info.interface_number + 1) : 0;}
static int ftdi_baud(struct SerialPort* p, u32 baud) {
    static const u8 fraction[8] = {0, 3, 2, 4, 1, 5, 6, 7};
    if (!baud || baud > 3000000U) return -1;
    u32 eighths = (48000000U * 4U + baud / 2U) / baud;   /* 3 MHz base, 1/8 steps */
    u32 divisor = (eighths >> 3) | ((u32)fraction[eighths & 7U] << 14);
    if (divisor == 1) divisor = 0;              /* 3 Mbaud */
    else if (divisor == 0x4001) divisor = 1;    /* 2 Mbaud */
    u16 value = (u16)divisor, index = (u16)(divisor >> 16);
    if (p->multi_port) index = (u16)(((divisor >> 8) & 0xff00U) | ftdi_index(p));
    return vendor_out(p, 0x03, value, index);
}
static int ftdi_setup(struct SerialPort* p, u32 baud) {
    u16 index = ftdi_index(p);
    if (vendor_out(p, 0x00, 0, index)) return -1;           /* reset */
    if (ftdi_baud(p, baud)) return -1;
    if (vendor_out(p, 0x04, 0x0008, index)) return -1;      /* 8N1 */
    if (vendor_out(p, 0x02, 0, index)) return -1;           /* no flow control */
    (void)vendor_out(p, 0x09, 16, index);                   /* 16 ms latency */
    return vendor_out(p, 0x01, 0x0303, index);              /* DTR | RTS on */
}

/* ---- CP210x ---- */
static int cp210x_baud(struct SerialPort* p, u32 baud) {
    u8 rate[4] = {(u8)baud, (u8)(baud >> 8), (u8)(baud >> 16), (u8)(baud >> 24)};
    return control(p, 0x41, 0x1e, 0, p->info.interface_number, rate, 4) < 0 ? -1 : 0;
}
static int cp210x_setup(struct SerialPort* p, u32 baud) {
    u16 iface = p->info.interface_number;
    if (control(p, 0x41, 0x00, 1, iface, 0, 0) < 0) return -1;       /* IFC_ENABLE */
    if (cp210x_baud(p, baud)) return -1;
    if (control(p, 0x41, 0x03, 0x0800, iface, 0, 0) < 0) return -1;  /* 8N1 */
    return control(p, 0x41, 0x07, 0x0303, iface, 0, 0) < 0 ? -1 : 0; /* DTR | RTS */
}

/* ---- CH340/CH341 ---- */
static int ch34x_baud(struct SerialPort* p, u32 baud) {
    if (!baud) return -1;
    u32 factor = 1532620800U / baud, divisor = 3;
    while (factor > 0xfff0U && divisor) { factor >>= 3; divisor--; }
    if (factor > 0xfff0U) return -1;
    factor = 0x10000U - factor;
    if (vendor_out(p, 0x9a, 0x1312, (u16)((factor & 0xff00U) | divisor))) return -1;
    return vendor_out(p, 0x9a, 0x0f2c, (u16)(factor & 0xffU));
}
static int ch34x_setup(struct SerialPort* p, u32 baud) {
    (void)vendor_in(p, 0x5f, 0, 0, 2);                       /* version */
    if (vendor_out(p, 0xa1, 0, 0)) return -1;                /* serial init */
    if (ch34x_baud(p, baud)) return -1;
    (void)vendor_in(p, 0x95, 0x2518, 0, 2);
    if (vendor_out(p, 0x9a, 0x2518, 0x00c3)) return -1;      /* RX/TX on, 8N1 */
    (void)vendor_in(p, 0x95, 0x0706, 0, 2);
    if (vendor_out(p, 0xa1, 0x501f, 0xd90a)) return -1;
    if (ch34x_baud(p, baud)) return -1;
    return vendor_out(p, 0xa4, (u16)~0x60U, 0);              /* DTR | RTS (active low) */
}

/* ---- PL2303 ---- */
static int pl2303_setup(struct SerialPort* p, u32 baud) {
    static const u16 reads[] = {0x8484, 0, 0x8484, 0x8383, 0x8484, 0, 0x8484, 0x8383};
    static const u16 writes[] = {0, 0x0404, 0, 0, 0, 0x0404, 0, 0};
    static const u16 write_values[] = {0, 0, 0, 0, 0, 1, 0, 0};
    for (unsigned i = 0; i < 8; i++) {
        if (writes[i]) { if (control(p, 0x40, 1, writes[i], write_values[i], 0, 0) < 0) return -1; }
        else { u8 b[1]; if (control(p, 0xc0, 1, reads[i], 0, b, 1) < 0) return -1; }
    }
    if (control(p, 0x40, 1, 0, 1, 0, 0) < 0) return -1;
    if (control(p, 0x40, 1, 1, 0, 0, 0) < 0) return -1;
    if (control(p, 0x40, 1, 2, p->info.speed == USB_SPEED_HIGH ? 0x44 : 0x24, 0, 0) < 0) return -1;
    return cdc_line_coding(p, 0, baud);
}

static int setup(struct SerialPort* p, u32 baud) {
    switch (p->chip) {
    case SERIAL_CHIP_FTDI: return ftdi_setup(p, baud);
    case SERIAL_CHIP_CP210X: return cp210x_setup(p, baud);
    case SERIAL_CHIP_CH34X: return ch34x_setup(p, baud);
    case SERIAL_CHIP_PL2303: return pl2303_setup(p, baud);
    case SERIAL_CHIP_CDC_ACM: return cdc_line_coding(p, (u16)p->comm_interface, baud);
    default: return -1;
    }
}

int serial_open(u32 host, u32 port, u32 baud) {
    if (!g_api || !baud) return SERIAL_ERROR_ARGUMENT;
    int slot = -1;
    for (int i = 0; i < SERIAL_PORTS; i++) if (!g_ports[i].used) { slot = i; break; }
    if (slot < 0) return SERIAL_ERROR_FULL;
    struct UsbOpenRequest request = {host, port, {0}};
    if (g_api->usb_control(USB_OP_OPEN, &request, sizeof(request))) return SERIAL_ERROR_OPEN;
    struct SerialPort* p = &g_ports[slot];
    for (unsigned i = 0; i < sizeof(*p); i++) ((u8*)p)[i] = 0;
    p->info = request.info; p->usb = request.info.handle;
    p->chip = chip_for(p->info.vendor, p->info.product, p->info.reserved);
    p->packet = p->info.speed == USB_SPEED_HIGH ? 512U : 64U;
    p->multi_port = p->chip == SERIAL_CHIP_FTDI && (p->info.product == 0x6010 || p->info.product == 0x6011);
    p->used = 1;
    /* CDC-ACM line settings go to the communication interface. */
    p->comm_interface = p->info.interface_number ? p->info.interface_number - 1U : 0;
    {
        static struct UsbPortInfo ports[64];
        struct UsbPortsRequest list = {ports, 64};
        int n = g_api->usb_control(USB_OP_PORTS, &list, sizeof(list));
        for (int i = 0; i < n; i++)
            if (ports[i].host == host && ports[i].port == port && ports[i].comm_interface != 0xff)
                p->comm_interface = ports[i].comm_interface;
    }
    if (!p->chip) { serial_close(slot + 1); return SERIAL_ERROR_UNSUPPORTED; }
    if (setup(p, baud)) { serial_close(slot + 1); return SERIAL_ERROR_SETUP; }
    return slot + 1;
}
int serial_set_baud(int handle, u32 baud) {
    struct SerialPort* p = port_of(handle);
    if (!p || !baud) return SERIAL_ERROR_ARGUMENT;
    int rc;
    switch (p->chip) {
    case SERIAL_CHIP_FTDI: rc = ftdi_baud(p, baud); break;
    case SERIAL_CHIP_CP210X: rc = cp210x_baud(p, baud); break;
    case SERIAL_CHIP_CH34X: rc = ch34x_baud(p, baud); break;
    default: rc = setup(p, baud); break;
    }
    return rc ? SERIAL_ERROR_SETUP : 0;
}
int serial_write(int handle, const void* data, u32 bytes) {
    struct SerialPort* p = port_of(handle);
    if (!p || (!data && bytes)) return SERIAL_ERROR_ARGUMENT;
    u32 done = 0;
    while (done < bytes) {
        u32 n = bytes - done > 4096U ? 4096U : bytes - done;
        struct UsbBulkRequest r = {p->usb, p->info.bulk_out, n, 0, (void*)((const u8*)data + done)};
        int rc = g_api->usb_control(USB_OP_BULK, &r, sizeof(r));
        if (rc < 0) return done ? (int)done : SERIAL_ERROR_GONE;
        done += (u32)rc;
        if (!rc) break;
    }
    return (int)done;
}
/* One IN poll; FTDI prefixes every max-size packet with 2 modem status bytes. */
static int fill(struct SerialPort* p, u32 wait_ms) {
    struct UsbBulkRequest r = {p->usb, p->info.bulk_in, sizeof(g_packet), wait_ms, g_packet};
    int rc = g_api->usb_control(USB_OP_BULK, &r, sizeof(r));
    if (rc <= 0) return rc < 0 ? SERIAL_ERROR_GONE : 0;
    u32 added = 0;
    for (u32 at = 0; at < (u32)rc;) {
        u32 chunk = (u32)rc - at;
        u32 start = 0;
        if (p->chip == SERIAL_CHIP_FTDI) { if (chunk > p->packet) chunk = p->packet; start = 2; }
        for (u32 i = start; i < chunk; i++) {
            if (p->rx_head - p->rx_tail >= SERIAL_RX) p->rx_tail++;   /* drop oldest */
            p->rx[p->rx_head++ % SERIAL_RX] = g_packet[at + i];
            added++;
        }
        at += chunk;
    }
    return (int)added;
}
int serial_read(int handle, void* data, u32 bytes, u32 timeout_ms) {
    struct SerialPort* p = port_of(handle);
    if (!p || !data || !bytes) return SERIAL_ERROR_ARGUMENT;
    u32 start = g_api->uptime_ms ? g_api->uptime_ms() : 0;
    while (p->rx_head == p->rx_tail) {
        u32 elapsed = g_api->uptime_ms ? g_api->uptime_ms() - start : timeout_ms;
        u32 left = elapsed < timeout_ms ? timeout_ms - elapsed : 0;
        int rc = fill(p, left > 10U ? 10U : left);
        if (rc < 0) return rc;
        if (p->rx_head != p->rx_tail || !left) break;
        if (g_api->yield) g_api->yield();
    }
    u32 n = 0;
    while (n < bytes && p->rx_tail != p->rx_head) ((u8*)data)[n++] = p->rx[p->rx_tail++ % SERIAL_RX];
    return (int)n;
}
int serial_close(int handle) {
    struct SerialPort* p = port_of(handle);
    if (!p) return SERIAL_ERROR_ARGUMENT;
    if (p->chip == SERIAL_CHIP_CP210X) (void)control(p, 0x41, 0x00, 0, p->info.interface_number, 0, 0);
    struct UsbCloseRequest r = {p->usb};
    (void)g_api->usb_control(USB_OP_CLOSE, &r, sizeof(r));
    p->used = 0;
    return 0;
}
