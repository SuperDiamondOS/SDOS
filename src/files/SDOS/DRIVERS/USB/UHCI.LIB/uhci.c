#include "usb_host.h"

#define PCI_CONFIG_ADDRESS 0x0CF8U
#define PCI_CONFIG_DATA 0x0CFCU
#define PCI_USB_CLASS_SUBCLASS 0x0C03U
#define PCI_UHCI_PROGIF 0x00U
#define PCI_UHCI_LEGSUP 0xC0U

#define UHCI_USBCMD 0x00U
#define UHCI_USBSTS 0x02U
#define UHCI_USBINTR 0x04U
#define UHCI_FRNUM 0x06U
#define UHCI_FLBASEADD 0x08U
#define UHCI_SOFMOD 0x0CU
#define UHCI_PORTSC1 0x10U
#define UHCI_PORTSC2 0x12U

#define UHCI_CMD_RUN 0x0001U
#define UHCI_CMD_HCRESET 0x0002U
#define UHCI_CMD_GRESET 0x0004U
#define UHCI_CMD_CONFIGURE 0x0040U
#define UHCI_CMD_MAX_PACKET 0x0080U
#define UHCI_STS_HALTED 0x0020U

#define UHCI_PORT_CONNECT 0x0001U
#define UHCI_PORT_CONNECT_CHANGE 0x0002U
#define UHCI_PORT_ENABLE 0x0004U
#define UHCI_PORT_ENABLE_CHANGE 0x0008U
#define UHCI_PORT_LOW_SPEED 0x0100U
#define UHCI_PORT_RESET 0x0200U
#define UHCI_PORT_CHANGE_BITS \
    (UHCI_PORT_CONNECT_CHANGE | UHCI_PORT_ENABLE_CHANGE)

#define UHCI_LINK_TERMINATE 0x00000001U
#define UHCI_LINK_QH 0x00000002U
#define UHCI_LINK_DEPTH 0x00000004U

#define UHCI_TD_STATUS_BITSTUFF 0x00020000U
#define UHCI_TD_STATUS_CRC_TIMEOUT 0x00040000U
#define UHCI_TD_STATUS_NAK 0x00080000U
#define UHCI_TD_STATUS_BABBLE 0x00100000U
#define UHCI_TD_STATUS_BUFFER 0x00200000U
#define UHCI_TD_STATUS_STALLED 0x00400000U
#define UHCI_TD_STATUS_ACTIVE 0x00800000U
#define UHCI_TD_STATUS_IOC 0x01000000U
#define UHCI_TD_STATUS_LOW_SPEED 0x04000000U
#define UHCI_TD_STATUS_ERROR_COUNT_3 0x18000000U
#define UHCI_TD_STATUS_SHORT_PACKET 0x20000000U
#define UHCI_TD_FATAL_MASK \
    (UHCI_TD_STATUS_BITSTUFF | UHCI_TD_STATUS_CRC_TIMEOUT | \
     UHCI_TD_STATUS_BABBLE | UHCI_TD_STATUS_BUFFER | \
     UHCI_TD_STATUS_STALLED)

#define USB_PID_OUT 0xE1U
#define USB_PID_IN 0x69U
#define USB_PID_SETUP 0x2DU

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

#define USB_CONFIG_BUFFER_SIZE 512U
#define USB_SECTOR_SIZE 512U
#define UHCI_FRAME_COUNT 1024U
#define UHCI_MAX_TDS 70U

struct UhciTd {
    volatile u32 link;
    volatile u32 status;
    volatile u32 token;
    volatile u32 buffer;
} __attribute__((packed, aligned(16)));

struct UhciQh {
    volatile u32 head;
    volatile u32 element;
} __attribute__((packed, aligned(16)));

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

static u16 g_io_base;
static u8 g_device_address;
static u8 g_device_low_speed;
static u8 g_ep0_mps;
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

static u32 g_frame_list[UHCI_FRAME_COUNT] __attribute__((aligned(4096)));
static struct UhciQh g_transfer_qh __attribute__((aligned(16)));
static struct UhciTd g_tds[UHCI_MAX_TDS] __attribute__((aligned(16)));
static struct UsbSetup g_setup __attribute__((aligned(16)));
static u8 g_device_descriptor[64] __attribute__((aligned(16)));
static u8 g_config_descriptor[USB_CONFIG_BUFFER_SIZE]
    __attribute__((aligned(16)));
static u8 g_scsi_buffer[USB_SECTOR_SIZE] __attribute__((aligned(16)));
static struct UsbMscCbw g_cbw __attribute__((aligned(16)));
static struct UsbMscCsw g_csw __attribute__((aligned(16)));

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u16 inw(u16 port) {
    u16 value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline u32 inl(u16 port) {
    u32 value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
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

static int find_uhci_from(u32 start_index, u8* out_bus, u8* out_slot,
                          u8* out_func, u16* out_io_base,
                          u32* out_next_index) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0U; bus < 256U; bus++) {
        for (slot = 0U; slot < 32U; slot++) {
            for (func = 0U; func < 8U; func++) {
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
                class_reg = pci_read32((u8)bus, (u8)slot,
                                       (u8)func, 0x08U);
                if ((u16)(class_reg >> 16) != PCI_USB_CLASS_SUBCLASS ||
                    (u8)(class_reg >> 8) != PCI_UHCI_PROGIF) {
                    continue;
                }
                bar = pci_read32((u8)bus, (u8)slot,
                                 (u8)func, 0x20U);
                if ((bar & 1U) == 0U || (bar & ~0x1FU) == 0U) {
                    continue;
                }
                *out_bus = (u8)bus;
                *out_slot = (u8)slot;
                *out_func = (u8)func;
                *out_io_base = (u16)(bar & ~0x1FU);
                if (out_next_index) {
                    *out_next_index = index + 1U;
                }
                return 1;
            }
        }
    }
    return 0;
}

static u32 encode_length(u32 length) {
    return length == 0U ? 0x7FFU : (length - 1U) & 0x7FFU;
}

static u32 td_token(u8 pid, u8 address, u8 endpoint,
                    u8 toggle, u32 length) {
    return (u32)pid |
           ((u32)address << 8) |
           ((u32)endpoint << 15) |
           ((u32)(toggle & 1U) << 19) |
           (encode_length(length) << 21);
}

static void td_init(struct UhciTd* td, u8 pid, u8 address,
                    u8 endpoint, u8 toggle, void* buffer,
                    u32 length, int low_speed, int short_packet) {
    memory_set(td, 0, sizeof(*td));
    td->link = UHCI_LINK_TERMINATE;
    td->status = UHCI_TD_STATUS_ACTIVE |
                 UHCI_TD_STATUS_ERROR_COUNT_3 |
                 (low_speed ? UHCI_TD_STATUS_LOW_SPEED : 0U) |
                 (short_packet ? UHCI_TD_STATUS_SHORT_PACKET : 0U);
    td->token = td_token(pid, address, endpoint, toggle, length);
    td->buffer = length != 0U ? phys32(buffer) : 0U;
}

/* The controller first marks the last descriptor as done and then writes the queue head. The next
   transfer must not be set up in between: that late write would remove it. After a short packet
   the queue head stays as it is, so two frames (2 ms) are the limit. */
static void wait_queue_written(void) {
    volatile u32* element = (volatile u32*)&g_transfer_qh.element;
    u32 start = inw((u16)(g_io_base + UHCI_FRNUM)) & 0x7FFU;
    u32 guard;

    for (guard = 0U; guard < 100000U; guard++) {
        if ((*element & UHCI_LINK_TERMINATE) != 0U) {
            return;
        }
        if (((inw((u16)(g_io_base + UHCI_FRNUM)) - start) & 0x7FFU) >= 2U) {
            return;
        }
    }
}

/* A transfer is looked at often first and then once in a millisecond: counting alone gave a slow
   stick only a fraction of a second on a fast processor. */
#define UHCI_FAST_CHECKS 1000000U
#define UHCI_TRANSFER_WAIT_MS 5000U

static int run_tds(u32 count, u32* out_actual) {
    u32 guard;
    u32 i;
    u32 actual = 0U;

    if (count == 0U || count > UHCI_MAX_TDS) {
        return 0;
    }
    for (i = 0U; i + 1U < count; i++) {
        g_tds[i].link = phys32(&g_tds[i + 1U]) | UHCI_LINK_DEPTH;
    }
    g_tds[count - 1U].link = UHCI_LINK_TERMINATE;
    g_tds[count - 1U].status |= UHCI_TD_STATUS_IOC;
    g_transfer_qh.element = phys32(&g_tds[0]);
    __asm__ volatile ("" : : : "memory");

    for (guard = 0U; guard < UHCI_FAST_CHECKS + UHCI_TRANSFER_WAIT_MS; guard++) {
        int all_done = 1;
        for (i = 0U; i < count; i++) {
            u32 status = g_tds[i].status;
            if ((status & UHCI_TD_FATAL_MASK) != 0U) {
                g_transfer_qh.element = UHCI_LINK_TERMINATE;
                return 0;
            }
            if ((status & UHCI_TD_STATUS_ACTIVE) != 0U) {
                all_done = 0;
                break;
            }
        }
        if (all_done) {
            wait_queue_written();
            break;
        }
        if (guard < UHCI_FAST_CHECKS) {
            __asm__ volatile ("pause");
        } else {
            delay_ms(1U);
        }
    }
    g_transfer_qh.element = UHCI_LINK_TERMINATE;
    if (guard == UHCI_FAST_CHECKS + UHCI_TRANSFER_WAIT_MS) {
        return 0;
    }

    for (i = 0U; i < count; i++) {
        u32 encoded = g_tds[i].status & 0x7FFU;
        if (encoded != 0x7FFU) {
            actual += encoded + 1U;
        }
    }
    if (out_actual) {
        *out_actual = actual;
    }
    return 1;
}

static int control_transfer(u8 address, const struct UsbSetup* setup,
                            void* data, u32 length, u8 max_packet,
                            int low_speed) {
    u32 count = 0U;
    u32 offset = 0U;
    u8 toggle = 1U;
    int direction_in = (setup->request_type & 0x80U) != 0U;

    g_setup = *setup;
    td_init(&g_tds[count++], USB_PID_SETUP, address, 0U, 0U,
            &g_setup, 8U, low_speed, 0);

    while (offset < length) {
        u32 packet = length - offset;
        if (packet > max_packet) {
            packet = max_packet;
        }
        if (count + 1U >= UHCI_MAX_TDS) {
            return 0;
        }
        td_init(&g_tds[count++],
                direction_in ? USB_PID_IN : USB_PID_OUT,
                address, 0U, toggle, (u8*)data + offset,
                packet, low_speed, direction_in);
        toggle ^= 1U;
        offset += packet;
    }

    td_init(&g_tds[count++],
            direction_in ? USB_PID_OUT : USB_PID_IN,
            address, 0U, 1U, 0, 0U, low_speed, 0);
    return run_tds(count, 0);
}

static int get_descriptor(u8 address, u8 type, u8 index,
                          void* data, u16 length, u8 max_packet,
                          int low_speed) {
    struct UsbSetup setup;
    setup.request_type = 0x80U;
    setup.request = USB_REQ_GET_DESCRIPTOR;
    setup.value = (u16)(((u16)type << 8) | index);
    setup.index = 0U;
    setup.length = length;
    return control_transfer(address, &setup, data, length,
                            max_packet, low_speed);
}

static int set_address(u8 address, int low_speed) {
    struct UsbSetup setup;
    setup.request_type = 0x00U;
    setup.request = USB_REQ_SET_ADDRESS;
    setup.value = address;
    setup.index = 0U;
    setup.length = 0U;
    return control_transfer(0U, &setup, 0, 0U, 8U, low_speed);
}

static int set_configuration(u8 configuration) {
    struct UsbSetup setup;
    setup.request_type = 0x00U;
    setup.request = USB_REQ_SET_CONFIGURATION;
    setup.value = configuration;
    setup.index = 0U;
    setup.length = 0U;
    return control_transfer(g_device_address, &setup, 0, 0U,
                            g_ep0_mps, g_device_low_speed);
}

static int bulk_transfer(u8 endpoint, u16 max_packet, void* data,
                         u32 length, int direction_in, u8* toggle,
                         u32* out_actual) {
    u32 count = 0U;
    u32 offset = 0U;
    u32 actual = 0U;
    u8 original_toggle = *toggle;

    while (offset < length) {
        u32 packet = length - offset;
        if (packet > max_packet) {
            packet = max_packet;
        }
        if (count >= UHCI_MAX_TDS) {
            return 0;
        }
        td_init(&g_tds[count++],
                direction_in ? USB_PID_IN : USB_PID_OUT,
                g_device_address, endpoint, *toggle,
                (u8*)data + offset, packet,
                g_device_low_speed, direction_in);
        *toggle ^= 1U;
        offset += packet;
    }
    if (!run_tds(count, &actual)) {
        *toggle = original_toggle;
        return 0;
    }
    if (out_actual) {
        *out_actual = actual;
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
                g_config_descriptor[offset + 5U] ==
                    USB_CLASS_MASS_STORAGE &&
                g_config_descriptor[offset + 6U] ==
                    USB_MSC_SUBCLASS_SCSI &&
                g_config_descriptor[offset + 7U] ==
                    USB_MSC_PROTOCOL_BULK_ONLY;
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
    return g_bulk_in_endpoint != 0U &&
           g_bulk_out_endpoint != 0U &&
           g_bulk_in_mps != 0U &&
           g_bulk_out_mps != 0U;
}

static int enumerate_mass_storage(u8 address, int low_speed) {
    u32 total_length;

    g_error_stage = "UHCI device descriptor header";
    memory_set(g_device_descriptor, 0, sizeof(g_device_descriptor));
    if (!get_descriptor(0U, USB_DESC_DEVICE, 0U,
                        g_device_descriptor, 8U, 8U, low_speed)) {
        return 0;
    }
    g_ep0_mps = g_device_descriptor[7];
    if (g_ep0_mps != 8U && g_ep0_mps != 16U &&
        g_ep0_mps != 32U && g_ep0_mps != 64U) {
        return 0;
    }

    g_error_stage = "UHCI Set Address";
    if (!set_address(address, low_speed)) {
        return 0;
    }
    delay_ms(10U);
    g_device_address = address;
    g_device_low_speed = (u8)(low_speed != 0);

    g_error_stage = "UHCI full device descriptor";
    if (!get_descriptor(address, USB_DESC_DEVICE, 0U,
                        g_device_descriptor, 18U,
                        g_ep0_mps, low_speed)) {
        return 0;
    }
    g_error_stage = "UHCI configuration header";
    memory_set(g_config_descriptor, 0, sizeof(g_config_descriptor));
    if (!get_descriptor(address, USB_DESC_CONFIGURATION, 0U,
                        g_config_descriptor, 9U,
                        g_ep0_mps, low_speed)) {
        return 0;
    }
    total_length = (u32)g_config_descriptor[2] |
                   ((u32)g_config_descriptor[3] << 8);
    if (total_length < 9U ||
        total_length > sizeof(g_config_descriptor)) {
        return 0;
    }
    g_error_stage = "UHCI configuration descriptor";
    if (!get_descriptor(address, USB_DESC_CONFIGURATION, 0U,
                        g_config_descriptor, (u16)total_length,
                        g_ep0_mps, low_speed)) {
        return 0;
    }
    g_error_stage = "UHCI mass-storage BOT interface";
    if (!parse_mass_storage_endpoints(total_length)) {
        return 0;
    }
    g_bulk_in_toggle = 0U;
    g_bulk_out_toggle = 0U;
    g_error_stage = "UHCI Set Configuration";
    return set_configuration(g_config_descriptor[5]);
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
        } else if (!bulk_transfer(g_bulk_out_endpoint,
                                  g_bulk_out_mps,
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
    for (attempt = 0U; attempt < 10U; attempt++) {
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
    return msc_command(command, 10U, out_sector,
                       USB_SECTOR_SIZE, 1);
}

static u32 mbr_first_fat_lba(const u8* mbr) {
    u32 i;
    for (i = 0U; i < 4U; i++) {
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
    if (g_scsi_buffer[510] != 0x55U ||
        g_scsi_buffer[511] != 0xAAU ||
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

static int uhci_controller_init(u8 bus, u8 slot, u8 func,
                                u16 io_base) {
    u32 command;
    u32 legacy;
    u32 i;
    u32 guard;

    pci_set_power_d0(bus, slot, func);
    command = pci_read32(bus, slot, func, 0x04U);
    pci_write32(bus, slot, func, 0x04U, command | 0x00000005U);
    legacy = pci_read32(bus, slot, func, PCI_UHCI_LEGSUP);
    pci_write32(bus, slot, func, PCI_UHCI_LEGSUP,
                (legacy & 0xFFFF0000U) | 0x00008F00U);

    g_io_base = io_base;
    outw((u16)(g_io_base + UHCI_USBCMD), 0U);
    delay_ms(1U);
    outw((u16)(g_io_base + UHCI_USBCMD), UHCI_CMD_GRESET);
    delay_ms(50U);
    outw((u16)(g_io_base + UHCI_USBCMD), 0U);
    delay_ms(10U);
    outw((u16)(g_io_base + UHCI_USBCMD), UHCI_CMD_HCRESET);
    for (guard = 0U; guard < 1000000U; guard++) {
        if ((inw((u16)(g_io_base + UHCI_USBCMD)) &
             UHCI_CMD_HCRESET) == 0U) {
            break;
        }
        __asm__ volatile ("pause");
    }
    if (guard == 1000000U) {
        return 0;
    }

    g_transfer_qh.head = UHCI_LINK_TERMINATE;
    g_transfer_qh.element = UHCI_LINK_TERMINATE;
    for (i = 0U; i < UHCI_FRAME_COUNT; i++) {
        g_frame_list[i] = phys32(&g_transfer_qh) | UHCI_LINK_QH;
    }
    outw((u16)(g_io_base + UHCI_USBINTR), 0U);
    outw((u16)(g_io_base + UHCI_USBSTS), 0x003FU);
    outw((u16)(g_io_base + UHCI_FRNUM), 0U);
    outl((u16)(g_io_base + UHCI_FLBASEADD),
         phys32(g_frame_list));
    outb((u16)(g_io_base + UHCI_SOFMOD), 64U);
    outw((u16)(g_io_base + UHCI_USBCMD),
         UHCI_CMD_CONFIGURE | UHCI_CMD_MAX_PACKET |
         UHCI_CMD_RUN);
    delay_ms(10U);
    if ((inw((u16)(g_io_base + UHCI_USBSTS)) &
         UHCI_STS_HALTED) != 0U) {
        return 0;
    }
    g_status = USB_HOST_STATUS_CONTROLLER;
    return 1;
}

static void uhci_controller_stop(void) {
    if (g_io_base != 0U) {
        outw((u16)(g_io_base + UHCI_USBCMD), 0U);
    }
    g_io_base = 0U;
}

static int uhci_reset_port(u16 port_offset, int* out_low_speed) {
    u16 port = (u16)(g_io_base + port_offset);
    u16 value = inw(port);
    u32 elapsed;

    if ((value & UHCI_PORT_CONNECT) == 0U) {
        return 0;
    }
    value &= ~UHCI_PORT_CHANGE_BITS;
    value |= UHCI_PORT_RESET;
    outw(port, value);
    delay_ms(50U);
    value = inw(port);
    value &= (u16)~(UHCI_PORT_CHANGE_BITS | UHCI_PORT_RESET);
    outw(port, value);
    delay_ms(10U);

    for (elapsed = 0U; elapsed < 100U; elapsed++) {
        value = inw(port);
        if ((value & UHCI_PORT_CONNECT) == 0U) {
            return 0;
        }
        value &= ~UHCI_PORT_CHANGE_BITS;
        value |= UHCI_PORT_ENABLE;
        outw(port, value);
        delay_ms(1U);
        value = inw(port);
        if ((value & UHCI_PORT_ENABLE) != 0U) {
            *out_low_speed =
                (value & UHCI_PORT_LOW_SPEED) != 0U;
            return 1;
        }
    }
    return 0;
}

int usb_host_probe_impl(void) {
    u8 bus;
    u8 slot;
    u8 func;
    u16 io_base;
    return find_uhci_from(0U, &bus, &slot, &func,
                          &io_base, 0);
}

int usb_host_init_impl(void) {
    u32 search_index = 0U;
    u32 next_index = 0U;
    u8 bus;
    u8 slot;
    u8 func;
    u16 io_base;
    int initialized_controller = 0;
    int found_mass_storage = 0;

    g_status = USB_HOST_STATUS_NONE;
    g_io_base = 0U;
    g_msc_tag = 0x55484349U;
    g_sector_count = 0U;
    g_error_stage = "UHCI PCI discovery";

    while (find_uhci_from(search_index, &bus, &slot, &func,
                          &io_base, &next_index)) {
        u32 port_index;
        static const u16 ports[2] = {
            UHCI_PORTSC1, UHCI_PORTSC2
        };
        search_index = next_index;
        g_error_stage = "UHCI controller initialization";
        if (!uhci_controller_init(bus, slot, func, io_base)) {
            uhci_controller_stop();
            continue;
        }
        initialized_controller = 1;
        for (port_index = 0U; port_index < 2U; port_index++) {
            int low_speed = 0;
            /* An empty port must not hide the problem of the other one. */
            if ((inw((u16)(g_io_base + ports[port_index])) & UHCI_PORT_CONNECT) == 0U) {
                continue;
            }
            g_error_stage = "UHCI root-port reset";
            if (!uhci_reset_port(ports[port_index], &low_speed)) {
                continue;
            }
            g_error_stage = "UHCI USB enumeration";
            if (!enumerate_mass_storage(
                    (u8)(1U + port_index), low_speed)) {
                continue;
            }
            found_mass_storage = 1;
            g_error_stage = "UHCI SCSI initialization";
            if (!msc_prepare()) {
                continue;
            }
            g_error_stage = "UHCI boot-disk matching";
            if (is_bios_boot_disk()) {
                g_status = USB_HOST_STATUS_MASS_STORAGE;
                g_error_stage = "ready";
                return 0;
            }
        }
        uhci_controller_stop();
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

int usb_host_get_status_impl(void) {
    return g_status;
}

const char* usb_host_get_name_impl(void) {
    return "UHCI";
}

const char* usb_host_get_error_stage_impl(void) {
    return g_error_stage;
}
