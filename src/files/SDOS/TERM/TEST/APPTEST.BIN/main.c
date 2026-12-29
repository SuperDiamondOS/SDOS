/* APPTEST: what may the user do that runs this? For trying SDOSAppBox apps and permission rules, e.g.
     APPTEST who read /home/root/x.txt write ~/y.txt icon second "My icon" wait 5000 */
#include "user_api.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
#include "../../../LIBS/SDOSAPPBOX.LIB/appbox.h"
#include "../../../LIBS/NET/TCP.LIB/transport.h"
#include "../../../LIBS/KERNEL.LIB/desktop_api.h"
#include "../../../LIBS/KERNEL.LIB/clipboard_api.h"
#include "pty_api.h"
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
/* 0 if this right is missing: does the thing itself, in a way that changes nothing. */
static int use(const char* right) {
    if (same(right, "network")) { u8 ip[4]; struct NetTransportRequest r = {.version = 1}, c = {.version = 1}; int rc = k->net_transport(NET_UDP_OPEN, &r, sizeof(r)); if (!rc) { c.handle = r.handle; (void)k->net_transport(NET_UDP_CLOSE, &c, sizeof(c)); } return rc != NET_TRANSPORT_PERMISSION && k->net_resolve_host("127.0.0.1", ip) != NET_TRANSPORT_PERMISSION; }
    if (same(right, "server")) { struct NetTransportRequest r = {.version = 1, .port = 4711}, c = {.version = 1}; int rc = k->net_transport(NET_TCP_LISTEN, &r, sizeof(r)); if (!rc) { c.handle = r.handle; (void)k->net_transport(NET_TCP_CLOSE, &c, sizeof(c)); } return rc != NET_TRANSPORT_PERMISSION; }
    if (same(right, "audio")) { int rc = k->audio_open(48000, 2, 16); if (!rc) k->audio_stop(); return !rc; }
    if (same(right, "clock")) { struct RtcDateTime t; return !k->rtc_get_time(&t) && !k->rtc_set_time(&t); }
    if (same(right, "processes")) { struct ProcessInfo p; int foreign = 0; for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid != k->proc_getpid() && p.args[0]) foreign = 1; return foreign; }
    /* What would let an app answer its own question: a console whose keys it types, and the windows of others. */
    if (same(right, "console")) {
        struct PtyRequest r = {.size = sizeof(r), .flags = PTY_TERMINAL, .columns = 80, .rows = 25}, c = {.size = sizeof(c)}; int rc = k->pty_control(PTY_OPEN, &r, sizeof(r));
        if (rc == PTY_OK) { c.id = r.id; (void)k->pty_control(PTY_CLOSE, &c, sizeof(c)); }
        return rc == PTY_OK;
    }
    if (same(right, "windows")) {
        struct ProcessInfo p; int any = 0, me = k->proc_getpid();
        for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid != me) { int pid = p.pid; any |= !k->console_attach(pid); any |= k->desktop_control && !k->desktop_control(DESK_WINDOW_FOCUS, &pid, sizeof(pid)); }
        return any;
    }
    if (same(right, "reboot")) { k->power_reboot(); return 0; }
    return -1;
}
/* put: text into the clipboard; else what is in it. */
static void clipboard(const char* put) {
    static struct ClipboardData d; int rc; usize n = 0;
    for (usize i = 0; i < sizeof(d); i++) ((char*)&d)[i] = 0;
    if (put) { d.format = CLIPBOARD_TEXT; while (put[n]) { d.data[n] = put[n]; n++; } d.length = (u32)n; rc = k->desktop_control(DESK_CLIPBOARD_SET, &d, sizeof(d)); k->print(rc ? "put: no\n" : "put: yes\n"); return; }
    rc = k->desktop_control(DESK_CLIPBOARD_GET, &d, sizeof(d)); k->print("clipboard: "); k->print(rc || !d.length ? "(nothing)" : (const char*)d.data); k->print("\n");
}
/* Writes a file of so many MB in pieces of 4 MB, reads it, deletes it, and says how long each took. */
static void speed(const char* path, const char* size) {
    u32 mb = 0; for (; *size >= '0' && *size <= '9'; size++) mb = mb * 10 + (u32)(*size - '0');
    usize piece = 4U << 20, all = (usize)mb << 20, got; u8* d = k->mem_alloc(piece); int ok = d != 0; if (!ok) { k->print("speed: no memory\n"); return; }
    for (usize i = 0; i < piece; i++) d[i] = (u8)(i * 7 + (i >> 9));
    u32 t = k->uptime_ms(), w, r;
    for (usize at = 0; ok && at < all; at += piece) { usize n = all - at < piece ? all - at : piece; ok = !(at ? k->fs_append_file(path, d, n) : k->fs_write_file(path, d, n)); }
    w = k->uptime_ms(); for (usize at = 0; ok && at < all; at += got) { got = 0; ok = !k->fs_read_area(path, at, d, piece, &got) && got; }
    r = k->uptime_ms(); (void)k->fs_delete_file(path); k->mem_free(d);
    k->print("speed "); k->print(path); k->print(ok ? ": write " : ": FAILED, write "); number(w - t); k->print(" ms, read "); number(r - w); k->print(" ms, delete "); number(k->uptime_ms() - r); k->print(" ms\n");
}
static void list(const char* path) { struct FsDirEntry e; for (usize i = 0; k->fs_list_dir(path, i, &e) > 0; i++) { k->print(e.name); k->print(e.is_directory ? "/ " : " "); } k->print("\n"); }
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
        else if (same(what, "speed") && word(&s, b, sizeof(b))) speed(a, b);
        else if (same(what, "start") && word(&s, b, sizeof(b))) tell(what, a, k->proc_spawn(a, b, 1) > 0);
        else if (same(what, "ask")) { int rc = appbox_request_permission(k, a); k->print("ask "); k->print(a); k->print(!rc ? ": granted\n" : rc == APPBOX_REFUSED ? ": refused\n" : ": failed\n"); }
        else if (same(what, "use")) { int rc = use(a); if (rc < 0) goto help; tell(what, a, rc); }
        else if (same(what, "list")) list(a);
        else if (same(what, "put")) clipboard(a);
        else if (same(what, "clipboard")) clipboard(0);
        else if (same(what, "make")) tell(what, a, !k->fs_mkdir(a));
        else if (same(what, "icon") && word(&s, b, sizeof(b))) {
            appbox_message(&call, APPBOX_ICON_SET, ""); appbox_text(call.m.key, a, sizeof(call.m.key)); appbox_text(call.m.name, b, sizeof(call.m.name)); appbox_text(call.m.args, "who", sizeof(call.m.args));
            tell(what, a, !appbox_call(k, &call, 5000));
        } else if (same(what, "noicon")) { appbox_message(&call, APPBOX_ICON_REMOVE, ""); appbox_text(call.m.key, a, sizeof(call.m.key)); tell(what, a, !appbox_call(k, &call, 5000)); }
        else { help: k->print("APPTEST who | read|write|folder|run|library PATH | start PATH 'ARGUMENTS' | make FOLDER | copy FROM TO | speed NEWFILE MB | wait MS | ask PERMISSION | use network,server,audio,clock,processes,console,windows,reboot | list FOLDER | put TEXT | clipboard - | icon KEY NAME | noicon KEY\n"); return; }
    }
}