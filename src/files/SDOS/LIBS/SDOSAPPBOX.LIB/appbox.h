#ifndef SDOS_APPBOX_LIBRARY_H
#define SDOS_APPBOX_LIBRARY_H
/* SDOSAPPBOX.LIB: for programs that are installed as apps of SDOSAppBox. Open it with lib_open and take
   the functions with lib_get_export. It runs in the ring of the program.

   Permissions have the names of USER_RIGHT_LIST in users_api.h: INTERNET, SERVER, AUDIO,
   ACCESS_ALL_FILES, CLIPBOARD, SCREEN_CAPTURE, PROCESSES, USB, POWER, CLOCK, WIFI, DISPLAY.
   A program that is no app has those of its user, so the same code works there without a question. */
#include "../KERNEL.LIB/user_api.h"
#define SDOS_APPBOX_LIBRARY "/SDOS/LIBS/SDOSAPPBOX.LIB"
#define APPBOX_ALLOWED 1            /* appbox_permission: it can be used now */
#define APPBOX_NOT_ALLOWED 0
/* The names below are also those of the exports. */
typedef int (*appbox_is_app_fn)(const struct KernelApi*);                       /* 1: runs as an app */
typedef int (*appbox_permission_fn)(const struct KernelApi*, const char* name);  /* 1 yes, 0 no, below 0: no such name. Never asks */
/* Asks the person if there is no answer yet, and waits for it. 0: it can be used. APPBOX_REFUSED (-5):
   refused, now or earlier; the person can change that with APPBOX ALLOW. Others: sdosappbox_api.h. */
typedef int (*appbox_request_fn)(const struct KernelApi*, const char* name);
/* Icons on the desktop: key a-z 0-9 - _; picture: a PNG or JPG of the app, ~/FILE or ""; args for the program. */
typedef int (*appbox_icon_set_fn)(const struct KernelApi*, const char* key, const char* name, const char* picture, const char* args);
typedef int (*appbox_icon_remove_fn)(const struct KernelApi*, const char* key);

/* For a program that needs just one permission at a time: opens the library, asks, closes it. */
static inline int appbox_request_permission(const struct KernelApi* k, const char* name) {
    int h = k->lib_open(SDOS_APPBOX_LIBRARY), rc = -7; if (h <= 0) return rc;
    appbox_request_fn ask = (appbox_request_fn)k->lib_get_export(h, "appbox_request");
    if (ask) rc = ask(k, name);
    k->lib_close(h); return rc;
}
/* The same for one icon. */
static inline int appbox_set_icon(const struct KernelApi* k, const char* key, const char* name, const char* picture, const char* args) {
    int h = k->lib_open(SDOS_APPBOX_LIBRARY), rc = -7; if (h <= 0) return rc;
    appbox_icon_set_fn set = (appbox_icon_set_fn)k->lib_get_export(h, "appbox_icon_set");
    if (set) rc = set(k, key, name, picture, args);
    k->lib_close(h); return rc;
}
static inline int appbox_remove_icon(const struct KernelApi* k, const char* key) {
    int h = k->lib_open(SDOS_APPBOX_LIBRARY), rc = -7; if (h <= 0) return rc;
    appbox_icon_remove_fn drop = (appbox_icon_remove_fn)k->lib_get_export(h, "appbox_icon_remove");
    if (drop) rc = drop(k, key);
    k->lib_close(h); return rc;
}
#endif
