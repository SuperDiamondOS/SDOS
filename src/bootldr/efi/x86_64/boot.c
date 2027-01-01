/* BOOTX64.EFI: starts SDOS on computers with a 64-bit UEFI, both the x86_64 and the i686 system.

   Both kernels begin in 32-bit protected mode and expect what the BIOS loader (BOOT2) leaves in
   memory. So this loader reads the same files, builds the same tables in memory of its own, ends
   the firmware's services, and then goes down to 32-bit mode (start.asm), where everything is
   moved to its place. Until then nothing of the firmware is overwritten.

   No pointers in constant data: build.py turns the linked file into a PE image that may run at
   any address, and its relocations are 64 bits wide. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#include "../font8x8_basic.h"

u64 efi_call(void* function, u64 a, u64 b, u64 c, u64 d, u64 e);
u64 cpu_rdmsr(u32 number);
void cpu_wrmsr(u32 number, u64 value);
void cpu_irq_off(void);
u32 pci_read(u32 place);
void pci_write(u32 place, u32 value);
void stub_enter(void* stub);
extern const u8 stub_start[], stub_end[];

#define FAILED(status) ((long long)(status) < 0)
#define AT(base, offset, type) (*(type*)((u8*)(base) + (offset)))

/* Where the kernels look (BOOT2, core/boot/soft_boot.h, core/terminal/boot_video.h). */
#define BIOS_DATA 0x400U                /* 0x40E: segment of the ACPI pointer below */
#define MEMORY_COUNT 0x5F0U
#define MEMORY_MAGIC 0x5F4U
#define MEMORY_MAP 0x600U
#define MEMORY_MAX 32U
#define VIDEO_INFO 0xF00U
#define TEXT_CELLS 0x3000U
#define FONT 0x5000U
#define BOOT_SECTOR 0x7C00U
#define LOW_TABLES 0x10000U             /* LOW_API in start.asm */
#define LOW_MODULES (LOW_TABLES + 0x80U)
#define LOW_GDT (LOW_TABLES + 0x100U)
#define LOW_GDT_POINTER (LOW_TABLES + 0x140U)
#define LOW_PATHS (LOW_TABLES + 0x180U)
#define ACPI_POINTER 0x98000U
#define KERNEL 0x200000U
#define KERNEL_MAX 0x80000U
#define KERNEL_MEMORY_END 0x400000U
#define MODULES 0xA00000U
#define MODULES_STEP 0x40000U
#define MODULES_END 0x1000000U
#define PROGRAMS 0x1000000U
#define PROGRAMS_SIZE 0x900000U
#define RAM_DISK 0x4B534452U             /* KERNEL_MEMORY_RAM_DISK */
#define LOW_END 0x4000000U              /* everything above may hold our own copies */

#define PATH_SIZE 40U
#ifdef SDOS_BOOT_X64
#define MODULE_COUNT 5U
#define ELF_CLASS 2U
#define ELF_MACHINE 62U
static const char module_paths[MODULE_COUNT][PATH_SIZE] = {
    "/SDOS/DRIVERS/USB/XHCI.LIB", "/SDOS/DRIVERS/USB/EHCI.LIB", "/SDOS/DRIVERS/USB/UHCI.LIB",
    "/SDOS/DRIVERS/DISK/AHCI.LIB", "/SDOS/DRIVERS/DISK/NVME.LIB"};
#else
#define MODULE_COUNT 7U
#define ELF_CLASS 1U
#define ELF_MACHINE 3U
static const char module_paths[MODULE_COUNT][PATH_SIZE] = {
    "/SDOS/DRIVERS/USB/USBSTACK.LIB", "/SDOS/DRIVERS/USB/OHCI.LIB",
    "/SDOS/DRIVERS/USB/XHCI.LIB", "/SDOS/DRIVERS/USB/EHCI.LIB", "/SDOS/DRIVERS/USB/UHCI.LIB",
    "/SDOS/DRIVERS/DISK/AHCI.LIB", "/SDOS/DRIVERS/DISK/NVME.LIB"};
#endif

struct Guid { u32 a; u16 b, c; u8 d[8]; };
static const struct Guid loaded_image_guid = {0x5B1B31A1U, 0x9562, 0x11D2, {0x8E, 0x3F, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
static const struct Guid file_system_guid = {0x964E5B22U, 0x6459, 0x11D2, {0x8E, 0x39, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
static const struct Guid file_info_guid = {0x09576E92U, 0x6D3F, 0x11D2, {0x8E, 0x39, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
static const struct Guid device_path_guid = {0x09576E91U, 0x6D3F, 0x11D2, {0x8E, 0x39, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
static const struct Guid block_io_guid = {0x964E5B21U, 0x6459, 0x11D2, {0x8E, 0x39, 0, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
static const struct Guid graphics_guid = {0x9042A9DEU, 0x23DC, 0x4A38, {0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A}};
static const struct Guid acpi2_guid = {0x8868E871U, 0xE4F1, 0x11D3, {0xBC, 0x22, 0, 0x80, 0xC7, 0x3C, 0x88, 0x81}};
static const struct Guid acpi1_guid = {0xEB9D2D30U, 0x2D88, 0x11D3, {0x9A, 0x16, 0, 0x90, 0x27, 0x3F, 0xC1, 0x4D}};

/* Offsets in the firmware's tables (64-bit). */
enum { S_CONSOLE_HANDLE = 56, S_CONSOLE = 64, S_BOOT = 96, S_TABLE_COUNT = 104, S_TABLES = 112 };
enum { B_ALLOCATE_PAGES = 40, B_MEMORY_MAP = 56, B_HANDLE_PROTOCOL = 152, B_LOCATE_PATH = 184, B_EXIT = 232, B_STALL = 248,
       B_WATCHDOG = 256, B_LOCATE_PROTOCOL = 320 };
enum { F_OPEN = 8, F_CLOSE = 16, F_READ = 32, F_INFO = 64 };

struct MemoryRange { u32 base_low, base_high, length_low, length_high, type, attributes; };
struct Move { u32 from, to, bytes; };
struct BootApi {                        /* struct KernelExtApi as 32-bit code sees it */
    u32 print, put_char, clear, set_color, power_shutdown, read, write;
    u32 modules, module_count, memory_map, memory_count, programs, programs_size;
    u32 flags, read_many, write_many, disk_bus, disk_location, hid, device, recovery;
};

static u8* firmware;                    /* the system table */
static u8* boot;                        /* its boot services */
static u8 memory_map[65536] __attribute__((aligned(16)));
static struct MemoryRange ranges[256];
static struct Move moves[32];
static u32 move_count;
static u8* low;                         /* our copy of 0x400-0x1000 */

static void zero(void* to, u64 n) { u8* p = to; while (n--) *p++ = 0; }
static void copy(void* to, const void* from, u64 n) { u8* p = to; const u8* q = from; while (n--) *p++ = *q++; }
static int same(const void* a, const void* b, u32 n) {
    const u8 *p = a, *q = b; while (n--) if (*p++ != *q++) return 0;
    return 1;
}
static void print(const char* text) {
    u16 line[2] = {0, 0}; void* console = AT(firmware, S_CONSOLE, void*);
    if (!console) return;
    for (; *text; text++) {
        if (*text == '\n') { line[0] = '\r'; efi_call(AT(console, 8, void*), (u64)console, (u64)line, 0, 0, 0); }
        line[0] = (u8)*text; efi_call(AT(console, 8, void*), (u64)console, (u64)line, 0, 0, 0);
    }
}
static void print_hex(u64 value) {
    char text[17]; int i = 16; text[16] = 0;
    do { u32 d = (u32)value & 15U; text[--i] = (char)(d < 10U ? '0' + d : 'A' + d - 10U); value >>= 4; } while (value);
    print(text + i);
}
/* Back to the firmware, which goes on with the next boot entry; time to read first. */
static u64 stop(const char* text, const char* more) {
    print("\nSDOS cannot start: "); print(text); print(more); print("\n");
    efi_call(AT(boot, B_STALL, void*), 15000000U, 0, 0, 0, 0);
    return 0x8000000000000001ULL;
}
/* Memory below 4 GiB, and above everything the kernel gets; 0: none. */
static void* allocate(u64 bytes, u32 type) {
    u64 address = 0xFFFFFFFFULL;
    u64 status = efi_call(AT(boot, B_ALLOCATE_PAGES, void*), 1, type, (bytes + 4095U) >> 12, (u64)&address, 0);
    if (FAILED(status) || address < LOW_END) return 0;
    zero((void*)address, (bytes + 4095U) & ~4095ULL);
    return (void*)address;
}
static void move(const void* from, u32 to, u64 bytes) {
    moves[move_count].from = (u32)(u64)from; moves[move_count].to = to; moves[move_count++].bytes = (u32)bytes;
}

/* A whole file in new memory, or 0. */
static void* load(void* root, const char* path, u64 most, u64* size) {
    u16 name[PATH_SIZE + 1]; u64 info[64], bytes = sizeof(info); void *file = 0, *data = 0; u32 n = 0;
    while (path[n] && n < PATH_SIZE) { name[n] = path[n] == '/' ? '\\' : (u8)path[n]; n++; }
    name[n] = 0; *size = 0;
    if (FAILED(efi_call(AT(root, F_OPEN, void*), (u64)root, (u64)&file, (u64)name, 1, 0)) || !file) return 0;
    if (!FAILED(efi_call(AT(file, F_INFO, void*), (u64)file, (u64)&file_info_guid, (u64)&bytes, (u64)info, 0)) &&
        info[1] && info[1] <= most && (data = allocate(info[1], 2)) != 0) {
        bytes = info[1];
        if (FAILED(efi_call(AT(file, F_READ, void*), (u64)file, (u64)&bytes, (u64)data, 0, 0)) || bytes != info[1]) data = 0;
        else *size = bytes;
    }
    efi_call(AT(file, F_CLOSE, void*), (u64)file, 0, 0, 0, 0);
    return data;
}

/* The partition this file came from, as the boot sector at 0x7C00 tells it. */
static void boot_sector(void* device, u8* sector) {
    u8* node = 0;
    sector[510] = 0x55; sector[511] = 0xAA;
    if (FAILED(efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), (u64)device, (u64)&device_path_guid, (u64)&node, 0, 0)) || !node) return;
    for (u32 i = 0; i < 64U && node[0] != 0x7FU; i++) {
        u32 length = node[2] | (u32)node[3] << 8;
        if (length < 4U) return;
        if (node[0] == 4U && node[1] == 1U && length >= 42U) {
            sector[446 + 4] = 0x0C;
            copy(sector + 446 + 8, node + 8, 4); copy(sector + 446 + 12, node + 16, 4);
            if (node[41] == 1U || node[41] == 2U) copy(sector + 440, node + 24, 4);     /* boot_table.h: id */
        }
        node += length;
    }
}

/* ---- CD ---------------------------------------------------------------- */
/* Started from a CD, or from a USB stick that holds the same image: its first sector has the partition
   table. A CD goes into memory as a whole, because SDOS runs from a disk that it can write to. */
static u8* cd;
static u32 cd_size;
static const char* read_cd(void* device, u8* sector) {
    static u8 parent[1024]; u8 *path = 0, *to = parent, *io = 0; void* handle = 0; u32 at = 0, length;
    if (FAILED(efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), (u64)device, (u64)&device_path_guid, (u64)&path, 0, 0)) || !path) return 0;
    for (;; at += length) {
        length = path[at + 2U] | (u32)path[at + 3U] << 8;
        if (path[at] == 0x7FU || length < 4U || at + length + 4U > sizeof(parent)) return 0;
        if (path[at] == 4U && path[at + 1U] == 2U) break;
    }
    copy(parent, path, at); parent[at] = 0x7F; parent[at + 1U] = 0xFF; parent[at + 2U] = 4; parent[at + 3U] = 0;
    if (FAILED(efi_call(AT(boot, B_LOCATE_PATH, void*), (u64)&block_io_guid, (u64)&to, (u64)&handle, 0, 0)) ||
        FAILED(efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), (u64)handle, (u64)&block_io_guid, (u64)&io, 0, 0)) || !io) return "the CD cannot be read.";
    u8* media = AT(io, 8, u8*); u32 id = AT(media, 0, u32), block = AT(media, 12, u32); u8* first = allocate(4096, 2);
    if (!first || (block != 512U && block != 2048U) || FAILED(efi_call(AT(io, 24, void*), (u64)io, id, 0, 2048, (u64)first)) ||
        first[510] != 0x55U || first[511] != 0xAAU || first[450] != 0x0CU) return "the CD cannot be read.";
    copy(sector + 440, first + 440, 22);        /* signature and first partition */
    if (block != 2048U) return 0;
    u32 sectors = (AT(first, 454, u32) + AT(first, 458, u32) + 3U) & ~3U;
    if (sectors >= 0x400000U || (cd = allocate(sectors * 512ULL + 0x200000U, 0)) == 0) return "not enough memory: the whole CD is copied into it.";
    cd = (u8*)(((u64)cd + 0x1FFFFFU) & ~0x1FFFFFULL); cd_size = sectors * 512U;
    print("Reading the CD ");
    for (u32 done = 0, step = (cd_size / 32U + 0x10000U) & ~0xFFFFU; done < cd_size; done += step) {
        u32 n = cd_size - done < step ? cd_size - done : step;
        if (FAILED(efi_call(AT(io, 24, void*), (u64)io, id, done / 2048U, n, (u64)(cd + done)))) return "the CD cannot be read.";
        print(".");
    }
    print(" done\n");
    return 0;
}

/* ---- picture ---------------------------------------------------------- */
static int shift_of(u32 mask) {
    for (u32 i = 0; i <= 24U; i += 8U) if (mask == 0xFFU << i) return (int)i;
    return -1;
}
/* info: u32 version, width, height, format, red, green, blue, reserved, pixels per line */
static int usable(const u32* info, u32 shifts[3]) {
    if (info[1] < 640U || info[1] > 1920U || info[2] < 480U || info[2] > 1080U || info[8] < info[1] || info[8] > 4096U) return 0;
    if (info[3] == 0U) { shifts[0] = 0; shifts[1] = 8; shifts[2] = 16; return 1; }
    if (info[3] == 1U) { shifts[0] = 16; shifts[1] = 8; shifts[2] = 0; return 1; }
    if (info[3] != 2U) return 0;
    for (u32 i = 0; i < 3U; i++) { int s = shift_of(info[4 + i]); if (s < 0) return 0; shifts[i] = (u32)s; }
    return 1;
}
/* The present mode if SDOS can use it, else the largest one it can. */
static const char* picture(u8* video) {
    void* graphics = 0; u32 shifts[3];
    if (AT(firmware, S_CONSOLE_HANDLE, u64))
        efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), AT(firmware, S_CONSOLE_HANDLE, u64), (u64)&graphics_guid, (u64)&graphics, 0, 0);
    if (!graphics) efi_call(AT(boot, B_LOCATE_PROTOCOL, void*), (u64)&graphics_guid, 0, (u64)&graphics, 0, 0);
    if (!graphics) return "the firmware offers no picture (GOP).";
    u8* mode = AT(graphics, 24, u8*);
    if (!usable(AT(mode, 8, const u32*), shifts)) {
        u32 best = 0, pixels = 0;
        for (u32 i = 0; i < AT(mode, 0, u32) && i < 256U; i++) {
            u64 size = 0; u32* info = 0;
            if (FAILED(efi_call(AT(graphics, 0, void*), (u64)graphics, i, (u64)&size, (u64)&info, 0)) || !info || !usable(info, shifts)) continue;
            if (info[1] * info[2] > pixels) { pixels = info[1] * info[2]; best = i; }
        }
        if (!pixels || FAILED(efi_call(AT(graphics, 8, void*), (u64)graphics, best, 0, 0, 0))) return "no picture size between 640 x 480 and 1920 x 1080.";
        mode = AT(graphics, 24, u8*);
    }
    const u32* info = AT(mode, 8, const u32*); u64 address = AT(mode, 24, u64);
    if (!usable(info, shifts)) return "the picture has an unknown form.";
    u64 end = address + (u64)info[8] * 4U * info[2];
    if (address < 0x1000000U || end > 0xFFFFFFFFULL) return "the picture memory is not below 4 GiB.";
    AT(video, 0, u32) = 0x42464453U; AT(video, 4, u32) = (u32)address;
    AT(video, 8, u32) = info[1]; AT(video, 12, u32) = info[2]; AT(video, 16, u32) = info[8] * 4U;
    video[20] = (u8)shifts[0]; video[21] = (u8)shifts[1]; video[22] = (u8)shifts[2]; video[23] = 32;
    AT(video, 24, u32) = 1; AT(video, 28, u32) = FONT; AT(video, 32, u32) = 1;
    return 0;
}
static void font(u8* to) {
    for (u32 c = 0; c < 128U; c++) for (u32 row = 0; row < 16U; row++) {
        u8 bits = g_font8x8_basic[c][row / 2U], turned = 0;
        for (u32 b = 0; b < 8U; b++) turned = (u8)(turned << 1 | (bits >> b & 1U));
        to[c * 32U + row] = turned;
    }
}

/* ---- memory map -------------------------------------------------------- */
static u32 kind(u32 type) {
    if (type >= 1U && type <= 4U) return 1;     /* loader and boot services: free once the kernel runs */
    if (type == 7U) return 1;
    if (type == 9U) return 3;                   /* ACPI tables */
    if (type == 10U) return 4;
    return type == 8U ? 5 : 2;
}
static u64 range_end(const struct MemoryRange* r) {
    return ((u64)r->base_high << 32 | r->base_low) + ((u64)r->length_high << 32 | r->length_low);
}
/* What the kernel takes must be RAM. The firmware's own running parts may be there: SDOS never
   calls them. Returns the address of something else, or 0. */
static u64 in_the_way(u64 size, u64 step) {
    static const u32 parts[][2] = {{0x1000, 0x8FFF}, {LOW_TABLES, 0x10FFF}, {0x80000, 0x8FFFF}, {ACPI_POINTER, ACPI_POINTER + 63U},
        {KERNEL, KERNEL_MEMORY_END - 1U}, {0x800000, 0x809FFF}, {MODULES, PROGRAMS + PROGRAMS_SIZE - 1U}};
    for (u64 at = 0; at + step <= size; at += step) {
        u32 type = AT(memory_map, at, u32); u64 from = AT(memory_map, at + 8U, u64), to = from + (AT(memory_map, at + 24U, u64) << 12);
        if ((type >= 1U && type <= 7U) || type == 10U) continue;
        for (u32 i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
            if (from <= parts[i][1] && to > parts[i][0]) return from > parts[i][0] ? from : parts[i][0];
    }
    return 0;
}
/* As the BIOS gives it (E820), in order. The kernel takes 32 entries: RAM comes first, and then
   the largest pieces. */
static u32 convert(u64 size, u64 step, struct MemoryRange* out) {
    u32 count = 0;
    for (u64 at = 0; at + step <= size; at += step) {
        u64 base = AT(memory_map, at + 8U, u64), length = AT(memory_map, at + 24U, u64) << 12; u32 type = kind(AT(memory_map, at, u32)), i;
        if (!length) continue;
        for (i = count; i && ((u64)ranges[i - 1U].base_high << 32 | ranges[i - 1U].base_low) > base; i--) {}
        if (i && ranges[i - 1U].type == type && range_end(&ranges[i - 1U]) == base) {
            length += (u64)ranges[i - 1U].length_high << 32 | ranges[i - 1U].length_low;
            ranges[i - 1U].length_low = (u32)length; ranges[i - 1U].length_high = (u32)(length >> 32);
            continue;
        }
        if (count == sizeof(ranges) / sizeof(ranges[0])) continue;
        for (u32 k = count; k > i; k--) ranges[k] = ranges[k - 1U];
        ranges[i].base_low = (u32)base; ranges[i].base_high = (u32)(base >> 32);
        ranges[i].length_low = (u32)length; ranges[i].length_high = (u32)(length >> 32);
        ranges[i].type = type; ranges[i].attributes = 1; count++;
    }
    for (u32 i = 1; i < count;) {               /* neighbours that were not in order */
        if (ranges[i].type == ranges[i - 1U].type && range_end(&ranges[i - 1U]) == ((u64)ranges[i].base_high << 32 | ranges[i].base_low)) {
            u64 length = range_end(&ranges[i]) - ((u64)ranges[i - 1U].base_high << 32 | ranges[i - 1U].base_low);
            ranges[i - 1U].length_low = (u32)length; ranges[i - 1U].length_high = (u32)(length >> 32);
            for (u32 k = i + 1U; k < count; k++) ranges[k - 1U] = ranges[k];
            count--;
        } else i++;
    }
    while (count > MEMORY_MAX - (cd ? 1U : 0U)) {                /* without the smallest, other kinds first */
        u32 worst = 0; u64 least = ~0ULL;
        for (u32 i = 0; i < count; i++) {
            u64 length = (u64)ranges[i].length_high << 32 | ranges[i].length_low;
            if (ranges[i].type == 1U) length |= 1ULL << 63;
            if (length < least) { least = length; worst = i; }
        }
        for (u32 k = worst + 1U; k < count; k++) ranges[k - 1U] = ranges[k];
        count--;
    }
    for (u32 i = 0; i < count; i++) out[i] = ranges[i];
    return count;
}

/* ---- devices above 4 GiB ------------------------------------------------ */
/* A 64-bit UEFI may place the registers of a device above 4 GiB. The drivers of SDOS expect them
   below, where a BIOS puts them: give such devices a free place there. Not graphics cards: their
   picture is already below 4 GiB (see picture()). */
struct Used { u32 bus, from, to; };             /* taken, as seen on this bus; to: the last byte */
struct Bridge { u32 parent, bus, from, to; };
static struct Used used[512];
static struct Bridge bridges[64];
static u32 places[256];
static u32 used_count, bridge_count, place_count;

static void take(u32 bus, u32 from, u32 to) {
    if (used_count < sizeof(used) / sizeof(used[0])) used[used_count++] = (struct Used){bus, from, to};
}
static u32 bar_size(u32 place) {                /* decoding is off */
    u32 before = pci_read(place), mask;
    pci_write(place, ~0U); mask = pci_read(place) & ~15U; pci_write(place, before);
    return 0U - mask;
}
static u32 free_place(u32 bus, u32 size, u64 map_size, u64 step) {
    u64 from = 0xFFFFFFFFULL, to = 0xFEBFFFFFULL, at;
    if (!bus) {                                 /* between the other devices: that is what the bus passes on */
        for (u32 i = 0; i < used_count; i++) if (!used[i].bus && used[i].from < from) from = used[i].from;
    } else for (u32 i = 0; i < bridge_count; i++) if (bridges[i].bus == bus) { from = bridges[i].from; to = bridges[i].to; }
    for (at = (from + size - 1U) & ~(u64)(size - 1U); at + size - 1U <= to;) {
        u64 next = 0;
        for (u32 i = 0; i < used_count; i++)
            if (used[i].bus == bus && at <= used[i].to && at + size > used[i].from && used[i].to + 1ULL > next) next = used[i].to + 1ULL;
        for (u64 m = 0; m + step <= map_size; m += step) {
            u64 first = AT(memory_map, m + 8U, u64), end = first + (AT(memory_map, m + 24U, u64) << 12);
            if (AT(memory_map, m, u32) != 11U && at < end && at + size > first && end > next) next = end;
        }
        if (!next) return (u32)at;
        at = (next + size - 1U) & ~(u64)(size - 1U);
    }
    return 0;
}
static void devices_below_4g(u64 map_size, u64 step) {
    int high = 0;
    for (u32 bus = 0; bus < 256U; bus++) for (u32 device = 0; device < 32U; device++) for (u32 function = 0; function < 8U; function++) {
        u32 place = bus << 16 | device << 11 | function << 8;
        if ((pci_read(place) & 0xFFFFU) == 0xFFFFU) { if (!function) break; continue; }
        u32 type = pci_read(place | 0x0C) >> 16 & 255U;
        if ((type & 127U) == 1U) {
            u32 window = pci_read(place | 0x20), from = (window & 0xFFF0U) << 16, to = window | 0xFFFFFU, own = pci_read(place | 0x18) >> 8 & 255U;
            if (from && from <= to) {
                take(bus, from, to);
                if (bridge_count < sizeof(bridges) / sizeof(bridges[0])) bridges[bridge_count++] = (struct Bridge){bus, own, from, to};
            }
            window = pci_read(place | 0x24); from = (window & 0xFFF0U) << 16; to = window | 0xFFFFFU;
            if (from && from <= to && !pci_read(place | 0x28)) take(bus, from, to);
        } else if (!(type & 127U) && place_count < sizeof(places) / sizeof(places[0])) {
            places[place_count++] = place;
            for (u32 i = 0x10; i <= 0x20U; i += 4U) {
                u32 bar = pci_read(place | i);
                if (!(bar & 1U) && (bar & 6U) == 4U) { i += 4U; if (pci_read(place | i) && pci_read(place | 8) >> 24 != 3U) high = 1; }
            }
        }
        if (!function && !(type & 128U)) break;
    }
    if (!high) return;
    for (int move_them = 0; move_them < 2; move_them++) for (u32 n = 0; n < place_count; n++) {
        u32 place = places[n], command = pci_read(place | 4) & 0xFFFFU;
        if (pci_read(place | 8) >> 24 == 6U) continue;
        pci_write(place | 4, command & ~7U);
        for (u32 i = 0x10; i <= 0x24U; i += 4U) {
            u32 bar = pci_read(place | i), at = place | i, size, top = 0, to;
            if (bar & 1U) continue;
            size = bar_size(at);
            if ((bar & 6U) == 4U && i < 0x24U) { i += 4U; top = pci_read(place | i); }
            if (!size) continue;
            if (!move_them) { if (!top && bar & ~15U) take(place >> 16, bar & ~15U, (bar & ~15U) + size - 1U); continue; }
            if (!top || pci_read(place | 8) >> 24 == 3U || (to = free_place(place >> 16, size, map_size, step)) == 0) continue;
            pci_write(place | i, 0); pci_write(at, to | (bar & 15U)); take(place >> 16, to, to + size - 1U);
        }
        pci_write(place | 4, command);
    }
}

/* ---- interrupts --------------------------------------------------------- */
static u8* acpi_root(void) {
    u8 *tables = AT(firmware, S_TABLES, u8*), *found = 0;
    for (u64 i = 0; i < AT(firmware, S_TABLE_COUNT, u64) && i < 256U; i++) {
        if (same(tables + i * 24U, &acpi2_guid, 16)) return AT(tables + i * 24U, 16, u8*);
        if (same(tables + i * 24U, &acpi1_guid, 16)) found = AT(tables + i * 24U, 16, u8*);
    }
    return found;
}
static u8* acpi_table(const u8* root, const char* name) {
    if (!root) return 0;
    int wide = root[15] >= 2U && AT(root, 24, u64);
    u8* list = wide ? AT(root, 24, u8*) : (u8*)(u64)AT(root, 16, u32);
    if (!list) return 0;
    for (u32 at = 36, step = wide ? 8U : 4U; at + step <= AT(list, 4, u32); at += step) {
        u8* table = (u8*)(u64)AT(list, at, u32);
        if (wide) table = (u8*)((u64)table | (u64)AT(list, at + 4U, u32) << 32);
        if (table && same(table, name, 4)) return table;
    }
    return 0;
}
/* SDOS keeps the time with the old timer (PIT) through the old interrupt controller, which is how
   a BIOS leaves the computer. A UEFI may use newer ones: switch those off. */
static void old_interrupts(const u8* root) {
    u8 *madt = acpi_table(root, "APIC"), *hpet = acpi_table(root, "HPET");
    if (madt) for (u32 at = 44; at + 2U <= AT(madt, 4, u32) && madt[at + 1U] >= 2U; at += madt[at + 1U]) {
        if (madt[at] != 1U) continue;
        volatile u32* io = (volatile u32*)(u64)AT(madt, at + 4U, u32);
        io[0] = 1;
        for (u32 i = 0, n = (io[4] >> 16 & 255U) + 1U; i < n; i++) { io[0] = 16U + 2U * i; io[4] = io[4] | 1U << 16; }
    }
    if (hpet && hpet[40] == 0U && AT(hpet, 44, u64)) {
        volatile u32* h = (volatile u32*)AT(hpet, 44, u64);
        for (u32 i = 0, n = (h[0] >> 8 & 31U) + 1U; i < n; i++) h[(0x100U + 0x20U * i) / 4U] &= ~4U;
        h[4] &= ~2U;
    }
    u64 base = cpu_rdmsr(0x1B);
    if (!(base & 1U << 11)) return;
    if (base & 1U << 10) { cpu_wrmsr(0x1B, base & ~0xC00ULL); base &= ~0x400ULL; cpu_wrmsr(0x1B, base); }
    volatile u32* local = (volatile u32*)(base & 0xFFFFF000ULL);
    local[0x320 / 4] = 1U << 16; local[0x380 / 4] = 0;      /* its own timer off */
    local[0xF0 / 4] = 0x1FF; local[0x80 / 4] = 0;
    local[0x350 / 4] = 0x700; local[0x360 / 4] = 0x400;     /* LINT0: the old controller; LINT1: NMI */
    for (u32 i = 0; i < 64U; i++) local[0xB0 / 4] = 0;      /* nothing stays in service */
}

u64 loader_main(void* image, u8* system) {
    void *loaded = 0, *files = 0, *root = 0; const char* problem;
    firmware = system; boot = AT(system, S_BOOT, u8*);
    efi_call(AT(boot, B_WATCHDOG, void*), 0, 0, 0, 0, 0);
    print("SDOS loader for 64-bit UEFI\n");
    if (FAILED(efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), (u64)image, (u64)&loaded_image_guid, (u64)&loaded, 0, 0)) || !loaded)
        return stop("the firmware does not say where it was started from.", "");
    void* device = AT(loaded, 24, void*);
    if (FAILED(efi_call(AT(boot, B_HANDLE_PROTOCOL, void*), (u64)device, (u64)&file_system_guid, (u64)&files, 0, 0)) || !files ||
        FAILED(efi_call(AT(files, 8, void*), (u64)files, (u64)&root, 0, 0, 0)) || !root)
        return stop("the system volume cannot be read.", "");

    u8* stub = allocate(4096, 1);               /* code */
    u8* glyphs = allocate(8192, 2); u8* sector = allocate(4096, 2); u8* cells = allocate(4096, 2);
    u8* tables = allocate(4096, 2); u8* pointer = allocate(4096, 2);
    low = allocate(4096, 2);
    if (!stub || !glyphs || !sector || !cells || !tables || !pointer || !low) return stop("not enough memory.", "");

    u64 size;
    void* kernel = load(root, "/SDOS/KERNEXT.BIN", KERNEL_MAX, &size);
    if (!kernel) return stop("/SDOS/KERNEXT.BIN is missing or damaged.", "");
    move(kernel, KERNEL, size);

    struct BootApi* api = (struct BootApi*)tables;
    u32* modules = (u32*)(tables + (LOW_MODULES - LOW_TABLES)); u32 next = MODULES;
    for (u32 i = 0; i < MODULE_COUNT; i++) {
        u32 path = LOW_PATHS + i * PATH_SIZE; u8* data = load(root, module_paths[i], MODULES_END - next, &size);
        copy(tables + (path - LOW_TABLES), module_paths[i], PATH_SIZE); modules[i * 3U] = path;
        if (!data || size < 52U || AT(data, 0, u32) != 0x464C457FU || data[4] != ELF_CLASS || AT(data, 18, u16) != ELF_MACHINE) {
            print(module_paths[i]); print(": missing or invalid; skipped\n"); continue;
        }
        modules[i * 3U + 1U] = next; modules[i * 3U + 2U] = (u32)size; move(data, next, size);
        next = (next + (u32)size + 4095U) & ~4095U;
        if (next < MODULES + (i + 1U) * MODULES_STEP) next = MODULES + (i + 1U) * MODULES_STEP;
    }

    api->modules = LOW_MODULES; api->module_count = MODULE_COUNT;
    api->programs = PROGRAMS; api->programs_size = PROGRAMS_SIZE;
    AT(tables, LOW_GDT - LOW_TABLES + 8U, u64) = 0x00CF9A000000FFFFULL;
    AT(tables, LOW_GDT - LOW_TABLES + 16U, u64) = 0x00CF92000000FFFFULL;
    AT(tables, LOW_GDT_POINTER - LOW_TABLES, u16) = 23;
    copy(tables + (LOW_GDT_POINTER - LOW_TABLES) + 2, &(u32){LOW_GDT}, 4);
    move(tables, LOW_TABLES, 4096);
    boot_sector(device, sector); move(sector, BOOT_SECTOR, 512);
    if ((problem = read_cd(device, sector)) != 0) return stop(problem, "");
    /* The font of the system has all 256 characters. */
    u8* text_font = load(root, "/SDOS/FONTS/TEXT.FNT", 8192, &size);
    if (text_font && size == 8192U) glyphs = text_font; else font(glyphs);
    move(glyphs, FONT, 8192); move(cells, TEXT_CELLS, 4096);
    u8* acpi = acpi_root();
    if (acpi) {
        copy(pointer, acpi, acpi[15] >= 2U ? 36 : 20); move(pointer, ACPI_POINTER, 64);
        AT(low, 0x40EU - BIOS_DATA, u16) = ACPI_POINTER >> 4;
    }
    move(low, BIOS_DATA, 0x1000U - BIOS_DATA);
    if ((problem = picture(low + (VIDEO_INFO - BIOS_DATA))) != 0) return stop(problem, "");

    u64 map_size, key = 0, step = 0, status = 0, wrong; u32 version = 0;
    for (u32 attempt = 0; attempt < 4U; attempt++) {
        map_size = sizeof(memory_map);
        status = efi_call(AT(boot, B_MEMORY_MAP, void*), (u64)&map_size, (u64)memory_map, (u64)&key, (u64)&step, (u64)&version);
        if (FAILED(status) || step < 40U) return stop("the firmware gives no memory map.", "");
        if (!attempt && (wrong = in_the_way(map_size, step)) != 0) {
            print("\nThe firmware needs the memory at 0x"); print_hex(wrong); print(".\n");
            return stop("SDOS needs that memory too.", "");
        }
        status = efi_call(AT(boot, B_EXIT, void*), (u64)image, key, 0, 0, 0);
        if (!FAILED(status)) break;
    }
    if (FAILED(status)) return stop("the firmware does not end its services.", "");

    /* From here on the computer is ours. */
    cpu_irq_off();
    u32 count = convert(map_size, step, (struct MemoryRange*)(low + (MEMORY_MAP - BIOS_DATA)));
    if (cd) ((struct MemoryRange*)(low + (MEMORY_MAP - BIOS_DATA)))[count++] = (struct MemoryRange){(u32)(u64)cd, 0, cd_size, 0, 2, RAM_DISK};
    AT(low, MEMORY_COUNT - BIOS_DATA, u16) = (u16)count; AT(low, MEMORY_MAGIC - BIOS_DATA, u32) = 0x534D4150U;
    api->memory_map = MEMORY_MAP; api->memory_count = count;
    old_interrupts(acpi);
    devices_below_4g(map_size, step);
    u64 bytes = (u64)(stub_end - stub_start);
    copy(stub, stub_start, bytes); copy(stub + bytes, moves, sizeof(moves[0]) * (move_count + 1U));
    stub_enter(stub);
    return 0;
}
