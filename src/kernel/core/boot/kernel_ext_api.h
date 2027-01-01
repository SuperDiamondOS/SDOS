#ifndef KERNEL_EXT_API_H
#define KERNEL_EXT_API_H

#include "types.h"
#include "user_api.h"

struct KernelBootModule;
struct UsbHidHost;
struct UsbDeviceHost;
struct DiskRecoveryOps;

struct KernelMemoryRange {
    u32 base_low;
    u32 base_high;
    u32 length_low;
    u32 length_high;
    u32 type;
    u32 attributes;
} __attribute__((packed));
/* "attributes" of a reserved range with a disk in it: the loader has copied a CD there, and SDOS runs
   from that. The range is a whole number of sectors long. */
#define KERNEL_MEMORY_RAM_DISK 0x4B534452U     /* "RDSK" */

struct KernelExtApi {
    void (*print)(const char* s);
    void (*put_char)(char c);
    void (*clear)(void);
    void (*set_color)(u8 color);
    void (*power_shutdown)(void);
    int (*disk_read_sector)(u32 lba, void* out_sector);
    int (*disk_write_sector)(u32 lba, const void* in_sector);
    const struct KernelBootModule* boot_modules;
    usize boot_module_count;
    const struct KernelMemoryRange* memory_map;
    usize memory_map_count;
    u32 app_memory_base;
    usize app_memory_size;
    u32 boot_disk_flags;
    int (*disk_read_sectors)(u32 lba, u32 count, void* out);
    int (*disk_write_sectors)(u32 lba, u32 count, const void* in);
    u32 boot_disk_bus;
    u32 boot_disk_location;
    /* Valid only when KERNEL_BOOT_USB_HID is set. Native i686 callbacks only. */
    const struct UsbHidHost* (*usb_hid_host)(void);
    /* Appended boot-only i686 provider; read only with its validity flag. */
    const struct UsbDeviceHost* (*usb_device_host)(void);
    /* Retained native i686 transport only; never read without its flag. */
    const struct DiskRecoveryOps* (*host_disk_recovery)(void);
};

#define KERNEL_BOOT_DISK_USB 0x00000001U
#define KERNEL_BOOT_USB_HID 0x00000002U
#define KERNEL_BOOT_USB_DEVICE_HOST 0x00000004U
#define KERNEL_BOOT_DISK_RECOVERY 0x00000008U

struct KernelBootModule {
    const char* path;
    void* address;
    usize size;
};

typedef void (*kernel_ext_entry_t)(const struct KernelExtApi* api);

#endif
