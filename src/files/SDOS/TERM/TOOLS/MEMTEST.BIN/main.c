#include "user_api.h"

#define BOOT_FLAG_PATH "/SDOS/BOOTFLAG"
#define BOOT_FLAG_VALUE "MEMTEST"

void app_main(const struct KernelApi* api) {
    if (!api) {
        return;
    }

    api->clear();
    api->print("MEMTEST.BIN\n");
    api->print("Setting boot flag to MEMTEST...\n");

    if (!api->fs_write_file || api->fs_write_file(BOOT_FLAG_PATH, BOOT_FLAG_VALUE, 7) != 0) {
        api->print("Failed to write /SDOS/BOOT_FLAG\n");
        api->print("Press any key to return.\n");
        (void)api->read_char();
        return;
    }

    api->print("Boot flag written.\n");
    api->print("Rebooting into memory test...\n");

    if (api->power_reboot) {
        api->power_reboot();
    }

    for (;;) {
    }
}
