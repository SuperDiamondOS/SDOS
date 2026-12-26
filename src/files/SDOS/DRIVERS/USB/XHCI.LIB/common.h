#ifndef SDOS_XHCI_HID_PRIVATE_H
#define SDOS_XHCI_HID_PRIVATE_H
/* Private xHCI HID implementation, included after the shared controller code.
   Storage retains its original slot, contexts, rings and public ABI. */
#ifdef SDOS_BOOT_NO_HID
static int xhci_hid_event(const struct XhciTrb* event) {(void)event;return 0;}
static inline int xhci_hid_busy(void) {return 0;}
static inline int xhci_hid_owns_port(u32 port) {(void)port;return 0;}
static inline int xhci_hid_claimed_port(u32 port) {(void)port;return 0;}
const struct UsbHidHost* usb_hid_host(void) {return 0;}
#else
#ifdef SDOS_BOOT_HID_SMALL
#define XHCI_HID_DEVICES 1U
#define XHCI_HID_ENDPOINTS 2U
#define XHCI_HID_QUEUE 4U
#else
#define XHCI_HID_DEVICES 4U
#define XHCI_HID_ENDPOINTS USB_HID_DEVICES
#define XHCI_HID_QUEUE 16U
#ifdef SDOS_X86_64
#define XHCI_HID_DEEP 2U
#else
#define XHCI_HID_DEEP 1U        /* the i686 driver's fixed 512 KiB have room for one */
#endif
#endif
#define XHCI_HID_TRBS 16U
#define XHCI_HID_PORT_CSC (1U << 17)
struct XhciHidDevice {
    struct XhciTrb trbs[XHCI_HID_TRBS] __attribute__((aligned(256)));
    struct XhciRing ep0;
    u32 slot, port, speed, mps;
    u8 used, broken;
};
struct XhciHidEndpoint {
    struct XhciTrb trbs[XHCI_HID_TRBS] __attribute__((aligned(256)));
    u8 buffer[64] __attribute__((aligned(64)));
    struct HidMouse mouse;
    struct XhciRing ring;
    u32 pending;
    u8 used, device, dci, kind, mps, interval, active, failed, removed;
    u8 deep, tail, waiting;     /* deep: 1 + its place in g_hid_deep, 0: one report at a time */
};
#ifdef XHCI_HID_DEEP
/* A mouse reports up to 1000 times a second, but a program may ask for it only once
   a picture. So the controller has requests for many reports and collects them by itself;
   with a single one, all but one movement between two pictures was lost. All of them
   together stay far below the 256 places of the event ring. */
#define XHCI_HID_DEEP_TRBS 64U
#define XHCI_HID_DEEP_WAITING 60U
struct XhciHidDeep {
    struct XhciTrb trbs[XHCI_HID_DEEP_TRBS] __attribute__((aligned(1024)));
    u8 buffer[XHCI_HID_DEEP_TRBS][64];
};
static struct XhciHidDeep g_hid_deep[XHCI_HID_DEEP] __attribute__((aligned(1024)));
#endif
static struct XhciHidDevice g_hid_devices[XHCI_HID_DEVICES];
static struct XhciHidEndpoint g_hid_endpoints[XHCI_HID_ENDPOINTS];
static u8 g_hid_context[XHCI_HID_DEVICES][2048] __attribute__((aligned(2048)));
static u8 g_hid_input[33 * 64] __attribute__((aligned(64)));
static u8 g_hid_config[512] __attribute__((aligned(64)));
static u8 g_hid_transfer[512] __attribute__((aligned(512)));
static struct UsbHidReport g_hid_queue[XHCI_HID_QUEUE];
static unsigned g_hid_read, g_hid_write, g_hid_scan_port = 1;
static u32 g_hid_storage_port, g_hid_clock, g_hid_frame, g_hid_scan_due;
static u8 g_hid_seen[256];
static u8 g_hid_quarantined;
static int g_hid_started, g_hid_inside;
volatile u32 xhci_hid_mice, xhci_hid_keyboards, xhci_hid_reports, xhci_hid_errors;
static inline int xhci_hid_busy(void) {return g_hid_inside;}
static inline int xhci_hid_claimed_port(u32 port) {
    for(u32 i=0;i<XHCI_HID_DEVICES;i++)
        if(g_hid_devices[i].used && g_hid_devices[i].port==port)return 1;
    return 0;
}
static inline int xhci_hid_owns_port(u32 port) {
    return port==g_hid_storage_port||xhci_hid_claimed_port(port);
}

static int hid_command(unsigned type, unsigned slot, unsigned dci, u32 pointer) {
    struct XhciTrb command = {pointer, 0, 0,
        (type << TRB_TYPE_SHIFT) | (slot << 24) | (dci << 16)};
    return submit_command(&command, 0);
}

static u32 hid_clock_us(void) {
    if (g_controller_ready) {
        u32 frame = mmio_read32(g_runtime, 0) & 0x3fff;
        g_hid_clock += ((frame - g_hid_frame) & 0x3fff) * 125;
        g_hid_frame = frame;
    }
    return g_hid_clock;
}

static void hid_arm(struct XhciHidEndpoint* e) {
#ifdef XHCI_HID_DEEP
    if (e->deep) {
        while (e->waiting < XHCI_HID_DEEP_WAITING) {
            struct XhciTrb request = {phys32(g_hid_deep[e->deep-1].buffer[e->ring.enqueue]), 0, e->mps,
                (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC | TRB_ISP};
            (void)ring_push(&e->ring, &request); e->waiting++;
        }
        e->active = 1;
        ring_doorbell(g_hid_devices[e->device].slot, e->dci);
        return;
    }
#endif
    struct XhciTrb trb = {phys32(e->buffer), 0, e->mps,
        (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC | TRB_ISP};
    e->pending = ring_push(&e->ring, &trb);
    e->active = 1;
    ring_doorbell(g_hid_devices[e->device].slot, e->dci);
}

/* The buffer that a completed request filled; 0: no request of this endpoint. */
static const u8* hid_completed(struct XhciHidEndpoint* e, u32 pointer) {
#ifdef XHCI_HID_DEEP
    if (e->deep) {
        struct XhciHidDeep* deep = &g_hid_deep[e->deep-1];
        u32 offset = pointer - phys32(deep->trbs), index = offset / 16, last = XHCI_HID_DEEP_TRBS - 1;
        if ((offset & 15) || index >= last) return 0;
        /* They complete in order; one whose event got lost is done as well. */
        u32 passed = (index + last - e->tail) % last;
        if (passed >= e->waiting) return 0;
        e->waiting = (u8)(e->waiting - passed - 1); e->tail = (u8)((index + 1) % last);
        return deep->buffer[index];
    }
#endif
    return pointer == e->pending ? e->buffer : 0;
}

static void hid_put32(u8* p, int v) {for (unsigned b = 0; b < 4; b++) p[b] = (u8)((u32)v >> (b*8));}
static int hid_get32(const u8* p) {return (int)((u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24);}
/* Movement with the same buttons as the newest waiting report of this mouse is added to it. */
static int hid_joined(const struct XhciHidEndpoint* e, const struct UsbHidReport* r) {
    if (!e->deep || g_hid_write == g_hid_read) return 0;
    struct UsbHidReport* q = &g_hid_queue[(g_hid_write-1) % XHCI_HID_QUEUE];
    if (q->id != r->id || q->kind != USB_HID_MOUSE_RELATIVE || q->data[0] != r->data[0]) return 0;
    int x = hid_get32(q->data+1) + hid_get32(r->data+1), y = hid_get32(q->data+5) + hid_get32(r->data+5);
    if (x > 32767 || x < -32767 || y > 32767 || y < -32767) return 0;
    hid_put32(q->data+1, x); hid_put32(q->data+5, y);
    return 1;
}

static int xhci_hid_event(const struct XhciTrb* event) {
    /* Polled serial/vendor IN completions are claimed first (vendor_device.h). */
    if (vendor_event(event)) return 1;
    if (((event->control >> TRB_TYPE_SHIFT) & 63) != TRB_TYPE_TRANSFER_EVENT) return 0;
    unsigned slot = event->control >> 24, dci = (event->control >> 16) & 31;
    for (unsigned i = 0; i < XHCI_HID_ENDPOINTS; i++) {
        struct XhciHidEndpoint* e = &g_hid_endpoints[i];
        if (!e->used || g_hid_devices[e->device].slot != slot || e->dci != dci) continue;
        /* Stale events, Event Data pointers and foreign TDs cannot complete an
           outstanding interrupt TD or release its DMA buffer. */
        const u8* buffer;
        if (!e->active || event->parameter_high || (event->control & 4) ||
            !(buffer = hid_completed(e, event->parameter_low))) return 1;
        e->active = 0;
        unsigned code = event->status >> 24, residual = event->status & 0xffffff;
        if ((code != 1 && code != 13) || residual > e->mps) {
            e->failed = 1; xhci_hid_errors++; return 1;
        }
        unsigned length = e->mps - residual;
        struct UsbHidReport report = {.id=i, .kind=e->kind, .length=length};
        int accepted = 0;
        __asm__ volatile ("" ::: "memory");
        if (e->kind == USB_HID_MOUSE_RELATIVE) {
            struct HidMouseSample sample;
            if (hid_mouse_decode(&e->mouse, buffer, length, &sample)) {
                report.length = 9; report.data[0] = sample.buttons;
                hid_put32(report.data+1, sample.dx); hid_put32(report.data+5, sample.dy);
                accepted = 1;
            }
        } else if (length >= (e->kind == USB_HID_KEYBOARD ? 8U : 3U)) {
            if (e->deep) {                                  /* the boot protocol: three bytes */
                report.kind = USB_HID_MOUSE_RELATIVE; report.length = 9; report.data[0] = buffer[0];
                hid_put32(report.data+1, (signed char)buffer[1]); hid_put32(report.data+5, (signed char)buffer[2]);
            } else memory_copy(report.data, buffer, length);
            accepted = 1;
        }
        if (accepted && !hid_joined(e, &report)) {
            if (g_hid_write - g_hid_read == XHCI_HID_QUEUE) g_hid_read++;
            g_hid_queue[g_hid_write++ % XHCI_HID_QUEUE] = report;
        }
        if (accepted) xhci_hid_reports++;
        hid_arm(e);
        return 1;
    }
    return 0;
}

static int hid_reset_ring(unsigned slot, unsigned dci, struct XhciRing* ring) {
    return hid_command(14, slot, dci, 0) &&
        hid_command(16, slot, dci, phys32(&ring->trbs[ring->enqueue]) | ring->cycle);
}

static int hid_control(void* context, u8 type, u8 request, u16 value, u16 index,
                       void* data, u16 size) {
    struct XhciHidDevice* d = context;
    struct UsbSetup setup = {type, request, value, index, size};
    if (g_hid_quarantined || d->broken || size>sizeof(g_hid_transfer) || (size&&!data)) return -1;
    if (size && !(type&0x80)) memory_copy(g_hid_transfer,data,size);
    /* Keep all DMA payloads inside one 64-KiB window, including callers whose
       report-descriptor buffer is on an unaligned kernel stack. */
    if (xhci_control_on(d->slot, &d->ep0, &setup, g_hid_transfer, size)) {
        if (size && (type&0x80)) memory_copy(data,g_hid_transfer,g_control_actual);
        return (int)g_control_actual;
    }
    /* A failed SET_PROTOCOL/descriptor request may halt EP0. Retire its queued
       Status TD before boot fallback; never publish more work to a halted ring. */
    if (g_debug_transfer_completion != 6 || !hid_reset_ring(d->slot, 1, &d->ep0)) d->broken = 1;
    return -1;
}

static void hid_forget(unsigned device) {
    struct XhciHidDevice* d = &g_hid_devices[device];
    for (unsigned i = 0; i < XHCI_HID_ENDPOINTS; i++) {
        struct XhciHidEndpoint* e = &g_hid_endpoints[i];
        if (!e->used || e->device != device) continue;
        e->active = 0; e->removed = 1; e->used = 2;
        for (unsigned q = g_hid_read; q != g_hid_write; q++)
            if (g_hid_queue[q % XHCI_HID_QUEUE].id == i) g_hid_queue[q % XHCI_HID_QUEUE].kind = 0;
    }
    if (!d->slot || hid_command(10, d->slot, 0, 0)) {
        if (d->slot) g_dcbaa[d->slot] = 0;
        d->slot = 0; d->used = 0;
    } else {
        d->used = 2; /* Keep contexts/rings alive if hardware still owns DMA. */
        /* A late control TD/command may still reference shared scratch. Other
           interrupt rings can run, but no new HID control/enumeration may. */
        g_hid_quarantined = 1;
        xhci_hid_errors++;
    }
}

static unsigned hid_interval(unsigned speed, unsigned interval) {
    if (speed == 3) return interval >= 1 && interval <= 16 ? interval - 1 : 255;
    /* FS/LS bInterval is milliseconds; xHCI encodes floor(log2(microframes)). */
    unsigned exponent = 3;
    while (interval > 1) { interval >>= 1; exponent++; }
    return exponent;
}

static int hid_enumerate(unsigned device, unsigned port, unsigned speed) {
    struct XhciHidDevice* d = &g_hid_devices[device];
    struct XhciTrb command = {0,0,0,TRB_TYPE_ENABLE_SLOT << TRB_TYPE_SHIFT};
    u8 descriptor[18];
    if (g_hid_quarantined) return 0;
    d->used = 1; d->port = port; d->speed = speed; d->broken = 0;
    d->mps = speed == 3 ? 64 : 8;
    ring_init(&d->ep0, d->trbs, XHCI_HID_TRBS);
    if (!submit_command(&command, &d->slot) || !d->slot || d->slot > XHCI_MAX_SLOTS) return 0;
    g_dcbaa[d->slot] = phys32(g_hid_context[device]);
    memory_set(g_hid_context[device], 0, sizeof(g_hid_context[device]));
    memory_set(g_hid_input, 0, sizeof(g_hid_input));
    u32* control = (u32*)g_hid_input;
    u32* slot = (u32*)(g_hid_input + g_context_size);
    u32* ep0 = (u32*)(g_hid_input + 2*g_context_size);
    control[1] = 3;
    slot[0] = (speed << 20) | (1U << 27); slot[1] = port << 16;
    ep0[1] = (d->mps << 16) | (4U << 3) | (3U << 1);
    ep0[2] = phys32(d->trbs) | 1; ep0[4] = 8;
    if (!hid_command(11, d->slot, 0, phys32(g_hid_input))) return 0;
    delay_ms(10);
    if (hid_control(d,0x80,6,0x100,0,descriptor,8) != 8 || descriptor[1] != 1) return 0;
    unsigned mps = descriptor[7];
    if ((mps != 8 && mps != 16 && mps != 32 && mps != 64) || (speed == 2 && mps != 8)) return 0;
    if (mps != d->mps) {
        memory_set(g_hid_input,0,sizeof(g_hid_input)); control[1] = 2;
        memory_copy(ep0,g_hid_context[device]+g_context_size,g_context_size);
        ep0[1] = (ep0[1] & 0xffff) | (mps << 16);
        if (!hid_command(13,d->slot,0,phys32(g_hid_input))) return 0;
        d->mps = mps;
    }
    if (hid_control(d,0x80,6,0x100,0,descriptor,18) != 18 || descriptor[4] == 9) return 0;
    if (hid_control(d,0x80,6,0x200,0,g_hid_config,9) != 9 || g_hid_config[1] != 2) return 0;
    unsigned total = g_hid_config[2] | (unsigned)g_hid_config[3] << 8;
    if (total < 9 || total > sizeof(g_hid_config) ||
        hid_control(d,0x80,6,0x200,0,g_hid_config,(u16)total) != (int)total) return 0;
    /* Avoid sending SET_CONFIGURATION to unrelated storage/vendor devices. */
    struct HidInterface interface;
    unsigned cursor = 0;
    if (hid_interface_next(g_hid_config,total,&cursor,&interface) != 1) return 0;
    if (hid_control(d,0,9,g_hid_config[5],0,0,0)) return 0;
    cursor = 0;
    unsigned count = 0, max_dci = 1; int found;
    while ((found = hid_interface_next(g_hid_config,total,&cursor,&interface)) > 0) {
#ifdef SDOS_BOOT_HID_SMALL
        /* BOOT2 has room for one receiver. Do not let a separate keyboard on
           an earlier root port consume the mouse's only device slot. */
        if (interface.subclass==1 && interface.protocol==1) continue;
#endif
        unsigned interval = hid_interval(speed,interface.interval), i;
        if (interval == 255 || (speed == 2 && interface.mps > 8)) continue;
        for (i=0;i<XHCI_HID_ENDPOINTS;i++) if (!g_hid_endpoints[i].used) break;
        if (i == XHCI_HID_ENDPOINTS) break;
        struct XhciHidEndpoint* e = &g_hid_endpoints[i];
        memory_set(e,0,sizeof(*e));
        enum HidProtocol protocol = hid_interface_prepare(&interface,&e->mouse,d,hid_control);
        if (!protocol) continue;
        e->device = (u8)device; e->dci = interface.endpoint*2+1;
        for (unsigned j=0;j<i;j++) if (g_hid_endpoints[j].used &&
            g_hid_endpoints[j].device==device && g_hid_endpoints[j].dci==e->dci) return 0;
        e->used = 1; e->mps = interface.mps; e->interval = (u8)interval;
        e->kind = protocol == HID_PROTOCOL_MOUSE ? USB_HID_MOUSE_RELATIVE :
                  protocol == HID_PROTOCOL_KEYBOARD ? USB_HID_KEYBOARD : USB_HID_MOUSE;
#ifdef XHCI_HID_DEEP
        for (unsigned k=1;k<=XHCI_HID_DEEP && !e->deep && e->kind!=USB_HID_KEYBOARD && e->mps<=64;k++) {
            unsigned taken=0;
            for (unsigned j=0;j<XHCI_HID_ENDPOINTS;j++) taken|=g_hid_endpoints[j].used && g_hid_endpoints[j].deep==k;
            if (!taken) e->deep=(u8)k;
        }
        if (e->deep) {
            ring_init(&e->ring,g_hid_deep[e->deep-1].trbs,XHCI_HID_DEEP_TRBS);
            if (e->interval<4) e->interval=4;     /* every 2 ms: the requests last for 120 ms */
        } else
#endif
        ring_init(&e->ring,e->trbs,XHCI_HID_TRBS);
        if (e->dci > max_dci) max_dci = e->dci;
        count++;
    }
    if (!count || found < 0 || d->broken) return 0;
    memory_set(g_hid_input,0,sizeof(g_hid_input));
    memory_copy(slot,g_hid_context[device],g_context_size);
    slot[0] = (slot[0] & ~(31U << 27)) | (max_dci << 27); control[1] = 1;
    for (unsigned i=0;i<XHCI_HID_ENDPOINTS;i++) {
        struct XhciHidEndpoint* e = &g_hid_endpoints[i];
        if (e->used != 1 || e->device != device) continue;
        u32* ep = (u32*)(g_hid_input+(e->dci+1)*g_context_size);
        control[1] |= 1U << e->dci;
        ep[0] = (u32)e->interval << 16;
        ep[1] = ((u32)e->mps << 16) | (7U << 3) | (3U << 1);
        ep[2] = phys32(e->ring.trbs) | 1;
        ep[4] = e->mps | ((u32)e->mps << 16);
    }
    if (!hid_command(12,d->slot,0,phys32(g_hid_input))) return 0;
    for (unsigned i=0;i<XHCI_HID_ENDPOINTS;i++) {
        struct XhciHidEndpoint* e = &g_hid_endpoints[i];
        if (e->used != 1 || e->device != device) continue;
        if (e->kind == USB_HID_KEYBOARD) xhci_hid_keyboards++; else xhci_hid_mice++;
        hid_arm(e);
    }
    return 1;
}

static void hid_scan_port(unsigned port) {
    if (g_hid_quarantined || !port || port>g_max_ports || port == g_hid_storage_port || vendor_port_owned(port)) return;
    u32 status = mmio_read32(g_operational,0x400+(port-1)*16);
    if (!(status & XHCI_PORT_CCS)) { g_hid_seen[port] = 0; return; }
    if (g_hid_seen[port]) return;
    unsigned device;
    for (device=0;device<XHCI_HID_DEVICES;device++) if (!g_hid_devices[device].used) {
        unsigned i;
        for (i=0;i<XHCI_HID_ENDPOINTS;i++)
            if (g_hid_endpoints[i].used && g_hid_endpoints[i].device==device) break;
        if (i==XHCI_HID_ENDPOINTS) break;
    }
    if (device==XHCI_HID_DEVICES) return;
    g_hid_seen[port] = 1;
    u32 old_port=g_port_id, old_speed=g_device_speed, old_attempt=g_enumeration_attempt;
    g_enumeration_attempt=0;
    int reset=xhci_reset_port(port,0);
    unsigned speed=g_device_speed;
    g_port_id=old_port;g_device_speed=old_speed;g_enumeration_attempt=old_attempt;
    if (!reset || speed<1 || speed>3) return; /* Root-attached USB2 HID only. */
    if (!hid_enumerate(device,port,speed)) {xhci_hid_errors++;hid_forget(device);}
}

static int hid_host_init(u32 mmio) {
    /* Only an explicit no-USB-storage authorization permits changing routing. */
    if ((mmio && mmio!=USB_HID_XHCI_COLD_START) || g_sync_active || g_hid_inside) return -1;
    if (g_hid_started) return g_controller_ready ? 0 : -1;
    if (!g_controller_ready && mmio!=USB_HID_XHCI_COLD_START) return -1;
    g_hid_inside=1;
    if (!g_controller_ready && !xhci_init_controller()) {
        /* Matches storage initialization failure cleanup, including restoring
           the saved Intel USB2/USB3 routing and clearing controller readiness. */
        xhci_stop_controller();g_hid_inside=0;return -1;
    }
    const char* error=g_error_stage;
    g_hid_storage_port=(storage_port_reserved(g_port_id)||g_status==USB_HOST_STATUS_MASS_STORAGE)?g_port_id:0;
    g_hid_frame=mmio_read32(g_runtime,0)&0x3fff;
    for (unsigned port=1;port<=g_max_ports;port++) hid_scan_port(port);
    g_error_stage=error;g_hid_started=1;g_hid_inside=0;
    return 0;
}

static int hid_storage_change_pending(void) {
    volatile struct XhciTrb* event=&g_event_trbs[g_event_dequeue];
    u32 control=event->control;
    if ((control&TRB_CYCLE)!=g_event_cycle ||
        ((control>>TRB_TYPE_SHIFT)&63)!=34 || !g_hid_storage_port) return 0;
    __asm__ volatile ("" ::: "memory");
    return (event->parameter_low>>24)==g_hid_storage_port;
}

static int hid_host_next(struct UsbHidReport* out) {
    if (!out || !g_hid_started || !g_controller_ready || g_hid_inside || g_sync_active) return 0;
    g_hid_inside=1;
    const char* error=g_error_stage;
    int retired=0,storage_pending=hid_storage_change_pending();
    for (unsigned d=0;!storage_pending && d<XHCI_HID_DEVICES;d++) if (g_hid_devices[d].used==1) {
        unsigned port=g_hid_devices[d].port;
        if (port==g_hid_storage_port) continue;
        u32 offset=0x400+(port-1)*16,status=mmio_read32(g_operational,offset);
        if (!(status&XHCI_PORT_CCS) || (status&XHCI_HID_PORT_CSC)) {
            /* CSC survives a disconnect/reconnect between polls. Acknowledge
               only this HID port's CSC, never PED, reset or other W1C bits. */
            if (status&XHCI_HID_PORT_CSC)
                mmio_write32(g_operational,offset,(status&~(XHCI_PORT_CHANGE_BITS|
                    XHCI_PORT_PED|XHCI_PORT_RESET|XHCI_PORT_WARM_RESET|(1U<<16)))|XHCI_HID_PORT_CSC);
            g_hid_seen[port]=0;hid_forget(d);retired=1;break;
        }
    }
    struct XhciTrb event;
    /* Do not consume the storage owner's port notification or clear PORTSC.
       Its next synchronous operation can drain it; HID reports already queued
       remain deliverable while that notification is at the event-ring head. */
    for (unsigned n=0;n<XHCI_EVENT_TRBS && !hid_storage_change_pending() && next_event(&event,1);n++)
        (void)xhci_hid_event(&event);
    int result=0;
    for (unsigned i=0;!storage_pending && !retired && i<XHCI_HID_ENDPOINTS;i++) {
        struct XhciHidEndpoint* e=&g_hid_endpoints[i];
        if (e->used==1 && e->failed) {hid_forget(e->device);retired=1;break;}
    }
    for (unsigned i=0;i<XHCI_HID_ENDPOINTS;i++) {
        struct XhciHidEndpoint* e=&g_hid_endpoints[i];
        if (e->removed) {
            *out=(struct UsbHidReport){.id=i,.kind=USB_HID_REMOVED};
            e->removed=0;result=1;
            if (!g_hid_devices[e->device].used) e->used=0;
            break;
        }
    }
    while (!result && g_hid_read!=g_hid_write) {
        *out=g_hid_queue[g_hid_read++%XHCI_HID_QUEUE];
        if (out->kind) result=1;
    }
    u32 now=hid_clock_us();
    if (!result && !retired && !hid_storage_change_pending() && (int)(now-g_hid_scan_due)>=0) {
        g_hid_scan_due=now+250000;
        hid_scan_port(g_hid_scan_port);
        if (++g_hid_scan_port>g_max_ports) g_hid_scan_port=1;
    }
    g_error_stage=error;g_hid_inside=0;
    return result;
}

const struct UsbHidHost* usb_hid_host(void) {
    static const struct UsbHidHost api={USB_HID_HOST_VERSION,sizeof(struct UsbHidHost),
        hid_host_init,hid_host_next,hid_clock_us};
    return &api;
}
#endif
#endif
