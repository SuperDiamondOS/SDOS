/* APPTEST: what may the user do that runs this? For trying SDOSAppBox apps and permission rules, e.g.
     APPTEST who read /home/root/x.txt write ~/y.txt icon second "My icon" wait 5000 */
#include "user_api.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
static const struct KernelApi* k;
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void number(u32 v) { char t[12]; int n = 11; t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v); k->print(t + n); }
static int word(const char** at, char* out, usize size) {
    const char* s = *at; char quote = 0; usize n = 0;
    while (*s == ' ') s++;
    if (!*s) return 0;
    if (*s == '"' || *s == '\'') quote = *s++;
    while (*s && (quote ? *s != quote : *s != ' ')) { if (n + 1 < size) out[n++] = *s; s++; }
    if (quote && *s) s++;
    out[n] = 0; *at = s; return 1;
}
static int copy(const char* from, const char* to) {
    static char part[8192]; usize got = 0;
    if (!k->fs_is_file(from) || k->fs_write_file(to, "", 0)) return 0;
    for (usize at = 0;; at += got) {
        got = 0; if (k->fs_read_area(from, at, part, sizeof(part), &got)) return 0;
        if (!got) return 1;
        if (k->fs_append_file(to, part, got)) return 0;
    }
}
static void tell(const char* what, const char* path, int ok) { k->print(what); k->print(" "); k->print(path); k->print(ok ? ": yes\n" : ": no\n"); }
void app_main(const struct KernelApi* api) {
    static struct AppBoxCall call; char what[16], a[256], b[256]; struct UserInfo u; usize got;
    k = api; const char* s = k->get_command_line();
    while (word(&s, what, sizeof(what))) {
        if (same(what, "who")) {
            if (k->user_control(USER_CURRENT, 0, &u, sizeof(u))) { k->print("who: unknown\n"); continue; }
            k->print("who: "); k->print(u.name); k->print(" uid "); number(u.uid); k->print(" groups ["); k->print(u.groups); k->print("] home "); k->print(u.home); k->print("\n");
        } else if (same(what, "pause")) k->yield();
        else if (!word(&s, a, sizeof(a))) break;
        else if (same(what, "read")) tell(what, a, !k->fs_read_area(a, 0, b, 1, &got) && got == 1);
        else if (same(what, "write")) tell(what, a, !k->fs_write_file(a, "written\n", 8));
        else if (same(what, "folder")) tell(what, a, k->fs_is_dir(a));
        else if (same(what, "run")) tell(what, a, k->proc_spawn(a, "", 1) > 0);
        else if (same(what, "library")) { int h = k->lib_open(a); tell(what, a, h > 0); if (h > 0) k->lib_close(h); }
        else if (same(what, "wait")) {
            u32 ms = 0, start = k->uptime_ms(); for (const char* c = a; *c >= '0' && *c <= '9'; c++) ms = ms * 10 + (u32)(*c - '0');
            while (k->uptime_ms() - start < ms) { if (k->thread_wait) (void)k->thread_wait(0, 0, 20); else k->yield(); }
        } else if (same(what, "copy") && word(&s, b, sizeof(b))) tell(what, b, copy(a, b));
        else if (same(what, "start") && word(&s, b, sizeof(b))) tell(what, a, k->proc_spawn(a, b, 1) > 0);
        else if (same(what, "make")) tell(what, a, !k->fs_mkdir(a));
        else if (same(what, "icon") && word(&s, b, sizeof(b))) {
            appbox_message(&call, APPBOX_ICON_SET, ""); appbox_text(call.m.key, a, sizeof(call.m.key)); appbox_text(call.m.name, b, sizeof(call.m.name)); appbox_text(call.m.args, "who", sizeof(call.m.args));
            tell(what, a, !appbox_call(k, &call, 5000));
        } else if (same(what, "noicon")) { appbox_message(&call, APPBOX_ICON_REMOVE, ""); appbox_text(call.m.key, a, sizeof(call.m.key)); tell(what, a, !appbox_call(k, &call, 5000)); }
        else { k->print("APPTEST who | read|write|folder|run|library PATH | start PATH 'ARGUMENTS' | make FOLDER | copy FROM TO | wait MS | icon KEY NAME | noicon KEY\n"); return; }
    }
}