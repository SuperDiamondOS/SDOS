#include "usbstack.h"

typedef int (*host_probe_t)(void);
typedef int (*host_init_t)(void);
typedef int (*host_read_sector_t)(u32 lba, void* out_sector);
typedef int (*host_write_sector_t)(u32 lba, const void* in_sector);
typedef int (*host_get_status_t)(void);
typedef const char* (*host_get_name_t)(void);
typedef const char* (*host_get_error_stage_t)(void);

struct UsbHostDriver {
    const char* fallback_name;
    struct UsbBootModule module;
};

static host_read_sector_t g_read_sector;
static host_write_sector_t g_write_sector;
static host_get_status_t g_get_status;
static const char* g_controller_name = "none";
static const char* g_error_stage = "not started";
static int g_last_error;
static int g_attempt_result[USB_BOOT_MODULE_COUNT];
static const char* g_attempt_stage[USB_BOOT_MODULE_COUNT];

static void configure_driver(struct UsbHostDriver* driver,
                             const struct UsbBootModules* modules,
                             u8 host_id) {
    if (host_id == USB_HOST_EHCI) {
        driver->fallback_name = "EHCI";
        driver->module = modules->ehci;
    } else if (host_id == USB_HOST_UHCI) {
        driver->fallback_name = "UHCI";
        driver->module = modules->uhci;
    } else if (host_id == USB_HOST_OHCI) {
        driver->fallback_name = "OHCI";
        driver->module = modules->ohci;
    } else {
        driver->fallback_name = "xHCI";
        driver->module = modules->xhci;
    }
}

static u16 read_u16le(const u8* p) {
    return (u16)((u16)p[0] | ((u16)p[1] << 8));
}

static u32 read_u32le(const u8* p) {
    return (u32)p[0] |
           ((u32)p[1] << 8) |
           ((u32)p[2] << 16) |
           ((u32)p[3] << 24);
}

static int strings_equal_n(const char* a, const char* b, usize max_len) {
    usize i;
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

static void* klib_export(const struct UsbBootModule* module, const char* name) {
    u8* base;
    u16 count;
    usize i;

    if (!module || !module->address || module->size < 8U) {
        return 0;
    }
    base = (u8*)module->address;
    if (base[0] != 'K' || base[1] != 'L' ||
        base[2] != 'I' || base[3] != 'B') {
        return 0;
    }
    count = read_u16le(base + 6U);
    if (8U + (usize)count * 32U > module->size) {
        return 0;
    }
    for (i = 0; i < (usize)count; i++) {
        usize entry = 8U + i * 32U;
        u32 code_offset = read_u32le(base + entry + 4U);
        const char* export_name = (const char*)(base + entry + 8U);
        if (strings_equal_n(export_name, name, 24U) &&
            (usize)code_offset < module->size) {
            return base + code_offset;
        }
    }
    return 0;
}

static int try_host(const struct UsbHostDriver* driver, int* detected) {
    host_probe_t probe;
    host_init_t init;
    host_read_sector_t read_sector;
    host_write_sector_t write_sector;
    host_get_status_t get_status;
    host_get_name_t get_name;
    host_get_error_stage_t get_error_stage;
    int result;

    probe = (host_probe_t)klib_export(&driver->module, "host_probe");
    init = (host_init_t)klib_export(&driver->module, "host_init");
    read_sector = (host_read_sector_t)klib_export(
        &driver->module, "host_read_sector");
    write_sector = (host_write_sector_t)klib_export(
        &driver->module, "host_write_sector");
    get_status = (host_get_status_t)klib_export(
        &driver->module, "host_get_status");
    get_name = (host_get_name_t)klib_export(
        &driver->module, "host_get_name");
    get_error_stage = (host_get_error_stage_t)klib_export(
        &driver->module, "host_get_error_stage");

    if (!probe || !init || !read_sector || !write_sector) {
        return -10;
    }
    if (!probe()) {
        return -11;
    }
    *detected = 1;
    g_controller_name = get_name ? get_name() : driver->fallback_name;
    result = init();
    if (result != 0) {
        g_error_stage = get_error_stage ?
                        get_error_stage() : "unspecified host failure";
        return result;
    }

    g_read_sector = read_sector;
    g_write_sector = write_sector;
    g_get_status = get_status;
    g_error_stage = get_error_stage ? get_error_stage() : "ready";
    return 0;
}

int usbstack_init_impl(const struct UsbBootModules* modules) {
    struct UsbHostDriver drivers[USB_BOOT_MODULE_COUNT];
    usize i;
    int detected = 0;
    int first_detected_error = -1;
    const char* first_detected_name = "none";
    const char* first_detected_stage = "not detected";

    g_read_sector = 0;
    g_write_sector = 0;
    g_get_status = 0;
    g_controller_name = "none";
    g_error_stage = "not started";
    g_last_error = -1;
    for (i = 0; i < USB_BOOT_MODULE_COUNT; i++) {
        g_attempt_result[i] = -11;
        g_attempt_stage[i] = "not detected";
    }
    if (!modules) {
        return g_last_error;
    }

    for (i = 0; i < USB_BOOT_MODULE_COUNT; i++) {
        configure_driver(&drivers[i], modules, modules->order[i]);
    }

    for (i = 0; i < USB_BOOT_MODULE_COUNT; i++) {
        int detected_before = detected;
        g_error_stage = "not detected";
        int result = try_host(&drivers[i], &detected);
        g_attempt_result[i] = result;
        if (result == -10) {
            g_attempt_stage[i] = "invalid driver module";
        } else if (result == -11) {
            g_attempt_stage[i] = "not detected";
        } else {
            g_attempt_stage[i] = g_error_stage;
        }
        if (result == 0) {
            g_last_error = 0;
            return 0;
        }
        if (!detected_before && detected) {
            first_detected_error = result;
            first_detected_name = g_controller_name;
            first_detected_stage = g_error_stage;
        }
        if (result != -11) {
            g_last_error = result;
        }
    }

    if (!detected) {
        g_last_error = -20;
        g_controller_name = "none";
        g_error_stage = "no supported PCI USB controller";
    } else {
        g_last_error = first_detected_error;
        g_controller_name = first_detected_name;
        g_error_stage = first_detected_stage;
    }
    return g_last_error;
}

int usbstack_read_sector_impl(u32 lba, void* out_sector) {
    if (!g_read_sector) {
        return 0;
    }
    return g_read_sector(lba, out_sector);
}

int usbstack_write_sector_impl(u32 lba, const void* in_sector) {
    if (!g_write_sector) {
        return 0;
    }
    return g_write_sector(lba, in_sector);
}

int usbstack_get_status_impl(void) {
    if (!g_get_status) {
        return 0;
    }
    return g_get_status();
}

const char* usbstack_get_controller_impl(void) {
    return g_controller_name;
}

int usbstack_get_last_error_impl(void) {
    return g_last_error;
}

const char* usbstack_get_error_stage_impl(void) {
    return g_error_stage;
}

int usbstack_get_attempt_result_impl(u32 index) {
    if (index >= USB_BOOT_MODULE_COUNT) {
        return -100;
    }
    return g_attempt_result[index];
}

const char* usbstack_get_attempt_stage_impl(u32 index) {
    if (index >= USB_BOOT_MODULE_COUNT) {
        return "invalid controller index";
    }
    return g_attempt_stage[index];
}
