#include "usb_host.h"

#ifndef USB_HOST_PROGIF
#error USB_HOST_PROGIF must be defined
#endif

#ifndef USB_HOST_NAME
#error USB_HOST_NAME must be defined
#endif

#define PCI_CONFIG_ADDRESS 0x0CF8U
#define PCI_CONFIG_DATA 0x0CFCU
#define PCI_USB_CLASS_SUBCLASS 0x0C03U

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline u32 inl(u16 port) {
    u32 value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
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

int usb_host_probe_impl(void) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 id = pci_read32((u8)bus, (u8)slot, (u8)func, 0x00U);
                u32 class_reg;
                u16 class_subclass;
                u8 prog_if;
                if ((id & 0xFFFFU) == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                class_reg = pci_read32((u8)bus, (u8)slot, (u8)func, 0x08U);
                class_subclass = (u16)(class_reg >> 16);
                prog_if = (u8)(class_reg >> 8);
                if (class_subclass == PCI_USB_CLASS_SUBCLASS &&
                    prog_if == (u8)USB_HOST_PROGIF) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

int usb_host_init_impl(void) {
    /*
     * The manager can now detect and load this controller independently.
     * Transfer scheduling for legacy host controllers is intentionally
     * kept out of USBSTACK.LIB and will live in this module.
     */
    return -30;
}

int usb_host_read_sector_impl(u32 lba, void* out_sector) {
    (void)lba;
    (void)out_sector;
    return 0;
}

int usb_host_write_sector_impl(u32 lba, const void* in_sector) {
    (void)lba;
    (void)in_sector;
    return 0;
}

int usb_host_get_status_impl(void) {
    return usb_host_probe_impl() ? USB_HOST_STATUS_CONTROLLER :
                                  USB_HOST_STATUS_NONE;
}

const char* usb_host_get_name_impl(void) {
    return USB_HOST_NAME;
}

const char* usb_host_get_error_stage_impl(void) {
    return "legacy transfer scheduler unavailable";
}
