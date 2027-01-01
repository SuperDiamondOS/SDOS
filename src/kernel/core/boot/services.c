#include "modules.h"
#ifndef SDOS_X86_64
#include "../../arch_specific/i686/own_start.h"
#endif
#include "kernel_ext_api.h"
#include "kernel_boot.h"
#include "boot_hw.h"
#include "ata_disk.h"
#include "disk.h"
#include "disk_driver.h"
#include "fat32.h"
#include "kernel_api.h"
#include "net.h"
#include "net_dispatch.h"
#include "driver_manager.h"
#include "paging.h"
#include "task.h"
#include "cpus.h"
#include "textdisp.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#endif
#include "usbstack.h"
#include "usb_input.h"
#include "disk_recovery.h"

#define BOOT_FLAG_PATH "/SDOS/BOOTFLAG"
#define DRIVERS_ETH_DIR "/SDOS/DRIVERS/ETHERNET"
#define DRIVERS_FS_DIR "/SDOS/DRIVERS/FS"
#define DRIVERS_DISPLAY_DIR "/SDOS/DRIVERS/DISPADAP"
#define DRIVERS_GPU_DIR "/SDOS/DRIVERS/GPU"
#define DRIVERS_USB_DIR "/SDOS/DRIVERS/USB"
#define DRIVERS_AUDIO_DIR "/SDOS/DRIVERS/AUDIO"
#define RTL8139_DRIVER_PATH "/SDOS/DRIVERS/ETHERNET/RTL8139.LIB"
#define MEMTEST_PASS_COUNT 3U
#define MEMTEST_SAFE_START_ADDRESS 0x04000000U
#define MEMTEST_ADDRESS_LIMIT 0xFFF00000U
#define MEMTEST_MAX_RANGES 32U
#define MEMTEST_MAX_FAILS 64U

struct MemtestRange {
    u32 start;
    u32 end;
};

struct CallbackDisk {
    int (*read_sector)(u32 lba, void* out_sector);
    int (*write_sector)(u32 lba, const void* in_sector);
    int (*read_many)(u32 lba, u32 count, void* out);
    int (*write_many)(u32 lba, u32 count, const void* in);
};

static struct CallbackDisk g_boot_disk;
static struct CallbackDisk g_usb_stack_disk;
#ifndef SDOS_X86_64
static int (*g_usb_stack_flush)(void);
static int usb_stack_flush(u32 location) {(void)location;return g_usb_stack_flush?g_usb_stack_flush():0;}
#endif
static int g_boot_disk_registered;
static int g_boot_disk_is_usb;
static int g_usb_stack_registered;

static int callback_disk_read(void* context, u32 lba, void* out_sector) {
    struct CallbackDisk* disk = (struct CallbackDisk*)context;
    return disk && disk->read_sector ? disk->read_sector(lba, out_sector) : 0;
}

static int callback_disk_write(void* context, u32 lba,
                               const void* in_sector) {
    struct CallbackDisk* disk = (struct CallbackDisk*)context;
    return disk && disk->write_sector ? disk->write_sector(lba, in_sector) : 0;
}

static int callback_disk_read_many(void* context,u32 lba,u32 count,void* out) {
    struct CallbackDisk* disk=context;
    return disk && disk->read_many ? disk->read_many(lba,count,out) : 0;
}
static int callback_disk_write_many(void* context,u32 lba,u32 count,const void* in) {
    struct CallbackDisk* disk=context;
    return disk && disk->write_many ? disk->write_many(lba,count,in) : 0;
}

static char to_upper_ascii(char c){return c>='a'&&c<='z'?(char)(c-32):c;}

static void print_hex_byte(const struct KernelExtApi* api, u8 value) {
    static const char hex[] = "0123456789ABCDEF";
    char out[3];
    out[0] = hex[(value >> 4) & 0x0F];
    out[1] = hex[value & 0x0F];
    out[2] = 0;
    api->print(out);
}

static u32 read_u32le(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u16 read_u16le(const u8* p) {
    return (u16)p[0] | ((u16)p[1] << 8);
}

static void apply_boot_disk_hint_from_mbr(void) {
    const u8* mbr = (const u8*)(usize)0x7C00U;
    u32 sig;
    u32 lba = 0;
    int i;

    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return;
    }

    sig = read_u32le(mbr + 440);
    for (i = 0; i < 4; i++) {
        const u8* entry = mbr + 446 + i * 16;
        u8 type = entry[4];
        if (type == 0x0B || type == 0x0C) {
            lba = read_u32le(entry + 8);
            if (lba != 0U) {
                break;
            }
        }
    }

    fat32_set_boot_hint(sig, lba);
}

static void print_hex_u32(const struct KernelExtApi* api, u32 value) {
    static const char hex[] = "0123456789ABCDEF";
    int i;
    char out[11];
    out[0] = '0';
    out[1] = 'x';
    for (i = 0; i < 8; i++) {
        int shift = (7 - i) * 4;
        out[2 + i] = hex[(value >> shift) & 0x0F];
    }
    out[10] = 0;
    api->print(out);
}

static void print_u32_dec(const struct KernelExtApi* api, u32 value) {
    char buf[16];
    u32 n = value;
    int i = 0;
    int j;
    if (n == 0) {
        api->put_char('0');
        return;
    }
    while (n > 0 && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (n % 10U));
        n /= 10U;
    }
    for (j = i - 1; j >= 0; j--) {
        api->put_char(buf[j]);
    }
}

static u32 detect_total_memory_bytes(void) {
    u32 ext_kb = (u32)boot_cmos_read(0x30) | ((u32)boot_cmos_read(0x31) << 8);
    u32 ext16_chunks = (u32)boot_cmos_read(0x34) | ((u32)boot_cmos_read(0x35) << 8);
    u32 total;

    if (ext16_chunks != 0U) {
        if (ext16_chunks >=
            (MEMTEST_ADDRESS_LIMIT - 0x01000000U) / 65536U) {
            total = MEMTEST_ADDRESS_LIMIT;
        } else {
            total = 0x01000000U + ext16_chunks * 65536U;
        }
    } else if (ext_kb != 0U) {
        total = 0x00100000U + ext_kb * 1024U;
    } else {
        total = 0x04000000U;
    }

    if (total > MEMTEST_ADDRESS_LIMIT) {
        total = MEMTEST_ADDRESS_LIMIT;
    }
    return total & ~3U;
}

/* Internal boot-only query, not part of the application syscall ABI. */
extern void kernel_api_heap_live_range(u32* base,u32* end);

static usize build_memtest_ranges(const struct KernelExtApi* api,
                                  struct MemtestRange ranges[MEMTEST_MAX_RANGES],
                                  u32* out_total_words,
                                  int* out_high_memory_skipped,
                                  u32* out_high_memory_mib) {
    usize count = 0U;
    u32 total_words = 0U;
    u32 high_memory_mib = 0U;
    int high_memory_skipped = 0;
    usize i;
    u32 heap_start,heap_end;
    kernel_api_heap_live_range(&heap_start,&heap_end);

    if (api && api->memory_map && api->memory_map_count != 0U) {
        for (i = 0U; i < api->memory_map_count && count < MEMTEST_MAX_RANGES; i++) {
            const struct KernelMemoryRange* entry = &api->memory_map[i];
            u32 start;
            u32 end;

            if (entry->type != 1U ||
                (entry->length_low == 0U && entry->length_high == 0U)) {
                continue;
            }
            if (entry->base_high != 0U) {
                high_memory_skipped = 1;
                if (entry->length_high <= 0x000FFFFFU) {
                    high_memory_mib += entry->length_high << 12;
                    high_memory_mib += entry->length_low >> 20;
                }
                continue;
            }

            start = entry->base_low;
            if (start >= MEMTEST_ADDRESS_LIMIT) {
                continue;
            }
            if (entry->length_high != 0U ||
                entry->length_low > MEMTEST_ADDRESS_LIMIT - start) {
                end = MEMTEST_ADDRESS_LIMIT;
                high_memory_skipped = 1;
            } else {
                end = start + entry->length_low;
            }
            if (start < MEMTEST_SAFE_START_ADDRESS) {
                start = MEMTEST_SAFE_START_ADDRESS;
            }
            if (end > MEMTEST_ADDRESS_LIMIT) {
                end = MEMTEST_ADDRESS_LIMIT;
            }
            start = (start + 3U) & ~3U;
            end &= ~3U;
            if (end <= start) {
                continue;
            }

            if(start<heap_end && end>heap_start) {
                if(start<heap_start) {
                    ranges[count].start=start; ranges[count].end=heap_start;
                    total_words+=(heap_start-start)/4U;
                    if(++count==MEMTEST_MAX_RANGES)break;
                }
                start=heap_end;
                if(start>=end)continue;
            }

            ranges[count].start = start;
            ranges[count].end = end;
            total_words += (end - start) / 4U;
            count++;
        }
    }

    if (count == 0U && (!api || !api->memory_map || !api->memory_map_count)) {
        u32 fallback_end = detect_total_memory_bytes();
        if (fallback_end > MEMTEST_SAFE_START_ADDRESS) {
            ranges[0].start = MEMTEST_SAFE_START_ADDRESS;
            ranges[0].end = fallback_end;
            total_words = (fallback_end - MEMTEST_SAFE_START_ADDRESS) / 4U;
            count = 1U;
        }
    }

    *out_total_words = total_words;
    *out_high_memory_skipped = high_memory_skipped;
    *out_high_memory_mib = high_memory_mib;
    return count;
}

static u32 memtest_pattern(u32 pass, u32 address) {
    if (pass == 0U) return 0xAAAAAAAAU;
    if (pass == 1U) return 0x55555555U;
    return address ^ 0xA5A5A5A5U;
}

static void print_memtest_progress(const struct KernelExtApi* api, u32 pass,
                                   u32 pass_percent) {
    u32 total_percent = (pass * 100U + pass_percent) / MEMTEST_PASS_COUNT;
    api->print("Total: ");
    print_u32_dec(api, total_percent);
    api->print("%\nPass ");
    print_u32_dec(api, pass + 1U);
    api->print(" of ");
    print_u32_dec(api, MEMTEST_PASS_COUNT);
    api->print(": ");
    print_u32_dec(api, pass_percent);
    api->print("%\n");
}

static int starts_with_memtest(const u8* data, usize size) {
    static const char key[] = "MEMTEST";
    usize i;
    if (!data || size < 7) {
        return 0;
    }
    for (i = 0; i < 7; i++) {
        if ((char)data[i] != key[i]) {
            return 0;
        }
    }
    return 1;
}

static int driver_file_exists(const char* path) {
    return fat32_is_file(path) == 1;
}

static int driver_name_is_library(const char* name) {
    usize length = 0;

    if (!name) {
        return 0;
    }
    while (name[length]) {
        length++;
    }
    if (length < 4U) {
        return 0;
    }
    return to_upper_ascii(name[length - 4U]) == '.' &&
           to_upper_ascii(name[length - 3U]) == 'L' &&
           to_upper_ascii(name[length - 2U]) == 'I' &&
           to_upper_ascii(name[length - 1U]) == 'B';
}

static void driver_make_path(char* out_path, usize out_size,
                             const char* directory, const char* name) {
    usize i = 0;
    usize j = 0;

    if (!out_path || out_size == 0U) {
        return;
    }
    while (directory && directory[i] && i + 1U < out_size) {
        out_path[i] = directory[i];
        i++;
    }
    if (i + 1U < out_size && (i == 0U || out_path[i - 1U] != '/')) {
        out_path[i++] = '/';
    }
    while (name && name[j] && i + 1U < out_size) {
        out_path[i++] = name[j++];
    }
    out_path[i] = 0;
}

/*
 * Optional driver ABI for modules that are not one of the built-in
 * subsystem adapters. A driver may export driver_api() -> 1, driver_probe()
 * -> non-zero, and driver_init() -> 0. Unknown or incomplete modules are
 * reported and skipped, never allowed to stop the kernel extension.
 */
static void driver_scan_and_load(const struct KernelExtApi* api,
                                 const char* directory) {
    usize index = 0;
    struct FsDirEntry entry;

    api->print("Scanning ");
    api->print(directory);
    api->print(" for driver libraries...\n");

    while (fat32_list_dir(directory, index, &entry) != 0) {
        char path[192];
        int handle;
        int (*driver_api)(void);
        int (*driver_probe)(void);
        int (*driver_init)(void);

        index++;
        if (entry.is_directory || !driver_name_is_library(entry.name)) {
            continue;
        }

        driver_make_path(path, sizeof(path), directory, entry.name);
        handle = kernel_api_lib_open(path);
        if (handle <= 0) {
            api->print("  ");
            api->print(entry.name);
            api->print(" skipped (not a loadable KLIB)\n");
            continue;
        }

        driver_api = (int (*)(void))kernel_api_lib_get_export(handle, "driver_api");
        driver_probe = (int (*)(void))kernel_api_lib_get_export(handle, "driver_probe");
        driver_init = (int (*)(void))kernel_api_lib_get_export(handle, "driver_init");

        api->print("  ");
        api->print(entry.name);
        if (!driver_api || driver_api() != 1) {
            api->print(" loaded (no generic ABI; subsystem manager decides)\n");
        } else if (driver_probe && !driver_probe()) {
            api->print(" present but hardware is unavailable\n");
        } else if (driver_init && driver_init() != 0) {
            api->print(" initialization failed; skipped\n");
        } else {
            api->print(" loaded and initialized\n");
        }
        (void)kernel_api_lib_close(handle);
    }
}

static void driver_list_fs(const struct KernelExtApi* api) {
    usize idx = 0;
    struct FsDirEntry entry;
    int found = 0;

    api->print("FS drivers: ");
    while (fat32_list_dir(DRIVERS_FS_DIR, idx, &entry) != 0) {
        if (!entry.is_directory) {
            if (!found) {
                api->print("\n");
            }
            found = 1;
            api->print("  ");
            api->print(entry.name);
            api->print("\n");
        }
        idx++;
    }
    if (!found) {
        api->print("none\n");
    }
}

static void driver_list_gpu(const struct KernelExtApi* api) {
    usize idx = 0;
    struct FsDirEntry entry;
    int found = 0;

    api->print("GPU drivers: ");
    while (fat32_list_dir(DRIVERS_GPU_DIR, idx, &entry) != 0) {
        if (!entry.is_directory) {
            if (!found) {
                api->print("\n");
            }
            found = 1;
            api->print("  ");
            api->print(entry.name);
            api->print("\n");
        }
        idx++;
    }
    if (!found) {
        api->print("none\n");
    }
}

static void driver_list_display(const struct KernelExtApi* api) {
    usize idx = 0;
    struct FsDirEntry entry;
    int found = 0;

    api->print("Display-adapter drivers: ");
    while (fat32_list_dir(DRIVERS_DISPLAY_DIR, idx, &entry) != 0) {
        if (!entry.is_directory) {
            if (!found) {
                api->print("\n");
            }
            found = 1;
            api->print("  ");
            api->print(entry.name);
            api->print("\n");
        }
        idx++;
    }
    if (!found) {
        api->print("none\n");
    }
}

static void driver_list_usb(const struct KernelExtApi* api) {
    usize idx = 0;
    struct FsDirEntry entry;
    int found = 0;

    api->print("USB drivers: ");
    while (fat32_list_dir(DRIVERS_USB_DIR, idx, &entry) != 0) {
        if (!entry.is_directory) {
            if (!found) {
                api->print("\n");
            }
            found = 1;
            api->print("  ");
            api->print(entry.name);
            api->print("\n");
        }
        idx++;
    }
    if (!found) {
        api->print("none\n");
    }
}

static void driver_list_audio(const struct KernelExtApi* api) {
    usize idx = 0;
    struct FsDirEntry entry;
    int found = 0;
    api->print("Audio drivers: ");
    while (fat32_list_dir(DRIVERS_AUDIO_DIR, idx, &entry) != 0) {
        if (!entry.is_directory) {
            if (!found) api->print("\n");
            found = 1;
            api->print("  ");
            api->print(entry.name);
            api->print("\n");
        }
        idx++;
    }
    if (!found) api->print("none\n");
}

static int strings_equal_n(const char* a, const char* b, usize max_len) {
    usize i;
    if (!a || !b) {
        return 0;
    }
    for (i = 0; i < max_len; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
        if (a[i] == 0) {
            return 1;
        }
    }
    return 1;
}

static void* boot_module_export(const struct KernelBootModule* module,
                                const char* wanted_name) {
    const u8* base;
    u16 count;
    usize i;

    if (!module || !module->address || module->size < 8U) {
        return 0;
    }
    base = (const u8*)module->address;
    if (base[0] != 'K' || base[1] != 'L' ||
        base[2] != 'I' || base[3] != 'B' ||
        read_u16le(base + 4U) != 2U) {
        return 0;
    }
    count = read_u16le(base + 6U);
    if (8U + (usize)count * 32U > module->size) {
        return 0;
    }
    for (i = 0; i < (usize)count; i++) {
        usize entry = 8U + i * 32U;
        u32 offset = read_u32le(base + entry + 4U);
        const char* name = (const char*)(base + entry + 8U);
        if (strings_equal_n(name, wanted_name, 24U) &&
            (usize)offset < module->size) {
            return (void*)(base + offset);
        }
    }
    return 0;
}

#ifndef SDOS_X86_64
extern u8* kernel_api_lib_place(const u8* file,usize length,usize* size);
/* The drivers BOOT2 loaded, each moved to memory of its own. BOOT2 of an older
   image passes drivers linked for their address instead ("KLIB"): used in place. */
static struct KernelBootModule g_boot_drivers[8];
static usize g_boot_driver_count;
static void place_boot_modules(const struct KernelExtApi* api) {
    if(g_boot_driver_count||!api->boot_modules)return;
    for(usize i=0;i<api->boot_module_count&&g_boot_driver_count<8U;i++) {
        struct KernelBootModule m=api->boot_modules[i];
        if(!m.path||!m.address||m.size<52U)continue;
        if(*(const u8*)m.address==0x7fU) {
            usize size=0;m.address=kernel_api_lib_place((const u8*)m.address,m.size,&size);m.size=size;
            if(!m.address){api->print(m.path);api->print(": damaged driver file or not enough memory.\n");continue;}
        }
        g_boot_drivers[g_boot_driver_count++]=m;
    }
}

static const struct KernelBootModule* find_boot_module(
    const struct KernelExtApi* api, const char* path) {
    usize i;
    if (!api || !path) {
        return 0;
    }
    for (i = 0; i < g_boot_driver_count; i++) {
        const struct KernelBootModule* module = &g_boot_drivers[i];
        if (module->path && strings_equal_n(module->path, path, 128U)) {
            return module;
        }
    }
    return 0;
}

static void bind_passed_usb_device_hosts(const struct KernelExtApi* api,int boot_host) {
    if(!api)return;
    /* BOOT2 may retain its own controller, rather than the copied KLIB instance.
       The flag gates the appended field for compatibility with older BOOT2. */
    if(boot_host) {
        if((api->boot_disk_flags&KERNEL_BOOT_USB_DEVICE_HOST)&&api->usb_device_host)
            (void)disk_usb_host_bind(api->usb_device_host());
        /* Copied KLIBs do not own BOOT2's active controller, even on old boots. */
        return;
    }
    for(usize i=0;i<g_boot_driver_count;i++) {
        const struct UsbDeviceHost* (*get)(void)=
            (const struct UsbDeviceHost* (*)(void))boot_module_export(
                &g_boot_drivers[i],"usb_device_host");
        if(get)(void)disk_usb_host_bind(get());
    }
}
#endif

static void initialize_passed_usb_stack(const struct KernelExtApi* api) {
#ifdef SDOS_X86_64
    (void)api;
    if(!g_usb_stack_registered){usb_disks_init64();g_usb_stack_registered=1;}
    return;
#else
    const struct KernelBootModule* stack_module;
    int (*usb_init)(const struct UsbBootModules* modules);
    int (*usb_read_sector)(u32 lba, void* out_sector);
    int (*usb_write_sector)(u32 lba, const void* in_sector);
    struct UsbBootModules modules;
    const struct KernelBootModule* module;
    int result;

    if (g_usb_stack_registered) {
        return;
    }
    if (g_boot_disk_registered && g_boot_disk_is_usb) {
        bind_passed_usb_device_hosts(api,1);
        if((api->boot_disk_flags&KERNEL_BOOT_USB_HID)&&api->usb_hid_host)
            usb_input_bind(api->usb_hid_host(),0);
        api->print("USB stack: BOOT2 USB disk already registered.\n");
        g_usb_stack_registered = 1;
        return;
    }

    place_boot_modules(api);
    stack_module = find_boot_module(api, "/SDOS/DRIVERS/USB/USBSTACK.LIB");
    usb_init = (int (*)(const struct UsbBootModules*))
               boot_module_export(stack_module, "usb_init");
    if (!usb_init) {
        api->print("USB stack module was not passed by BOOT2.\n");
        return;
    }

    modules.xhci.address = 0;
    modules.xhci.size = 0;
    modules.ehci.address = 0;
    modules.ehci.size = 0;
    modules.uhci.address = 0;
    modules.uhci.size = 0;
    modules.ohci.address = 0;
    modules.ohci.size = 0;
    modules.order[0] = USB_HOST_XHCI;
    modules.order[1] = USB_HOST_EHCI;
    modules.order[2] = USB_HOST_UHCI;
    modules.order[3] = USB_HOST_OHCI;

    module = find_boot_module(api, "/SDOS/DRIVERS/USB/XHCI.LIB");
    if (module) {
        modules.xhci.address = module->address;
        modules.xhci.size = module->size;
    }
    module = find_boot_module(api, "/SDOS/DRIVERS/USB/EHCI.LIB");
    if (module) {
        modules.ehci.address = module->address;
        modules.ehci.size = module->size;
    }
    module = find_boot_module(api, "/SDOS/DRIVERS/USB/UHCI.LIB");
    if (module) {
        modules.uhci.address = module->address;
        modules.uhci.size = module->size;
    }
    module = find_boot_module(api, "/SDOS/DRIVERS/USB/OHCI.LIB");
    if (module) {
        modules.ohci.address = module->address;
        modules.ohci.size = module->size;
    }

    api->print("USB stack: initializing passed driver modules...\n");
    result = usb_init(&modules);
    bind_passed_usb_device_hosts(api,0);
    module=find_boot_module(api,"/SDOS/DRIVERS/USB/XHCI.LIB");
    const struct UsbHidHost* (*hid)(void)=
        (const struct UsbHidHost* (*)(void))boot_module_export(module,"usb_hid_host");
    if(hid)usb_input_bind(hid(),result!=0);
    if (result == 0) {
        api->print("USB stack: initialized.\n");
        usb_read_sector = (int (*)(u32, void*))
                          boot_module_export(stack_module, "usb_read_sector");
        usb_write_sector = (int (*)(u32, const void*))
                           boot_module_export(stack_module, "usb_write_sector");
        /* When xHCI found the disk, talk to it directly, as the 64-bit kernel
           does: multi-sector transfers, flush barriers and reconnect recovery.
           The USB stack's generic entry points move one sector at a time. */
        const struct KernelBootModule* xhci=find_boot_module(api,"/SDOS/DRIVERS/USB/XHCI.LIB");
        int (*xhci_status)(void)=(int (*)(void))boot_module_export(xhci,"host_get_status");
        const struct DiskRecoveryOps* (*recovery)(void)=0;
        g_usb_stack_disk.read_many=0;g_usb_stack_disk.write_many=0;g_usb_stack_flush=0;
        if(xhci_status&&xhci_status()==2 /* USB_HOST_STATUS_MASS_STORAGE */) {
            int (*r)(u32,void*)=(int (*)(u32,void*))boot_module_export(xhci,"host_read_sector");
            int (*w)(u32,const void*)=(int (*)(u32,const void*))boot_module_export(xhci,"host_write_sector");
            if(r&&w){usb_read_sector=r;usb_write_sector=w;}
            g_usb_stack_disk.read_many=(int (*)(u32,u32,void*))boot_module_export(xhci,"host_read_sectors");
            g_usb_stack_disk.write_many=(int (*)(u32,u32,const void*))boot_module_export(xhci,"host_write_sectors");
            g_usb_stack_flush=(int (*)(void))boot_module_export(xhci,"host_flush");
            recovery=(const struct DiskRecoveryOps* (*)(void))boot_module_export(xhci,"host_disk_recovery");
        }
        if (usb_read_sector && usb_write_sector) {
            g_usb_stack_disk.read_sector = usb_read_sector;
            g_usb_stack_disk.write_sector = usb_write_sector;
            u32 disk_id=disk_register("USB-STACK", callback_disk_read,
                                     callback_disk_write,&g_usb_stack_disk);
            if (disk_id == DISK_ID_INVALID) {
                api->print("USB stack: disk registry is full.\n");
                return;
            }
            disk_set_identity(disk_id,DISK_BUS_USB,0);
            if(g_usb_stack_disk.read_many&&g_usb_stack_disk.write_many)
                (void)disk_set_bulk(disk_id,callback_disk_read_many,callback_disk_write_many);
            if(g_usb_stack_flush)(void)disk_set_flush(disk_id,usb_stack_flush);
            if(!recovery||!disk_set_recovery(disk_id,recovery()))
                api->print("USB stack: reconnect unsupported; removal remains blocked.\n");
            g_usb_stack_registered = 1;
            fat32_reset();
            if (!fat32_init()) {
                api->print("USB stack: FAT32 remount failed.\n");
            }
        }
    } else {
        api->print("USB stack: no usable controller.\n");
    }
#endif
}

static void driver_try_init_gpu(const struct KernelExtApi* api) {
    usize count;
    usize i;
    struct GpuInfo info;

    kernel_api_gpu_refresh();
    count = kernel_api_gpu_get_count();
    if (count == 0) {
        api->print("GPU acceleration: no drivers available.\n");
        return;
    }

    api->print("GPU acceleration:\n");
    for (i = 0; i < count; i++) {
        if (kernel_api_gpu_get_info(i, &info) != 0) {
            continue;
        }
        api->print("  ");
        api->print(info.name);
        if (info.active) {
            api->print(" [active]");
        }
        if (info.is_builtin) {
            api->print(" [builtin]");
        }
        api->print(" -> ");
        api->print(info.driver_path);
        api->print("\n");
    }
}

static void driver_try_init_audio(const struct KernelExtApi* api) {
    usize count;
    usize i;
    struct AudioInfo info;
    kernel_api_audio_refresh();
    count = kernel_api_audio_get_count();
    if (count == 0U) {
        api->print("Audio: no loadable drivers.\n");
        return;
    }
    api->print("Audio devices:\n");
    for (i = 0U; i < count; i++) {
        if (kernel_api_audio_get_info(i, &info) != 0) continue;
        api->print("  ");
        api->print(info.name);
        if (info.active) api->print(" [active]");
        if (!info.available) api->print(" [unavailable]");
        api->print(" -> ");
        api->print(info.driver_path);
        api->print("\n");
    }
}

static void driver_try_init_display(const struct KernelExtApi* api) {
    usize count;
    usize i;
    struct DisplayAdapterInfo info;

    kernel_api_display_refresh();
    count = kernel_api_display_get_count();
    if (count == 0U) {
        api->print("Display adapters: no drivers available.\n");
        return;
    }

    api->print("Display adapters:\n");
    for (i = 0U; i < count; i++) {
        if (kernel_api_display_get_info(i, &info) != 0) {
            continue;
        }
        api->print("  ");
        api->print(info.name);
        if (info.active) {
            api->print(" [active]");
        }
        if (!info.available) {
            api->print(" [unavailable]");
        }
        if (info.is_builtin) {
            api->print(" [builtin]");
        }
        api->print(" -> ");
        api->print(info.driver_path);
        api->print("\n");
    }
}

static int driver_try_ethernet_file(const struct KernelExtApi* api,const char* path) {
    int handle;
    struct NetDriverApi driver;
    struct NetUdpDriverApi udp={.version=1,.size=sizeof(udp)};
    const struct NetTcpDriverApi* (*get_tcp)(void);
    const struct NetRouteApi* (*get_route)(void);
    const struct NetPortDriverApi* (*get_port)(void);
    handle = kernel_api_lib_open(path);
    if (handle <= 0) {
        api->print(path); api->print(": ");
        api->print("driver could not be loaded as a KLIB binary.\n");
        return 0;
    }

    driver.init = (void (*)(void))kernel_api_lib_get_export(handle, "net_init");
    driver.poll = (void (*)(void))kernel_api_lib_get_export(handle, "net_poll");
    driver.is_ready = (int (*)(void))kernel_api_lib_get_export(handle, "net_is_ready");
    driver.get_mac = (void (*)(u8[6]))kernel_api_lib_get_export(handle, "net_get_mac");
    driver.get_rx_count = (u32 (*)(void))kernel_api_lib_get_export(handle, "net_get_rx_count");
    driver.get_tx_count = (u32 (*)(void))kernel_api_lib_get_export(handle, "net_get_tx_count");
    driver.send_test_frame = (int (*)(void))kernel_api_lib_get_export(handle, "net_send_test_frame");
    driver.resolve_host = (int (*)(const char*, u8[4]))kernel_api_lib_get_export(handle, "net_resolve_host");
    driver.ping_host = (int (*)(const char*, u32, u32*, u8[4], u8*))kernel_api_lib_get_export(handle, "net_ping_host");
    driver.get_debug = (int (*)(struct NetDebugInfo*))kernel_api_lib_get_export(handle, "net_get_debug");
    driver.http_get = (int (*)(const char*, char*, usize, usize*))kernel_api_lib_get_export(handle, "net_http_get");
    driver.tcp_connect = (int (*)(const char*, u16, u32))kernel_api_lib_get_export(handle, "net_tcp_connect");
    driver.tcp_send = (int (*)(const void*, usize))kernel_api_lib_get_export(handle, "net_tcp_send");
    driver.tcp_recv = (int (*)(void*, usize, usize*, u32))kernel_api_lib_get_export(handle, "net_tcp_recv");
    driver.tcp_close = (int (*)(void))kernel_api_lib_get_export(handle, "net_tcp_close");
    udp.udp_open = (int (*)(u16*))kernel_api_lib_get_export(handle, "net_udp_open");
    udp.udp_send = (int (*)(int,const u8*,u16,const void*,usize))kernel_api_lib_get_export(handle, "net_udp_send");
    udp.udp_recv = (int (*)(int,void*,usize,usize*,u8*,u16*,u32))kernel_api_lib_get_export(handle, "net_udp_recv");
    udp.udp_close = (int (*)(int))kernel_api_lib_get_export(handle, "net_udp_close");
    get_tcp = (const struct NetTcpDriverApi* (*)(void))kernel_api_lib_get_export(handle, "net_tcp_api");
    get_route = (const struct NetRouteApi* (*)(void))kernel_api_lib_get_export(handle, "net_route_api");
    get_port = (const struct NetPortDriverApi* (*)(void))kernel_api_lib_get_export(handle, "net_port_api");

    if (!driver.init || !driver.poll || !driver.is_ready ||
        !driver.get_mac || !driver.get_rx_count || !driver.get_tx_count ||
        !driver.send_test_frame || !driver.resolve_host ||
        !driver.ping_host || !driver.get_debug || !driver.http_get ||
        !driver.tcp_connect || !driver.tcp_send || !driver.tcp_recv ||
        !driver.tcp_close) {
        api->print("driver exports are incomplete.\n");
        (void)kernel_api_lib_close(handle);
        return 0;
    }
    api->print(path); api->print(": probing...\n");
    int port_id=net_port_register(path,&driver,&udp,get_tcp?get_tcp():0,
        get_route?get_route():0,get_port?get_port():0);
    if (port_id > 0) {
        u8 mac[6];
        u8 i;
        struct NetDebugInfo debug;
        driver.get_mac(mac);
        api->print("NET port "); print_u32_dec(api,(u32)port_id); api->print(": ");
        if(driver.get_debug(&debug)==0) api->print(debug.driver);
        api->print(" ready, MAC ");
        for (i = 0; i < 6; i++) {
            if (i != 0) {
                api->put_char(':');
            }
            print_hex_byte(api, mac[i]);
        }
        api->print((u32)port_id==net_ports_wan()?" [WAN]\n":" [disabled]\n");
        return 1;
    } else {
        api->print("  No independent usable port (absent, duplicate singleton, or unsupported ABI).\n");
        struct NetDebugInfo debug={0};(void)driver.get_debug(&debug);debug.device_status[sizeof(debug.device_status)-1]=0;
        if(debug.device_status[0]){api->print("  ");api->print(debug.driver);api->print(": ");api->print(debug.device_status);api->print("\n");net_probe_failed(&debug);}
        /* A failed hardware probe can leave DMA live. Do not unload memory
           still owned by a ready adapter; duplicates share boot-owned code. */
        if (!driver.is_ready()) (void)kernel_api_lib_close(handle);
    }
    return 0;
}

static void driver_try_init_ethernet(const struct KernelExtApi* api) {
    struct FsDirEntry entry;
    usize index=0;
    char path[256];
    net_bind_driver(0);
    api->print("ETH driver scan:\n");
    while(fat32_list_dir(DRIVERS_ETH_DIR,index++,&entry)) {
        if(entry.is_directory) continue;
        usize n=0,j=0;
        const char* prefix=DRIVERS_ETH_DIR "/";
        while(prefix[n] && n+1<sizeof(path)) { path[n]=prefix[n]; n++; }
        while(entry.name[j] && n+1<sizeof(path)) path[n++]=entry.name[j++];
        path[n]=0;
        (void)driver_try_ethernet_file(api,path);
    }
    if (!net_ports_count()) api->print("NET: no supported Ethernet adapter found.\n");
    else api->print("Additional Ethernet ports remain disabled until explicitly selected.\n");
}

static int run_boot_memtest(const struct KernelExtApi* api) {
    struct MemtestRange ranges[MEMTEST_MAX_RANGES];
    usize range_count;
    u32 total_words = 0U;
    u32 pass_operations;
    u32 pass;
    u32 i;
    u32 failed[MEMTEST_MAX_FAILS];
    u32 stored_fail_count = 0U;
    u32 total_fail_count = 0U;
    u32 high_memory_mib = 0U;
    int high_memory_skipped = 0;
    usize range_index;

    range_count = build_memtest_ranges(api, ranges, &total_words,
                                       &high_memory_skipped,
                                       &high_memory_mib);
    api->print("BIOS E820 entries: ");
    print_u32_dec(api, api && api->memory_map ? (u32)api->memory_map_count : 0U);
    api->print("\nUsable test ranges: ");
    print_u32_dec(api, (u32)range_count);
    api->print("\nTestable memory: ");
    print_u32_dec(api, total_words >> 18);
    api->print(" MiB\n");
    api->print("Protected low memory: first 64 MiB (running SDOS and MEMTEST)\n");
    if (high_memory_skipped) {
        api->print("Usable RAM above 4 GiB: ");
        print_u32_dec(api, high_memory_mib);
        api->print(" MiB (requires PAE or a 64-bit kernel)\n");
    }
    if (range_count == 0U || total_words == 0U) {
        api->print("No safe memory range is available above reserved kernel RAM.\n");
        return 0;
    }
    for (range_index = 0U; range_index < range_count; range_index++) {
        api->print("  ");
        print_hex_u32(api, ranges[range_index].start);
        api->print(" .. ");
        print_hex_u32(api, ranges[range_index].end);
        api->print("\n");
    }

    pass_operations = total_words * 2U;

    for (pass = 0; pass < MEMTEST_PASS_COUNT; pass++) {
        u32 completed_operations = 0U;
        u32 next_percent = 10U;
        u32 progress_quantum = (pass_operations + 99U) / 100U;

        for (range_index = 0U; range_index < range_count; range_index++) {
            volatile u32* mem =
                (volatile u32*)(usize)ranges[range_index].start;
            u32 word_count =
                (ranges[range_index].end - ranges[range_index].start) / 4U;
            for (i = 0U; i < word_count; i++) {
                u32 address = ranges[range_index].start + i * 4U;
                mem[i] = memtest_pattern(pass, address);
                completed_operations++;
                if (next_percent < 100U &&
                    completed_operations >= progress_quantum * next_percent) {
                    print_memtest_progress(api, pass, next_percent);
                    next_percent += 10U;
                }
            }
        }

        for (range_index = 0U; range_index < range_count; range_index++) {
            volatile u32* mem =
                (volatile u32*)(usize)ranges[range_index].start;
            u32 word_count =
                (ranges[range_index].end - ranges[range_index].start) / 4U;
            for (i = 0U; i < word_count; i++) {
                u32 address = ranges[range_index].start + i * 4U;
                u32 got = mem[i];
                u32 expected = memtest_pattern(pass, address);
                if (got != expected) {
                    total_fail_count++;
                    if (stored_fail_count < MEMTEST_MAX_FAILS) {
                        failed[stored_fail_count++] = address;
                    }
                }
                completed_operations++;
                if (next_percent < 100U &&
                    completed_operations >= progress_quantum * next_percent) {
                    print_memtest_progress(api, pass, next_percent);
                    next_percent += 10U;
                }
            }
        }
        print_memtest_progress(api, pass, 100U);
    }

    api->print("Affected memory addresses:");
    if (total_fail_count == 0U) {
        api->print(" none\n");
        return 1;
    }
    api->print("\n");
    for (i = 0; i < stored_fail_count; i++) {
        print_hex_u32(api, failed[i]);
        api->print("\n");
    }
    if (total_fail_count > stored_fail_count) {
        api->print("Additional failures not shown: ");
        print_u32_dec(api, total_fail_count - stored_fail_count);
        api->print("\n");
    }
    return 0;
}

/* SDOS was started from a SATA or NVMe disk: their drivers are files on that disk, so the loader
   has brought them along. Not needed, and not touched, if USB or IDE has the disk. */
static int boot_files_open;
#ifndef SDOS_X86_64
static const struct KernelExtApi* boot_files_api;
#endif
const u8* kernel_boot_file(const char* path,usize* size) {
    if(!boot_files_open)return 0;
#ifdef SDOS_X86_64
    struct Module32 {u32 path,address,size;};
    const u32 api=*(const volatile u32*)0x7400;     /* the table of the 32-bit loader, see usb.c */
    if(api<0x10000U||api>0xFFF00U)return 0;
    const u32 list=*(const u32*)(usize)(api+28U),count=*(const u32*)(usize)(api+32U);
    if(list<0x10000U||count>8U||list>0x100000U-8U*sizeof(struct Module32))return 0;
    const struct Module32* modules=(const struct Module32*)(usize)list;
#else
    const struct KernelBootModule* modules=boot_files_api->boot_modules;
    const u32 count=modules?(u32)boot_files_api->boot_module_count:0;
#endif
    for(u32 i=0;i<count;i++) {
        if(!modules[i].path||!modules[i].address||modules[i].size<52U||
           !strings_equal_n((const char*)(usize)modules[i].path,path,128U))continue;
        *size=modules[i].size;return (const u8*)(usize)modules[i].address;
    }
    return 0;
}
static int boot_disk_found(void) {
    static u8 sector[512];const u8* mbr=(const u8*)(usize)0x7C00U;
    if(mbr[510]!=0x55||mbr[511]!=0xAA)return 1;
    for(usize i=0;i<disk_get_count();i++)
        if(disk_read_sector(disk_get_id(i),0,sector)&&sector[510]==0x55&&sector[511]==0xAA&&
           read_u32le(sector+440)==read_u32le(mbr+440))return 1;
    return 0;
}
static void find_boot_disk(const struct KernelExtApi* api) {
    static const char* const drivers[]={"/SDOS/DRIVERS/DISK/AHCI.LIB","/SDOS/DRIVERS/DISK/NVME.LIB"};
#ifndef SDOS_X86_64
    boot_files_api=api;
#endif
    for(u32 i=0;i<2U&&!boot_disk_found();i++) {
        boot_files_open=1;disk_drivers_boot(drivers[i],api->print);boot_files_open=0;
        fat32_reset();                  /* look at the disks again */
    }
}

/* SDOS was started from a CD: the loader has copied it into memory. So SDOS can write to its volumes,
   and needs no driver for the CD drive. */
static int ram_disk_piece(void* base,u32 lba,u32 count,void* data,int write) {
    u32* disk=(u32*)((u8*)base+(usize)lba*512U);u32* other=data;
    for(u32 n=count*128U;n;n--){if(write)*disk++=*other++;else *other++=*disk++;}
    return 1;
}
static int ram_disk_read(void* c,u32 lba,void* out){return ram_disk_piece(c,lba,1,out,0);}
static int ram_disk_write(void* c,u32 lba,const void* in){return ram_disk_piece(c,lba,1,(void*)(usize)in,1);}
static int ram_disk_read_many(void* c,u32 lba,u32 n,void* out){return ram_disk_piece(c,lba,n,out,0);}
static int ram_disk_write_many(void* c,u32 lba,u32 n,const void* in){return ram_disk_piece(c,lba,n,(void*)(usize)in,1);}
static void ram_disk_register(const struct KernelExtApi* api) {
    for(usize i=0;api->memory_map&&i<api->memory_map_count;i++) {
        const struct KernelMemoryRange* r=&api->memory_map[i];
        if(r->type==1U||r->attributes!=KERNEL_MEMORY_RAM_DISK||r->base_high||r->length_high)continue;
        u32 id=disk_register("RAM-DISK",ram_disk_read,ram_disk_write,(void*)(usize)r->base_low);
        if(id==DISK_ID_INVALID)return;
        (void)disk_set_bulk(id,ram_disk_read_many,ram_disk_write_many);
        const struct DiskMedia media={STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,STORAGE_CAPACITY_KNOWN,512,r->length_low/512U};
        (void)disk_set_media(id,&media);
        api->print("The CD is in memory.\n");
        return;
    }
}

static int prepare_x86(void* context) {
    const struct KernelExtApi* api=context;
    api->print("Kernel EXT loaded.\n");
    if (api->app_memory_base != 0U &&
        !paging_set_app_memory(api->app_memory_base, api->app_memory_size)) {
        api->print("Invalid application memory reservation.\n");
        api->power_shutdown();
    }
    paging_init();
    kernel_api_configure_heap(api);
    api->print("Paging initialized.\n");
    disk_reset();
    g_boot_disk_registered = 0;
    g_boot_disk_is_usb = 0;
    g_usb_stack_registered = 0;
    if (api->disk_read_sector) {
        g_boot_disk.read_sector = api->disk_read_sector;
        g_boot_disk.write_sector = api->disk_write_sector;
        g_boot_disk.read_many = api->disk_read_sectors;
        g_boot_disk.write_many = api->disk_write_sectors;
        if (disk_register("BOOT-DISK", callback_disk_read,
                          callback_disk_write,
                          &g_boot_disk) != DISK_ID_INVALID) {
            g_boot_disk_registered = 1;
            (void)disk_set_bulk(0U,
                g_boot_disk.read_many ? callback_disk_read_many : 0,
                g_boot_disk.write_many ? callback_disk_write_many : 0);
            g_boot_disk_is_usb =
                (api->boot_disk_flags & KERNEL_BOOT_DISK_USB) != 0U;
            disk_set_identity(0U,g_boot_disk_is_usb?DISK_BUS_USB:api->boot_disk_bus,
                              api->boot_disk_location);
            if(g_boot_disk_is_usb) {
                if((api->boot_disk_flags&KERNEL_BOOT_DISK_RECOVERY)&&api->host_disk_recovery) {
                    if(!disk_set_recovery(0U,api->host_disk_recovery()))
                        api->print("USB boot recovery provider rejected; reconnect remains blocked.\n");
                } else api->print("USB boot reconnect unsupported by this host; removal remains blocked.\n");
            }
            api->print("Disk 0: inherited BOOT2 boot storage.\n");
        }
    }
    ram_disk_register(api);
    /* Before any mount: the USB stack below remounts FAT32 once its disk is up,
       and must already prefer the volume this machine booted from. */
    apply_boot_disk_hint_from_mbr();
    (void)ata_disk_register_all();
    initialize_passed_usb_stack(api);
    find_boot_disk(api);

    return 0;
}
static void ready_x86(void* context) {
    const struct KernelExtApi* api=context;
    u8 boot_flag_data[32];usize boot_flag_size=0;
    /* Before their drivers. Without them SDOS runs on, but has no network or no sound. */
    (void)kernel_module_load("NET",api->print);
    (void)kernel_module_load("AUDIO",api->print);
    kernel_api_fonts_init();
    textdisp_refresh();
    api->print("TEXTDISP drivers initialized.\n");


    api->print("Driver manager: /SDOS/DRIVERS\n");
    if (api->boot_modules && api->boot_module_count != 0U) {
        api->print("BOOT2 passed boot driver modules: ");
        print_u32_dec(api, (u32)api->boot_module_count);
        api->print("\n");
    }
    driver_list_fs(api);
    driver_list_display(api);
    driver_list_gpu(api);
    driver_list_usb(api);
    driver_list_audio(api);
    driver_scan_and_load(api, DRIVERS_FS_DIR);
    driver_scan_and_load(api, DRIVERS_DISPLAY_DIR);
    driver_scan_and_load(api, DRIVERS_GPU_DIR);
    driver_scan_and_load(api, DRIVERS_USB_DIR);
    driver_scan_and_load(api, DRIVERS_ETH_DIR);
    initialize_passed_usb_stack(api);
    driver_try_init_display(api);
    driver_try_init_gpu(api);
    driver_try_init_ethernet(api);
    driver_apply_disabled();
    driver_try_init_audio(api);
    disk_drivers_load(api->print);

    if (fat32_read_file(BOOT_FLAG_PATH, boot_flag_data, sizeof(boot_flag_data), &boot_flag_size) == 0 &&
        starts_with_memtest(boot_flag_data, boot_flag_size)) {
        api->print("BOOT_FLAG=MEMTEST detected.\n");
        (void)fat32_delete_file(BOOT_FLAG_PATH);
        (void)run_boot_memtest(api);
        api->print("Press enter to reboot\n");
        boot_reboot_after_enter(api);
    }

    (void)kernel_api_hibernation_restore();

}
static void schedule_x86(void* context) {
    const struct KernelExtApi* api=context;
    task_preemption_start();
    api->print("Scheduler: preemptive, 100 Hz; kernel critical sections protected.\n");
#ifdef SDOS_X86_64
    api->print("Processors: ");print_u32_dec(api,(u32)cpus_count());
    if(cpus_problem()){api->print(" (");api->print(cpus_problem());api->print(")");}
    api->print("\n");
#endif
}
static void failed_x86(void* context){
    const struct KernelExtApi* api=context;
    api->print("Startup or recovery stopped. Shutting down.\n");
    api->power_shutdown();
}
void kext_main(const struct KernelExtApi* api) {
#ifndef SDOS_X86_64
    api=own_start(api);
#endif
    const struct KernelBootOps ops={prepare_x86,ready_x86,schedule_x86,
        kernel_api_run_bin_with_args,failed_x86,api->print,0};
    kernel_boot((void*)api,&ops);
}
