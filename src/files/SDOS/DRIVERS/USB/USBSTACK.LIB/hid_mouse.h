#ifndef SDOS_HID_MOUSE_H
#define SDOS_HID_MOUSE_H
#include "types.h"

/* Bounded, controller-independent relative mouse report parser. No VID/PID
   guesses: receiver vendor/keyboard reports must never become pointer input. */
#define HID_MOUSE_REPORTS 16
#define HID_MOUSE_PACKET 64
#define HID_MOUSE_DESCRIPTOR 512
struct HidMouseField { u16 bit; u8 size, sign; };
struct HidMouseReport {
    u16 bits;
    u8 id, used;
    struct HidMouseField x, y, buttons[8];
};
struct HidMouse {
    struct HidMouseReport reports[HID_MOUSE_REPORTS];
    u8 count, numbered, buttons;
};
struct HidMouseSample { int dx, dy; u8 buttons; };
struct HidMouseGlobals { u32 page, size, count, id; int minimum, maximum; };
struct HidMouseUsage { u32 first, last; };

static u32 hid_mouse_usage(const struct HidMouseUsage* usages, unsigned count, unsigned index) {
    for (unsigned i = 0; i < count; i++) {
        u32 span = usages[i].last - usages[i].first;
        if (index <= span) return usages[i].first + index;
        index -= span + 1;
    }
    return usages[count - 1].last;
}

static int hid_mouse_signed(u32 value, unsigned bytes) {
    if (bytes && bytes < 4 && (value & (1U << (bytes * 8 - 1))))
        value |= ~((1U << (bytes * 8)) - 1U);
    return (int)value;
}

/* Returns 1 for a supported mouse, 0 for another HID, -1 for malformed or
   over-limit input. Failure never exposes a partially parsed layout. */
static int hid_mouse_parse(struct HidMouse* out, const u8* data, unsigned length) {
    struct HidMouse parsed = {0};
    struct HidMouseGlobals g = {0}, stack[8];
    struct HidMouseUsage usages[64];
    u32 minimum_usage = 0;
    unsigned usage_count = 0, pending_minimum = 0, sp = 0, depth = 0;
    u8 collections[16];
    int in_mouse = 0, have_x = 0, have_y = 0;
    if (!out) return -1;
    *out = parsed;
    if (!data || !length || length > HID_MOUSE_DESCRIPTOR) return -1;
    for (unsigned at = 0; at < length;) {
        u8 prefix = data[at++];
        unsigned size = prefix & 3U, type = (prefix >> 2) & 3U, tag = prefix >> 4;
        u32 value = 0;
        if (prefix == 0xfe) return -1; /* Long items have no defined HID 1.11 semantics. */
        if (size == 3) size = 4;
        if (size > length - at) return -1;
        for (unsigned i = 0; i < size; i++) value |= (u32)data[at++] << (8 * i);
        if (type == 1) {
            switch (tag) {
            case 0: if (value > 0xffff) return -1; g.page = value; break;
            case 1: g.minimum = hid_mouse_signed(value, size); break;
            case 2: g.maximum = g.minimum < 0 ? hid_mouse_signed(value, size) : (int)value; break;
            case 7: g.size = value; break;
            case 8:
                if (!value || value > 255) return -1;
                g.id = value; parsed.numbered = 1; break;
            case 9: g.count = value; break;
            case 10:
                if (size || sp == 8) return -1;
                stack[sp++] = g; break;
            case 11:
                if (size || !sp) return -1;
                g = stack[--sp]; break;
            default: break; /* Physical ranges, units and exponents do not change offsets. */
            }
        } else if (type == 2) {
            u32 usage = size == 4 ? value : (g.page << 16) | value;
            if (tag == 0) {
                if (usage_count == 64) return -1;
                usages[usage_count++] = (struct HidMouseUsage){usage, usage};
            } else if (tag == 1) {
                if (pending_minimum) return -1;
                minimum_usage = usage; pending_minimum = 1;
            } else if (tag == 2) {
                if (!pending_minimum || usage < minimum_usage ||
                    (usage >> 16) != (minimum_usage >> 16) || usage_count == 64) return -1;
                usages[usage_count++] = (struct HidMouseUsage){minimum_usage, usage};
                pending_minimum = 0;
            } else if (tag == 10) return -1; /* Alternative usage sets are unsupported. */
        } else if (type == 0) {
            if (pending_minimum) return -1;
            if (tag == 10) {
                if (size != 1 || depth == 16) return -1;
                collections[depth++] = (u8)in_mouse;
                if (value == 1) in_mouse = usage_count && usages[0].first == 0x10002U;
            } else if (tag == 12) {
                if (size || !depth) return -1;
                in_mouse = collections[--depth];
            } else if (tag == 8) {
                if (!depth || !size || !g.size || !g.count || g.size > 512 ||
                    g.count > 512 / g.size) return -1;
                unsigned n;
                for (n = 0; n < parsed.count; n++) if (parsed.reports[n].id == g.id) break;
                if (n == parsed.count) {
                    if (n == HID_MOUSE_REPORTS) return -1;
                    parsed.count++; parsed.reports[n].id = (u8)g.id;
                }
                struct HidMouseReport* r = &parsed.reports[n];
                unsigned bits = g.size * g.count;
                if (bits > 512U - r->bits) return -1;
                if (in_mouse && (value & 3) == 2 && !(value & 0x100) && g.size <= 16) {
                    if (g.minimum > g.maximum) return -1;
                    for (unsigned i = 0; i < g.count && usage_count; i++) {
                        u32 usage = hid_mouse_usage(usages, usage_count, i);
                        struct HidMouseField field = {(u16)(r->bits + i * g.size), (u8)g.size, g.minimum < 0};
                        struct HidMouseField* target = 0;
                        if ((value & 4) && usage == 0x10030U) { target = &r->x; have_x = 1; }
                        if ((value & 4) && usage == 0x10031U) { target = &r->y; have_y = 1; }
                        if (usage >= 0x90001U && usage <= 0x90008U) target = &r->buttons[usage - 0x90001U];
                        if (target) {
                            if (target->size) return -1; /* Ambiguous duplicate controls. */
                            *target = field; r->used = 1;
                        }
                    }
                }
                r->bits += (u16)bits;
            }
            usage_count = 0; pending_minimum = 0;
        } else return -1;
    }
    if (depth || sp || pending_minimum) return -1;
    for (unsigned i = 0; i < parsed.count; i++) {
        struct HidMouseReport* r = &parsed.reports[i];
        if (parsed.numbered && (!r->id || r->bits > 504)) return -1;
    }
    if (!have_x || !have_y) return 0;
    *out = parsed;
    return 1;
}

static int hid_mouse_field(const u8* data, struct HidMouseField f) {
    u32 value = 0;
    for (unsigned i = 0; i < f.size; i++)
        value |= (u32)((data[(f.bit + i) / 8] >> ((f.bit + i) % 8)) & 1) << i;
    if (f.sign && f.size && (value & (1U << (f.size - 1))))
        return (int)value - (int)(1U << f.size);
    return (int)value;
}

/* Unknown IDs and short packets leave both button state and output untouched. */
static int hid_mouse_decode(struct HidMouse* mouse, const u8* data, unsigned length,
                            struct HidMouseSample* out) {
    if (!mouse || !data || !out || !length || length > HID_MOUSE_PACKET) return 0;
    unsigned id = 0;
    if (mouse->numbered) { id = *data++; length--; }
    for (unsigned i = 0; i < mouse->count; i++) {
        const struct HidMouseReport* r = &mouse->reports[i];
        if (r->id != id || !r->used) continue;
        if (length < (r->bits + 7U) / 8U) return 0;
        u8 buttons = mouse->buttons;
        for (unsigned b = 0; b < 8; b++) if (r->buttons[b].size) {
            buttons &= (u8)~(1U << b);
            if (hid_mouse_field(data, r->buttons[b])) buttons |= (u8)(1U << b);
        }
        *out = (struct HidMouseSample){hid_mouse_field(data, r->x), hid_mouse_field(data, r->y), buttons};
        mouse->buttons = buttons;
        return 1;
    }
    return 0;
}
#endif
