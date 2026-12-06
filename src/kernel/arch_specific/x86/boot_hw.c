#include "boot_hw.h"
static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

u8 boot_cmos_read(u8 reg) {
    outb(0x70, (u8)(reg | 0x80));
    return inb(0x71);
}

void boot_reboot_after_enter(const struct KernelExtApi* api) {
    struct {
        u16 limit;
        u32 base;
    } __attribute__((packed)) empty_idt = {0U, 0U};
    u32 spin;

    while ((inb(0x64) & 1U) != 0U) {
        (void)inb(0x60);
    }
    for (;;) {
        u8 status = inb(0x64);
        u8 scan_code;
        if ((status & 1U) == 0U) {
            __asm__ volatile ("pause");
            continue;
        }
        scan_code = inb(0x60);
        if ((status & 0x20U) != 0U) continue;
        if (scan_code == 0x1CU) break;
    }
    api->print("Rebooting...\n");

    __asm__ volatile ("cli");
    for (spin = 0U; spin < 1000000U && (inb(0x64) & 0x02U) != 0U; spin++) {
        __asm__ volatile ("pause");
    }
    outb(0x64, 0xFE);
    for (spin = 0U; spin < 1000000U; spin++) {
        __asm__ volatile ("pause");
    }

    outb(0x0CF9, 0x02);
    outb(0x0CF9, 0x06);
    for (spin = 0U; spin < 1000000U; spin++) {
        __asm__ volatile ("pause");
    }

    __asm__ volatile ("lidt %0; int $3" : : "m"(empty_idt));
    for (;;) {
        __asm__ volatile ("hlt");
    }
}
