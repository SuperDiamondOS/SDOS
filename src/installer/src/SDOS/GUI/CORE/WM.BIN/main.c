/* The window manager of the installer medium. The kernel starts /SDOS/GUI/CORE/WM.BIN for the first
   program that connects to the desktop; this one only shows that program, the same picture on every
   screen that has a driver, and ends with it. There is no desktop, no taskbar and nothing to start. */
#include "../../../../../../files/SDOS/GUI/CORE/GUI.BIN/gui_common.h"
#include "../../../../../../files/SDOS/GUI/CORE/GUI.BIN/display_settings.h"

/* All connected screens show what the first one shows. 1: the layout was changed. */
static int mirror_all(const struct KernelApi* api) {
    struct MonitorLayout layout; int source = -1, changed = 0;
    if (api->monitor_control(MONITOR_LAYOUT_STATUS, 0, 0) == 1 || api->monitor_control(MONITOR_LAYOUT_GET, &layout, sizeof(layout)) || layout.count > MONITOR_MAX) return 0;
    for (u32 i = 0; i < layout.count; i++) {
        struct MonitorInfo info = {.id = i}; struct MonitorPlacement* p = &layout.outputs[i];
        /* A screen that is not there keeps its place: the kernel asks for that. */
        if (api->monitor_control(MONITOR_INFO, &info, sizeof(info)) || !info.connected || (info.flags & (MONITOR_UNAVAILABLE | MONITOR_MODE_FAILED))) continue;
        if (source < 0) {
            source = (int)i;
            if (!p->enabled || p->mirror >= 0 || p->x || p->y) { p->enabled = 1; p->mirror = -1; p->x = p->y = 0; changed = 1; }
        } else if (!p->enabled || p->mirror != source) { p->enabled = 1; p->mirror = source; changed = 1; }
    }
    return changed && !api->monitor_control(MONITOR_LAYOUT_SET, &layout, sizeof(layout));
}
static int start(const struct KernelApi* api, int best) {
    if (gui_enter_graphics_mode(api, GUI_DEFAULT_WIDTH, GUI_DEFAULT_HEIGHT)) return -1;
    if (api->monitor_control) {
        if (best) (void)display_settings_default(api); else (void)api->monitor_control(MONITOR_RESET, 0, 0);
        (void)mirror_all(api);
    }
    return api->desktop_start(DESKTOP_START);
}
void app_main(const struct KernelApi* api) {
    if (api->desktop_start(DESKTOP_STATUS) > 0) return;
    if (start(api, 1) && start(api, 0)) {
        api->video_set_mode(VIDEO_MODE_TEXT);
        api->print("The screen has no graphics mode for the installer.\n"); return;
    }
    u32 looked = api->uptime_ms(), alone = looked;
    for (;;) {
        u32 now = api->uptime_ms();
        if (api->desktop_start(DESKTOP_CLIENTS) > 0) alone = now;
        /* The program is gone, or did not come: back to the text menu. */
        if ((api->desktop_start(DESKTOP_EXIT_PENDING) > 0 || now - alone > 300U) && !api->desktop_start(DESKTOP_STOP)) {
            api->video_set_mode(VIDEO_MODE_TEXT); return;
        }
        if (api->monitor_control && now - looked > 1000U) { looked = now; (void)mirror_all(api); }     /* a screen that was plugged in */
        (void)api->read_char_nonblock();    /* this is when the kernel moves the mouse and draws; the keys go to the program */
        gui_idle(api);
    }
}
