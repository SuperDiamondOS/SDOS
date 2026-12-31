#include "usb_host.h"

#define PCI_CONFIG_ADDRESS 0x0CF8U
#define PCI_CONFIG_DATA 0x0CFCU
#define EHCI_CLASS_CODE 0x0C0320U

#define EHCI_USBCMD 0x00U
#define EHCI_USBSTS 0x04U
#define EHCI_USBINTR 0x08U
#define EHCI_CTRLDSSEGMENT 0x10U
#define EHCI_PERIODICLISTBASE 0x14U
#define EHCI_ASYNCLISTADDR 0x18U
#define EHCI_CONFIGFLAG 0x40U
#define EHCI_PORTSC_BASE 0x44U

#define EHCI_CMD_RUN 0x00000001U
#define EHCI_CMD_RESET 0x00000002U
#define EHCI_CMD_ASYNC_ENABLE 0x00000020U
#define EHCI_CMD_ASYNC_ADVANCE 0x00000040U
#define EHCI_STS_HALTED 0x00001000U
#define EHCI_STS_ASYNC_ADVANCE 0x00000020U
#define EHCI_STS_ASYNC_STATUS 0x00008000U

#define EHCI_PORT_CONNECT 0x00000001U
#define EHCI_PORT_ENABLE 0x00000004U
#define EHCI_PORT_RESET 0x00000100U
#define EHCI_PORT_POWER 0x00001000U
#define EHCI_PORT_OWNER 0x00002000U
#define EHCI_PORT_CHANGE_BITS 0x0000002AU
#define EHCI_PORT_LINE_STATUS_MASK 0x00000C00U
#define EHCI_PORT_LINE_STATUS_K 0x00000400U
#define EHCI_HCS_PORT_POWER_CONTROL 0x00000010U

#define EHCI_LINK_TERMINATE 0x00000001U
#define EHCI_LINK_QH 0x00000002U
#define EHCI_QH_DTC 0x00004000U
#define EHCI_QH_HEAD 0x00008000U
#define EHCI_QH_SPEED_HIGH 0x00002000U
#define EHCI_QH_MULT_ONE 0x40000000U

#define EHCI_QTD_ACTIVE 0x00000080U
#define EHCI_QTD_HALTED 0x00000040U
#define EHCI_QTD_ERROR_MASK 0x0000007CU
#define EHCI_QTD_PID_OUT 0x00000000U
#define EHCI_QTD_PID_IN 0x00000100U
#define EHCI_QTD_PID_SETUP 0x00000200U
#define EHCI_QTD_CERR_3 0x00000C00U
#define EHCI_QTD_IOC 0x00008000U
#define EHCI_QTD_TOGGLE 0x80000000U

#define USB_REQ_GET_DESCRIPTOR 6U
#define USB_REQ_SET_ADDRESS 5U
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

#define USB_SECTOR_SIZE 512U
#define USB_CONFIG_BUFFER_SIZE 512U

struct EhciQtd {
    volatile u32 next;
    volatile u32 alt_next;
    volatile u32 token;
    volatile u32 buffer[5];
    volatile u32 ext_buffer[5];
} __attribute__((aligned(32)));

/* The controller expects this at byte 16 of the queue head. struct EhciQtd
   would be moved to byte 32 there, because it is aligned to 32 bytes. */
struct EhciOverlay {
    volatile u32 next;
    volatile u32 alt_next;
    volatile u32 token;
    volatile u32 buffer[5];
    volatile u32 ext_buffer[5];
};

struct EhciQh {
    volatile u32 horizontal;
    volatile u32 endpoint_chars;
    volatile u32 endpoint_caps;
    volatile u32 current_qtd;
    struct EhciOverlay overlay;
} __attribute__((aligned(32)));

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

static volatile u8* g_capability;
static volatile u8* g_operational;
static u32 g_port_count;
static u8 g_device_address;
static u8 g_bulk_in_endpoint;
static u8 g_bulk_out_endpoint;
static u16 g_bulk_in_mps;
static u16 g_bulk_out_mps;
static u8 g_bulk_in_toggle;
static u8 g_bulk_out_toggle;
static u32 g_sector_count;
static u32 g_msc_tag;
static int g_status;
static const char* g_error_stage = "not started";
static u32 g_connected_ports;
static u32 g_enabled_ports;
static int g_port_power_control;
static int g_has_companion;

static struct EhciQh g_async_head __attribute__((aligned(32)));
static struct EhciQh g_transfer_qh __attribute__((aligned(32)));
static struct EhciQtd g_qtd[3] __attribute__((aligned(32)));
static struct UsbSetup g_setup __attribute__((aligned(32)));
static u8 g_device_descriptor[64] __attribute__((aligned(32)));
static u8 g_config_descriptor[USB_CONFIG_BUFFER_SIZE] __attribute__((aligned(32)));
static u8 g_scsi_buffer[USB_SECTOR_SIZE] __attribute__((aligned(32)));
static struct UsbMscCbw g_cbw __attribute__((aligned(32)));
static struct UsbMscCsw g_csw __attribute__((aligned(32)));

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

static u32 phys32(const void* ptr) {
    return (u32)(usize)ptr;
}

static u32 read_be32(const u8* p) {
    return ((u32)p[0] << 24) |
           ((u32)p[1] << 16) |
           ((u32)p[2] << 8) |
           (u32)p[3];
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

static void delay_ms(u32 milliseconds) {
    u8 speaker_state = inb(0x61U);

    while (milliseconds != 0U) {
        u32 chunk = milliseconds > 50U ? 50U : milliseconds;
        u16 count = (u16)(chunk * 1193U);
        u32 start_guard = 0U;
        u32 finish_guard = 0U;

        /* PIT channel 2 is independent of the kernel timer interrupt. */
        outb(0x61U, (u8)(speaker_state & ~0x03U));
        outb(0x43U, 0xB0U);
        outb(0x42U, (u8)count);
        outb(0x42U, (u8)(count >> 8));
        outb(0x61U, (u8)((speaker_state & ~0x02U) | 0x01U));

        /* Mode 0 goes low while counting, then high at terminal count. */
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
                delay_ms(20U);
            }
            return;
        }
        if (next == 0U || next == capability) {
            break;
        }
        capability = next;
    }
}

static u32 mmio_read32(volatile u8* base, u32 offset) {
    return *(volatile u32*)(base + offset);
}

static void mmio_write32(volatile u8* base, u32 offset, u32 value) {
    *(volatile u32*)(base + offset) = value;
    (void)*(volatile u32*)(base + offset);
}

static int wait_reg(volatile u8* base, u32 offset,
                    u32 mask, u32 expected, u32 timeout) {
    u32 i;
    for (i = 0; i < timeout; i++) {
        if ((mmio_read32(base, offset) & mask) == expected) {
            return 1;
        }
        __asm__ volatile ("pause");
    }
    return 0;
}

static int find_ehci_from(u32 start_index, u8* out_bus, u8* out_slot,
                          u8* out_func, u32* out_bar,
                          u32* out_next_index) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 index = ((bus * 32U) + slot) * 8U + func;
                u32 id;
                u32 class_reg;
                u32 bar;
                if (index < start_index) {
                    continue;
                }
                id = pci_read32((u8)bus, (u8)slot, (u8)func, 0x00U);
                if ((id & 0xFFFFU) == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                class_reg = pci_read32((u8)bus, (u8)slot, (u8)func, 0x08U);
                if ((class_reg >> 8) != EHCI_CLASS_CODE) {
                    continue;
                }
                bar = pci_read32((u8)bus, (u8)slot, (u8)func, 0x10U);
                if ((bar & 1U) != 0U || (bar & 6U) == 4U) {
                    continue;
                }
                bar &= ~0x0FU;
                if (bar == 0U) {
                    continue;
                }
                *out_bus = (u8)bus;
                *out_slot = (u8)slot;
                *out_func = (u8)func;
                *out_bar = bar;
                if (out_next_index) {
                    *out_next_index = index + 1U;
                }
                return 1;
            }
        }
    }
    return 0;
}

static int has_legacy_companion(void) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0U; bus < 256U; bus++) {
        for (slot = 0U; slot < 32U; slot++) {
            for (func = 0U; func < 8U; func++) {
                u32 id = pci_read32((u8)bus, (u8)slot,
                                    (u8)func, 0x00U);
                u32 class_reg;
                u8 programming_interface;

                if ((id & 0xFFFFU) == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                class_reg = pci_read32((u8)bus, (u8)slot,
                                       (u8)func, 0x08U);
                if ((u16)(class_reg >> 16) != 0x0C03U) {
                    continue;
                }
                programming_interface = (u8)(class_reg >> 8);
                if (programming_interface == 0x00U) {
                    u32 bar = pci_read32((u8)bus, (u8)slot,
                                         (u8)func, 0x20U);
                    if ((bar & 1U) != 0U &&
                        (bar & ~0x1FU) != 0U) {
                        return 1;
                    }
                } else if (programming_interface == 0x10U) {
                    u32 bar = pci_read32((u8)bus, (u8)slot,
                                         (u8)func, 0x10U);
                    if ((bar & 1U) == 0U &&
                        (bar & ~0x0FU) != 0U) {
                        return 1;
                    }
                }
            }
        }
    }
    return 0;
}

static void ehci_take_ownership(u8 bus, u8 slot, u8 func) {
    u32 hcc_params = mmio_read32(g_capability, 0x08U);
    u8 eecp = (u8)((hcc_params >> 8) & 0xFFU);
    u32 guard;

    if (eecp == 0U) {
        return;
    }
    {
        u32 legacy = pci_read32(bus, slot, func, eecp);
        legacy |= 0x01000000U;
        pci_write32(bus, slot, func, eecp, legacy);
    }
    for (guard = 0; guard < 1000000U; guard++) {
        u32 legacy = pci_read32(bus, slot, func, eecp);
        if ((legacy & 0x00010000U) == 0U) {
            break;
        }
        __asm__ volatile ("pause");
    }
    pci_write32(bus, slot, func, (u8)(eecp + 4U), 0U);
}

static void qtd_set_buffer(struct EhciQtd* qtd, void* data) {
    u32 address = phys32(data);
    u32 page = address & ~0xFFFU;
    u32 i;
    qtd->buffer[0] = address;
    for (i = 1U; i < 5U; i++) {
        page += 0x1000U;
        qtd->buffer[i] = page;
    }
}

static void qtd_init(struct EhciQtd* qtd, u32 pid, void* data,
                     u32 length, u32 toggle, int ioc) {
    memory_set(qtd, 0, sizeof(*qtd));
    qtd->next = EHCI_LINK_TERMINATE;
    qtd->alt_next = EHCI_LINK_TERMINATE;
    qtd->token = EHCI_QTD_ACTIVE | EHCI_QTD_CERR_3 | pid |
                 (length << 16) |
                 (toggle ? EHCI_QTD_TOGGLE : 0U) |
                 (ioc ? EHCI_QTD_IOC : 0U);
    if (length != 0U) {
        qtd_set_buffer(qtd, data);
    }
}

static void qh_init(struct EhciQh* qh, u8 address, u8 endpoint,
                    u16 max_packet, struct EhciQtd* first) {
    memory_set(qh, 0, sizeof(*qh));
    qh->horizontal = phys32(&g_async_head) | EHCI_LINK_QH;
    qh->endpoint_chars =
        (u32)address |
        ((u32)endpoint << 8) |
        EHCI_QH_SPEED_HIGH |
        EHCI_QH_DTC |
        ((u32)max_packet << 16) |
        (4U << 28);
    qh->endpoint_caps = EHCI_QH_MULT_ONE;
    qh->current_qtd = 0U;
    qh->overlay.next = phys32(first);
    qh->overlay.alt_next = EHCI_LINK_TERMINATE;
    qh->overlay.token = 0U;
}

static void async_advance(void) {
    u32 command = mmio_read32(g_operational, EHCI_USBCMD);
    mmio_write32(g_operational, EHCI_USBSTS, EHCI_STS_ASYNC_ADVANCE);
    mmio_write32(g_operational, EHCI_USBCMD,
                 command | EHCI_CMD_ASYNC_ADVANCE);
    (void)wait_reg(g_operational, EHCI_USBSTS,
                   EHCI_STS_ASYNC_ADVANCE,
                   EHCI_STS_ASYNC_ADVANCE, 1000000U);
    mmio_write32(g_operational, EHCI_USBSTS, EHCI_STS_ASYNC_ADVANCE);
}

/* A transfer is looked at often first and then once in a millisecond: counting alone gave a slow
   stick only a fraction of a second on a fast processor. */
#define EHCI_FAST_CHECKS 1000000U
#define EHCI_TRANSFER_WAIT_MS 5000U

static int run_qh(struct EhciQh* qh, struct EhciQtd* last,
                  u32 requested, u32* out_actual) {
    u32 guard;
    u32 token;

    qh->horizontal = phys32(&g_async_head) | EHCI_LINK_QH;
    g_async_head.horizontal = phys32(qh) | EHCI_LINK_QH;
    __asm__ volatile ("" : : : "memory");

    for (guard = 0; guard < EHCI_FAST_CHECKS + EHCI_TRANSFER_WAIT_MS; guard++) {
        token = last->token;
        if ((token & EHCI_QTD_ACTIVE) == 0U) {
            break;
        }
        if (guard < EHCI_FAST_CHECKS) {
            __asm__ volatile ("pause");
        } else {
            delay_ms(1U);
        }
    }

    g_async_head.horizontal = phys32(&g_async_head) | EHCI_LINK_QH;
    async_advance();
    token = last->token;
    if (out_actual) {
        u32 remaining = (token >> 16) & 0x7FFFU;
        *out_actual = remaining <= requested ?
                      requested - remaining : 0U;
    }
    return guard < EHCI_FAST_CHECKS + EHCI_TRANSFER_WAIT_MS &&
           (token & (EHCI_QTD_ACTIVE | EHCI_QTD_ERROR_MASK)) == 0U;
}

static int ehci_control(u8 address, const struct UsbSetup* setup,
                        void* data, u32 length, u16 max_packet) {
    u32 direction_in = (setup->request_type & 0x80U) != 0U;
    struct EhciQtd* status_qtd;

    g_setup = *setup;
    qtd_init(&g_qtd[0], EHCI_QTD_PID_SETUP, &g_setup, 8U, 0U, 0);
    if (length != 0U) {
        qtd_init(&g_qtd[1],
                 direction_in ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT,
                 data, length, 1U, 0);
        qtd_init(&g_qtd[2],
                 direction_in ? EHCI_QTD_PID_OUT : EHCI_QTD_PID_IN,
                 0, 0U, 1U, 1);
        g_qtd[0].next = phys32(&g_qtd[1]);
        g_qtd[1].next = phys32(&g_qtd[2]);
        status_qtd = &g_qtd[2];
    } else {
        qtd_init(&g_qtd[1], EHCI_QTD_PID_IN, 0, 0U, 1U, 1);
        g_qtd[0].next = phys32(&g_qtd[1]);
        status_qtd = &g_qtd[1];
    }
    qh_init(&g_transfer_qh, address, 0U, max_packet, &g_qtd[0]);
    return run_qh(&g_transfer_qh, status_qtd, 0U, 0);
}

static int usb_get_descriptor(u8 address, u8 type, u8 index,
                              void* data, u16 length, u16 max_packet) {
    struct UsbSetup setup;
    setup.request_type = 0x80U;
    setup.request = USB_REQ_GET_DESCRIPTOR;
    setup.value = (u16)(((u16)type << 8) | index);
    setup.index = 0U;
    setup.length = length;
    return ehci_control(address, &setup, data, length, max_packet);
}

static int usb_set_address(u8 address) {
    struct UsbSetup setup;
    setup.request_type = 0x00U;
    setup.request = USB_REQ_SET_ADDRESS;
    setup.value = address;
    setup.index = 0U;
    setup.length = 0U;
    return ehci_control(0U, &setup, 0, 0U, 64U);
}

static int usb_set_configuration(u8 configuration) {
    struct UsbSetup setup;
    setup.request_type = 0x00U;
    setup.request = USB_REQ_SET_CONFIGURATION;
    setup.value = configuration;
    setup.index = 0U;
    setup.length = 0U;
    return ehci_control(g_device_address, &setup, 0, 0U, 64U);
}

static int bulk_transfer(u8 endpoint, u16 max_packet,
                         void* data, u32 length, int direction_in,
                         u8* toggle, u32* out_actual) {
    u32 packet_count;
    qtd_init(&g_qtd[0],
             direction_in ? EHCI_QTD_PID_IN : EHCI_QTD_PID_OUT,
             data, length, *toggle, 1);
    qh_init(&g_transfer_qh, g_device_address, endpoint,
            max_packet, &g_qtd[0]);
    if (!run_qh(&g_transfer_qh, &g_qtd[0], length, out_actual)) {
        return 0;
    }
    packet_count = ((*out_actual) + (u32)max_packet - 1U) /
                   (u32)max_packet;
    if ((packet_count & 1U) != 0U) {
        *toggle ^= 1U;
    }
    return 1;
}

static int parse_mass_storage_endpoints(u32 total_length) {
    u32 offset = 0U;
    int in_mass_interface = 0;
    g_bulk_in_endpoint = 0U;
    g_bulk_out_endpoint = 0U;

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
            u16 mps = (u16)g_config_descriptor[offset + 4U] |
                      ((u16)g_config_descriptor[offset + 5U] << 8);
            if ((address & 0x80U) != 0U) {
                g_bulk_in_endpoint = address & 0x0FU;
                g_bulk_in_mps = mps;
            } else {
                g_bulk_out_endpoint = address & 0x0FU;
                g_bulk_out_mps = mps;
            }
        }
        offset += length;
    }
    return g_bulk_in_endpoint != 0U && g_bulk_out_endpoint != 0U;
}

static int enumerate_mass_storage(u8 address) {
    u32 total_length;
    g_error_stage = "USB device descriptor";
    memory_set(g_device_descriptor, 0, sizeof(g_device_descriptor));
    if (!usb_get_descriptor(0U, USB_DESC_DEVICE, 0U,
                            g_device_descriptor, 8U, 64U) ||
        !usb_set_address(address)) {
        return 0;
    }
    delay_ms(10U);
    g_device_address = address;
    g_error_stage = "addressed device descriptor";
    if (!usb_get_descriptor(address, USB_DESC_DEVICE, 0U,
                            g_device_descriptor, 18U, 64U)) {
        return 0;
    }
    g_error_stage = "USB configuration header";
    memory_set(g_config_descriptor, 0, sizeof(g_config_descriptor));
    if (!usb_get_descriptor(address, USB_DESC_CONFIGURATION, 0U,
                            g_config_descriptor, 9U, 64U)) {
        return 0;
    }
    total_length = (u32)g_config_descriptor[2] |
                   ((u32)g_config_descriptor[3] << 8);
    if (total_length < 9U || total_length > sizeof(g_config_descriptor) ||
        !usb_get_descriptor(address, USB_DESC_CONFIGURATION, 0U,
                            g_config_descriptor, (u16)total_length, 64U)) {
        return 0;
    }
    g_error_stage = "mass-storage BOT interface";
    if (!parse_mass_storage_endpoints(total_length)) {
        return 0;
    }
    g_bulk_in_toggle = 0U;
    g_bulk_out_toggle = 0U;
    g_error_stage = "Set Configuration request";
    return usb_set_configuration(g_config_descriptor[5]);
}

static int msc_command(const u8* command, u8 command_length,
                       void* data, u32 data_length, int direction_in) {
    u32 actual = 0U;
    memory_set(&g_cbw, 0, sizeof(g_cbw));
    g_cbw.signature = 0x43425355U;
    g_cbw.tag = ++g_msc_tag;
    g_cbw.transfer_length = data_length;
    g_cbw.flags = direction_in ? 0x80U : 0x00U;
    g_cbw.command_length = command_length;
    memory_copy(g_cbw.command, command, command_length);

    if (!bulk_transfer(g_bulk_out_endpoint, g_bulk_out_mps,
                       &g_cbw, sizeof(g_cbw), 0,
                       &g_bulk_out_toggle, &actual) ||
        actual != sizeof(g_cbw)) {
        return 0;
    }
    if (data_length != 0U) {
        if (direction_in) {
            if (!bulk_transfer(g_bulk_in_endpoint, g_bulk_in_mps,
                               data, data_length, 1,
                               &g_bulk_in_toggle, &actual)) {
                return 0;
            }
        } else if (!bulk_transfer(g_bulk_out_endpoint, g_bulk_out_mps,
                                  data, data_length, 0,
                                  &g_bulk_out_toggle, &actual) ||
                   actual != data_length) {
            return 0;
        }
    }
    memory_set(&g_csw, 0, sizeof(g_csw));
    if (!bulk_transfer(g_bulk_in_endpoint, g_bulk_in_mps,
                       &g_csw, sizeof(g_csw), 1,
                       &g_bulk_in_toggle, &actual) ||
        actual != sizeof(g_csw)) {
        return 0;
    }
    return g_csw.signature == 0x53425355U &&
           g_csw.tag == g_cbw.tag &&
           g_csw.status == 0U;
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
        delay_ms(10U);
    }
    if (attempt == 10U) {
        return 0;
    }
    memory_set(command, 0, sizeof(command));
    command[0] = SCSI_READ_CAPACITY_10;
    if (!msc_command(command, 10U, g_scsi_buffer, 8U, 1) ||
        read_be32(g_scsi_buffer + 4U) != USB_SECTOR_SIZE) {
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

static int is_bios_boot_disk(void) {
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

static int ehci_controller_init(u8 bus, u8 slot, u8 func, u32 bar) {
    u32 command;
    u8 cap_length;
    u32 hcs_params;

    g_error_stage = "PCI command enable";
    pci_set_power_d0(bus, slot, func);
    command = pci_read32(bus, slot, func, 0x04U);
    pci_write32(bus, slot, func, 0x04U, command | 0x00000006U);
    g_capability = (volatile u8*)(usize)bar;
    cap_length = *(volatile u8*)g_capability;
    g_operational = g_capability + cap_length;
    hcs_params = mmio_read32(g_capability, 0x04U);
    g_port_count = hcs_params & 0x0FU;
    g_port_power_control =
        (hcs_params & EHCI_HCS_PORT_POWER_CONTROL) != 0U;
    g_error_stage = "BIOS ownership handoff";
    ehci_take_ownership(bus, slot, func);

    g_error_stage = "controller halt";
    mmio_write32(g_operational, EHCI_USBCMD,
                 mmio_read32(g_operational, EHCI_USBCMD) & ~EHCI_CMD_RUN);
    if (!wait_reg(g_operational, EHCI_USBSTS,
                  EHCI_STS_HALTED, EHCI_STS_HALTED, 1000000U)) {
        return 0;
    }
    g_error_stage = "controller reset";
    mmio_write32(g_operational, EHCI_USBCMD, EHCI_CMD_RESET);
    if (!wait_reg(g_operational, EHCI_USBCMD,
                  EHCI_CMD_RESET, 0U, 1000000U)) {
        return 0;
    }

    memory_set(&g_async_head, 0, sizeof(g_async_head));
    g_async_head.horizontal = phys32(&g_async_head) | EHCI_LINK_QH;
    g_async_head.endpoint_chars =
        EHCI_QH_HEAD | EHCI_QH_SPEED_HIGH | (64U << 16);
    g_async_head.endpoint_caps = EHCI_QH_MULT_ONE;
    g_async_head.overlay.next = EHCI_LINK_TERMINATE;
    g_async_head.overlay.alt_next = EHCI_LINK_TERMINATE;

    mmio_write32(g_operational, EHCI_USBINTR, 0U);
    mmio_write32(g_operational, EHCI_USBSTS, 0xFFFFFFFFU);
    mmio_write32(g_operational, EHCI_CTRLDSSEGMENT, 0U);
    mmio_write32(g_operational, EHCI_PERIODICLISTBASE, 0U);
    mmio_write32(g_operational, EHCI_ASYNCLISTADDR,
                 phys32(&g_async_head));
    mmio_write32(g_operational, EHCI_CONFIGFLAG, 1U);
    g_error_stage = "controller run";
    mmio_write32(g_operational, EHCI_USBCMD,
                 EHCI_CMD_RUN | EHCI_CMD_ASYNC_ENABLE | (8U << 16));
    if (!wait_reg(g_operational, EHCI_USBSTS,
                  EHCI_STS_HALTED, 0U, 1000000U)) {
        return 0;
    }
    if (!wait_reg(g_operational, EHCI_USBSTS,
                  EHCI_STS_ASYNC_STATUS,
                  EHCI_STS_ASYNC_STATUS, 1000000U)) {
        return 0;
    }
    delay_ms(10U);
    g_status = USB_HOST_STATUS_CONTROLLER;
    g_error_stage = "root-port scan";
    return 1;
}

static void ehci_controller_stop(void) {
    u32 command;
    if (!g_operational) {
        return;
    }
    command = mmio_read32(g_operational, EHCI_USBCMD);
    command &= ~(EHCI_CMD_RUN | EHCI_CMD_ASYNC_ENABLE);
    mmio_write32(g_operational, EHCI_USBCMD, command);
    (void)wait_reg(g_operational, EHCI_USBSTS,
                   EHCI_STS_HALTED, EHCI_STS_HALTED, 1000000U);
    g_operational = 0;
    g_capability = 0;
}

static int ehci_reset_port(u32 port) {
    u32 offset = EHCI_PORTSC_BASE + (port - 1U) * 4U;
    u32 value = mmio_read32(g_operational, offset);
    u32 elapsed;

    if ((value & EHCI_PORT_CONNECT) == 0U) {
        return 0;
    }
    g_connected_ports++;

    if ((value & EHCI_PORT_OWNER) != 0U) {
        g_error_stage = "EHCI port belongs to companion controller";
        return 0;
    }

    if ((value & EHCI_PORT_LINE_STATUS_MASK) == EHCI_PORT_LINE_STATUS_K) {
        if (g_has_companion) {
            mmio_write32(g_operational, offset,
                         (value & ~EHCI_PORT_CHANGE_BITS) |
                         EHCI_PORT_OWNER);
            delay_ms(20U);
            g_error_stage =
                "EHCI low-speed device handed to USB 1.1 companion";
        } else {
            g_error_stage =
                "EHCI has no companion; low-speed port needs xHCI";
        }
        return 0;
    }

    if (g_port_power_control && (value & EHCI_PORT_POWER) == 0U) {
        value &= ~EHCI_PORT_CHANGE_BITS;
        value |= EHCI_PORT_POWER;
        mmio_write32(g_operational, offset, value);
        delay_ms(20U);
    }

    value = mmio_read32(g_operational, offset);
    value &= ~(EHCI_PORT_CHANGE_BITS | EHCI_PORT_ENABLE);
    value |= EHCI_PORT_RESET;
    mmio_write32(g_operational, offset, value);
    delay_ms(50U);

    value = mmio_read32(g_operational, offset);
    value &= ~(EHCI_PORT_CHANGE_BITS | EHCI_PORT_RESET);
    mmio_write32(g_operational, offset, value);

    for (elapsed = 0U; elapsed < 100U; elapsed++) {
        value = mmio_read32(g_operational, offset);
        if ((value & EHCI_PORT_CONNECT) == 0U) {
            g_error_stage = "EHCI device disconnected during reset";
            return 0;
        }
        if ((value & EHCI_PORT_RESET) == 0U &&
            (value & EHCI_PORT_ENABLE) != 0U) {
            break;
        }
        delay_ms(1U);
    }
    value = mmio_read32(g_operational, offset);
    if ((value & EHCI_PORT_ENABLE) == 0U) {
        if (g_has_companion) {
            mmio_write32(g_operational, offset,
                         (value & ~EHCI_PORT_CHANGE_BITS) |
                         EHCI_PORT_OWNER);
            delay_ms(20U);
            g_error_stage =
                "EHCI full-speed device handed to USB 1.1 companion";
        } else {
            g_error_stage =
                "EHCI has no companion; full-speed port needs xHCI";
        }
        return 0;
    }
    g_enabled_ports++;
    return 1;
}

int usb_host_probe_impl(void) {
    u8 bus;
    u8 slot;
    u8 func;
    u32 bar;
    return find_ehci_from(0U, &bus, &slot, &func, &bar, 0);
}

int usb_host_init_impl(void) {
    u32 search_index = 0U;
    u32 next_index = 0U;
    u8 bus;
    u8 slot;
    u8 func;
    u32 bar;
    int initialized_controller = 0;
    int found_mass_storage = 0;
    const char* device_error = 0;
    g_status = USB_HOST_STATUS_NONE;
    g_msc_tag = 0x45484349U;
    g_sector_count = 0U;
    g_connected_ports = 0U;
    g_enabled_ports = 0U;
    g_port_power_control = 0;
    g_has_companion = has_legacy_companion();
    g_error_stage = "PCI discovery";

    while (find_ehci_from(search_index, &bus, &slot, &func, &bar,
                          &next_index)) {
        u32 port;
        search_index = next_index;
        g_operational = 0;
        g_capability = 0;
        if (!ehci_controller_init(bus, slot, func, bar)) {
            ehci_controller_stop();
            continue;
        }
        initialized_controller = 1;
        for (port = 1U; port <= g_port_count; port++) {
            if (!ehci_reset_port(port)) {
                continue;
            }
            g_error_stage = "USB device enumeration";
            if (!enumerate_mass_storage((u8)port)) {
                device_error = g_error_stage;
                continue;
            }
            found_mass_storage = 1;
            g_error_stage = "SCSI mass-storage initialization";
            if (!msc_prepare()) {
                device_error = g_error_stage;
                continue;
            }
            g_error_stage = "boot-disk matching";
            if (is_bios_boot_disk()) {
                g_status = USB_HOST_STATUS_MASS_STORAGE;
                g_error_stage = "ready";
                return 0;
            }
        }
        ehci_controller_stop();
    }
    if (device_error) {
        g_error_stage = device_error;
    } else if (g_connected_ports == 0U) {
        g_error_stage = "no connected device in EHCI port status";
    }
    if (found_mass_storage) {
        return -3;
    }
    return initialized_controller ? -2 : -1;
}

int usb_host_read_sector_impl(u32 lba, void* out_sector) {
    if (g_status != USB_HOST_STATUS_MASS_STORAGE ||
        !out_sector || lba >= g_sector_count) {
        return 0;
    }
    return msc_read_sector_raw(lba, out_sector);
}

int usb_host_write_sector_impl(u32 lba, const void* in_sector) {
    u8 command[16];
    if (g_status != USB_HOST_STATUS_MASS_STORAGE ||
        !in_sector || lba >= g_sector_count) {
        return 0;
    }
    memory_set(command, 0, sizeof(command));
    command[0] = SCSI_WRITE_10;
    write_be32(command + 2U, lba);
    write_be16(command + 7U, 1U);
    return msc_command(command, 10U, (void*)in_sector,
                       USB_SECTOR_SIZE, 0);
}

#ifdef SDOS_X86_64
/* Many sectors in one transfer. A qTD holds at least 16 KiB, and the buffer
   is below 4 GiB, which the caller's memory need not be. */
#define EHCI_BULK_SECTORS 32U
static u8 g_bulk_buffer[EHCI_BULK_SECTORS * USB_SECTOR_SIZE] __attribute__((aligned(4096)));

static int msc_transfer_sectors(u32 lba, u32 count, u8* data, int reading) {
    if (g_status != USB_HOST_STATUS_MASS_STORAGE || !data ||
        lba > g_sector_count || count > g_sector_count - lba) {
        return 0;
    }
    while (count != 0U) {
        u32 now = count > EHCI_BULK_SECTORS ? EHCI_BULK_SECTORS : count;
        u32 bytes = now * USB_SECTOR_SIZE;
        u8 command[16];
        memory_set(command, 0, sizeof(command));
        command[0] = reading ? SCSI_READ_10 : SCSI_WRITE_10;
        write_be32(command + 2U, lba);
        write_be16(command + 7U, (u16)now);
        if (!reading) memory_copy(g_bulk_buffer, data, bytes);
        if (!msc_command(command, 10U, g_bulk_buffer, bytes, reading) ||
            g_csw.residue != 0U) {
            return 0;
        }
        if (reading) memory_copy(data, g_bulk_buffer, bytes);
        lba += now;
        data += bytes;
        count -= now;
    }
    return 1;
}

int usb_host_read_sectors_impl(u32 lba, u32 count, void* data) {
    return msc_transfer_sectors(lba, count, (u8*)data, 1);
}

int usb_host_write_sectors_impl(u32 lba, u32 count, const void* data) {
    return msc_transfer_sectors(lba, count, (u8*)data, 0);
}
#endif

int usb_host_get_status_impl(void) {
    return g_status;
}

const char* usb_host_get_name_impl(void) {
    return "EHCI";
}

const char* usb_host_get_error_stage_impl(void) {
    return g_error_stage;
}
