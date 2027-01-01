#include "kernel_ext_api.h"
#include "ata_disk.h"
#include "disk.h"
#include "disk_driver.h"
#include "boot_video.h"
#include "fat32.h"
#include "boot_table.h"
#include "usb_host.h"
#include "terminal.h"
#include "types.h"
#include "soft_boot.h"
#include "usb_hid_host.h"
#ifdef SDOS_BOOT_X64
/* x86_64 BOOT2 reads the boot disk with its own USB/ATA drivers; the 64-bit
   kernel then starts its native modules and never calls back into BOOT2. */
#define BOOT2_NATIVE_DISKS 1
#endif
#ifdef BOOT2_NATIVE_DISKS
int boot2_ehci_probe(void);
int boot2_ehci_init(void);
int boot2_ehci_read_sector(u32 lba, void* out_sector);
int boot2_ehci_write_sector(u32 lba, const void* in_sector);
const char* boot2_ehci_error_stage(void);
int boot2_uhci_probe(void);
int boot2_uhci_init(void);
int boot2_uhci_read_sector(u32 lba, void* out_sector);
int boot2_uhci_write_sector(u32 lba, const void* in_sector);
const char* boot2_uhci_error_stage(void);
#endif
/* i686 BOOT2 reads files through BIOS INT 13h (real-mode thunk in entry.asm)
   and only prepares the kernel: the kernel starts every disk and USB driver
   itself from the modules loaded here, so nothing in BOOT2 stays in use. x86_64 does so only if
   its own drivers do not find the disk: SATA and NVMe. */
u32 bios_int13(u32 ax, u32 dap);
extern struct KernelExtApi g_kext_api;

#define KEXT_LOAD_ADDRESS ((void*)0x00200000U)
#define KEXT_MAX_SIZE 524288U
#define KEXT_FILESYSTEM_PATH "/SDOS/KERNEXT.BIN"
/* Driver files go here one after the other, each as long as it is; the kernel
   moves them to memory of their own. SEMIREBOOT's image starts at the end. */
#define MODULES_ADDRESS 0x00A00000U
#define MODULES_STEP 0x00040000U
#define MODULES_END SOFT_IMAGE_ADDRESS
#ifdef SDOS_BOOT_X64
#define BOOT_MODULE_COUNT 5U
#else
#define BOOT_MODULE_COUNT 7U
#endif
#define BIOS_MEMORY_MAP_COUNT_ADDRESS 0x000005F0U
#define BIOS_MEMORY_MAP_MAGIC_ADDRESS 0x000005F4U
#define BIOS_MEMORY_MAP_ADDRESS 0x00000600U
#define BIOS_MEMORY_MAP_MAX_ENTRIES 32U
#define BIOS_MEMORY_MAP_MAGIC 0x534D4150U
#define BGA_INDEX_PORT 0x01CEU
#define BGA_DATA_PORT 0x01CFU
#define BGA_DATA_PORT_ALT 0x01D0U
#define BGA_INDEX_ID 0x0U
#define BGA_INDEX_XRES 0x1U
#define BGA_INDEX_YRES 0x2U
#define BGA_INDEX_BPP 0x3U
#define BGA_INDEX_ENABLE 0x4U
#define BGA_ENABLED 0x01U
#define BGA_ENABLE_LFB 0x40U
#define GFX_FALLBACK_W 320
#define GFX_FALLBACK_H 200

struct IdtEntry {
    u16 offset_low;
    u16 selector;
    u8 zero;
    u8 flags;
    u16 offset_high;
} __attribute__((packed));

struct IdtPtr {
    u16 limit;
    u32 base;
} __attribute__((packed));

extern void* stage1_isr_ptrs[32];
static struct IdtEntry g_stage1_idt[256];
static struct IdtPtr g_stage1_idt_ptr;
#define g_vga boot_text_memory()
static u16 g_vga_pos = 0;
static u8 g_boot_diag_sector[DISK_SECTOR_SIZE];
static u32 g_boot_disk_id = DISK_ID_INVALID;
#ifdef BOOT2_NATIVE_DISKS
static u8 g_boot_usb_controller;
#endif

struct Stage1FaultFrame {
    u32 vector;
    u32 error_code;
    u32 eip;
    u32 cs;
    u32 eflags;
    u32 old_esp;
    u32 old_ss;
};

struct PanicGfxSurface {
    volatile u8* fb;
    int width;
    int height;
};

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outl(u16 port, u32 value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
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

static void vga_clear(u8 color) {
    u16 i;
    u16 entry = (u16)(((u16)color << 8) | ' ');
    for (i = 0; i < 80U * 25U; i++) {
        g_vga[i] = entry;
    }
    g_vga_pos = 0;
}

static void vga_putc(char c, u8 color) {
    if (c == '\n') {
        g_vga_pos = (u16)(((g_vga_pos / 80U) + 1U) * 80U);
        if (g_vga_pos >= 80U * 25U) {
            g_vga_pos = (u16)(80U * 24U);
        }
        return;
    }
    if (g_vga_pos < 80U * 25U) {
        g_vga[g_vga_pos++] = (u16)(((u16)color << 8) | (u8)c);
    }
}

static void vga_print(const char* s, u8 color) {
    while (*s) {
        vga_putc(*s++, color);
    }
}

static void vga_print_hex_u32(u32 value, u8 color) {
    static const char hex[] = "0123456789ABCDEF";
    int i;
    vga_print("0x", color);
    for (i = 7; i >= 0; i--) {
        u8 nibble = (u8)((value >> (i * 4)) & 0x0FU);
        vga_putc(hex[nibble], color);
    }
}

static void append_text(char* dst, usize max_len, const char* src) {
    usize i = 0;
    if (max_len == 0) {
        return;
    }
    while (dst[i] && i + 1 < max_len) {
        i++;
    }
    while (*src && i + 1 < max_len) {
        dst[i++] = *src++;
    }
    dst[i] = 0;
}

static void append_hex_u32(char* dst, usize max_len, u32 value) {
    static const char hex[] = "0123456789ABCDEF";
    int i;
    append_text(dst, max_len, "0x");
    for (i = 7; i >= 0; i--) {
        char c[2];
        c[0] = hex[(value >> (u32)(i * 4)) & 0x0FU];
        c[1] = 0;
        append_text(dst, max_len, c);
    }
}

static u16 bga_read_reg_at_port(u16 index, u16 data_port) {
    outw(BGA_INDEX_PORT, index);
    return inw(data_port);
}

static u16 bga_detect_data_port(void) {
    u16 id = bga_read_reg_at_port(BGA_INDEX_ID, BGA_DATA_PORT);
    if (id >= 0xB0C0U && id <= 0xB0CFU) {
        return BGA_DATA_PORT;
    }
    id = bga_read_reg_at_port(BGA_INDEX_ID, BGA_DATA_PORT_ALT);
    if (id >= 0xB0C0U && id <= 0xB0CFU) {
        return BGA_DATA_PORT_ALT;
    }
    return 0;
}

static u32 pci_cfg_read_u32(u8 bus, u8 slot, u8 func, u8 offset) {
    u32 address = 0x80000000U |
                  ((u32)bus << 16) |
                  ((u32)slot << 11) |
                  ((u32)func << 8) |
                  ((u32)offset & 0xFCU);
    outl(0xCF8, address);
    return inl(0xCFC);
}

static u32 bga_find_pci_lfb_addr(void) {
    u32 bus;
    u32 slot;
    u32 func;

    for (bus = 0; bus < 256U; bus++) {
        for (slot = 0; slot < 32U; slot++) {
            for (func = 0; func < 8U; func++) {
                u32 id = pci_cfg_read_u32((u8)bus, (u8)slot, (u8)func, 0x00U);
                u16 vendor = (u16)(id & 0xFFFFU);
                u16 device = (u16)((id >> 16) & 0xFFFFU);
                if (vendor == 0xFFFFU) {
                    if (func == 0U) {
                        break;
                    }
                    continue;
                }
                if (vendor == 0x1234U && device == 0x1111U) {
                    u32 bar0 = pci_cfg_read_u32((u8)bus, (u8)slot, (u8)func, 0x10U);
                    if ((bar0 & 0x1U) == 0U) {
                        return bar0 & ~0x0FU;
                    }
                }
            }
        }
    }

    return 0;
}

static int detect_panic_graphics_surface(struct PanicGfxSurface* out_surface) {
    u16 data_port = bga_detect_data_port();
    u16 enable;
    u16 width;
    u16 height;
    u16 bpp;
    u32 lfb;

    if (!out_surface) {
        return 0;
    }

    if (data_port == 0U) {
        return 0;
    }

    enable = bga_read_reg_at_port(BGA_INDEX_ENABLE, data_port);
    if ((enable & BGA_ENABLED) == 0U || (enable & BGA_ENABLE_LFB) == 0U) {
        return 0;
    }

    width = bga_read_reg_at_port(BGA_INDEX_XRES, data_port);
    height = bga_read_reg_at_port(BGA_INDEX_YRES, data_port);
    bpp = bga_read_reg_at_port(BGA_INDEX_BPP, data_port);
    if (bpp != 8U || width < 64U || height < 64U || width > 4096U || height > 2160U) {
        return 0;
    }

    lfb = bga_find_pci_lfb_addr();
    if (lfb == 0U) {
        return 0;
    }

    out_surface->fb = (volatile u8*)(usize)lfb;
    out_surface->width = (int)width;
    out_surface->height = (int)height;
    return 1;
}

static void panic_gfx_clear(struct PanicGfxSurface* surface, u8 color) {
    usize i;
    usize pixels;
    if (!surface || !surface->fb || surface->width <= 0 || surface->height <= 0) {
        return;
    }
    pixels = (usize)surface->width * (usize)surface->height;
    for (i = 0; i < pixels; i++) {
        surface->fb[i] = color;
    }
}

static void panic_gfx_put_pixel(struct PanicGfxSurface* surface, int x, int y, u8 color) {
    if (!surface || !surface->fb) {
        return;
    }
    if (x < 0 || y < 0 || x >= surface->width || y >= surface->height) {
        return;
    }
    surface->fb[(usize)y * (usize)surface->width + (usize)x] = color;
}

static void panic_gfx_draw_char(struct PanicGfxSurface* surface, int x, int y, u8 color, char c) {
    const u8* font = (const u8*)(usize)0x000FFA6EU;
    const u8* glyph;
    u8 ch = (u8)c;
    int row;
    int col;

    if (ch < 32U || ch > 126U) {
        ch = (u8)'?';
    }
    glyph = font + ((usize)ch * 8U);

    for (row = 0; row < 8; row++) {
        u8 bits = glyph[row];
        for (col = 0; col < 8; col++) {
            if ((bits & (u8)(1U << (7 - col))) != 0U) {
                panic_gfx_put_pixel(surface, x + col, y + row, color);
            }
        }
    }
}

static void panic_gfx_draw_text(struct PanicGfxSurface* surface, int x, int y, u8 color, const char* text) {
    int cx = x;
    int cy = y;
    if (!surface || !text) {
        return;
    }
    while (*text) {
        char c = *text++;
        if (c == '\n') {
            cx = x;
            cy += 10;
            continue;
        }
        panic_gfx_draw_char(surface, cx, cy, color, c);
        cx += 8;
    }
}

static void render_fault_graphics(const struct Stage1FaultFrame* frame, u32 cr2, u32 esp_now, int has_priv_stack) {
    if(boot_video_valid()) return;
    struct PanicGfxSurface surface;
    char line[96];
    int y = 8;

    if (detect_panic_graphics_surface(&surface)) {
        panic_gfx_clear(&surface, 17);
    } else {
        surface.fb = (volatile u8*)(usize)0x000A0000U;
        surface.width = GFX_FALLBACK_W;
        surface.height = GFX_FALLBACK_H;
        panic_gfx_clear(&surface, 17);
    }

    panic_gfx_draw_text(&surface, 8, y, 231, "SDOS_CPU_EXCEPTION");
    y += 24;

    line[0] = 0;
    append_text(line, sizeof(line), "Vector: ");
    append_hex_u32(line, sizeof(line), frame ? frame->vector : 0U);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "Error:  ");
    append_hex_u32(line, sizeof(line), frame ? frame->error_code : 0U);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "CR2:    ");
    append_hex_u32(line, sizeof(line), cr2);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "EIP:    ");
    append_hex_u32(line, sizeof(line), frame ? frame->eip : 0U);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "CS:     ");
    append_hex_u32(line, sizeof(line), frame ? frame->cs : 0U);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "EFLAGS: ");
    append_hex_u32(line, sizeof(line), frame ? frame->eflags : 0U);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    line[0] = 0;
    append_text(line, sizeof(line), "ESP:    ");
    append_hex_u32(line, sizeof(line), esp_now);
    panic_gfx_draw_text(&surface, 8, y, 231, line);
    y += 10;

    if (has_priv_stack && frame) {
        line[0] = 0;
        append_text(line, sizeof(line), "OLD_ESP:");
        append_hex_u32(line, sizeof(line), frame->old_esp);
        panic_gfx_draw_text(&surface, 8, y, 231, line);
        y += 10;

        line[0] = 0;
        append_text(line, sizeof(line), "OLD_SS: ");
        append_hex_u32(line, sizeof(line), frame->old_ss);
        panic_gfx_draw_text(&surface, 8, y, 231, line);
        y += 10;
    } else {
        panic_gfx_draw_text(&surface, 8, y, 231, "OLD_ESP: n/a");
        y += 10;
        panic_gfx_draw_text(&surface, 8, y, 231, "OLD_SS:  n/a");
        y += 10;
    }

    y += 6;
    panic_gfx_draw_text(&surface, 8, y, 231, "System halted.");
}

static void set_idt_gate(int vec, u32 handler) {
    g_stage1_idt[vec].offset_low = (u16)(handler & 0xFFFFU);
    g_stage1_idt[vec].selector = 0x08;
    g_stage1_idt[vec].zero = 0;
    g_stage1_idt[vec].flags = 0x8E;
    g_stage1_idt[vec].offset_high = (u16)((handler >> 16) & 0xFFFFU);
}

static void stage1_idt_init(void) {
    int i;
    u32 default_handler = (u32)(usize)stage1_isr_ptrs[0];

    for (i = 0; i < 256; i++) {
        set_idt_gate(i, default_handler);
    }
    for (i = 0; i < 32; i++) {
        set_idt_gate(i, (u32)(usize)stage1_isr_ptrs[i]);
    }

    g_stage1_idt_ptr.limit = (u16)(sizeof(g_stage1_idt) - 1U);
    g_stage1_idt_ptr.base = (u32)(usize)&g_stage1_idt[0];
    __asm__ volatile ("lidt %0" : : "m"(g_stage1_idt_ptr));
}

static u32 first_fat_partition_lba(const u8* mbr);

static void print_storage_diagnostics(void) {
    char line[96];
    usize i;
    usize count = disk_get_count();

#ifdef BOOT2_NATIVE_DISKS
    terminal_print("xHCI: ");
    terminal_print(usb_host_get_error_stage_impl());
    terminal_print("\n");
    terminal_print("EHCI: ");
    terminal_print(boot2_ehci_error_stage());
    terminal_print("\n");
    terminal_print("UHCI: ");
    terminal_print(boot2_uhci_error_stage());
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI port/speed: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(0U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(1U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI PORTSC before/after: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(2U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(3U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI transfer CC/residual: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(4U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(5U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI event/fail ports: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(6U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(7U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI TRB/attempt/probe bytes: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(8U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(9U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(10U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI command type/CC/recovery: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(11U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(12U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(15U));
    terminal_print(line);
    terminal_print("\n");
    line[0] = 0;
    append_text(line, sizeof(line), "xHCI USBSTS/CRCR at failure: ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(13U));
    append_text(line, sizeof(line), " / ");
    append_hex_u32(line, sizeof(line), usb_host_get_debug_impl(14U));
    terminal_print(line);
    terminal_print("\n");
#endif
    line[0] = 0;
    append_text(line, sizeof(line), "Registered disks: ");
    append_hex_u32(line, sizeof(line), (u32)count);
    terminal_print(line);
    terminal_print("\n");
#ifdef BOOT2_NATIVE_DISKS
    if (count == 0U) {
        u32 port;
        u32 shown = 0U;
        for (port = 1U; port <= 32U && shown < 4U; port++) {
            const struct UsbHostPortDebug* result = usb_host_get_port_debug_impl(port);
            if (!result) continue;
            line[0] = 0;
            append_text(line, sizeof(line), "Port ");
            append_hex_u32(line, sizeof(line), result->port);
            append_text(line, sizeof(line), " CC=");
            append_hex_u32(line, sizeof(line), result->completion);
            append_text(line, sizeof(line), " ");
            append_text(line, 80U, result->stage);
            terminal_print(line);
            terminal_print("\n");
            shown++;
        }
    }
#endif
    for (i = 0U; i < count && i < 4U; i++) {
        u32 disk_id = disk_get_id(i);
        int read_ok;
        line[0] = 0;
        append_text(line, sizeof(line), "Disk ");
        append_hex_u32(line, sizeof(line), disk_id);
        append_text(line, sizeof(line), " ");
        append_text(line, sizeof(line), disk_get_name(disk_id));
        append_text(line, sizeof(line), ": LBA0 ");
        read_ok = disk_read_sector(disk_id, 0U, g_boot_diag_sector);
        append_text(line, sizeof(line), read_ok ? "OK" : "FAIL");
        if (read_ok) {
            append_text(line, sizeof(line), " sig=");
            append_text(line, sizeof(line),
                        g_boot_diag_sector[510] == 0x55U &&
                        g_boot_diag_sector[511] == 0xAAU ? "55AA" : "BAD");
            append_text(line, sizeof(line), " fatLBA=");
            append_hex_u32(line, sizeof(line),
                           first_fat_partition_lba(g_boot_diag_sector));
        }
        terminal_print(line);
        terminal_print("\n");
    }
}

static void bootstrap_bsod(const char* reason) {
    terminal_set_color(0x1F);
    terminal_clear();
    terminal_print("\n\n\n\n\n\n");
    terminal_print("SDOS_BOOT_ERROR\n\n");
    terminal_print(reason);
    terminal_print("\n\n");
    print_storage_diagnostics();
    terminal_print("System halted.\n");
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static void stage1_power_shutdown(void) {
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

static u32 read_u32le(const u8* p) {
    return (u32)p[0] |
           ((u32)p[1] << 8) |
           ((u32)p[2] << 16) |
           ((u32)p[3] << 24);
}

static u32 first_fat_partition_lba(const u8* mbr) {
    int i;
    for (i = 0; i < 4; i++) {
        const u8* entry = mbr + 446U + (usize)i * 16U;
        if (entry[4] == 0x0BU || entry[4] == 0x0CU) {
            u32 lba = read_u32le(entry + 8U);
            if (lba != 0U) {
                return lba;
            }
        }
    }
    return 0U;
}

static void apply_stage1_boot_disk_hint(void) {
    const u8* boot_mbr = (const u8*)(usize)0x00007C00U;

    if (boot_mbr[510] != 0x55U || boot_mbr[511] != 0xAAU) {
        return;
    }

    fat32_set_boot_hint(read_u32le(boot_mbr + 440U),
                        first_fat_partition_lba(boot_mbr));
}

static u16 read_u16le(const u8* p) {
    return (u16)p[0] | ((u16)p[1] << 8);
}

struct BiosDap {
    u8 size, zero;
    u16 count, offset, segment;
    u32 lba_low, lba_high;
} __attribute__((packed));
#define BIOS_DAP_ADDRESS 0x00001F00U
#define BIOS_BOUNCE_ADDRESS 0x00002000U   /* 0x2000-0x5FFF; RM stack below 0x7000 */
#define BIOS_BOUNCE_SIZE 16384U
static u32 g_bios_sector = DISK_SECTOR_SIZE;    /* 2048 on a CD */

static void bios_copy(void* dst, const void* src, usize size) {
    u8* d = (u8*)dst; const u8* s = (const u8*)src;
    while (size--) *d++ = *s++;
}

static int bios_transfer(u32 lba, u32 count, void* data, int write) {
    volatile struct BiosDap* dap = (volatile struct BiosDap*)(usize)BIOS_DAP_ADDRESS;
    u8* bounce = (u8*)(usize)BIOS_BOUNCE_ADDRESS;
    u8* bytes = (u8*)data;
    while (count) {
        u32 n = count > BIOS_BOUNCE_SIZE / g_bios_sector ? BIOS_BOUNCE_SIZE / g_bios_sector : count;
        int done = 0;
        if (write) bios_copy(bounce, bytes, n * g_bios_sector);
        for (int attempt = 0; attempt < 3 && !done; attempt++) {
            dap->size = 16U; dap->zero = 0U; dap->count = (u16)n;
            dap->offset = (u16)(BIOS_BOUNCE_ADDRESS & 0xFU);
            dap->segment = (u16)(BIOS_BOUNCE_ADDRESS >> 4);
            dap->lba_low = lba; dap->lba_high = 0U;
            u32 result = bios_int13(write ? 0x4300U : 0x4200U, BIOS_DAP_ADDRESS);
            if (!(result & 0x10000U)) done = 1;
            else (void)bios_int13(0x0000U, BIOS_DAP_ADDRESS);   /* AH=0: reset */
        }
        if (!done) return 0;
        if (!write) bios_copy(bytes, bounce, n * g_bios_sector);
        bytes += n * g_bios_sector; lba += n; count -= n;
    }
    return 1;
}
static int bios_disk_read(void* context, u32 lba, void* out) {
    (void)context; return bios_transfer(lba, 1U, out, 0);
}
static int bios_disk_write(void* context, u32 lba, const void* in) {
    (void)context; return bios_transfer(lba, 1U, (void*)in, 1);
}
static int bios_disk_read_many(void* context, u32 lba, u32 count, void* out) {
    (void)context; return bios_transfer(lba, count, out, 0);
}
static int bios_disk_write_many(void* context, u32 lba, u32 count, const void* in) {
    (void)context; return bios_transfer(lba, count, (void*)in, 1);
}
/* A CD in memory (read_cd). */
static u8* g_ram_disk;
static int ram_read_many(void* context, u32 lba, u32 count, void* out) {
    (void)context; bios_copy(out, g_ram_disk + lba * DISK_SECTOR_SIZE, count * DISK_SECTOR_SIZE); return 1;
}
static int ram_read(void* context, u32 lba, void* out) { return ram_read_many(context, lba, 1U, out); }
static int bios_read(u32 disk, u32 lba, void* out) { (void)disk; return g_ram_disk ? ram_read(0, lba, out) : bios_transfer(lba, 1U, out, 0); }
/* Started from a CD. Its beginning looks like a disk with an MBR and the system volume (iso_image.py),
   and all of that goes to the end of the RAM below 4 GiB, which the kernel then gets as a disk. */
#define CD_LEAVE 0x08000000U                    /* what stays free below it, at least */
static void read_cd(void) {
    u8* sector = (u8*)(usize)0x00007C00U;
    struct KernelMemoryRange *map = (struct KernelMemoryRange*)(usize)BIOS_MEMORY_MAP_ADDRESS, *best = 0;
    volatile u16* count = (volatile u16*)(usize)BIOS_MEMORY_MAP_COUNT_ADDRESS;
    if (read_u32le(sector + BOOT_VOLUME_TAG_OFFSET) != BOOT_CD_TAG) return;
    g_bios_sector = 2048U;
    if (!bios_transfer(0, 1U, sector, 0) || sector[510] != 0x55U || sector[511] != 0xAAU || sector[450] != 0x0CU)
        bootstrap_bsod("The CD could not be read.");
    u32 sectors = (read_u32le(sector + 454) + read_u32le(sector + 458) + 3U) & ~3U, size = sectors * DISK_SECTOR_SIZE, start = 0;
    for (u32 i = 0; sectors < 0x400000U && i < g_kext_api.memory_map_count; i++) {
        struct KernelMemoryRange* r = &map[i];
        if (r->type != 1U || r->base_high || r->length_high || r->length_low > 0xF0000000U - r->base_low || r->base_low >= 0xF0000000U) continue;
        u32 end = (r->base_low + r->length_low) & ~0x1FFFFFU;
        if (end < size || ((end - size) & ~0x1FFFFFU) < CD_LEAVE || ((end - size) & ~0x1FFFFFU) < r->base_low || ((end - size) & ~0x1FFFFFU) < start) continue;
        start = (end - size) & ~0x1FFFFFU; best = r;
    }
    if (!best || g_kext_api.memory_map_count >= BIOS_MEMORY_MAP_MAX_ENTRIES) bootstrap_bsod("Not enough memory: SDOS copies the whole CD into it.");
    best->length_low = start - best->base_low;
    map[*count] = (struct KernelMemoryRange){start, 0, size, 0, 2U, KERNEL_MEMORY_RAM_DISK};
    *count = (u16)(*count + 1U); g_kext_api.memory_map_count = *count;
    terminal_print("Reading the CD ");
    for (u32 at = 0, step = sectors / 128U + 1U; at < sectors / 4U; at += step) {
        u32 n = sectors / 4U - at < step ? sectors / 4U - at : step;
        if (!bios_transfer(at, n, (void*)(usize)(start + at * 2048U), 0)) bootstrap_bsod("The CD could not be read.");
        terminal_print(".");
    }
    terminal_print(" done\n");
    g_ram_disk = (u8*)(usize)start;
}
/* Says at 0x7C00 which volume this is, as the UEFI loader does it: a partition table with only that one.
   The boot sector of a volume has none, when an MBR of someone else or GRUB started it, and in the
   first sector of an installed disk there can be others too, or only the mark of a GPT. */
static void name_boot_volume(void) {
    u8* sector = (u8*)(usize)0x00007C00U; struct BootPart parts[BOOT_PARTS];
    u32 volume = 0, place = 0;
    if (read_u32le(sector + BOOT_VOLUME_TAG_OFFSET) == BOOT_VOLUME_TAG) volume = read_u32le(sector + 28);      /* 0: an image that was not installed */
    else {
        place = read_u32le(sector + BOOT_MBR_PLACE);       /* BOOT2 is inside its volume */
        if (read_u32le(sector + SOFT_TAG_OFFSET) != SOFT_TAG || place == 1U) return;
    }
    int count = boot_table(bios_read, 0, g_boot_diag_sector, parts);
    for (u32 i = 440U; i < 510U; i++) sector[i] = 0;
    for (int i = 0; i < count; i++) {
        if (parts[i].type != BOOT_PART_FAT || (volume && parts[i].first != volume) ||
            (place && place - parts[i].first >= parts[i].sectors)) continue;
        sector[450] = 0x0cU;
        bios_copy(sector + 440, &parts[i].id, 4U); bios_copy(sector + 454, &parts[i].first, 4U); bios_copy(sector + 458, &parts[i].sectors, 4U);
        return;
    }
}
static void register_bios_boot_disk(void) {
    u32 id = disk_register("BIOS-DISK", bios_disk_read, bios_disk_write, 0);
    if (id == DISK_ID_INVALID) bootstrap_bsod("BOOT2 could not register the BIOS boot disk.");
    (void)disk_set_bulk(id, bios_disk_read_many, bios_disk_write_many);
    u8 drive = *(const volatile u8*)(usize)0x500U;
    char hex[6] = {'0', 'x', "0123456789ABCDEF"[drive >> 4], "0123456789ABCDEF"[drive & 15U], '\n', 0};
    terminal_print("Boot storage: BIOS INT 13h drive ");
    terminal_print(hex);
}
#ifdef BOOT2_NATIVE_DISKS
/* Whether one of the disks is the one the BIOS has started from. */
static int native_boot_disk(void) {
    const u8* boot_mbr = (const u8*)(usize)0x00007C00U;
    u32 id = read_u32le(boot_mbr + 440U), first = first_fat_partition_lba(boot_mbr); struct BootPart parts[BOOT_PARTS];
    for (usize i = 0; i < disk_get_count(); i++)
        for (int k = boot_table(disk_read_sector, disk_get_id(i), g_boot_diag_sector, parts) - 1; k >= 0; k--)
            if (parts[k].id == id && parts[k].first == first) return 1;
    return 0;
}
#endif

/* After a SEMIREBOOT every file is already in memory; the disk is not needed. */
static const struct SoftImage* g_soft_image;
static int soft_file(const char* path, void* address, usize max_size, usize* size) {
    const struct SoftImage* image = g_soft_image;
    for (u32 i = 0; i < image->count; i++) {
        const struct SoftFile* file = &image->files[i];
        usize n = 0;
        while (path[n] && path[n] == file->path[n]) n++;
        if (path[n] || file->path[n]) continue;
        if (file->size > max_size) return 0;
        const u8* from = (const u8*)image + file->offset;
        for (n = 0; n < file->size; n++) ((u8*)address)[n] = from[n];
        if (size) *size = file->size;
        return 1;
    }
    return 0;
}
static int soft_image_find(void) {
    const struct SoftImage* image = (const struct SoftImage*)(usize)SOFT_IMAGE_ADDRESS;
    if (*(const volatile u32*)(usize)SOFT_RESUMED_ADDRESS != 1U) return 0;
    if (image->magic != SOFT_RESTART_MAGIC || image->size < sizeof(*image) ||
        image->size > SOFT_IMAGE_MAX || image->count > SOFT_IMAGE_FILES ||
        soft_checksum(image) != image->checksum) {
        terminal_print("SEMIREBOOT: files in memory are damaged; reading the disk.\n");
        return 0;
    }
    g_soft_image = image;
    terminal_print("SEMIREBOOT: boot files are already in memory.\n");
    return 1;
}
static int load_file(const char* path, void* address, usize max_size, usize* size) {
    return g_soft_image ? soft_file(path, address, max_size, size) :
                          fat32_load_file(path, address, max_size, size);
}

static int load_boot_module(const char* path,
                            void* address,
                            usize max_size,
                            struct KernelBootModule* out_module) {
    usize size = 0;
    u8* image = (u8*)address;

    if (!path || !address || !out_module) {
        return 0;
    }
    out_module->address = 0;
    out_module->size = 0;
    if (!load_file(path, address, max_size, &size)) {
        return 0;
    }
    if (size < 52U || read_u32le(image) != 0x464C457FU || image[5] != 1U ||
#ifdef SDOS_BOOT_X64
        image[4] != 2U || read_u16le(image + 18U) != 62U) {
#else
        image[4] != 1U || read_u16le(image + 18U) != 3U) {
#endif
        return 0;
    }

    out_module->path = path;
    out_module->address = address;
    out_module->size = size;
    return 1;
}

static struct KernelBootModule g_boot_modules[BOOT_MODULE_COUNT] = {
#ifndef SDOS_BOOT_X64
    { "/SDOS/DRIVERS/USB/USBSTACK.LIB", 0, 0 },
    { "/SDOS/DRIVERS/USB/OHCI.LIB", 0, 0 },
#endif
    { "/SDOS/DRIVERS/USB/XHCI.LIB", 0, 0 },
    { "/SDOS/DRIVERS/USB/EHCI.LIB", 0, 0 },
    { "/SDOS/DRIVERS/USB/UHCI.LIB", 0, 0 },
    { "/SDOS/DRIVERS/DISK/AHCI.LIB", 0, 0 },     /* the kernel needs these to read its own disk */
    { "/SDOS/DRIVERS/DISK/NVME.LIB", 0, 0 }
};

static void load_boot_modules(void) {
    u32 next = MODULES_ADDRESS;
    usize i;

    terminal_print("Loading boot driver modules from FAT32...\n");
    for (i = 0; i < BOOT_MODULE_COUNT; i++) {
        terminal_print("  ");
        terminal_print(g_boot_modules[i].path);
        terminal_print(" ... ");
        if (!load_boot_module(g_boot_modules[i].path,
                              (void*)(usize)next,
                              MODULES_END - next,
                              &g_boot_modules[i])) {
            terminal_print("missing or invalid; skipped\n");
            continue;
        }
        next = (next + g_boot_modules[i].size + 4095U) & ~4095U;
        if (next < MODULES_ADDRESS + (u32)(i + 1U) * MODULES_STEP)
            next = MODULES_ADDRESS + (u32)(i + 1U) * MODULES_STEP;
        terminal_print("loaded\n");
    }
}

#ifdef BOOT2_NATIVE_DISKS
static int native_usb_disk_read(void* context, u32 lba, void* out_sector) {
    (void)context;
    if (g_boot_usb_controller == 1U) {
        return usb_host_read_sector_impl(lba, out_sector);
    }
    if (g_boot_usb_controller == 2U) {
        return boot2_ehci_read_sector(lba, out_sector);
    }
    if (g_boot_usb_controller == 3U) {
        return boot2_uhci_read_sector(lba, out_sector);
    }
    return 0;
}

static int native_usb_disk_write(void* context, u32 lba,
                                 const void* in_sector) {
    (void)context;
    if (g_boot_usb_controller == 1U) {
        return usb_host_write_sector_impl(lba, in_sector);
    }
    if (g_boot_usb_controller == 2U) {
        return boot2_ehci_write_sector(lba, in_sector);
    }
    if (g_boot_usb_controller == 3U) {
        return boot2_uhci_write_sector(lba, in_sector);
    }
    return 0;
}

static int selected_boot_disk_read(u32 lba, void* out_sector) {
    return g_boot_disk_id != DISK_ID_INVALID &&
           disk_read_sector(g_boot_disk_id, lba, out_sector);
}

static int selected_boot_disk_write(u32 lba, const void* in_sector) {
    return g_boot_disk_id != DISK_ID_INVALID &&
           disk_write_sector(g_boot_disk_id, lba, in_sector);
}

extern int usb_host_read_sectors_impl(u32 lba, u32 count, void* out);
extern int usb_host_write_sectors_impl(u32 lba, u32 count, const void* in);
static int native_usb_read_many(void* context,u32 lba,u32 count,void* out) {
    (void)context;
    if (g_boot_usb_controller==1U) return usb_host_read_sectors_impl(lba,count,out);
    for(u32 i=0;i<count;i++) if(!native_usb_disk_read(0,lba+i,(u8*)out+i*512U)) return 0;
    return 1;
}
static int native_usb_write_many(void* context,u32 lba,u32 count,const void* in) {
    (void)context;
    if (g_boot_usb_controller==1U) return usb_host_write_sectors_impl(lba,count,in);
    for(u32 i=0;i<count;i++) if(!native_usb_disk_write(0,lba+i,(const u8*)in+i*512U)) return 0;
    return 1;
}
static int selected_boot_disk_read_many(u32 lba,u32 count,void* out) {
    return disk_read_sectors(g_boot_disk_id,lba,count,out);
}
static int selected_boot_disk_write_many(u32 lba,u32 count,const void* in) {
    return disk_write_sectors(g_boot_disk_id,lba,count,in);
}

static int try_usb_controller(const char* display_name,
                              const char* disk_name,
                              u8 controller,
                              int (*probe)(void),
                              int (*init)(void),
                              const char* (*error_stage)(void)) {
    int result;
    if (!probe()) return 0;
    terminal_print("Native ");
    terminal_print(display_name);
    terminal_print(" boot-storage probe...\n");
    result = init();
    if (result != 0) {
        terminal_print(display_name);
        terminal_print(" unavailable: ");
        terminal_print(error_stage());
        terminal_print("\n");
        return 0;
    }
    g_boot_usb_controller = controller;
    u32 disk_id = disk_register(disk_name, native_usb_disk_read,
                                native_usb_disk_write, 0);
    if (disk_id == DISK_ID_INVALID) {
        g_boot_usb_controller = 0U;
        terminal_print("USB disk registry is full.\n");
        return 0;
    }
    (void)disk_set_bulk(disk_id,native_usb_read_many,native_usb_write_many);
    disk_set_identity(disk_id,DISK_BUS_USB,(u32)controller-1U);
    terminal_print("Boot storage: native ");
    terminal_print(display_name);
    terminal_print(" USB mass storage.\n");
    return 1;
}

static int try_native_usb_boot_storage(void) {
    if (try_usb_controller("xHCI", "USB-XHCI", 1U,
                           usb_host_probe_impl, usb_host_init_impl,
                           usb_host_get_error_stage_impl)) return 1;
    if (try_usb_controller("EHCI", "USB-EHCI", 2U,
                           boot2_ehci_probe, boot2_ehci_init,
                           boot2_ehci_error_stage)) return 1;
    if (try_usb_controller("UHCI", "USB-UHCI", 3U,
                           boot2_uhci_probe, boot2_uhci_init,
                           boot2_uhci_error_stage)) return 1;
    terminal_print("Native USB boot storage unavailable; trying ATA.\n");
    return 0;
}
#endif

void stage1_fault_handler(const struct Stage1FaultFrame* frame) {
    static int in_fault = 0;
    u32 cr2 = 0;
    u32 esp_now = 0;
    int has_priv_stack = 0;

    if (in_fault) {
        for (;;) {
            __asm__ volatile ("cli; hlt");
        }
    }
    in_fault = 1;

    __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
    __asm__ volatile ("mov %%esp, %0" : "=r"(esp_now));
    __asm__ volatile ("cli");
    vga_clear(0x1F);
    vga_print("SDOS_CPU_EXCEPTION\n\n", 0x1F);
    vga_print("Vector: ", 0x1F);
    vga_print_hex_u32(frame ? frame->vector : 0U, 0x1F);
    vga_print("\nError:  ", 0x1F);
    vga_print_hex_u32(frame ? frame->error_code : 0U, 0x1F);
    vga_print("\nCR2:    ", 0x1F);
    vga_print_hex_u32(cr2, 0x1F);
    vga_print("\nEIP:    ", 0x1F);
    vga_print_hex_u32(frame ? frame->eip : 0U, 0x1F);
    vga_print("\nCS:     ", 0x1F);
    vga_print_hex_u32(frame ? frame->cs : 0U, 0x1F);
    vga_print("\nEFLAGS: ", 0x1F);
    vga_print_hex_u32(frame ? frame->eflags : 0U, 0x1F);
    vga_print("\nESP:    ", 0x1F);
    vga_print_hex_u32(esp_now, 0x1F);
    if (frame) {
        has_priv_stack = ((frame->cs & 0x3U) != 0U);
    }
    render_fault_graphics(frame, cr2, esp_now, has_priv_stack);
    if (has_priv_stack) {
        vga_print("\nOLD_ESP:", 0x1F);
        vga_print_hex_u32(frame->old_esp, 0x1F);
        vga_print("\nOLD_SS: ", 0x1F);
        vga_print_hex_u32(frame->old_ss, 0x1F);
    } else {
        vga_print("\nOLD_ESP: n/a", 0x1F);
        vga_print("\nOLD_SS:  n/a", 0x1F);
    }
    vga_print("\n\nBoot stage halted.", 0x1F);
    if(boot_video_valid()) {
        boot_video()->text_mode=1;
        terminal_framebuffer_refresh(1);
    }
    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

struct KernelExtApi g_kext_api = {
    terminal_print,
    terminal_put_char,
    terminal_clear,
    terminal_set_color,
    stage1_power_shutdown,
    0,
    0,
    g_boot_modules,
    BOOT_MODULE_COUNT,
    0,
    0,
    0x01000000U,
    0x00900000U,
    0U
};

void kmain(void) {
    kernel_ext_entry_t kext_entry;
    usize kext_size = 0;
    struct FsMountInfo boot_mount;

    terminal_init();
    stage1_idt_init();
    if (*(const volatile u32*)(usize)BIOS_MEMORY_MAP_MAGIC_ADDRESS ==
        BIOS_MEMORY_MAP_MAGIC) {
        usize memory_map_count =
            *(const volatile u16*)(usize)BIOS_MEMORY_MAP_COUNT_ADDRESS;
        if (memory_map_count <= BIOS_MEMORY_MAP_MAX_ENTRIES) {
            g_kext_api.memory_map =
                (const struct KernelMemoryRange*)(usize)BIOS_MEMORY_MAP_ADDRESS;
            g_kext_api.memory_map_count = memory_map_count;
        }
    }
    terminal_print("SDOSBootLDR Stage-2\n");
    terminal_print("Init: FAT32 KERNEXT loader\n");

    if (!soft_image_find()) {
    disk_reset();
    read_cd();
    name_boot_volume();
    apply_stage1_boot_disk_hint();
    if (g_ram_disk) (void)disk_set_bulk(disk_register("RAM-DISK", ram_read, 0, 0), ram_read_many, 0);
    else {
#ifdef BOOT2_NATIVE_DISKS
    (void)try_native_usb_boot_storage();
    (void)ata_disk_register_all();
    if (!native_boot_disk()) register_bios_boot_disk();
#else
    register_bios_boot_disk();
#endif
    }
    terminal_print("Mounting boot FAT32 filesystem...\n");
    if (!fat32_init()) {
        bootstrap_bsod("BOOT2 could not mount a FAT32 boot filesystem.");
    }
    if (!fat32_get_mount_info(0U, &boot_mount)) {
        bootstrap_bsod("BOOT2 mounted FAT32 but lost its root mount.");
    }
    g_boot_disk_id = boot_mount.disk_id;
#ifdef BOOT2_NATIVE_DISKS
    struct DiskBinding binding;
    if(disk_get_binding(g_boot_disk_id,&binding)) {
        g_kext_api.boot_disk_bus=binding.bus;
        g_kext_api.boot_disk_location=binding.location;
    }
    g_kext_api.disk_read_sector = selected_boot_disk_read;
    g_kext_api.disk_write_sector = selected_boot_disk_write;
    g_kext_api.disk_read_sectors = selected_boot_disk_read_many;
    g_kext_api.disk_write_sectors = selected_boot_disk_write_many;
    {
        const struct UsbHidHost* usb_hid_host(void);
        g_kext_api.usb_hid_host = usb_hid_host;
        g_kext_api.boot_disk_flags |= KERNEL_BOOT_USB_HID;
    }
    if (boot_mount.disk_name[0] == 'U' &&
        boot_mount.disk_name[1] == 'S' &&
        boot_mount.disk_name[2] == 'B') {
        g_kext_api.boot_disk_flags |= KERNEL_BOOT_DISK_USB;
    }
#else
    /* The BIOS disk cannot be used from the kernel: pass no boot disk, so the
       kernel registers ATA and its own USB stack and mounts the volume whose
       MBR signature matches the one at 0x7C00. */
#endif
#ifdef BOOT2_NATIVE_DISKS
    terminal_print("Passing mounted boot disk to kernel extension: ");
    terminal_print(boot_mount.disk_name);
    terminal_print("\n");
#endif
    }

    load_boot_modules();

    terminal_print("Loading ");
    terminal_print(KEXT_FILESYSTEM_PATH);
    terminal_print(" from FAT32...\n");
    if (!load_file(KEXT_FILESYSTEM_PATH, KEXT_LOAD_ADDRESS,
                   KEXT_MAX_SIZE, &kext_size)) {
        bootstrap_bsod("Can not load /SDOS/KERNEXT.BIN from FAT32.");
    }

    if (g_soft_image) {
        u32* word = (u32*)(usize)SOFT_IMAGE_ADDRESS;
        for (u32 n = (g_soft_image->size + 3U) / 4U; n; n--) *word++ = 0U;
    }
    terminal_print("Jumping to kernel extension...\n");
    kext_entry = (kernel_ext_entry_t)KEXT_LOAD_ADDRESS;
    kext_entry(&g_kext_api);

    bootstrap_bsod("Kernel extension returned unexpectedly.");
}
