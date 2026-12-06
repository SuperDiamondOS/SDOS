#ifndef SDOS_GUI_TEXT_BRIDGE_H
#define SDOS_GUI_TEXT_BRIDGE_H

#include "user_api.h"

static int bridge_pid_alive(const struct KernelApi* api, int pid) {
    usize idx = 0;
    struct ProcessInfo info;
    if (!api->proc_list) {
        return 0;
    }
    while (api->proc_list(idx, &info)) {
        if (info.pid == pid) {
            return 1;
        }
        idx++;
    }
    return 0;
}

static void bridge_wait_pid(const struct KernelApi* api, int pid) {
    while (bridge_pid_alive(api, pid)) {
        if (api->read_char_nonblock) {
            (void)api->read_char_nonblock();
        } else {
            (void)api->read_char();
        }
        __asm__ volatile ("pause");
    }
}

static void gui_text_bridge_app(const struct KernelApi* api, const char* title, const char* target_path) {
    int pid;

    (void)title;

    if (!api->video_set_mode || !api->proc_spawn || !api->proc_list) {
        api->print("Required APIs unavailable.\n");
        return;
    }

    api->video_set_mode(VIDEO_MODE_TEXT);

    pid = api->proc_spawn(target_path, "", 1);
    if (pid < 0) {
        api->print("Launch failed.\n");
        (void)api->video_set_mode(VIDEO_MODE_GFX_320X200X256);
        return;
    }

    bridge_wait_pid(api, pid);

    (void)api->video_set_mode(VIDEO_MODE_GFX_320X200X256);
}

#endif
