#include "usb_host.h"
#include "../../../../../kernel/core/disk/disk_recovery.h"
#include "../../../../../kernel/core/disk/disk_driver.h"
#include "scsi_cache.h"
#include "../USBSTACK.LIB/usb_device_host.h"
#include "../DWC2.LIB/usb_hid_host.h"
#ifndef SDOS_BOOT_NO_HID
#include "../USBSTACK.LIB/hid_interface.h"
#endif

typedef unsigned long long u64;

#define PCI_CONFIG_ADDRESS 0x0CF8U
#define PCI_CONFIG_DATA 0x0CFCU
#define PCI_VENDOR_INTEL 0x8086U

#define XHCI_CLASS_CODE 0x0C0330U
#define XHCI_CMD_RUN 0x00000001U
#define XHCI_CMD_RESET 0x00000002U
#define XHCI_STS_HALTED 0x00000001U
#define XHCI_STS_CNR 0x00000800U
#define XHCI_CRCR_ABORT 0x00000004U
#define XHCI_CRCR_RUNNING 0x00000008U
#define XHCI_COMMAND_WAIT_MS 2000U
#define XHCI_BOOT_COMMAND_WAIT_MS 10000U
#define XHCI_COMMAND_ABORT_WAIT_MS 5000U
/* A stick that tidies up after long writing may not answer for many seconds. Giving up takes the
   system's drive away, so it gets as long as other systems allow. */
#define XHCI_TRANSFER_WAIT_MS 5000U
#define XHCI_DRIVE_WAIT_MS 30000U
/* For Address Device the controller talks to the stick. Without an answer in time nothing can be
   known about the controller any more, and the drive stays away until a restart. */
#define XHCI_RECOVERY_COMMAND_WAIT_MS 5000U
#define XHCI_PORT_CCS 0x00000001U
#define XHCI_PORT_PED 0x00000002U
#define XHCI_PORT_RESET 0x00000010U
#define XHCI_PORT_POWER 0x00000200U
#define XHCI_PORT_CHANGE_BITS 0x00FE0000U
#define XHCI_PORT_WARM_RESET 0x80000000U

#define TRB_CYCLE 0x00000001U
#define TRB_TOGGLE_CYCLE 0x00000002U
#define TRB_ISP 0x00000004U
#define TRB_IOC 0x00000020U
#define TRB_IDT 0x00000040U
#define TRB_DIR_IN 0x00010000U
#define TRB_TYPE_SHIFT 10U
#define TRB_TYPE_NORMAL 1U
#define TRB_TYPE_SETUP 2U
#define TRB_TYPE_DATA 3U
#define TRB_TYPE_STATUS 4U
#define TRB_TYPE_LINK 6U
#define TRB_TYPE_ENABLE_SLOT 9U
#define TRB_TYPE_ADDRESS_DEVICE 11U
#define TRB_TYPE_CONFIGURE_ENDPOINT 12U
#define TRB_TYPE_EVALUATE_CONTEXT 13U
#define TRB_TYPE_RESET_ENDPOINT 14U
#define TRB_TYPE_SET_DEQUEUE 16U
#define TRB_TYPE_TRANSFER_EVENT 32U
#define TRB_TYPE_COMMAND_COMPLETION 33U
#define TRB_COMPLETION_SUCCESS 1U
#define TRB_COMPLETION_STALL 6U
#define TRB_COMPLETION_SHORT_PACKET 13U
#define TRB_COMPLETION_COMMAND_RING_STOPPED 24U

#define USB_REQ_GET_DESCRIPTOR 6U
#define USB_REQ_SET_CONFIGURATION 9U
#define USB_DESC_DEVICE 1U
#define USB_DESC_CONFIGURATION 2U
#define USB_DESC_INTERFACE 4U
#define USB_DESC_ENDPOINT 5U
#define USB_CLASS_MASS_STORAGE 8U
#define USB_MSC_SUBCLASS_SCSI 6U
#define USB_MSC_PROTOCOL_BULK_ONLY 0x50U

#define SCSI_TEST_UNIT_READY 0x00U
#define SCSI_READ_CAPACITY_10 0x25U
#define SCSI_READ_10 0x28U
#define SCSI_WRITE_10 0x2AU

#define XHCI_RING_TRBS 256U
#define XHCI_EVENT_TRBS 256U
#define XHCI_MAX_SLOTS 32U
#define XHCI_MAX_SCRATCHPADS 64U

#define INTEL_XUSB2PR 0xD0U
#define INTEL_XUSB2PRM 0xD4U
#define INTEL_USB3_PSSEN 0xD8U
#define INTEL_USB3PRM 0xDCU
#define XHCI_HC_BIOS_OWNED 0x00010000U
#define XHCI_HC_OS_OWNED 0x01000000U
#define XHCI_LEGACY_DISABLE_SMI \
    ((0x7U << 1) | (0xFFU << 5) | (0x7U << 17))
#define XHCI_LEGACY_SMI_EVENTS (0x7U << 29)
#define USB_CONFIG_BUFFER_SIZE 512U
#define USB_SECTOR_SIZE 512U

struct XhciTrb {
    u32 parameter_low;
    u32 parameter_high;
    u32 status;
    u32 control;
} __attribute__((packed));

struct XhciErstEntry {
    u32 address_low;
    u32 address_high;
    u32 size;
    u32 reserved;
} __attribute__((packed));

struct XhciRing {
    struct XhciTrb* trbs;
    u32 count;
    u32 enqueue;
    u8 cycle;
};

struct UsbSetup {
    u8 request_type;
    u8 request;
    u16 value;
    u16 index;
    u16 length;
} __attribute__((packed));

struct UsbMscCbw {
    u32 signature;
    u32 tag;
    u32 transfer_length;
    u8 flags;
    u8 lun;
    u8 command_length;
    u8 command[16];
} __attribute__((packed));

struct UsbMscCsw {
    u32 signature;
    u32 tag;
    u32 residue;
    u8 status;
} __attribute__((packed));

static volatile u8* g_mmio;
static volatile u8* g_operational;
static volatile u8* g_runtime;
static volatile u32* g_doorbells;
static u32 g_context_size;
static u32 g_max_ports;
static u32 g_slot_id;
static u32 g_port_id;
static u32 g_device_speed;
static u32 g_ep0_mps;
static u32 g_bulk_in_dci;
static u32 g_bulk_out_dci;
static u16 g_bulk_in_mps;
static u16 g_bulk_out_mps;
static u32 g_msc_tag;
static u32 g_sector_count;
/* Cache only the working query/command, never a previous WCE=0 response. */
static u8 g_flush_method;
static u32 g_msc_phase, g_msc_failure_phase, g_msc_failure_opcode;
static u32 g_msc_failure_completion, g_msc_failure_residue;
static int g_status;
static const char* g_error_stage = "not started";
static u32 g_connected_ports;
static u32 g_enabled_ports;
static u8 g_pci_bus;
static u8 g_pci_slot;
static u8 g_pci_func;
static u32 g_intel_usb2_route;
static u32 g_intel_usb3_route;
static int g_intel_ports_routed;
static int g_intel_usb3_route_valid;
static int g_intel_usb2_route_failed;
static u32 g_debug_port;
static u32 g_debug_speed;
static u32 g_debug_portsc_before;
static u32 g_debug_portsc_after;
static u32 g_debug_transfer_completion;
static u32 g_debug_transfer_residual;
static u32 g_debug_transfer_event;
static u32 g_debug_descriptor_fail_ports;
static u32 g_debug_transfer_trb_type;
static u32 g_control_actual;
static u32 g_descriptor_probe_length;
static u32 g_enumeration_attempt;
static struct UsbHostPortDebug g_port_debug[32];
static const struct UsbHostPortDebug* g_failed_port;

static u64 g_dcbaa[256] __attribute__((aligned(64)));
static u64 g_scratchpad_pointers[XHCI_MAX_SCRATCHPADS] __attribute__((aligned(64)));
static u8 g_scratchpad_buffers[XHCI_MAX_SCRATCHPADS][4096] __attribute__((aligned(4096)));
static struct XhciTrb g_command_trbs[XHCI_RING_TRBS] __attribute__((aligned(4096)));
static struct XhciTrb g_event_trbs[XHCI_EVENT_TRBS] __attribute__((aligned(4096)));
static struct XhciTrb g_ep0_trbs[XHCI_RING_TRBS] __attribute__((aligned(4096)));
static struct XhciTrb g_bulk_in_trbs[XHCI_RING_TRBS] __attribute__((aligned(4096)));
static struct XhciTrb g_bulk_out_trbs[XHCI_RING_TRBS] __attribute__((aligned(4096)));
static struct XhciErstEntry g_erst[1] __attribute__((aligned(64)));
static u8 g_input_context[4096] __attribute__((aligned(64)));
static u8 g_device_context[4096] __attribute__((aligned(64)));
static u8 g_device_descriptor[64] __attribute__((aligned(64)));
static u8 g_config_descriptor[USB_CONFIG_BUFFER_SIZE] __attribute__((aligned(64)));
/* Retained i686 shares BOOT2 low RAM; both modes keep multi-sector BOT I/O. */
#ifdef SDOS_BOOT_USB_RETAINED
#define USB_STORAGE_BOUNCE_SECTORS 32U
#else
#define USB_STORAGE_BOUNCE_SECTORS 64U
#endif
/* Pinned until Disable Slot on failure; alignment prevents a 64-KiB crossing. */
static u8 g_scsi_buffer[USB_STORAGE_BOUNCE_SECTORS * USB_SECTOR_SIZE]
    __attribute__((aligned(USB_STORAGE_BOUNCE_SECTORS * USB_SECTOR_SIZE)));
static struct UsbMscCbw g_cbw __attribute__((aligned(64)));
static struct UsbMscCsw g_csw __attribute__((aligned(64)));

static struct XhciRing g_command_ring;
static struct XhciRing g_ep0_ring;
static struct XhciRing g_bulk_in_ring;
static struct XhciRing g_bulk_out_ring;
static u32 g_event_dequeue;
static u8 g_event_cycle;
static int g_controller_ready;
static unsigned g_sync_active;
static u32 g_recovery_wait_ms, g_command_timeout_epoch;
static int g_command_quarantined;
static int g_boot_enumerating;
static u32 g_debug_command_type, g_debug_command_completion;
static u32 g_debug_command_status, g_debug_command_ring, g_debug_command_recovery;
static int g_storage_dma_blocked;
static int storage_io_allowed(void);
static void storage_io_failed(void);
static void storage_recovery_seed(void);
static inline int storage_port_reserved(u32 port);
static int xhci_hid_event(const struct XhciTrb* event);
static int vendor_event(const struct XhciTrb* event);
static inline int vendor_port_owned(u32 port);
static inline void vendor_port_changed(u32 port);
static inline int xhci_hid_busy(void);
static inline int xhci_hid_owns_port(u32 port);
static inline int xhci_hid_claimed_port(u32 port);

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u32 inl(u16 port) {
    u32 value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void memory_set(void* ptr, u8 value, usize size) {
    u8* p = (u8*)ptr;
    usize i;
    for (i = 0; i < size; i++) {
        p[i] = value;
    }
}

static void memory_copy(void* dst, const void* src, usize size) {
    u8* d = (u8*)dst;
    const u8* s = (const u8*)src;
    usize i;
    for (i = 0; i < size; i++) {
        d[i] = s[i];
    }
}

void* memcpy(void* dst, const void* src, usize size) {
    memory_copy(dst, src, size);
    return dst;
}

void* memset(void* dst, int value, usize size) {
    memory_set(dst, (u8)value, size);
    return dst;
}

static u32 read_be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static void write_be32(u8* p, u32 value) {
    p[0] = (u8)(value >> 24);
    p[1] = (u8)(value >> 16);
    p[2] = (u8)(value >> 8);
    p[3] = (u8)value;
}

static void write_be16(u8* p, u16 value) {
    p[0] = (u8)(value >> 8);
    p[1] = (u8)value;
}

static u32 phys32(const void* ptr) {
    return (u32)(usize)ptr;
}

static void io_wait(u32 loops) {
    u32 i;
    for (i = 0; i < loops; i++) {
        __asm__ volatile ("pause");
    }
}

static void delay_ms(u32 milliseconds) {
    u8 speaker_state = inb(0x61U);

    while (milliseconds != 0U) {
        u32 chunk = milliseconds > 50U ? 50U : milliseconds;
        u16 count = (u16)(chunk * 1193U);
        u32 start_guard = 0U;
        u32 finish_guard = 0U;

        outb(0x61U, (u8)(speaker_state & ~0x03U));
        outb(0x43U, 0xB0U);
        outb(0x42U, (u8)count);
        outb(0x42U, (u8)(count >> 8));
        outb(0x61U, (u8)((speaker_state & ~0x02U) | 0x01U));
        while ((inb(0x61U) & 0x20U) != 0U &&
               start_guard++ < 1000000U) {
            __asm__ volatile ("pause");
        }
        while ((inb(0x61U) & 0x20U) == 0U &&
               finish_guard++ < 10000000U) {
            __asm__ volatile ("pause");
        }
        milliseconds -= chunk;
    }
    outb(0x61U, speaker_state);
}

static u32 mmio_read32(volatile u8* base, u32 offset) {
    return *(volatile u32*)(base + offset);
}

static void mmio_write32(volatile u8* base, u32 offset, u32 value) {
    *(volatile u32*)(base + offset) = value;
    (void)*(volatile u32*)(base + offset);
}

static void mmio_write64(volatile u8* base, u32 offset, u64 value) {
    mmio_write32(base, offset, (u32)value);
    mmio_write32(base, offset + 4U, (u32)(value >> 32));
}

static u32 pci_read32(u8 bus, u8 slot, u8 func, u8 offset) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  ((u32)offset & 0xFCU);
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_write32(u8 bus, u8 slot, u8 func, u8 offset, u32 value) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  ((u32)offset & 0xFCU);
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

static void pci_set_power_d0(u8 bus, u8 slot, u8 func) {
    u32 status_command = pci_read32(bus, slot, func, 0x04U);
    u8 capability;
    u32 guard = 0U;

    if ((status_command & 0x00100000U) == 0U) {
        return;
    }
    capability = (u8)(pci_read32(bus, slot, func, 0x34U) & 0xFCU);
    while (capability >= 0x40U && guard++ < 48U) {
        u32 header = pci_read32(bus, slot, func, capability);
        u8 id = (u8)(header & 0xFFU);
        u8 next = (u8)((header >> 8) & 0xFCU);
        if (id == 0x01U) {
            u8 pmcsr_offset = (u8)(capability + 4U);
            u32 pmcsr = pci_read32(bus, slot, func, pmcsr_offset);
            if ((pmcsr & 0x03U) != 0U) {
                pci_write32(bus, slot, func, pmcsr_offset,
                            pmcsr & ~0x03U);
                io_wait(2000000U);
            }
            return;
        }
        if (next == 0U || next == capability) {
            break;
        }
        capability = next;
    }
}

static int has_xhci_controller(void) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 id = pci_read32((u8)bus, (u8)slot,
                                    (u8)func, 0x00U);
                u32 class_reg;
                if ((id & 0xFFFFU) == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                class_reg = pci_read32((u8)bus, (u8)slot,
                                       (u8)func, 0x08U);
                if ((class_reg >> 8) == XHCI_CLASS_CODE) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int find_xhci_controller(u8* out_bus, u8* out_slot, u8* out_func, u32* out_bar) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 id = pci_read32((u8)bus, (u8)slot, (u8)func, 0x00U);
                u32 class_reg;
                u32 bar0;
                u32 bar1 = 0;
                u32 bar;
                if ((id & 0xFFFFU) == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                class_reg = pci_read32((u8)bus, (u8)slot, (u8)func, 0x08U);
                if ((class_reg >> 8) != XHCI_CLASS_CODE) {
                    continue;
                }
                bar0 = pci_read32((u8)bus, (u8)slot, (u8)func, 0x10U);
                if ((bar0 & 1U) != 0U) {
                    continue;
                }
                if ((bar0 & 6U) == 4U) {
                    bar1 = pci_read32((u8)bus, (u8)slot, (u8)func, 0x14U);
                    if (bar1 != 0U) {
                        continue;
                    }
                }
                bar = bar0 & ~0x0FU;
                if (bar == 0U) {
                    continue;
                }
                *out_bus = (u8)bus;
                *out_slot = (u8)slot;
                *out_func = (u8)func;
                *out_bar = bar;
                return 1;
            }
        }
    }
    return 0;
}

static void xhci_route_intel_ports(u8 bus, u8 slot, u8 func) {
    u32 id = pci_read32(bus, slot, func, 0x00U);
    u32 usb2_mask;
    u32 usb3_mask;

    g_intel_ports_routed = 0;
    g_intel_usb3_route_valid = 0;
    g_intel_usb2_route_failed = 0;
    if ((id & 0xFFFFU) != PCI_VENDOR_INTEL) {
        return;
    }

    usb2_mask = pci_read32(bus, slot, func, INTEL_XUSB2PRM);
    usb3_mask = pci_read32(bus, slot, func, INTEL_USB3PRM);
    if (usb2_mask == 0xFFFFFFFFU) {
        return;
    }

    g_pci_bus = bus;
    g_pci_slot = slot;
    g_pci_func = func;
    g_intel_usb2_route = pci_read32(bus, slot, func, INTEL_XUSB2PR);
    g_intel_usb3_route = pci_read32(bus, slot, func, INTEL_USB3_PSSEN);

    if (usb3_mask != 0xFFFFFFFFU) {
        pci_write32(bus, slot, func, INTEL_USB3_PSSEN, usb3_mask);
        g_intel_usb3_route_valid = 1;
    }
    pci_write32(bus, slot, func, INTEL_XUSB2PR, usb2_mask);
    g_intel_ports_routed = 1;
    delay_ms(100U);
    if (usb2_mask != 0U &&
        (pci_read32(bus, slot, func, INTEL_XUSB2PR) & usb2_mask) !=
            usb2_mask) {
        g_intel_usb2_route_failed = 1;
    }
}

static void xhci_restore_intel_ports(void) {
    if (!g_intel_ports_routed) {
        return;
    }
    pci_write32(g_pci_bus, g_pci_slot, g_pci_func,
                INTEL_XUSB2PR, g_intel_usb2_route);
    if (g_intel_usb3_route_valid) {
        pci_write32(g_pci_bus, g_pci_slot, g_pci_func,
                    INTEL_USB3_PSSEN, g_intel_usb3_route);
    }
    g_intel_ports_routed = 0;
    g_intel_usb3_route_valid = 0;
    delay_ms(100U);
}

static void xhci_take_ownership(void) {
    u32 hcc = mmio_read32(g_mmio, 0x10U);
    u32 off = ((hcc >> 16) & 0xFFFFU) * 4U;
    u32 guard = 0;

    while (off != 0U && guard++ < 64U) {
        u32 cap = mmio_read32(g_mmio, off);
        u8 id = (u8)(cap & 0xFFU);
        u32 next = (cap >> 8) & 0xFFU;
        if (id == 1U) {
            u32 legacy = cap | XHCI_HC_OS_OWNED;
            u32 control;
            mmio_write32(g_mmio, off, legacy);
            for (guard = 0; guard < 1000U; guard++) {
                legacy = mmio_read32(g_mmio, off);
                if ((legacy & XHCI_HC_BIOS_OWNED) == 0U) {
                    break;
                }
                delay_ms(1U);
            }
            if ((legacy & XHCI_HC_BIOS_OWNED) != 0U) {
                legacy = (legacy | XHCI_HC_OS_OWNED) &
                         ~XHCI_HC_BIOS_OWNED;
                mmio_write32(g_mmio, off, legacy);
            }
            control = mmio_read32(g_mmio, off + 4U);
            control &= XHCI_LEGACY_DISABLE_SMI;
            control |= XHCI_LEGACY_SMI_EVENTS;
            mmio_write32(g_mmio, off + 4U, control);
            return;
        }
        if (next == 0U) {
            break;
        }
        off += next * 4U;
    }
}

static int wait_reg(volatile u8* base, u32 offset, u32 mask,
                    u32 expected, u32 timeout_ms) {
    u32 elapsed;
    for (elapsed = 0U; elapsed < timeout_ms; elapsed++) {
        if ((mmio_read32(base, offset) & mask) == expected) {
            return 1;
        }
        delay_ms(1U);
    }
    return 0;
}

static void ring_init(struct XhciRing* ring, struct XhciTrb* trbs, u32 count) {
    struct XhciTrb* link;
    memory_set(trbs, 0, (usize)count * sizeof(struct XhciTrb));
    ring->trbs = trbs;
    ring->count = count;
    ring->enqueue = 0U;
    ring->cycle = 1U;
    link = &trbs[count - 1U];
    link->parameter_low = phys32(trbs);
    link->parameter_high = 0U;
    link->status = 0U;
    link->control = (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | TRB_TOGGLE_CYCLE | TRB_CYCLE;
}

static u32 ring_push_ready(struct XhciRing* ring,
                          const struct XhciTrb* source, int ready) {
    u32 index = ring->enqueue;
    struct XhciTrb* dst = &ring->trbs[index];

    dst->parameter_low = source->parameter_low;
    dst->parameter_high = source->parameter_high;
    dst->status = source->status;
    __asm__ volatile ("" : : : "memory");
    *(volatile u32*)&dst->control = (source->control & ~TRB_CYCLE) |
                                  (ring->cycle ^ (ready ? 0U : 1U));

    ring->enqueue++;
    if (ring->enqueue >= ring->count - 1U) {
        ring->trbs[ring->count - 1U].control =
            (TRB_TYPE_LINK << TRB_TYPE_SHIFT) | TRB_TOGGLE_CYCLE | ring->cycle;
        ring->enqueue = 0U;
        ring->cycle ^= 1U;
    }
    return phys32(dst);
}

static u32 ring_push(struct XhciRing* ring, const struct XhciTrb* source) {
    return ring_push_ready(ring, source, 1);
}

static void ring_doorbell(u32 slot, u32 endpoint) {
    __asm__ volatile ("" : : : "memory");
    g_doorbells[slot] = endpoint;
    (void)g_doorbells[slot];
}

static int next_event(struct XhciTrb* out_event, u32 timeout) {
    u32 i;
    for (i = 0; i < timeout; i++) {
        volatile struct XhciTrb* event = &g_event_trbs[g_event_dequeue];
        u32 control = event->control;
        if ((control & TRB_CYCLE) == g_event_cycle) {
            /* DMA publishes ownership last. Read the payload only after
               observing the new cycle bit, before acknowledging the event. */
            __asm__ volatile ("" : : : "memory");
            out_event->parameter_low = event->parameter_low;
            out_event->parameter_high = event->parameter_high;
            out_event->status = event->status;
            out_event->control = control;
            g_event_dequeue++;
            if (g_event_dequeue >= XHCI_EVENT_TRBS) {
                g_event_dequeue = 0U;
                g_event_cycle ^= 1U;
            }
            mmio_write64(g_runtime, 0x20U + 0x18U,
                         (u64)phys32(&g_event_trbs[g_event_dequeue]) | 8U);
            return 1;
        }
        __asm__ volatile ("pause");
    }
    return 0;
}

static void command_failure(u32 command_address, u32 completion) {
    if(g_debug_command_type)return;
    g_debug_command_type=(((const struct XhciTrb*)(usize)command_address)->control>>10)&63U;
    g_debug_command_completion=completion;
    g_debug_command_status=g_operational?mmio_read32(g_operational,4):0;
    g_debug_command_ring=g_operational?mmio_read32(g_operational,0x18):0;
}

/* Cold enumeration only: recover the command queue, not endpoint DMA. The
   caller still needs a successful Disable Slot before reusing device buffers. */
static int recover_boot_command_ring(void) {
    struct XhciTrb event;
    int stopped=0;
    if(!g_boot_enumerating||!g_command_quarantined||!g_operational||g_sync_active)return 0;
    for(u32 i=1;i<=XHCI_MAX_SLOTS;i++)if(i!=g_slot_id&&g_dcbaa[i])return 0;
    g_debug_command_recovery=2; /* attempted, not yet safe */
    if(mmio_read32(g_operational,4)&(XHCI_STS_HALTED|(1U<<2)|(1U<<12)))return 0;
    if(!(mmio_read32(g_operational,0x18)&XHCI_CRCR_RUNNING))return 0;
    /* Some controllers latch abort only after both CRCR halves are written.
       Keep an owned pointer if CRR clears between the writes. No doorbell is
       issued until the stop barrier below and the subsequent ring reset. */
    mmio_write64(g_operational,0x18,(u64)phys32(g_command_trbs)|1U|XHCI_CRCR_ABORT);
    for(u32 elapsed=0;elapsed<XHCI_COMMAND_ABORT_WAIT_MS;elapsed++) {
        if(next_event(&event,1)) {
            u32 type=(event.control>>10)&63U;
            if(type==TRB_TYPE_COMMAND_COMPLETION&&
               (event.status>>24)==TRB_COMPLETION_COMMAND_RING_STOPPED&&
               !event.parameter_high&&event.parameter_low>=phys32(g_command_trbs)&&
               event.parameter_low<phys32(g_command_trbs)+sizeof(g_command_trbs)&&
               !(event.parameter_low&15U))stopped=1;
            else (void)xhci_hid_event(&event);
        }
        if(stopped&&!(mmio_read32(g_operational,0x18)&XHCI_CRCR_RUNNING)) {
            ring_init(&g_command_ring,g_command_trbs,XHCI_RING_TRBS);
            mmio_write64(g_operational,0x18,(u64)phys32(g_command_trbs)|1U);
            g_command_quarantined=0;
            g_debug_command_recovery=1;
            return 1;
        }
        delay_ms(1);
    }
    return 0;
}

static int wait_command(u32 command_address, u32* out_slot) {
    struct XhciTrb event;
    u32 timeout=g_recovery_wait_ms?XHCI_RECOVERY_COMMAND_WAIT_MS:
        (g_boot_enumerating?XHCI_BOOT_COMMAND_WAIT_MS:XHCI_COMMAND_WAIT_MS);
    for (u32 elapsed=0;;elapsed++) {
        /* Drain a bounded batch, then advance time with the PIT delay. Port or
           HID events must not consume milliseconds of the command's budget. */
        for(u32 drained=0;drained<XHCI_EVENT_TRBS;drained++) {
            if(!next_event(&event,g_recovery_wait_ms?1U:10000U))break;
            u32 type=(event.control>>TRB_TYPE_SHIFT)&0x3FU;
            if(xhci_hid_event(&event)||type!=TRB_TYPE_COMMAND_COMPLETION)continue;
            if(event.parameter_high||event.parameter_low!=command_address)continue;
            u32 completion=event.status>>24;
            if(out_slot)*out_slot=event.control>>24;
            if(completion!=TRB_COMPLETION_SUCCESS)command_failure(command_address,completion);
            return completion==TRB_COMPLETION_SUCCESS;
        }
        if(elapsed>=timeout)break;
        delay_ms(1U);
    }
    g_command_timeout_epoch++;
    g_command_quarantined=1;
    command_failure(command_address,0xffffffffU);
    return 0;
}

static int submit_command(const struct XhciTrb* command, u32* out_slot) {
    if(g_command_quarantined)return 0;
    g_sync_active++;
    u32 command_address = ring_push(&g_command_ring, command);
    ring_doorbell(0U, 0U);
    int result = wait_command(command_address, out_slot);
    g_sync_active--;
    return result;
}

/* The kernel lets other tasks run while the drive works; returns the ms that took, or 0.
   Only for transfers of the disk: they alone are started inside storage calls. */
static u32 (*g_pause)(void);
static int g_pause_allowed;
#ifdef SDOS_X86_64
void usb_host_set_pause_impl(u32 (*pause)(void)) {g_pause=pause;}
#endif
static int wait_transfer(u32 slot_id, u32 endpoint_id, u32 requested,
                         u32 first_trb, u32 data_trb, u32 last_trb,
                         u32* out_actual) {
    struct XhciTrb event;
    u32 elapsed;
    u32 actual = requested;
    int short_data = 0;
    if (out_actual) *out_actual = 0U;
    g_debug_transfer_completion = 0xFFFFFFFFU;
    g_debug_transfer_residual = requested;
    g_debug_transfer_event = 0U;
    g_debug_transfer_trb_type = 0U;
    u32 limit = g_recovery_wait_ms ? g_recovery_wait_ms :
        g_pause && g_pause_allowed ? XHCI_DRIVE_WAIT_MS : XHCI_TRANSFER_WAIT_MS;
    for (elapsed = 0U; elapsed < limit; elapsed++) {
        u32 type;
        u32 completion;
        u32 event_slot;
        u32 event_endpoint;
        if (!next_event(&event, g_recovery_wait_ms?1U:10000U)) {
            u32 passed = g_pause && g_pause_allowed && !g_recovery_wait_ms ? g_pause() : 0U;
            if (!passed) delay_ms(1U);
            /* Others may have had the processor for long: look at the drive
               often enough before giving up. */
            else elapsed += (passed > 20U ? 20U : passed) - 1U;
            continue;
        }
        type = (event.control >> TRB_TYPE_SHIFT) & 0x3FU;
        if (xhci_hid_event(&event)) continue;
        if (type != TRB_TYPE_TRANSFER_EVENT) {
            continue;
        }
        event_slot = event.control >> 24;
        event_endpoint = (event.control >> 16) & 0x1FU;
        if (event_slot != slot_id || event_endpoint != endpoint_id) {
            continue;
        }
        if ((event.control & 4U) || event.parameter_high != 0U ||
            (event.parameter_low != first_trb &&
             event.parameter_low != last_trb &&
             (data_trb == 0U || event.parameter_low != data_trb))) {
            continue;
        }
        g_debug_transfer_event = type | (event_endpoint << 8) | (event_slot << 16);
        g_debug_transfer_trb_type =
            (((const struct XhciTrb*)(usize)event.parameter_low)->control >>
             TRB_TYPE_SHIFT) & 0x3FU;
        completion = event.status >> 24;
        g_debug_transfer_completion = completion;
        g_debug_transfer_residual = event.status & 0x00FFFFFFU;
        if (completion != TRB_COMPLETION_SUCCESS &&
            completion != TRB_COMPLETION_SHORT_PACKET) {
            if(completion==TRB_COMPLETION_STALL&&
               g_debug_transfer_residual<=requested&&out_actual)
                *out_actual=requested-g_debug_transfer_residual;
            return 0;
        }
        if (completion == TRB_COMPLETION_SHORT_PACKET) {
            if (g_debug_transfer_residual > requested) return 0;
            actual = requested - g_debug_transfer_residual;
            short_data = 1;
        }
        /* An IN short packet completes only the Data TD. EP0 remains busy
           until the matching Status TD completes; never consume its event
           as completion of the next request. */
        if (event.parameter_low != last_trb) continue;
        if (!short_data) {
            if (g_debug_transfer_residual > requested) return 0;
            actual = requested - g_debug_transfer_residual;
        }
        if (out_actual) *out_actual = actual;
        return 1;
    }
    return 0;
}

static u32* input_context(u32 index) {
    return (u32*)(g_input_context + (usize)index * g_context_size);
}

static int xhci_control_on(u32 slot_id, struct XhciRing* ring,
                          const struct UsbSetup* setup, void* data, u32 length) {
    struct XhciTrb trb;
    u32 direction_in = (setup->request_type & 0x80U) != 0U;
    u32 actual = 0U;
    u32 first_trb;
    u32 data_trb = 0U;
    u32 last_trb;
    u32 start_cycle = ring->cycle;
    int result;

    g_sync_active++;
    memory_set(&trb, 0, sizeof(trb));
    memory_copy(&trb.parameter_low, setup, 8U);
    trb.status = 8U;
    /* Setup, data, and status are separate control-transfer TDs. The Setup
       Stage TRB has no CH bit (bit 4 is reserved for this TRB type). */
    trb.control = (TRB_TYPE_SETUP << TRB_TYPE_SHIFT) | TRB_IDT;
    if (length != 0U) {
        trb.control |= direction_in ? (3U << 16) : (2U << 16);
    }
    first_trb = ring_push_ready(ring, &trb, 0);

    if (length != 0U) {
        memory_set(&trb, 0, sizeof(trb));
        trb.parameter_low = phys32(data);
        trb.status = length;
        trb.control = TRB_TYPE_DATA << TRB_TYPE_SHIFT;
        if (direction_in) {
            trb.control |= TRB_DIR_IN | TRB_ISP;
        }
        data_trb = ring_push(ring, &trb);
    }

    memory_set(&trb, 0, sizeof(trb));
    trb.control = (TRB_TYPE_STATUS << TRB_TYPE_SHIFT) | TRB_IOC;
    if (length == 0U || !direction_in) {
        trb.control |= TRB_DIR_IN;
    }
    last_trb = ring_push(ring, &trb);

    /* Publish the Setup TRB only after the whole request is ready for DMA. */
    __asm__ volatile ("" : : : "memory");
    ((volatile struct XhciTrb*)(usize)first_trb)->control =
        (((struct XhciTrb*)(usize)first_trb)->control & ~TRB_CYCLE) | start_cycle;
    ring_doorbell(slot_id, 1U);
    result = wait_transfer(slot_id, 1U, length, first_trb, data_trb,
                           last_trb, &actual);
    g_control_actual = actual;
    g_sync_active--;
    return result;
}

static int xhci_control(const struct UsbSetup* setup, void* data, u32 length) {
    return xhci_control_on(g_slot_id, &g_ep0_ring, setup, data, length);
}

static int usb_get_descriptor(u8 type, u8 index, void* data, u16 length) {
    struct UsbSetup setup;
    setup.request_type = 0x80U;
    setup.request = USB_REQ_GET_DESCRIPTOR;
    setup.value = (u16)(((u16)type << 8) | index);
    setup.index = 0U;
    setup.length = length;
    return xhci_control(&setup, data, length);
}

static int usb_set_configuration(u8 configuration) {
    struct UsbSetup setup;
    setup.request_type = 0x00U;
    setup.request = USB_REQ_SET_CONFIGURATION;
    setup.value = configuration;
    setup.index = 0U;
    setup.length = 0U;
    return xhci_control(&setup, 0, 0U);
}

static int xhci_bulk_transfer(struct XhciRing* ring, u32 endpoint_id,
                              void* data, u32 length, int direction_in,
                              u32* out_actual) {
    struct XhciTrb trb;
    u32 address;
    g_sync_active++;
    memory_set(&trb, 0, sizeof(trb));
    trb.parameter_low = phys32(data);
    trb.status = length;
    trb.control = (TRB_TYPE_NORMAL << TRB_TYPE_SHIFT) | TRB_IOC;
    if (direction_in) {
        trb.control |= TRB_ISP;
    }
    address = ring_push(ring, &trb);
    ring_doorbell(g_slot_id, endpoint_id);
    g_pause_allowed = 1;
    int result = wait_transfer(g_slot_id, endpoint_id, length,
                              address, 0U, address, out_actual);
    g_pause_allowed = 0;
    g_sync_active--;
    return result;
}

#include "bot_recovery.h"

static int xhci_init_controller(void) {
    u8 bus;
    u8 slot;
    u8 func;
    u32 bar;
    u32 command;
    u32 cap_length;
    u32 hcs1;
    u32 hcs2;
    u32 dboff;
    u32 rtsoff;
    u32 max_slots;

    g_error_stage = "PCI MMIO BAR unavailable";
    if (!find_xhci_controller(&bus, &slot, &func, &bar)) {
        return 0;
    }

    g_error_stage = "PCI command enable";
    pci_set_power_d0(bus, slot, func);
    command = pci_read32(bus, slot, func, 0x04U);
    command |= 0x00000006U;
    pci_write32(bus, slot, func, 0x04U, command);

    g_error_stage = "capability register access";
    g_mmio = (volatile u8*)(usize)bar;
    cap_length = *(volatile u8*)g_mmio;
    if (cap_length < 0x20U) {
        return 0;
    }
    g_operational = g_mmio + cap_length;
    hcs1 = mmio_read32(g_mmio, 0x04U);
    hcs2 = mmio_read32(g_mmio, 0x08U);
    max_slots = hcs1 & 0xFFU;
    if (max_slots == 0U) {
        return 0;
    }
    if (max_slots > XHCI_MAX_SLOTS) {
        max_slots = XHCI_MAX_SLOTS;
    }
    g_max_ports = (hcs1 >> 24) & 0xFFU;
    g_context_size = (mmio_read32(g_mmio, 0x10U) & 0x04U) ? 64U : 32U;
    dboff = mmio_read32(g_mmio, 0x14U) & ~3U;
    rtsoff = mmio_read32(g_mmio, 0x18U) & ~0x1FU;
    g_doorbells = (volatile u32*)(g_mmio + dboff);
    g_runtime = g_mmio + rtsoff;

    g_error_stage = "BIOS ownership handoff";
    xhci_take_ownership();
    g_error_stage = "Intel USB port routing";
    xhci_route_intel_ports(bus, slot, func);

    g_error_stage = "controller halt";
    mmio_write32(g_operational, 0x00U,
                 mmio_read32(g_operational, 0x00U) & ~XHCI_CMD_RUN);
    if (!wait_reg(g_operational, 0x04U, XHCI_STS_HALTED,
                  XHCI_STS_HALTED, 1000U)) {
        return 0;
    }
    g_error_stage = "controller reset";
    mmio_write32(g_operational, 0x00U, XHCI_CMD_RESET);
    if (!wait_reg(g_operational, 0x00U, XHCI_CMD_RESET, 0U, 1000U) ||
        !wait_reg(g_operational, 0x04U, XHCI_STS_CNR, 0U, 1000U)) {
        return 0;
    }

    g_command_quarantined=0;
    memory_set(g_dcbaa, 0, sizeof(g_dcbaa));
    memory_set(g_scratchpad_pointers, 0, sizeof(g_scratchpad_pointers));
    memory_set(g_event_trbs, 0, sizeof(g_event_trbs));
    memory_set(g_input_context, 0, sizeof(g_input_context));
    memory_set(g_device_context, 0, sizeof(g_device_context));
    ring_init(&g_command_ring, g_command_trbs, XHCI_RING_TRBS);
    ring_init(&g_ep0_ring, g_ep0_trbs, XHCI_RING_TRBS);
    ring_init(&g_bulk_in_ring, g_bulk_in_trbs, XHCI_RING_TRBS);
    ring_init(&g_bulk_out_ring, g_bulk_out_trbs, XHCI_RING_TRBS);
    g_event_dequeue = 0U;
    g_event_cycle = 1U;

    g_erst[0].address_low = phys32(g_event_trbs);
    g_erst[0].address_high = 0U;
    g_erst[0].size = XHCI_EVENT_TRBS;
    g_erst[0].reserved = 0U;

    {
        u32 scratchpads = ((hcs2 >> 27) & 0x1FU) |
                          (((hcs2 >> 21) & 0x1FU) << 5);
        u32 i;
        g_error_stage = "scratchpad allocation";
        if (scratchpads > XHCI_MAX_SCRATCHPADS) {
            return 0;
        }
        if (scratchpads != 0U) {
            for (i = 0; i < scratchpads; i++) {
                g_scratchpad_pointers[i] =
                    (u64)phys32(g_scratchpad_buffers[i]);
            }
            g_dcbaa[0] = (u64)phys32(g_scratchpad_pointers);
        }
    }

    mmio_write32(g_operational, 0x08U, 1U);
    mmio_write64(g_operational, 0x18U,
                 (u64)phys32(g_command_trbs) | 1U);
    mmio_write64(g_operational, 0x30U, (u64)phys32(g_dcbaa));
    mmio_write32(g_operational, 0x38U, max_slots);

    mmio_write32(g_runtime, 0x20U + 0x08U, 1U);
    mmio_write64(g_runtime, 0x20U + 0x10U, (u64)phys32(g_erst));
    mmio_write64(g_runtime, 0x20U + 0x18U,
                 (u64)phys32(g_event_trbs));

    g_error_stage = "controller run";
    mmio_write32(g_operational, 0x04U, 0xFFFFFFFFU);
    mmio_write32(g_operational, 0x00U, XHCI_CMD_RUN);
    if (!wait_reg(g_operational, 0x04U, XHCI_STS_HALTED, 0U, 1000U)) {
        return 0;
    }
    {
        u32 port;
        for (port = 1U; port <= g_max_ports; port++) {
            u32 offset = 0x400U + (port - 1U) * 0x10U;
            mmio_write32(g_operational, offset,
                         XHCI_PORT_POWER | XHCI_PORT_CHANGE_BITS);
        }
    }
    delay_ms(100U);
    g_status = USB_HOST_STATUS_CONTROLLER;
    g_controller_ready = 1;
    g_error_stage = "root-port scan";
    return 1;
}

static void xhci_stop_controller(void) {
    g_controller_ready = 0;
    if (g_operational) {
        u32 command = mmio_read32(g_operational, 0x00U);
        command &= ~XHCI_CMD_RUN;
        mmio_write32(g_operational, 0x00U, command);
        (void)wait_reg(g_operational, 0x04U, XHCI_STS_HALTED,
                       XHCI_STS_HALTED, 1000U);
    }
    xhci_restore_intel_ports();
}

static int xhci_reset_port(u32 port, int force_reset) {
    u32 offset;
    u32 value;
    u32 reset_bit;
    u32 speed;
    u32 guard;

    if (port == 0U || port > g_max_ports) {
        return 0;
    }
    offset = 0x400U + (port - 1U) * 0x10U;
    value = mmio_read32(g_operational, offset);
    if ((value & XHCI_PORT_CCS) == 0U) {
        return 0;
    }
    if (g_enumeration_attempt == 1U) g_connected_ports++;
    speed = (value >> 10) & 0x0FU;
    g_debug_port = port;
    g_debug_speed = speed;
    g_debug_portsc_before = value;
    g_debug_portsc_after = value;
    /* An enabled USB2 port may still contain firmware's device address.
       Each enumeration attempt must put the device back in Default state. */
    if (speed < 4U || force_reset || (value & XHCI_PORT_PED) == 0U) {
        reset_bit = speed >= 4U ?
                    XHCI_PORT_WARM_RESET : XHCI_PORT_RESET;
        mmio_write32(g_operational, offset,
                     (value & XHCI_PORT_POWER) | reset_bit |
                     XHCI_PORT_CHANGE_BITS);
        delay_ms(60U);
        for (guard = 0U; guard < 500U; guard++) {
            value = mmio_read32(g_operational, offset);
            g_debug_portsc_after = value;
            if ((value & XHCI_PORT_CCS) == 0U) {
                g_error_stage =
                    "xHCI device disconnected during port reset";
                return 0;
            }
            if ((value & reset_bit) == 0U &&
                (value & XHCI_PORT_PED) != 0U) {
                break;
            }
            delay_ms(1U);
        }
        if (guard == 500U) {
            g_error_stage = speed >= 4U ?
                "xHCI SuperSpeed warm reset timed out" :
                "xHCI USB2 port reset timed out";
            return 0;
        }
        delay_ms(20U);
    }
    value = mmio_read32(g_operational, offset);
    g_debug_portsc_after = value;
    if ((value & XHCI_PORT_CCS) != 0U &&
        (value & XHCI_PORT_PED) != 0U) {
        mmio_write32(g_operational, offset,
                     (value & XHCI_PORT_POWER) | XHCI_PORT_CHANGE_BITS);
        g_port_id = port;
        g_device_speed = (value >> 10) & 0x0FU;
        g_debug_speed = g_device_speed;
        if (g_enumeration_attempt == 1U) g_enabled_ports++;
        delay_ms(20U);
        return 1;
    }
    g_error_stage = "connected xHCI port could not be enabled";
    return 0;
}

static int xhci_address_device(void) {
    struct XhciTrb command;
    u32* control;
    u32* slot;
    u32* ep0;

    memory_set(&command, 0, sizeof(command));
    command.control = TRB_TYPE_ENABLE_SLOT << TRB_TYPE_SHIFT;
    g_error_stage = "Enable Slot command";
    if (!submit_command(&command, &g_slot_id) || g_slot_id == 0U) {
        return 0;
    }
    if(g_slot_id>XHCI_MAX_SLOTS||g_dcbaa[g_slot_id]) {
        /* Never disable or overwrite another class driver's unexpected slot. */
        g_slot_id=0;g_command_quarantined=1;g_command_timeout_epoch++;return 0;
    }

    g_dcbaa[g_slot_id] = (u64)phys32(g_device_context);
    memory_set(g_input_context, 0, sizeof(g_input_context));
    memory_set(g_device_context, 0, sizeof(g_device_context));
    control = input_context(0U);
    slot = input_context(1U);
    ep0 = input_context(2U);
    control[1] = 0x00000003U;

    if (g_device_speed >= 4U) {
        g_ep0_mps = 512U;
    } else if (g_device_speed == 3U) {
        g_ep0_mps = 64U;
    } else {
        g_ep0_mps = 8U;
    }

    slot[0] = (g_device_speed << 20) | (1U << 27);
    slot[1] = g_port_id << 16;
    ep0[1] = (g_ep0_mps << 16) | (4U << 3) | (3U << 1);
    ep0[2] = phys32(g_ep0_trbs) | 1U;
    ep0[3] = 0U;
    ep0[4] = 8U;

    memory_set(&command, 0, sizeof(command));
    command.parameter_low = phys32(g_input_context);
    command.control = (TRB_TYPE_ADDRESS_DEVICE << TRB_TYPE_SHIFT) |
                      (g_slot_id << 24);
    g_error_stage = "Address Device command";
    if (!submit_command(&command, 0)) {
        return 0;
    }
    /* USB requires a recovery interval after assigning a device address. */
    delay_ms(10U);
    return 1;
}

static int xhci_update_ep0_mps(u32 new_mps) {
    struct XhciTrb command;
    u32* control;
    u32* ep0;
    if (new_mps == g_ep0_mps || new_mps == 0U) {
        return 1;
    }
    memory_set(g_input_context, 0, sizeof(g_input_context));
    control = input_context(0U);
    ep0 = input_context(2U);
    control[1] = 0x00000002U;
    /* Preserve xHC-owned endpoint state, especially its current dequeue
       pointer, and change only Max Packet Size. */
    memory_copy(ep0, g_device_context + g_context_size, g_context_size);
    ep0[1] = (ep0[1] & 0x0000FFFFU) | (new_mps << 16);
    memory_set(&command, 0, sizeof(command));
    command.parameter_low = phys32(g_input_context);
    command.control = (TRB_TYPE_EVALUATE_CONTEXT << TRB_TYPE_SHIFT) |
                      (g_slot_id << 24);
    if (!submit_command(&command, 0)) {
        return 0;
    }
    g_ep0_mps = new_mps;
    return 1;
}

static int parse_mass_storage_endpoints(u32 total_length) {
    u32 offset = 0U;
    int in_mass_interface = 0;
    g_bulk_in_dci = 0U;
    g_bulk_out_dci = 0U;

    while (offset + 2U <= total_length) {
        u8 length = g_config_descriptor[offset];
        u8 type = g_config_descriptor[offset + 1U];
        if (length < 2U || offset + length > total_length) {
            break;
        }
        if (type == USB_DESC_INTERFACE && length >= 9U) {
            in_mass_interface =
                g_config_descriptor[offset + 5U] == USB_CLASS_MASS_STORAGE &&
                g_config_descriptor[offset + 6U] == USB_MSC_SUBCLASS_SCSI &&
                g_config_descriptor[offset + 7U] == USB_MSC_PROTOCOL_BULK_ONLY;
        } else if (type == USB_DESC_ENDPOINT && length >= 7U &&
                   in_mass_interface &&
                   (g_config_descriptor[offset + 3U] & 0x03U) == 0x02U) {
            u8 address = g_config_descriptor[offset + 2U];
            u8 endpoint = address & 0x0FU;
            u16 mps = (u16)g_config_descriptor[offset + 4U] |
                      ((u16)g_config_descriptor[offset + 5U] << 8);
            u32 dci = (u32)endpoint * 2U +
                      (((address & 0x80U) != 0U) ? 1U : 0U);
            if ((address & 0x80U) != 0U) {
                g_bulk_in_dci = dci;
                g_bulk_in_mps = mps;
            } else {
                g_bulk_out_dci = dci;
                g_bulk_out_mps = mps;
            }
        }
        offset += length;
    }
    return g_bulk_in_dci != 0U && g_bulk_out_dci != 0U;
}

static void fill_bulk_endpoint_context(u32 dci, int direction_in,
                                       u16 max_packet,
                                       struct XhciRing* ring) {
    u32* ep = input_context(dci + 1U);
    u32 endpoint_type = direction_in ? 6U : 2U;
    ep[1] = ((u32)max_packet << 16) | (endpoint_type << 3) | (3U << 1);
    ep[2] = phys32(ring->trbs) | 1U;
    ep[3] = 0U;
    ep[4] = 1024U;
}

static int xhci_configure_mass_storage(void) {
    struct XhciTrb command;
    u32* control;
    u32* slot;
    u32 max_dci = g_bulk_in_dci > g_bulk_out_dci ?
                  g_bulk_in_dci : g_bulk_out_dci;

    memory_set(g_input_context, 0, sizeof(g_input_context));
    control = input_context(0U);
    slot = input_context(1U);
    control[1] = 1U | (1U << g_bulk_in_dci) | (1U << g_bulk_out_dci);
    /* Configure Endpoint requires the current slot context, not a newly
       synthesized one that drops xHC-maintained address and route state. */
    memory_copy(slot, g_device_context, g_context_size);
    slot[0] = (slot[0] & ~(0x1FU << 27)) | (max_dci << 27);
    fill_bulk_endpoint_context(g_bulk_in_dci, 1, g_bulk_in_mps,
                               &g_bulk_in_ring);
    fill_bulk_endpoint_context(g_bulk_out_dci, 0, g_bulk_out_mps,
                               &g_bulk_out_ring);

    memory_set(&command, 0, sizeof(command));
    command.parameter_low = phys32(g_input_context);
    command.control = (TRB_TYPE_CONFIGURE_ENDPOINT << TRB_TYPE_SHIFT) |
                      (g_slot_id << 24);
    return submit_command(&command, 0);
}

static int usb_enumerate_mass_storage(u16 probe_length) {
    u32 total_length;
    u32 ep0_mps;

    if (!xhci_address_device()) {
        return 0;
    }

    g_error_stage = "USB device descriptor header";
    memory_set(g_device_descriptor, 0, sizeof(g_device_descriptor));
    if (!usb_get_descriptor(USB_DESC_DEVICE, 0U, g_device_descriptor,
                            probe_length) || g_control_actual < 8U) {
        if (g_port_id != 0U && g_port_id <= 32U) {
            g_debug_descriptor_fail_ports |= 1U << (g_port_id - 1U);
        }
        return 0;
    }
    ep0_mps = g_device_speed >= 4U ?
              (g_device_descriptor[7] < 16U ?
               (1U << g_device_descriptor[7]) : 0U) :
              g_device_descriptor[7];
    if (g_device_descriptor[0] < 8U ||
        g_device_descriptor[1] != USB_DESC_DEVICE ||
        (g_device_speed >= 4U && g_device_descriptor[7] != 9U) ||
        (g_device_speed < 4U && ep0_mps != 8U && ep0_mps != 16U &&
         ep0_mps != 32U && ep0_mps != 64U)) {
        g_error_stage = "invalid USB device descriptor header";
        if (g_port_id != 0U && g_port_id <= 32U) {
            g_debug_descriptor_fail_ports |= 1U << (g_port_id - 1U);
        }
        return 0;
    }
    if (!xhci_update_ep0_mps(ep0_mps)) {
        g_error_stage = "endpoint zero configuration";
        return 0;
    }

    g_error_stage = "USB device descriptor";
    memory_set(g_device_descriptor + 8U, 0,
               sizeof(g_device_descriptor) - 8U);
    if (!usb_get_descriptor(USB_DESC_DEVICE, 0U, g_device_descriptor, 18U) ||
        g_control_actual < 18U) {
        if (g_port_id != 0U && g_port_id <= 32U) {
            g_debug_descriptor_fail_ports |= 1U << (g_port_id - 1U);
        }
        return 0;
    }
    if (g_port_id != 0U && g_port_id <= 32U) {
        g_debug_descriptor_fail_ports &= ~(1U << (g_port_id - 1U));
    }

    g_error_stage = "USB configuration header";
    memory_set(g_config_descriptor, 0, sizeof(g_config_descriptor));
    if (!usb_get_descriptor(USB_DESC_CONFIGURATION, 0U,
                            g_config_descriptor, 9U) || g_control_actual < 9U) {
        return 0;
    }
    total_length = (u32)g_config_descriptor[2] |
                   ((u32)g_config_descriptor[3] << 8);
    if (total_length < 9U || total_length > sizeof(g_config_descriptor)) {
        g_error_stage = "unsupported configuration descriptor size";
        return 0;
    }
    g_error_stage = "USB configuration descriptor";
    if (!usb_get_descriptor(USB_DESC_CONFIGURATION, 0U,
                            g_config_descriptor, (u16)total_length) ||
        g_control_actual < total_length) {
        return 0;
    }
    g_error_stage = "mass-storage BOT interface";
    if (!parse_mass_storage_endpoints(total_length)) {
        g_error_stage = "no supported storage interface (skipped)";
        return 2;
    }
    g_error_stage = "bulk endpoint configuration";
    if (!xhci_configure_mass_storage()) {
        return 0;
    }
    g_error_stage = "Set Configuration request";
    if (!usb_set_configuration(g_config_descriptor[5])) {
        return 0;
    }
    return 1;
}

static int xhci_disable_current_slot(void) {
    struct XhciTrb command;
    if(g_command_quarantined&&!recover_boot_command_ring())return 0;
    if (g_slot_id == 0U) {
        return 1;
    }
    memory_set(&command, 0, sizeof(command));
    command.control = (10U << TRB_TYPE_SHIFT) | (g_slot_id << 24);
    if (!submit_command(&command, 0)) {
        if(!g_boot_enumerating)g_error_stage = "Disable Slot failed; DMA buffers retained";
        return 0;
    }
    g_dcbaa[g_slot_id] = 0U;
    g_slot_id = 0U;
    return 1;
}

static void reset_device_rings(void) {
    g_storage_dma_blocked=0;
    g_flush_method=0;
    g_msc_phase=g_msc_failure_phase=0;
    ring_init(&g_ep0_ring, g_ep0_trbs, XHCI_RING_TRBS);
    ring_init(&g_bulk_in_ring, g_bulk_in_trbs, XHCI_RING_TRBS);
    ring_init(&g_bulk_out_ring, g_bulk_out_trbs, XHCI_RING_TRBS);
    g_bulk_in_dci = 0U;
    g_bulk_out_dci = 0U;
    g_bulk_in_mps = 0U;
    g_bulk_out_mps = 0U;
}

static int msc_command_data(const u8* command, u8 command_length,
                            void* data, u32 data_length, int direction_in,
                            u32* received) {
    u32 actual = 0U;
    u32 data_actual = 0U;
    if(received)*received=0;
    if(g_storage_dma_blocked)return 0;
    g_msc_phase=1;

    memory_set(&g_cbw, 0, sizeof(g_cbw));
    g_cbw.signature = 0x43425355U;
    g_cbw.tag = ++g_msc_tag;
    g_cbw.transfer_length = data_length;
    g_cbw.flags = direction_in ? 0x80U : 0x00U;
    g_cbw.lun = 0U;
    g_cbw.command_length = command_length;
    memory_copy(g_cbw.command, command, command_length);

    if (!xhci_bulk_transfer(&g_bulk_out_ring, g_bulk_out_dci,
                            &g_cbw, sizeof(g_cbw), 0, &actual) ||
        actual != sizeof(g_cbw)) {
        msc_transport_failed();
        return 0;
    }

    if (data_length != 0U) {
        g_msc_phase=2;
        if (direction_in) {
            int ok=xhci_bulk_transfer(&g_bulk_in_ring,g_bulk_in_dci,
                                      data,data_length,1,&actual);
            if(!ok&&g_debug_transfer_completion==TRB_COMPLETION_STALL&&
               g_debug_transfer_residual<=data_length&&actual<=data_length)
                ok=msc_clear_stall(&g_bulk_in_ring,g_bulk_in_dci);
            if(!ok||actual>data_length||(!received&&actual!=data_length)) {
                msc_transport_failed();
                return 0;
            }
            data_actual=actual;
        } else {
            if (!xhci_bulk_transfer(&g_bulk_out_ring, g_bulk_out_dci,
                                    data, data_length, 0, &actual) ||
                actual != data_length) {
                msc_transport_failed();
                return 0;
            }
        }
    }

    g_msc_phase=3;
    memory_set(&g_csw, 0, sizeof(g_csw));
    int status_ok=xhci_bulk_transfer(&g_bulk_in_ring,g_bulk_in_dci,
                                    &g_csw,sizeof(g_csw),1,&actual);
    /* BOT permits a stalled CSW pipe. Retry only the status read once, never
       the CBW or write payload. A partial CSW or timeout is not this case. */
    if(!status_ok&&g_debug_transfer_completion==TRB_COMPLETION_STALL&&
       g_debug_transfer_residual==sizeof(g_csw)&&!actual&&
       msc_clear_stall(&g_bulk_in_ring,g_bulk_in_dci)) {
        memory_set(&g_csw,0,sizeof(g_csw));
        status_ok=xhci_bulk_transfer(&g_bulk_in_ring,g_bulk_in_dci,
                                     &g_csw,sizeof(g_csw),1,&actual);
    }
    if(!status_ok||actual!=sizeof(g_csw)) {
        msc_transport_failed();
        return 0;
    }
    if(g_csw.signature!=0x53425355U||g_csw.tag!=g_cbw.tag||
       g_csw.status>1U||g_csw.residue>data_length) {
        msc_transport_failed();return 0;
    }
    /* BOT may pad a short metadata reply. CSW residue identifies relevant
       bytes. Some bridges leave residue zero on short metadata replies; only
       received bytes may reach the strict sense/cache-page parsers.
       Sector reads/writes never opt into this path. */
    if(received){
        u32 relevant=data_length-g_csw.residue;
        if(!direction_in||(g_csw.residue&&relevant>data_actual)){
            msc_transport_failed();return 0;
        }
        if(relevant>data_actual)relevant=data_actual;
        *received=relevant;
        return g_csw.status==0U;
    }
    return g_csw.status==0U&&g_csw.residue==0U;
}

static int msc_command(const u8* command,u8 command_length,
                       void* data,u32 data_length,int direction_in) {
    return msc_command_data(command,command_length,data,data_length,direction_in,0);
}

static int msc_prepare(void) {
    u8 command[16];
    u32 attempt;
    memory_set(command, 0, sizeof(command));
    command[0] = SCSI_TEST_UNIT_READY;
    for (attempt = 0; attempt < 10U; attempt++) {
        if (msc_command(command, 6U, 0, 0U, 1)) {
            break;
        }
        io_wait(100000U);
    }
    if (attempt == 10U) {
        return 0;
    }

    memory_set(command, 0, sizeof(command));
    memory_set(g_scsi_buffer, 0, sizeof(g_scsi_buffer));
    command[0] = SCSI_READ_CAPACITY_10;
    if (!msc_command(command, 10U, g_scsi_buffer, 8U, 1)) {
        return 0;
    }
    if (read_be32(g_scsi_buffer + 4U) != USB_SECTOR_SIZE) {
        return 0;
    }
    g_sector_count = read_be32(g_scsi_buffer) + 1U;
    return g_sector_count != 0U;
}

static int msc_read_sector_raw(u32 lba, void* out_sector) {
    u8 command[16];
    memory_set(command, 0, sizeof(command));
    command[0] = SCSI_READ_10;
    write_be32(command + 2U, lba);
    write_be16(command + 7U, 1U);
    return msc_command(command, 10U, out_sector, USB_SECTOR_SIZE, 1);
}

static u32 mbr_first_fat_lba(const u8* mbr) {
    u32 i;
    for (i = 0; i < 4U; i++) {
        const u8* entry = mbr + 446U + i * 16U;
        if (entry[4] == 0x0BU || entry[4] == 0x0CU) {
            u32 lba = (u32)entry[8] |
                      ((u32)entry[9] << 8) |
                      ((u32)entry[10] << 16) |
                      ((u32)entry[11] << 24);
            if (lba != 0U) {
                return lba;
            }
        }
    }
    return 0U;
}

static int msc_is_bios_boot_disk(void) {
    const u8* boot_mbr = (const u8*)(usize)0x00007C00U;
    u32 boot_signature;
    u32 usb_signature;
    if (!msc_read_sector_raw(0U, g_scsi_buffer)) {
        return 0;
    }
    if (g_scsi_buffer[510] != 0x55U || g_scsi_buffer[511] != 0xAAU ||
        mbr_first_fat_lba(g_scsi_buffer) == 0U) {
        return 0;
    }
    /* EFI does not leave a BIOS boot sector at 0000:7C00. In that case the
       first enumerated FAT USB disk is the firmware-selected boot medium. */
    if (boot_mbr[510] != 0x55U || boot_mbr[511] != 0xAAU ||
        mbr_first_fat_lba(boot_mbr) == 0U) return 1;
    boot_signature = (u32)boot_mbr[440] |
                     ((u32)boot_mbr[441] << 8) |
                     ((u32)boot_mbr[442] << 16) |
                     ((u32)boot_mbr[443] << 24);
    usb_signature = (u32)g_scsi_buffer[440] |
                    ((u32)g_scsi_buffer[441] << 8) |
                    ((u32)g_scsi_buffer[442] << 16) |
                    ((u32)g_scsi_buffer[443] << 24);
    return boot_signature == usb_signature &&
           mbr_first_fat_lba(boot_mbr) ==
               mbr_first_fat_lba(g_scsi_buffer);
}

int usb_host_probe_impl(void) {
    return has_xhci_controller();
}

static void save_port_result(int failure) {
    struct UsbHostPortDebug* result;
    if (g_debug_port == 0U || g_debug_port > 32U) return;
    result = &g_port_debug[g_debug_port - 1U];
    result->port = g_debug_port;
    result->speed = g_debug_speed;
    result->attempt = g_enumeration_attempt;
    result->completion = g_debug_transfer_completion;
    result->residual = g_debug_transfer_residual;
    result->event = g_debug_transfer_event;
    result->trb_type = g_debug_transfer_trb_type;
    result->portsc_before = g_debug_portsc_before;
    result->portsc_after = g_debug_portsc_after;
    result->request_bytes = g_descriptor_probe_length;
    result->stage = g_error_stage;
    if (failure && !g_failed_port) g_failed_port = result;
}

static int xhci_boot_storage_init(void) {
    u32 port;
    int found_mass_storage = 0;
    const char* device_error = 0;

    /* A kernel handoff or a late storage probe must not reset live HID/DMA. */
    if (g_controller_ready) return g_status == USB_HOST_STATUS_MASS_STORAGE ? 0 : -2;

    g_status = USB_HOST_STATUS_NONE;
    g_slot_id = 0U;
    g_msc_tag = 0x53444F53U;
    g_sector_count = 0U;
    g_connected_ports = 0U;
    g_enabled_ports = 0U;
    g_intel_usb2_route_failed = 0;
    g_debug_port = 0U;
    g_debug_speed = 0U;
    g_debug_portsc_before = 0U;
    g_debug_portsc_after = 0U;
    g_debug_transfer_completion = 0xFFFFFFFFU;
    g_debug_transfer_residual = 0U;
    g_debug_transfer_event = 0U;
    g_debug_descriptor_fail_ports = 0U;
    g_failed_port = 0;
    memory_set(g_port_debug, 0, sizeof(g_port_debug));
    g_error_stage = "PCI discovery";

    if (!xhci_init_controller()) {
        xhci_stop_controller();
        return -1;
    }

    for (port = 1U; port <= g_max_ports; port++) {
        int enumerated = 0;
        for (g_enumeration_attempt = 1U; g_enumeration_attempt <= 3U;
             g_enumeration_attempt++) {
            u32 connected_before = g_connected_ports;
            g_debug_transfer_completion = 0xFFFFFFFFU;
            g_debug_transfer_residual = 0U;
            g_debug_transfer_event = 0U;
            g_debug_transfer_trb_type = 0U;
            g_descriptor_probe_length = 0U;
            g_debug_command_type=g_debug_command_completion=0;
            g_debug_command_status=g_debug_command_ring=g_debug_command_recovery=0;
            g_error_stage = "root-port reset";
            if (!xhci_reset_port(port, g_enumeration_attempt > 1U)) {
                if (g_connected_ports != connected_before ||
                    g_enumeration_attempt > 1U) {
                    device_error = g_error_stage;
                    save_port_result(1);
                }
                break;
            }
            /* Low-speed USB has no bulk endpoints. Leave HID enumeration to
               its own driver rather than letting a mouse block disk discovery. */
            if(g_device_speed==2U) {
                g_error_stage="low-speed device (not storage; skipped)";
                save_port_result(0);enumerated=2;break;
            }
            reset_device_rings();
            g_descriptor_probe_length = 8U;
            if (g_device_speed >= 3U && g_enumeration_attempt > 1U) {
                g_descriptor_probe_length = g_enumeration_attempt == 2U ? 18U : 64U;
            }
            enumerated = usb_enumerate_mass_storage((u16)g_descriptor_probe_length);
            if (enumerated == 1) break;
            if (enumerated == 0 && g_enumeration_attempt == 3U) {
                device_error = g_error_stage;
            }
            save_port_result(enumerated == 0 && g_enumeration_attempt == 3U);
            if (!xhci_disable_current_slot()) {
                save_port_result(1);
                xhci_stop_controller();
                return -2;
            }
            if (enumerated == 2) break;
            delay_ms(100U);
        }
        if (enumerated != 1) continue;
        if (port <= 32U) g_debug_descriptor_fail_ports &= ~(1U << (port - 1U));
        found_mass_storage = 1;
        g_error_stage = "SCSI mass-storage initialization";
        if (!msc_prepare()) {
            device_error = g_error_stage;
            save_port_result(1);
            if (!xhci_disable_current_slot()) {
                save_port_result(1);
                xhci_stop_controller();
                return -2;
            }
            continue;
        }
        g_error_stage = "boot-disk matching";
        if (msc_is_bios_boot_disk()) {
            g_status = USB_HOST_STATUS_MASS_STORAGE;
            g_error_stage = "ready";
            storage_recovery_seed();
            save_port_result(0);
            return 0;
        }
        device_error = g_error_stage;
        save_port_result(1);
        if (!xhci_disable_current_slot()) {
            save_port_result(1);
            xhci_stop_controller();
            return -2;
        }
    }
    if (g_failed_port) {
        g_error_stage = g_failed_port->stage;
    } else if (device_error) {
        g_error_stage = device_error;
    } else if (g_connected_ports == 0U) {
        g_error_stage = g_intel_usb2_route_failed ?
            "Intel rejected xHCI USB2 port routing" :
            "no connected device in xHCI port status";
    } else if (g_enabled_ports == 0U) {
        g_error_stage = "connected xHCI ports failed reset/enable";
    } else {
        g_error_stage = "no supported mass-storage device";
    }
    xhci_stop_controller();
    return found_mass_storage ? -3 : -2;
}

int usb_host_init_impl(void) {
    if(g_controller_ready)return g_status==USB_HOST_STATUS_MASS_STORAGE?0:-2;
    g_boot_enumerating=1;
    int result=xhci_boot_storage_init();
    g_boot_enumerating=0;
    return result;
}

static int msc_sectors(u32 lba, u32 count, void* data, int input) {
    if (g_status != USB_HOST_STATUS_MASS_STORAGE || !data || !count ||
        count > 64U || lba >= g_sector_count || count > g_sector_count-lba) return 0;
    for (u32 done = 0; done < count;) {
        u8 command[10] = {0};
        u32 sectors = count - done;
        if (sectors > USB_STORAGE_BOUNCE_SECTORS) sectors = USB_STORAGE_BOUNCE_SECTORS;
        u32 bytes = sectors * USB_SECTOR_SIZE;
        u8* caller = (u8*)data + done * USB_SECTOR_SIZE;
        if (!storage_io_allowed()) return 0;
        command[0] = input ? SCSI_READ_10 : SCSI_WRITE_10;
        write_be32(command + 2U, lba + done);
        write_be16(command + 7U, (u16)sectors);
        if (!input) memory_copy(g_scsi_buffer, caller, bytes);
        if (!msc_command(command, sizeof(command), g_scsi_buffer, bytes, input)) {
            storage_io_failed();
            return 0;
        }
        if (!storage_io_allowed()) return 0;
        if (input) memory_copy(caller, g_scsi_buffer, bytes);
        done += sectors;
    }
    return 1;
}

int usb_host_read_sector_impl(u32 lba, void* out_sector) {
    return msc_sectors(lba, 1U, out_sector, 1);
}

int usb_host_write_sector_impl(u32 lba, const void* in_sector) {
    return msc_sectors(lba, 1U, (void*)in_sector, 0);
}

int usb_host_read_sectors_impl(u32 lba, u32 count, void* out) {
    return msc_sectors(lba,count,out,1);
}

int usb_host_write_sectors_impl(u32 lba, u32 count, const void* in) {
    return msc_sectors(lba,count,(void*)in,0);
}

static int msc_flush_unsupported(void) {
    const u8 command[6]={0x03U,0,0,0,18,0};
    u32 received=0;
    memory_set(g_scsi_buffer,0,18);
    if(!msc_command_data(command,sizeof(command),g_scsi_buffer,18,1,&received)||
       !storage_io_allowed()||received<8)return 0;
    const u8* sense=g_scsi_buffer;
    u32 total=8U+sense[7];
    if(total>received)return 0;
    u8 key,asc,ascq;
    if((sense[0]&0x7fU)==0x70U){
        if(total<14)return 0;
        key=sense[2];asc=sense[12];ascq=sense[13];
    }else if(sense[0]==0x72U){
        for(u32 at=8;at<total;){
            if(total-at<2||2U+sense[at+1]>total-at)return 0;
            at+=2U+sense[at+1];
        }
        key=sense[1];asc=sense[2];ascq=sense[3];
    }else return 0; /* Deferred/unknown sense cannot classify this command. */
    return key==5U&&(asc==0x20U||asc==0x24U)&&ascq==0;
}

static int msc_flush_command(u8 opcode) {
    u8 command[16]={0};command[0]=opcode;
    int ok=msc_command(command,opcode==0x35U?10U:16U,0,0,0);
    if(ok&&storage_io_allowed())return 1;
    if(!ok&&!g_storage_dma_blocked&&g_csw.status==1U&&g_csw.residue==0&&
       storage_io_allowed()&&msc_flush_unsupported())return 0;
    return -1;
}

static int msc_cache_write_through(int mode10) {
    u8 command[10]={0};u32 received=0;
    command[0]=mode10?0x5aU:0x1aU;
    command[2]=8U; /* Current caching page, not saved/default/changeable values. */
    command[mode10?8:4]=64U;
    memory_set(g_scsi_buffer,0,64);
    if(msc_command_data(command,mode10?10U:6U,g_scsi_buffer,64U,1,&received)){
        if(!storage_io_allowed())return -1;
        return scsi_cache_write_through(g_scsi_buffer,received,mode10);
    }
    if(!g_storage_dma_blocked&&g_csw.status==1U&&storage_io_allowed()&&
       msc_flush_unsupported())return 2; /* This MODE SENSE form is unsupported. */
    return -1;
}

int usb_host_flush_impl(void) {
    if(g_status!=USB_HOST_STATUS_MASS_STORAGE||!storage_io_allowed())return 0;
    g_msc_failure_phase=0;
    int rc;
    if(g_flush_method){
        rc=(g_flush_method==35U||g_flush_method==16U)?
            msc_flush_command(g_flush_method==35U?0x35U:0x91U):
            msc_cache_write_through(g_flush_method==10U);
        if(rc==1)return 1;
        if(rc<0)goto failed;
        /* A previously verified policy disappeared/changed. Do not mix proof
           from contradictory formats or continue writes under stale policy. */
        return DISK_FLUSH_UNSUPPORTED;
    }
    /* IMMED=0, LBA/count=0: synchronize the entire medium. Only definitive
       command rejection allows another method, never a timeout/ambiguous DMA. */
    rc=msc_flush_command(0x35U);
    if(rc==1){g_flush_method=35U;return 1;}
    if(rc<0)goto failed;
    rc=msc_cache_write_through(0);
    if(rc==1){g_flush_method=6U;return 1;}
    if(rc<0)goto failed;
    if(rc==2){
        rc=msc_cache_write_through(1);
        if(rc==1){g_flush_method=10U;return 1;}
        if(rc<0)goto failed;
    }
    rc=msc_flush_command(0x91U);
    if(rc==1){g_flush_method=16U;return 1;}
    if(rc<0)goto failed;
    /* Absence of a cache page is NOT proof of write-through operation. */
    return DISK_FLUSH_UNSUPPORTED;
failed:
    if(!g_msc_failure_phase)msc_transport_failed();
    storage_io_failed();
    return 0;
}

int usb_host_get_status_impl(void) {
    return g_status;
}

const char* usb_host_get_name_impl(void) {
    return "xHCI";
}

const char* usb_host_get_error_stage_impl(void) {
    return g_error_stage;
}

u32 usb_host_get_debug_impl(u32 index) {
    switch(index) {
        case 11: return g_debug_command_type;
        case 12: return g_debug_command_completion;
        case 13: return g_debug_command_status;
        case 14: return g_debug_command_ring;
        case 15: return g_debug_command_recovery;
    }
    if (g_status != USB_HOST_STATUS_MASS_STORAGE && g_failed_port) {
        switch (index) {
            case 0U: return g_failed_port->port;
            case 1U: return g_failed_port->speed;
            case 2U: return g_failed_port->portsc_before;
            case 3U: return g_failed_port->portsc_after;
            case 4U: return g_failed_port->completion;
            case 5U: return g_failed_port->residual;
            case 6U: return g_failed_port->event;
            case 8U: return g_failed_port->trb_type;
            case 9U: return g_failed_port->attempt;
            case 10U: return g_failed_port->request_bytes;
        }
    }
    switch (index) {
        case 0U: return g_debug_port;
        case 1U: return g_debug_speed;
        case 2U: return g_debug_portsc_before;
        case 3U: return g_debug_portsc_after;
        case 4U: return g_debug_transfer_completion;
        case 5U: return g_debug_transfer_residual;
        case 6U: return g_debug_transfer_event;
        case 7U: return g_debug_descriptor_fail_ports;
        case 8U: return g_debug_transfer_trb_type;
        case 9U: return g_enumeration_attempt;
        case 10U: return g_descriptor_probe_length;
        case 16U: return g_msc_failure_phase;
        case 17U: return g_msc_failure_opcode;
        case 18U: return g_msc_failure_completion;
        case 19U: return g_msc_failure_residue;
        default: return 0U;
    }
}

const struct UsbHostPortDebug* usb_host_get_port_debug_impl(u32 port) {
    if (port == 0U || port > 32U || g_port_debug[port - 1U].port == 0U) return 0;
    return &g_port_debug[port - 1U];
}

#include "common.h"
#include "vendor_device.h"
#include "storage_recovery.h"
