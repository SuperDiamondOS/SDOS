/* The first program on the medium of the installer: asks which installer to start. */
#include "user_api.h"

#define GRAPHICAL "/SDOS/INSTALLER/GUI.BIN"
#define TEXT "/SDOS/INSTALLER/CLI.BIN"

void app_main(const struct KernelApi* api) {
    int graphical = api->fs_is_file(GRAPHICAL);
    for (;;) {
        api->clear();
        api->print("SDOS INSTALLER\n==============\n\n");
        if (graphical) api->print("  G   Graphical installer\n");
        api->print("  C   Text installer\n  S   Switch off\n\nPress a key: ");
        for (;;) {
            char c = api->read_char();
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            if (c == 'S') { api->power_shutdown(); break; }
            if (c != 'C' && (c != 'G' || !graphical)) continue;
            if (api->run_bin(c == 'G' ? GRAPHICAL : TEXT) < 0) {
                api->print("\nIt could not be started. Press a key: ");
                (void)api->read_char();
            }
            /* The screen is back in text mode when the window manager has ended. */
            for (u32 began = api->uptime_ms(); c == 'G' && api->desktop_start(DESKTOP_STATUS) > 0 && api->uptime_ms() - began < 5000U;) api->thread_wait(0, 0, 20);
            break;
        }
    }
}
