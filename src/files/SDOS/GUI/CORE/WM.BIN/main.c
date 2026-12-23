#include "gui_common.h"
#include "display_settings.h"

/* Privileged composition/input stay in the kernel; this single process owns
   their lifetime and pumps events independently of the desktop and clients. */
void app_main(const struct KernelApi* api) {
    if(!api->desktop_start || api->desktop_start(DESKTOP_STATUS)>0)return;
    int w,h;gui_load_resolution(api,&w,&h);
    if(gui_enter_graphics_mode(api,w,h)) {
        api->print("WM: could not enter graphics mode.\n");return;
    }
    display_settings_bootstrap(api);
    int failed=api->desktop_start(DESKTOP_START);
    if(failed&&api->monitor_control) {
        /* The chosen resolution does not work: the one the machine started with. */
        (void)api->monitor_control(MONITOR_RESET,0,0);
        if(!gui_enter_graphics_mode(api,w,h))failed=api->desktop_start(DESKTOP_START);
    }
    if(failed) {
        api->video_set_mode(VIDEO_MODE_TEXT);
        api->print("WM: could not start desktop.\n");return;
    }
    u32 last_shell_attempt=0;
    for(;;) {
        if(api->desktop_start(DESKTOP_EXIT_PENDING)>0 &&
           !api->desktop_start(DESKTOP_STOP)) {
            api->video_set_mode(VIDEO_MODE_TEXT);
            api->print("Text mode active.\n");return;
        }
        /* A directly launched GUI app can leave an otherwise empty session.
           Recover its desktop shell rather than strand the user on a blank screen. */
        if(!api->desktop_start(DESKTOP_EXIT_PENDING)&&!api->desktop_start(DESKTOP_CLIENTS)) {
            u32 now=api->uptime_ms?api->uptime_ms():2000;
            if(!last_shell_attempt||(u32)(now-last_shell_attempt)>=2000) {
                last_shell_attempt=now;
                api->proc_spawn("/SDOS/GUI/CORE/DESKTOP.BIN","",1);
            }
        }
        if(api->read_char_nonblock) {
            char key=api->read_char_nonblock();
            if(key=='g'||key=='G')api->proc_spawn("/SDOS/GUI/CORE/GUI.BIN","",1);
        }
        gui_idle(api);
    }
}
