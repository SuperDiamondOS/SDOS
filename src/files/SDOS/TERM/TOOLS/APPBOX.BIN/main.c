/* APPBOX: installs, lists, runs and removes the apps of SDOSAppBox. Its service does the work. */
#include "user_api.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"

static const struct KernelApi* k;
static struct AppBoxCall* call;
static int equal(const char* a, const char* b) { for (; *a && *b; a++, b++) { char c = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a; if (c != *b) return 0; } return *a == *b; }
static void number(u32 v) { char t[12]; int n = 11; t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v); k->print(t + n); }
/* The next word, in quotes if it has blanks. 0 at the end. */
static int word(const char** at, char* out, usize size) {
    const char* s = *at; char quote = 0; usize n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return 0;
    if (*s == '"' || *s == '\'') quote = *s++;
    while (*s && (quote ? *s != quote : *s != ' ' && *s != '\t')) { if (n + 1 < size) out[n++] = *s; s++; }
    if (quote && *s) s++;
    out[n] = 0; *at = s; return 1;
}
static int told(int rc) {
    if (rc == APPBOX_NO_SERVICE) k->print("SDOSAppBox does not run. EZBOOT starts it; an administrator can use APPBOX START.\n");
    else if (call->m.text[0]) { k->print(call->m.text); k->print("\n"); }
    else if (rc) k->print(rc == APPBOX_BUSY ? "SDOSAppBox is busy. Try again.\n" : rc == APPBOX_DENIED ? "Not allowed.\n" : rc == APPBOX_NOT_FOUND ? "Not found.\n" : "It failed.\n");
    return rc;
}
static void install(const char* path, u32 flags, const char* user) {
    usize size = 0, got; u32 token, room = APPBOX_SEND, shown = 0;
    if (!k->fs_is_file(path) || k->fs_get_file_size(path, &size) || (size >> 16) >> 16) { k->print("APPBOX: cannot read "); k->print(path); k->print("\n"); return; }
    struct AppBoxCall* big = k->mem_alloc(sizeof(*big) + room); if (!big) { k->print("APPBOX: not enough memory.\n"); return; }
    call = big; appbox_message(call, APPBOX_BEGIN, ""); call->m.number = (u32)size;
    if (told(appbox_call(k, call, 20000))) return;
    token = call->m.number;
    for (usize at = 0; at < size; at += got) {
        appbox_message(call, APPBOX_DATA, ""); call->m.number = token;
        usize n = size - at < room ? size - at : room;
        if (k->fs_read_area(path, at, (u8*)(call + 1), n, &got) || got != n) { k->print("APPBOX: the file cannot be read.\n"); return; }
        if (told(appbox_call_data(k, call, room, (u32)n, 60000))) return;
        u32 percent = (u32)((at + n) / (size / 100 + 1)); if (percent >= shown + 25) { shown = percent; number(percent); k->print("% "); }
    }
    if (shown) k->print("\n");
    appbox_message(call, APPBOX_INSTALL, ""); call->m.number = token; call->m.flags = flags; appbox_text(call->m.user, user, sizeof(call->m.user));
    int rc = appbox_call(k, call, IPC_FOREVER);
    if (call->m.name[0]) { k->print(call->m.name); k->print(" "); k->print(call->m.version); k->print(" ("); k->print(call->m.id); k->print("): "); }
    (void)told(rc);
}
void app_main(const struct KernelApi* api) {
    static struct AppBoxCall small; char command[16], id[256], next[64], user[32] = ""; u32 flags = 0;
    k = api; call = &small; const char* s = k->get_command_line();
    if (!k->ipc_control) { k->print("APPBOX: this SDOS kernel is too old.\n"); return; }
    if (!word(&s, command, sizeof(command))) goto help;
    struct UserInfo self; int admin = !k->user_control(USER_CURRENT, 0, &self, sizeof(self)) && self.superadmin;
    appbox_message(call, APPBOX_ICON_LIST, ""); call->m.index = 0xffffffffU;
    int missing = appbox_call(k, call, 5000) == APPBOX_NO_SERVICE;
    if (missing && admin && appbox_start(k)) { k->print("APPBOX: the service could not be started.\n"); return; }
    if (equal(command, "START")) { k->print(!missing ? "SDOSAppBox runs already.\n" : admin ? "SDOSAppBox started.\n" : "Administrators only.\n"); return; }
    if (equal(command, "INSTALL") && word(&s, id, sizeof(id))) {
        while (word(&s, next, sizeof(next))) { if (equal(next, "NOPROMPT")) flags |= APPBOX_NO_PROMPT; else if (!equal(next, "FOR") || !word(&s, user, sizeof(user))) goto help; }
        install(id, flags, user);
    } else if (equal(command, "LIST")) {
        (void)word(&s, user, sizeof(user));
        for (u32 i = 0;; i++) {
            appbox_message(call, APPBOX_LIST, ""); call->m.index = i; appbox_text(call->m.user, user, sizeof(call->m.user));
            int rc = appbox_call(k, call, 20000);
            if (rc) { if (!i && rc == APPBOX_NOT_FOUND && !call->m.text[0]) k->print("No apps are installed.\n"); else if (rc != APPBOX_NOT_FOUND || !i) (void)told(rc); break; }
            k->print(call->m.id); k->print("  "); k->print(call->m.name); k->print(" "); k->print(call->m.version);
            if (call->m.auid) { k->print("  AUID "); number(call->m.auid); }
            k->print("\n");
        }
    } else if ((equal(command, "RUN") || equal(command, "OPEN")) && word(&s, id, sizeof(id))) {
        int icon = equal(command, "OPEN"); if (icon && !word(&s, next, sizeof(next))) goto help;
        while (*s == ' ') s++;
        int pid = appbox_run(k, call, id, icon ? next : "main", icon ? "" : s); if (pid < 0) { (void)told(pid); if (icon) { k->print("Press a key to close this.\n"); (void)k->read_char(); } return; }
        if (!(call->m.flags & APPBOX_TERMINAL)) return;
        for (int found = 1; found;) {                    /* it uses this terminal until it ends */
            struct ProcessInfo p; found = 0;
            for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid == pid && p.state != PROC_STATE_EXITED) found = 1;
            if (found) { if (k->thread_wait) (void)k->thread_wait(0, 0, 20); else k->yield(); }
        }
    } else if ((equal(command, "ALLOW") || equal(command, "DENY") || equal(command, "ASK") || equal(command, "PERMISSIONS")) && word(&s, id, sizeof(id))) {
        int list = equal(command, "PERMISSIONS"); char right[32] = "";
        if (!list && !word(&s, right, sizeof(right))) goto help;
        if (word(&s, next, sizeof(next)) && (!equal(next, "FOR") || !word(&s, user, sizeof(user)))) goto help;
        appbox_message(call, list ? APPBOX_PERMISSION_GET : APPBOX_PERMISSION_SET, id); appbox_text(call->m.key, right, sizeof(call->m.key)); appbox_text(call->m.user, user, sizeof(call->m.user));
        call->m.index = equal(command, "ALLOW") ? 1 : equal(command, "DENY") ? 0 : 2;
        if (told(appbox_call(k, call, 60000))) return;
#define ROW(bit, file, name, text) k->print((call->m.number & (bit)) ? "yes  " : (call->m.flags & (bit)) ? "no   " : "ask  "); k->print(name); for (unsigned i = sizeof(name); i < 18; i++) k->print(" "); k->print(text "\n");
        USER_RIGHT_LIST(ROW)
    } else if (equal(command, "REMOVE") && word(&s, id, sizeof(id))) {
        if (word(&s, next, sizeof(next)) && (!equal(next, "FOR") || !word(&s, user, sizeof(user)))) goto help;
        appbox_message(call, APPBOX_REMOVE, id); appbox_text(call->m.user, user, sizeof(call->m.user)); (void)told(appbox_call(k, call, 60000));
    } else goto help;
    return;
help:
    k->print("APPBOX INSTALL file.zip [NOPROMPT] [FOR user]   install an app or another version of it\n"
             "APPBOX LIST [user]\nAPPBOX RUN id [arguments]\nAPPBOX OPEN id key                              like opening this icon of the app\nAPPBOX REMOVE id [FOR user]                     its data in ~/" APPBOX_DATA_FOLDER " stays\n"
             "APPBOX PERMISSIONS id [FOR user]                what the app may use\n"
             "APPBOX ALLOW|DENY|ASK id PERMISSION [FOR user]  change that; ASK: the app has to ask again\n"
             "APPBOX START                                    start the service (administrators)\n"
             "NOPROMPT and other users: only for superadmin and the group " APPBOX_ADMIN_GROUP ".\n");
}