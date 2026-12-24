#include <stddef.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef u32 usize;
typedef u32 EfiStatus;
typedef void* EfiHandle;
typedef u16 Char16;

#include "font8x8_basic.h"

#define EFIAPI __attribute__((cdecl))
#define EFI_SUCCESS 0U
#define EFI_ERROR(status) (((status) & 0x80000000U) != 0U)
#define EFI_LOAD_ERROR 0x80000001U
#define EFI_OUT_OF_RESOURCES 0x80000009U
#define EFI_ALLOCATE_ANY_PAGES 0U
#define EFI_ALLOCATE_ADDRESS 2U
#define EFI_LOADER_DATA 2U
#define KEXT_ADDRESS 0x00200000U
#define KEXT_MAX_SIZE 524288U
#define KEXT_RUNTIME_SIZE 0x00080000U
#define KEXT_BSS_ADDRESS 0x00350000U
#define KEXT_BSS_END 0x00400000U
#define APP_MEMORY_SIZE 0x00900000U
#define BOOT_MODULE_COUNT 6U
#define MEMORY_RANGE_MAX 256U

struct EfiGuid {
    u32 data1;
    u16 data2;
    u16 data3;
    u8 data4[8];
};

struct EfiTableHeader {
    u64 signature;
    u32 revision;
    u32 header_size;
    u32 crc32;
    u32 reserved;
};

struct EfiSimpleTextOutput;
typedef EfiStatus (EFIAPI *EfiOutputString)(struct EfiSimpleTextOutput*,
                                            const Char16*);
struct EfiSimpleTextOutput {
    void* reset;
    EfiOutputString output_string;
    void* test_string;
    void* query_mode;
    void* set_mode;
    void* set_attribute;
    void* clear_screen;
    void* set_cursor_position;
    void* enable_cursor;
    void* mode;
};

typedef EfiStatus (EFIAPI *EfiAllocatePages)(u32, u32, usize, u64*);
typedef EfiStatus (EFIAPI *EfiGetMemoryMap)(usize*, void*, usize*, usize*, u32*);
typedef EfiStatus (EFIAPI *EfiHandleProtocol)(EfiHandle,
                                              const struct EfiGuid*, void**);
typedef EfiStatus (EFIAPI *EfiExitBootServices)(EfiHandle, usize);

struct EfiBootServices {
    struct EfiTableHeader hdr;
    void* raise_tpl;
    void* restore_tpl;
    EfiAllocatePages allocate_pages;
    void* free_pages;
    EfiGetMemoryMap get_memory_map;
    void* allocate_pool;
    void* free_pool;
    void* create_event;
    void* set_timer;
    void* wait_for_event;
    void* signal_event;
    void* close_event;
    void* check_event;
    void* install_protocol_interface;
    void* reinstall_protocol_interface;
    void* uninstall_protocol_interface;
    EfiHandleProtocol handle_protocol;
    void* reserved;
    void* register_protocol_notify;
    void* locate_handle;
    void* locate_device_path;
    void* install_configuration_table;
    void* load_image;
    void* start_image;
    void* exit;
    void* unload_image;
    EfiExitBootServices exit_boot_services;
};

struct EfiSystemTable {
    struct EfiTableHeader hdr;
    Char16* firmware_vendor;
    u32 firmware_revision;
    EfiHandle console_in_handle;
    void* con_in;
    EfiHandle console_out_handle;
    struct EfiSimpleTextOutput* con_out;
    EfiHandle standard_error_handle;
    struct EfiSimpleTextOutput* std_err;
    void* runtime_services;
    struct EfiBootServices* boot_services;
    usize number_of_table_entries;
    void* configuration_table;
};

struct EfiLoadedImage {
    u32 revision;
    EfiHandle parent_handle;
    struct EfiSystemTable* system_table;
    EfiHandle device_handle;
    void* file_path;
    void* reserved;
    u32 load_options_size;
    void* load_options;
    void* image_base;
    u64 image_size;
    u32 image_code_type;
    u32 image_data_type;
    void* unload;
};

struct EfiFile;
typedef EfiStatus (EFIAPI *EfiFileOpen)(struct EfiFile*, struct EfiFile**,
                                        const Char16*, u64, u64);
typedef EfiStatus (EFIAPI *EfiFileClose)(struct EfiFile*);
typedef EfiStatus (EFIAPI *EfiFileRead)(struct EfiFile*, usize*, void*);
typedef EfiStatus (EFIAPI *EfiFileGetInfo)(struct EfiFile*,
                                           const struct EfiGuid*, usize*, void*);
struct EfiFile {
    u64 revision;
    EfiFileOpen open;
    EfiFileClose close;
    void* delete_file;
    EfiFileRead read;
    void* write;
    void* get_position;
    void* set_position;
    EfiFileGetInfo get_info;
    void* set_info;
    void* flush;
};

struct EfiSimpleFileSystem;
typedef EfiStatus (EFIAPI *EfiOpenVolume)(struct EfiSimpleFileSystem*,
                                          struct EfiFile**);
struct EfiSimpleFileSystem {
    u64 revision;
    EfiOpenVolume open_volume;
};

struct KernelBootModule {
    const char* path;
    void* address;
    usize size;
};

struct EfiBootModuleSpec {
    const char* path;
    const Char16* efi_path;
    u32 address;
    usize max_size;
};
/* Same 24-byte E820 layout BOOT2 hands to the kernel. */
struct KernelMemoryRange {
    u32 base_low;
    u32 base_high;
    u32 length_low;
    u32 length_high;
    u32 type;
    u32 attributes;
} __attribute__((packed));
struct KernelExtApi {
    void (*print)(const char*);
    void (*put_char)(char);
    void (*clear)(void);
    void (*set_color)(u8);
    void (*power_shutdown)(void);
    int (*disk_read_sector)(u32, void*);
    int (*disk_write_sector)(u32, const void*);
    const struct KernelBootModule* boot_modules;
    usize boot_module_count;
    const struct KernelMemoryRange* memory_map;
    usize memory_map_count;
    u32 app_memory_base;
    usize app_memory_size;
    u32 boot_disk_flags;
    int (*disk_read_sectors)(u32, u32, void*);
    int (*disk_write_sectors)(u32, u32, const void*);
    u32 boot_disk_bus;
    u32 boot_disk_location;
};

struct FaultFrame {
    u32 vector;
    u32 error_code;
    u32 eip;
    u32 cs;
    u32 eflags;
    u32 old_esp;
    u32 old_ss;
};

struct IdtEntry {
    u16 offset_low;
    u16 selector;
    u8 zero;
    u8 flags;
    u16 offset_high;
} __attribute__((packed));

struct IdtPointer {
    u16 limit;
    u32 base;
} __attribute__((packed));

extern void* stage1_isr_ptrs[32];

static const struct EfiGuid g_loaded_image_guid = {
    0x5B1B31A1U, 0x9562U, 0x11D2U,
    {0x8EU, 0x3FU, 0x00U, 0xA0U, 0xC9U, 0x69U, 0x72U, 0x3BU}
};
static const struct EfiGuid g_simple_fs_guid = {
    0x964E5B22U, 0x6459U, 0x11D2U,
    {0x8EU, 0x39U, 0x00U, 0xA0U, 0xC9U, 0x69U, 0x72U, 0x3BU}
};
static const struct EfiGuid g_file_info_guid = {
    0x09576E92U, 0x6D3FU, 0x11D2U,
    {0x8EU, 0x39U, 0x00U, 0xA0U, 0xC9U, 0x69U, 0x72U, 0x3BU}
};
static const Char16 g_kext_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'K', 'E', 'R', 'N', 'E', 'X', 'T',
    '.', 'B', 'I', 'N', 0
};
static const Char16 g_usbstack_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'U', 'S', 'B', '\\', 'U', 'S', 'B', 'S', 'T', 'A', 'C', 'K',
    '.', 'L', 'I', 'B', 0
};
static const Char16 g_xhci_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'U', 'S', 'B', '\\', 'X', 'H', 'C', 'I', '.', 'L', 'I', 'B', 0
};
static const Char16 g_ehci_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'U', 'S', 'B', '\\', 'E', 'H', 'C', 'I', '.', 'L', 'I', 'B', 0
};
static const Char16 g_uhci_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'U', 'S', 'B', '\\', 'U', 'H', 'C', 'I', '.', 'L', 'I', 'B', 0
};
static const Char16 g_ohci_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'U', 'S', 'B', '\\', 'O', 'H', 'C', 'I', '.', 'L', 'I', 'B', 0
};
static const Char16 g_fat32_path[] = {
    '\\', 'S', 'D', 'O', 'S', '\\', 'D', 'R', 'I', 'V', 'E', 'R', 'S',
    '\\', 'F', 'S', '\\', 'F', 'A', 'T', '3', '2', '.', 'L', 'I', 'B', 0
};
static const struct EfiBootModuleSpec g_boot_module_specs[BOOT_MODULE_COUNT] = {
    { "/SDOS/DRIVERS/USB/USBSTACK.LIB", g_usbstack_path, 0x00280000U, 16384U },
    { "/SDOS/DRIVERS/USB/XHCI.LIB", g_xhci_path, 0x00290000U, 32768U },
    { "/SDOS/DRIVERS/USB/EHCI.LIB", g_ehci_path, 0x00310000U, 32768U },
    { "/SDOS/DRIVERS/USB/UHCI.LIB", g_uhci_path, 0x00320000U, 32768U },
    { "/SDOS/DRIVERS/USB/OHCI.LIB", g_ohci_path, 0x00340000U, 8192U },
    { "/SDOS/DRIVERS/FS/FAT32.LIB", g_fat32_path, 0x001A0000U, 131072U }
};
static struct KernelBootModule g_boot_modules[BOOT_MODULE_COUNT];
static struct EfiSystemTable* g_system_table;
static struct IdtEntry g_idt[256];
static struct IdtPointer g_idt_pointer;
static u16 g_code_selector = 0x08U;
static volatile u16* const g_vga = (volatile u16*)0x000B8000U;
static usize g_cursor;
static u8 g_color = 0x07U;
static u8 g_memory_map[65536] __attribute__((aligned(16)));
static struct KernelMemoryRange g_memory_ranges[MEMORY_RANGE_MAX];

static void firmware_print(const char* text);

/* Size the file first: a read capped at the maximum cannot report overflow. */
static int file_fits(struct EfiFile* file, usize max_size, usize* size) {
    u64 info[64];
    usize info_size = sizeof(info);
    EfiStatus status = file->get_info(file, &g_file_info_guid, &info_size, info);
    /* EFI_FILE_INFO: Size, then FileSize. */
    if (EFI_ERROR(status) || info[1] == 0ULL || info[1] > max_size) return 0;
    *size = (usize)info[1];
    return 1;
}

static int file_read_exact(struct EfiFile* file, usize size, void* buffer) {
    usize read_size = size;
    EfiStatus status = file->read(file, &read_size, buffer);
    return !EFI_ERROR(status) && read_size == size;
}

/* Hand the kernel the final firmware map as E820 ranges. Only conventional
   memory is usable: loader, boot-services and runtime memory still back this
   loader's data, the boot modules and the stack until the kernel takes over. */
static usize convert_memory_map(usize map_size, usize descriptor_size) {
    usize count = 0U;
    usize offset;
    if (descriptor_size < 40U) return 0U;
    for (offset = 0U; offset + descriptor_size <= map_size;
         offset += descriptor_size) {
        const u8* descriptor = g_memory_map + offset;
        u32 efi_type = *(const u32*)descriptor;
        u64 base = *(const u64*)(descriptor + 8U);
        u64 length = *(const u64*)(descriptor + 24U) << 12;
        u32 type = 2U;
        if (!length) continue;
        if (efi_type == 7U) type = 1U;
        else if (efi_type == 9U) type = 3U;
        else if (efi_type == 10U) type = 4U;
        else if (efi_type == 8U) type = 5U;
        if (count) {
            struct KernelMemoryRange* last = &g_memory_ranges[count - 1U];
            u64 last_base = ((u64)last->base_high << 32) | last->base_low;
            u64 last_length = ((u64)last->length_high << 32) | last->length_low;
            if (last->type == type && last_base + last_length == base) {
                last_length += length;
                last->length_low = (u32)last_length;
                last->length_high = (u32)(last_length >> 32);
                continue;
            }
        }
        /* Descriptors never overlap, so dropping overflow loses RAM only. */
        if (count == MEMORY_RANGE_MAX) break;
        g_memory_ranges[count].base_low = (u32)base;
        g_memory_ranges[count].base_high = (u32)(base >> 32);
        g_memory_ranges[count].length_low = (u32)length;
        g_memory_ranges[count].length_high = (u32)(length >> 32);
        g_memory_ranges[count].type = type;
        g_memory_ranges[count].attributes = 1U;
        count++;
    }
    return count;
}

static void load_boot_modules(struct EfiBootServices* bs,
                              struct EfiFile* root) {
    usize i;

    for (i = 0U; i < BOOT_MODULE_COUNT; i++) {
        const struct EfiBootModuleSpec* spec = &g_boot_module_specs[i];
        struct EfiFile* module_file = 0;
        u64 address = spec->address;
        usize file_size = 0U;
        EfiStatus status;

        g_boot_modules[i].path = spec->path;
        g_boot_modules[i].address = 0;
        g_boot_modules[i].size = 0U;
        status = root->open(root, &module_file, spec->efi_path, 1ULL, 0ULL);
        if (EFI_ERROR(status) || !module_file) {
            firmware_print("EFI boot driver missing; skipped.\n");
            continue;
        }
        if (!file_fits(module_file, spec->max_size, &file_size)) {
            module_file->close(module_file);
            firmware_print("EFI boot driver empty or too large; skipped.\n");
            continue;
        }
        status = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
                                    (spec->max_size + 4095U) / 4096U,
                                    &address);
        if (EFI_ERROR(status) || address != spec->address) {
            module_file->close(module_file);
            firmware_print("EFI boot driver address unavailable; skipped.\n");
            continue;
        }
        if (!file_read_exact(module_file, file_size,
                             (void*)(usize)spec->address)) {
            module_file->close(module_file);
            firmware_print("EFI boot driver read failed; skipped.\n");
            continue;
        }
        module_file->close(module_file);
        g_boot_modules[i].address = (void*)(usize)spec->address;
        g_boot_modules[i].size = file_size;
    }
}

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(u16 port, u16 value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void firmware_print(const char* text) {
    Char16 line[160];
    usize used = 0U;
    if (!g_system_table || !g_system_table->con_out ||
        !g_system_table->con_out->output_string) return;
    while (text && *text) {
        char c = *text++;
        if (c == '\n') {
            line[used++] = '\r';
            line[used++] = '\n';
        } else {
            line[used++] = (u8)c;
        }
        if (used + 3U >= sizeof(line) / sizeof(line[0]) || !*text) {
            line[used] = 0;
            g_system_table->con_out->output_string(g_system_table->con_out,
                                                    line);
            used = 0U;
        }
    }
}

static void vga_clear(void) {
    usize i;
    for (i = 0U; i < 80U * 25U; i++) {
        g_vga[i] = (u16)(((u16)g_color << 8) | ' ');
    }
    g_cursor = 0U;
}

static void vga_put_char(char c) {
    if (c == '\r') {
        g_cursor -= g_cursor % 80U;
        return;
    }
    if (c == '\n') {
        g_cursor = ((g_cursor / 80U) + 1U) * 80U;
        if (g_cursor >= 80U * 25U) g_cursor = 80U * 24U;
        return;
    }
    if (g_cursor < 80U * 25U) {
        g_vga[g_cursor++] = (u16)(((u16)g_color << 8) | (u8)c);
    }
}

static void vga_print(const char* text) {
    while (text && *text) vga_put_char(*text++);
}

static void vga_set_color(u8 color) {
    g_color = color;
}

static void power_halt(void) {
    for (;;) __asm__ volatile ("cli; hlt");
}

static const u8 g_vga_mode3_regs[] = {
    0x67,
    0x03, 0x00, 0x03, 0x00, 0x07,
    0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
    0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x00,
    0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3,
    0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0x0C, 0x00, 0x0F, 0x08, 0x00
};

static void vga_set_text_mode(void) {
    const u8* regs = g_vga_mode3_regs;
    usize i;
    outw(0x01CEU, 4U);
    outw(0x01CFU, 0U);
    outb(0x3C2U, *regs++);
    for (i = 0U; i < 5U; i++) {
        outb(0x3C4U, (u8)i);
        outb(0x3C5U, *regs++);
    }
    outb(0x3D4U, 0x03U);
    outb(0x3D5U, (u8)(inb(0x3D5U) | 0x80U));
    outb(0x3D4U, 0x11U);
    outb(0x3D5U, (u8)(inb(0x3D5U) & 0x7FU));
    for (i = 0U; i < 25U; i++) {
        outb(0x3D4U, (u8)i);
        outb(0x3D5U, *regs++);
    }
    for (i = 0U; i < 9U; i++) {
        outb(0x3CEU, (u8)i);
        outb(0x3CFU, *regs++);
    }
    for (i = 0U; i < 21U; i++) {
        (void)inb(0x3DAU);
        outb(0x3C0U, (u8)i);
        outb(0x3C0U, *regs++);
    }
    (void)inb(0x3DAU);
    outb(0x3C0U, 0x20U);
}

static void vga_load_text_font(void) {
    volatile u8* plane = (volatile u8*)(usize)0x000A0000U;
    usize glyph;
    usize row;

    /* UEFI GOP does not promise a legacy VGA font. Install the bundled
       public-domain Basic Latin font, doubled vertically for 8x16 cells. */
    outw(0x3C4U, 0x0100U);
    outw(0x3C4U, 0x0402U);
    outw(0x3C4U, 0x0704U);
    outw(0x3C4U, 0x0300U);
    outw(0x3CEU, 0x0204U);
    outw(0x3CEU, 0x0005U);
    outw(0x3CEU, 0x0006U);
    for (glyph = 0U; glyph < 256U; glyph++) {
        for (row = 0U; row < 16U; row++) {
            u8 source = glyph < 128U ? g_font8x8_basic[glyph][row / 2U] : 0U;
            u8 reversed = 0U;
            usize bit;
            for (bit = 0U; bit < 8U; bit++) {
                reversed = (u8)((reversed << 1U) | ((source >> bit) & 1U));
            }
            plane[glyph * 32U + row] = reversed;
        }
        for (row = 16U; row < 32U; row++) {
            plane[glyph * 32U + row] = 0U;
        }
    }
    outw(0x3C4U, 0x0100U);
    outw(0x3C4U, 0x0302U);
    outw(0x3C4U, 0x0304U);
    outw(0x3C4U, 0x0300U);
    outw(0x3CEU, 0x0004U);
    outw(0x3CEU, 0x1005U);
    outw(0x3CEU, 0x0E06U);
}

static void set_idt_gate(usize vector, u32 handler) {
    g_idt[vector].offset_low = (u16)handler;
    g_idt[vector].selector = g_code_selector;
    g_idt[vector].zero = 0U;
    g_idt[vector].flags = 0x8EU;
    g_idt[vector].offset_high = (u16)(handler >> 16);
}

static void install_idt(void) {
    usize i;
    __asm__ volatile ("mov %%cs, %0" : "=r"(g_code_selector));
    for (i = 0U; i < 256U; i++) {
        set_idt_gate(i, (u32)stage1_isr_ptrs[0]);
    }
    for (i = 0U; i < 32U; i++) {
        set_idt_gate(i, (u32)stage1_isr_ptrs[i]);
    }
    g_idt_pointer.limit = (u16)(sizeof(g_idt) - 1U);
    g_idt_pointer.base = (u32)&g_idt[0];
    __asm__ volatile ("lidt %0" : : "m"(g_idt_pointer));
}

static void print_hex(u32 value) {
    static const char hex[] = "0123456789ABCDEF";
    int shift;
    vga_print("0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        vga_put_char(hex[(value >> (u32)shift) & 15U]);
    }
}

void stage1_fault_handler(const struct FaultFrame* frame) {
    u32 cr2;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
    g_color = 0x1FU;
    vga_clear();
    vga_print("SDOS_CPU_EXCEPTION\n\nVector: ");
    print_hex(frame ? frame->vector : 0U);
    vga_print("\nError:  ");
    print_hex(frame ? frame->error_code : 0U);
    vga_print("\nCR2:    ");
    print_hex(cr2);
    vga_print("\nEIP:    ");
    print_hex(frame ? frame->eip : 0U);
    vga_print("\n\nEFI boot stage halted.");
    power_halt();
}

static struct KernelExtApi g_kernel_api = {
    vga_print, vga_put_char, vga_clear, vga_set_color, power_halt,
    0, 0, g_boot_modules, BOOT_MODULE_COUNT, 0, 0U, 0U, 0U, 0U
};

EfiStatus EFIAPI efi_main(EfiHandle image_handle,
                          struct EfiSystemTable* system_table) {
    struct EfiBootServices* bs;
    struct EfiLoadedImage* loaded_image = 0;
    struct EfiSimpleFileSystem* fs = 0;
    struct EfiFile* root = 0;
    struct EfiFile* file = 0;
    u64 load_address = KEXT_ADDRESS;
    u64 app_memory_address = 0U;
    u64 bss_address = KEXT_BSS_ADDRESS;
    usize kext_size = 0U;
    usize map_size;
    usize map_key = 0U;
    usize descriptor_size = 0U;
    u32 descriptor_version = 0U;
    EfiStatus status;
    int retry;

    g_system_table = system_table;
    if (!system_table || !system_table->boot_services) return 1U;
    bs = system_table->boot_services;
    firmware_print("SDOSBootLDR EFI/i686\n");
    status = bs->handle_protocol(image_handle, &g_loaded_image_guid,
                                 (void**)&loaded_image);
    if (EFI_ERROR(status) || !loaded_image) {
        firmware_print("Loaded-image protocol failed.\n");
        return status;
    }
    status = bs->handle_protocol(loaded_image->device_handle,
                                 &g_simple_fs_guid, (void**)&fs);
    if (EFI_ERROR(status) || !fs) {
        firmware_print("FAT filesystem protocol failed.\n");
        return status;
    }
    status = fs->open_volume(fs, &root);
    if (EFI_ERROR(status) || !root) return status;
    status = root->open(root, &file, g_kext_path, 1ULL, 0ULL);
    if (EFI_ERROR(status) || !file) {
        firmware_print("Could not open \\SDOS\\KERNEXT.BIN.\n");
        return status;
    }
    if (!file_fits(file, KEXT_MAX_SIZE, &kext_size)) {
        file->close(file);
        root->close(root);
        firmware_print("KERNEXT.BIN is empty or too large.\n");
        return EFI_LOAD_ERROR;
    }
    status = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
                                (KEXT_RUNTIME_SIZE + 4095U) / 4096U,
                                &load_address);
    if (EFI_ERROR(status) || load_address != KEXT_ADDRESS) {
        firmware_print("Could not reserve the kernel load address.\n");
        return EFI_ERROR(status) ? status : EFI_OUT_OF_RESOURCES;
    }
    /* The kernel zeroes its NOLOAD BSS; keep firmware allocations out of it. */
    status = bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
                                (KEXT_BSS_END - KEXT_BSS_ADDRESS) / 4096U,
                                &bss_address);
    if (EFI_ERROR(status) || bss_address != KEXT_BSS_ADDRESS) {
        firmware_print("Could not reserve the kernel BSS.\n");
        return EFI_ERROR(status) ? status : EFI_OUT_OF_RESOURCES;
    }
    status = bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                                (APP_MEMORY_SIZE + 4095U) / 4096U,
                                &app_memory_address);
    if (EFI_ERROR(status) ||
        app_memory_address > 0xFFFFFFFFULL - APP_MEMORY_SIZE) {
        firmware_print("Could not reserve application memory.\n");
        return EFI_ERROR(status) ? status : EFI_OUT_OF_RESOURCES;
    }
    g_kernel_api.app_memory_base = (u32)app_memory_address;
    g_kernel_api.app_memory_size = APP_MEMORY_SIZE;
    if (!file_read_exact(file, kext_size, (void*)KEXT_ADDRESS)) {
        file->close(file);
        root->close(root);
        firmware_print("KERNEXT.BIN read failed.\n");
        return EFI_LOAD_ERROR;
    }
    file->close(file);
    firmware_print("Loading native boot driver modules...\n");
    load_boot_modules(bs, root);
    root->close(root);
    firmware_print("KERNEXT.BIN loaded; exiting UEFI services.\n");

    status = 1U;
    for (retry = 0; retry < 3; retry++) {
        map_size = sizeof(g_memory_map);
        status = bs->get_memory_map(&map_size, g_memory_map, &map_key,
                                    &descriptor_size, &descriptor_version);
        if (EFI_ERROR(status)) return status;
        status = bs->exit_boot_services(image_handle, map_key);
        if (!EFI_ERROR(status)) break;
    }
    if (EFI_ERROR(status)) return status;
    /* No allocation may happen after the final map; convert it in place. */
    g_kernel_api.memory_map_count = convert_memory_map(map_size,
                                                       descriptor_size);
    if (g_kernel_api.memory_map_count) g_kernel_api.memory_map = g_memory_ranges;

    *(volatile u32*)(usize)0x0f00U=0U;
    vga_set_text_mode();
    vga_load_text_font();
    g_color = 0x07U;
    vga_clear();
    install_idt();
    vga_print("SDOSBootLDR EFI/i686\nJumping to kernel extension...\n");
    ((void (*)(const struct KernelExtApi*))KEXT_ADDRESS)(&g_kernel_api);
    power_halt();
    return EFI_SUCCESS;
}
