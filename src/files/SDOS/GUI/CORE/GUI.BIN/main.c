#include "user_api.h"

/* GUI is only the session launcher; WM owns composition and DESKTOP the shell. */
void app_main(const struct KernelApi* api) {
    if(!api->desktop_start||!api->proc_spawn||!api->yield)return;
    int rc;
    do{rc=api->desktop_start(DESKTOP_CONNECT);if(rc>0)api->yield();}while(rc>0);
    if(rc<0){api->print("GUI: WM unavailable.\n");return;}
    if(api->desktop_start(DESKTOP_SHELL_STATUS)==0 &&
       api->proc_spawn("/SDOS/GUI/CORE/DESKTOP.BIN","",1)<=0)
        api->print("GUI: DESKTOP.BIN unavailable.\n");
    api->desktop_start(DESKTOP_DISCONNECT);
}
