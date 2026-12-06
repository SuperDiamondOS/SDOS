#ifndef SDOS_RPI1_BOOT_H
#define SDOS_RPI1_BOOT_H
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define RPI_BOOT_MAGIC 0x53445049U
#define RPI_PERIPHERALS 0x20000000U
#define RPI_KERNEL_MIN 0x00100000U
#define RPI_KERNEL_MAX 0x1f000000U
#define RPI_MAX_SEGMENTS 16

/* Physical addresses, caches/MMU off. Entry receives this pointer in r0,
   original firmware machine ID in r1 and DTB/ATAG address in r2. */
struct RpiBootInfo {
    u32 magic, version, size, machine, firmware_args;
    u32 ram_base, ram_size, board_revision, peripherals;
    u32 framebuffer, width, height, pitch, depth, pixel_order;
    u32 payload, payload_size, loader_end, font;
};
struct RpiSegment {u32 source, destination, file_size, memory_size;};
struct RpiElf {
    u32 entry, count;
    struct RpiSegment segments[RPI_MAX_SEGMENTS];
};
int rpi_payload(const u8* args,u32 size,u32* start,u32* length);
const char* rpi_elf_validate(const u8* data,u32 size,const struct RpiBootInfo* boot,struct RpiElf* elf);
void rpi_console_init(struct RpiBootInfo* boot);
void rpi_print(const char* text);
void rpi_hex(u32 value);
void rpi_halt(void) __attribute__((noreturn));
void rpi_enter(u32 entry, const struct RpiBootInfo* boot, u32 machine,u32 args);
#endif
