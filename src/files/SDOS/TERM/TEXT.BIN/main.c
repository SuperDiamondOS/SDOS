#include "user_api.h"

void app_main(const struct KernelApi* api) {
    int desktop = api->desktop_start && api->desktop_start(DESKTOP_REQUEST_TEXT) == 0;
    if (!api->video_set_mode || (!desktop && api->video_set_mode(VIDEO_MODE_TEXT))) {
        api->print("Could not switch to text mode.\n");
        return;
    }
    api->print(desktop ? "Leaving GUI for text mode...\n" : "Text mode active.\n");
    api->print("Run /SDOS/GUI/CORE/GUI.BIN to return to GUI.\n");
}
