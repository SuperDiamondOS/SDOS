/* USBMNGR: list USB root ports and talk to a USB serial adapter.

     USBMNGR                          list ports and what is plugged in
     USBMNGR CONNECT <port> [baud]    serial terminal (default 115200 baud)

   <port> is written as shown by the list ("0:3"), or just "3" for host 0.
   In the terminal, typed keys are sent (Enter sends CR) and received bytes
   are printed. Ctrl+Q quits. */
#include "user_api.h"
#include "usb_api.h"
#include "serial.h"

static const struct KernelApi* k;

static void print_u(u32 v) {
    char b[12]; int n = 0;
    do { b[n++] = (char)('0' + v % 10U); v /= 10U; } while (v);
    while (n) k->put_char(b[--n]);
}
static void print_hex4(u32 v) {
    static const char digits[] = "0123456789abcdef";
    for (int s = 12; s >= 0; s -= 4) k->put_char(digits[(v >> s) & 15U]);
}
static void pad(int used, int width) { while (used++ < width) k->put_char(' '); }
static int text_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void column(const char* s, int width) { k->print(s); pad(text_len(s), width); }
static int equal_word(const char* a, const char* b) {
    while (*a && *b) {
        char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        if (x != *b) return 0;
        a++; b++;
    }
    return !*a && !*b;
}
static const char* skip_spaces(const char* s) { while (*s == ' ') s++; return s; }
static const char* word(const char* s, char* out, int max) {
    int n = 0; s = skip_spaces(s);
    while (*s && *s != ' ') { if (n + 1 < max) out[n++] = *s; s++; }
    out[n] = 0; return s;
}
static int parse_u(const char* s, u32* out) {
    u32 v = 0; if (!*s) return 0;
    for (; *s; s++) { if (*s < '0' || *s > '9') return 0; v = v * 10U + (u32)(*s - '0'); }
    *out = v; return 1;
}
static const char* speed_name(u32 speed) {
    switch (speed) { case 1: return "full"; case 2: return "low"; case 3: return "high"; case 4: return "super"; default: return "-"; }
}
static const char* class_name(u32 c) {
    switch (c) {
    case 0x00: return "";
    case 0x01: return "audio";
    case 0x02: return "communications";
    case 0x03: return "HID";
    case 0x07: return "printer";
    case 0x08: return "mass storage";
    case 0x09: return "hub";
    case 0x0a: return "CDC data";
    case 0x0e: return "video";
    case 0xe0: return "wireless";
    case 0xef: return "composite";
    case 0xff: return "vendor";
    default: return "other";
    }
}
static const char* owner_name(u32 owner) {
    switch (owner) {
    case USB_PORT_EMPTY: return "empty";
    case USB_PORT_FREE: return "free";
    case USB_PORT_STORAGE: return "SDOS disk";
    case USB_PORT_HID: return "keyboard/mouse";
    case USB_PORT_OPEN: return "in use";
    default: return "unsupported";
    }
}

static int list_ports(struct SdosSerial* serial, int have_serial) {
    static struct UsbPortInfo ports[64];
    static struct SerialPortInfo serial_ports[64];
    struct UsbPortsRequest request = {ports, 64};
    int n = k->usb_control(USB_OP_PORTS, &request, sizeof(request));
    int serial_count = have_serial ? serial->list(serial_ports, 64) : 0;
    if (n <= 0) {
        k->print("No USB root ports found. USB device access needs the native xHCI driver\n"
                 "(x86_64 SDOS on a machine with a USB 3 / xHCI controller).\n");
        return 0;
    }
    k->print("PORT   SPEED  STATUS          DEVICE     CLASS           SERIAL\n");
    for (int i = 0; i < n; i++) {
        struct UsbPortInfo* p = &ports[i];
        int used = 0;
        print_u(p->host); k->put_char(':'); print_u(p->port);
        used = 2 + (p->port >= 10 ? 2 : 1) + (p->host >= 10 ? 1 : 0);
        pad(used, 7);
        column(p->owner == USB_PORT_EMPTY ? "" : speed_name(p->speed), 7);
        column(owner_name(p->owner), 16);
        if (p->vendor || p->product) { print_hex4(p->vendor); k->put_char(':'); print_hex4(p->product); pad(9, 11); }
        else pad(0, 11);
        column(class_name(p->interface_class ? p->interface_class : p->device_class), 16);
        for (int s = 0; s < serial_count; s++)
            if (serial_ports[s].host == p->host && serial_ports[s].port == p->port) k->print(serial_ports[s].name);
        k->put_char('\n');
    }
    if (!have_serial) k->print("(SERIAL.LIB is unavailable: serial chips are not identified)\n");
    k->print("Connect with: USBMNGR CONNECT <port> [baud]\n");
    return 0;
}

static void terminal(struct SdosSerial* serial, u32 host, u32 port, u32 baud) {
    int h = serial->open(host, port, baud);
    if (h <= 0) {
        k->print("USBMNGR: cannot connect: "); k->print(serial->error_text(h)); k->put_char('\n');
        return;
    }
    k->print("Connected to "); print_u(host); k->put_char(':'); print_u(port);
    k->print(" at "); print_u(baud); k->print(" baud (8N1). Ctrl+Q quits.\n");
    char buffer[256];
    for (;;) {
        char c = k->read_char_nonblock ? k->read_char_nonblock() : 0;
        if (c == 17) break;                       /* Ctrl+Q */
        if (c) {
            char out = c == '\n' ? '\r' : c;
            if (serial->write(h, &out, 1) < 0) { k->print("\nUSBMNGR: device gone\n"); break; }
        }
        int got = serial->read(h, buffer, sizeof(buffer), 10);
        if (got < 0) { k->print("\nUSBMNGR: "); k->print(serial->error_text(got)); k->put_char('\n'); break; }
        for (int i = 0; i < got; i++) {
            char b = buffer[i];
            if (b == '\r') continue;
            if (b == '\n' || b == '\t' || b == '\b' || (b >= 32 && b < 127)) k->put_char(b);
        }
    }
    serial->close(h);
    k->print("\nDisconnected.\n");
}

void app_main(const struct KernelApi* api) {
    k = api;
    if (!api->usb_control) { api->print("USBMNGR: this SDOS kernel has no USB device API\n"); return; }
    struct SdosSerial serial;
    int have_serial = !sdos_serial_bind(api, &serial);
    const char* args = api->get_command_line ? api->get_command_line() : "";
    char command[16], target[16], rate[16];
    const char* rest = word(args, command, sizeof(command));
    if (!command[0] || equal_word(command, "LIST")) { list_ports(&serial, have_serial); return; }
    if (!equal_word(command, "CONNECT")) {
        api->print("usage: USBMNGR [LIST]\n       USBMNGR CONNECT <port> [baud]\n");
        return;
    }
    rest = word(rest, target, sizeof(target));
    word(rest, rate, sizeof(rate));
    u32 host = 0, port = 0, baud = 115200;
    int colon = -1;
    for (int i = 0; target[i]; i++) if (target[i] == ':') colon = i;
    if (colon >= 0) { target[colon] = 0; if (!parse_u(target, &host) || !parse_u(target + colon + 1, &port)) port = 0; }
    else if (!parse_u(target, &port)) port = 0;
    if (!port || (rate[0] && (!parse_u(rate, &baud) || !baud))) {
        api->print("usage: USBMNGR CONNECT <port> [baud]   e.g. USBMNGR CONNECT 0:3 9600\n");
        return;
    }
    if (!have_serial) { api->print("USBMNGR: cannot load /SDOS/LIBS/USB/SERIAL.LIB\n"); return; }
    terminal(&serial, host, port, baud);
}
