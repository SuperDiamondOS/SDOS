#ifndef SDOS_HID_INTERFACE_H
#define SDOS_HID_INTERFACE_H
#include "types.h"
#include "hid_mouse.h"

enum HidProtocol { HID_PROTOCOL_NONE, HID_PROTOCOL_KEYBOARD, HID_PROTOCOL_BOOT_MOUSE, HID_PROTOCOL_MOUSE };
typedef int (*HidControl)(void*, u8, u8, u16, u16, void*, u16);

struct HidInterface {
    u8 number, subclass, protocol, endpoint, mps, interval;
    u16 report_length;
};

/* Walk every default alternate setting, not just interface zero or boot mice.
   Unsupported endpoints/interfaces are skipped without hiding later mice. */
static int hid_interface_next(const u8* cfg, unsigned length, unsigned* cursor,
                              struct HidInterface* out) {
    if (!cfg || !cursor || !out || length < 9 || cfg[0] < 9 || cfg[1] != 2 ||
        ((unsigned)cfg[2] | (unsigned)cfg[3] << 8) != length || *cursor > length) return -1;
    unsigned at = *cursor;
    while (at < length) {
        unsigned len = cfg[at];
        if (length - at < 2 || len < 2 || len > length - at) return -1;
        if (cfg[at + 1] != 4) { at += len; continue; }
        if (len < 9) return -1;
        int hid = !cfg[at + 3] && cfg[at + 5] == 3;
        struct HidInterface candidate = {0};
        candidate.number = cfg[at + 2]; candidate.subclass = cfg[at + 6];
        candidate.protocol = cfg[at + 7];
        at += len;
        while (at < length) {
            len = cfg[at];
            if (length - at < 2 || len < 2 || len > length - at) return -1;
            u8 type = cfg[at + 1];
            if (type == 4) break;
            if (hid && type == 0x21) {
                if (len < 6 || 6U + 3U * cfg[at + 5] > len) return -1;
                for (unsigned i = 6; i < 6U + 3U * cfg[at + 5]; i += 3) if (cfg[at + i] == 0x22) {
                    if (candidate.report_length) return -1;
                    candidate.report_length = (u16)(cfg[at + i + 1] | cfg[at + i + 2] << 8);
                }
            } else if (hid && type == 5) {
                if (len < 7) return -1;
                unsigned mps = (unsigned)cfg[at + 4] | (unsigned)cfg[at + 5] << 8;
                u8 ep = cfg[at + 2];
                if (!candidate.endpoint && (ep & 0x80) && !(ep & 0x70) && (ep & 15) &&
                    (cfg[at + 3] & 3) == 3 && mps && mps <= 64 && cfg[at + 6]) {
                    candidate.endpoint = ep & 15; candidate.mps = (u8)mps;
                    candidate.interval = cfg[at + 6];
                }
            }
            at += len;
        }
        *cursor = at;
        if (hid && candidate.endpoint) { *out = candidate; return 1; }
    }
    *cursor = at;
    return 0;
}

static enum HidProtocol hid_interface_prepare(const struct HidInterface* interface,
                                               struct HidMouse* mouse, void* device,
                                               HidControl control) {
    u8 descriptor[HID_MOUSE_DESCRIPTOR];
    enum HidProtocol protocol = HID_PROTOCOL_NONE;
    int boot = interface->subclass == 1;
    *mouse = (struct HidMouse){0};
    if (boot && interface->protocol == 1) {
        if (interface->mps >= 8 && !control(device, 0x21, 11, 0, interface->number, 0, 0))
            protocol = HID_PROTOCOL_KEYBOARD;
    } else {
        unsigned length = interface->report_length;
        if (length && length <= sizeof(descriptor) &&
            control(device, 0x81, 6, 0x2200, interface->number, descriptor, (u16)length) == (int)length &&
            hid_mouse_parse(mouse, descriptor, length) == 1) {
            int fits = 1;
            for (unsigned i = 0; i < mouse->count; i++) if (mouse->reports[i].used &&
                (mouse->reports[i].bits + 7U) / 8U + mouse->numbered > interface->mps) fits = 0;
            if (fits && (!boot || !control(device, 0x21, 11, 1, interface->number, 0, 0)))
                protocol = HID_PROTOCOL_MOUSE;
        }
        if (!protocol && boot && interface->protocol == 2 && interface->mps >= 3 &&
            !control(device, 0x21, 11, 0, interface->number, 0, 0))
            protocol = HID_PROTOCOL_BOOT_MOUSE;
    }
    if (protocol) (void)control(device, 0x21, 10, 0, interface->number, 0, 0);
    if (protocol != HID_PROTOCOL_MOUSE) *mouse = (struct HidMouse){0};
    return protocol;
}
#endif
