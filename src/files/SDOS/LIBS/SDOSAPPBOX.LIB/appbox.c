/* SDOSAPPBOX.LIB (appbox.h): what an app says to the service at the port sdos.appbox. */
#include "appbox.h"
#include "../KERNEL.LIB/ipc_api.h"
#include "../KERNEL.LIB/sdosappbox_api.h"

static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
int appbox_is_app_impl(const struct KernelApi* k) {
    struct UserInfo u;
    return !k->user_control(USER_CURRENT, 0, &u, sizeof(u)) && u.uid <= USER_APP_FIRST && u.uid >= USER_APP_LAST;
}
/* The kernel says it: who may read /dev/allow/NAME has the right. */
int appbox_permission_impl(const struct KernelApi* k, const char* name) {
#define ROW(bit, file, permission, text) if (same(name, permission)) return k->fs_is_file("/dev/allow/" file) != 0;
    USER_RIGHT_LIST(ROW)
#undef ROW
    return APPBOX_INVALID;
}
int appbox_request_impl(const struct KernelApi* k, const char* name) {
    struct AppBoxCall c; int rc = appbox_permission_impl(k, name);
    if (rc) return rc < 0 ? rc : 0;
    if (!appbox_is_app_impl(k)) return APPBOX_REFUSED;      /* an administrator took it away */
    for (;;) {
        appbox_message(&c, APPBOX_PERMISSION, ""); appbox_text(c.m.key, name, sizeof(c.m.key));
        rc = appbox_call(k, &c, IPC_FOREVER); if (rc != APPBOX_BUSY) break;
        if (k->thread_wait) (void)k->thread_wait(0, 0, 300); else k->yield();      /* another program of this app asks just now */
    }
    return rc ? rc : appbox_permission_impl(k, name) > 0 ? 0 : APPBOX_REFUSED;       /* its person does not have it either */
}
int appbox_icon_set_impl(const struct KernelApi* k, const char* key, const char* name, const char* picture, const char* args) {
    struct AppBoxCall c;
    appbox_message(&c, APPBOX_ICON_SET, ""); appbox_text(c.m.key, key, sizeof(c.m.key)); appbox_text(c.m.name, name, sizeof(c.m.name));
    appbox_text(c.m.icon, picture, sizeof(c.m.icon)); appbox_text(c.m.args, args, sizeof(c.m.args));
    return appbox_call(k, &c, 20000);
}
int appbox_icon_remove_impl(const struct KernelApi* k, const char* key) {
    struct AppBoxCall c; appbox_message(&c, APPBOX_ICON_REMOVE, ""); appbox_text(c.m.key, key, sizeof(c.m.key));
    return appbox_call(k, &c, 20000);
}
