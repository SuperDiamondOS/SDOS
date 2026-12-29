/* STEAM: starts Steam's Linux client with LINUX.BIN and looks after the folder it is in.

     STEAM [OPTIONS]            start it (OPTIONS go to Steam)
     STEAM ROOT [FOLDER]        show or set the folder with Steam and its Linux files
     STEAM CHECK                what is missing in it
     STEAM DRIVES               offer the volumes of SDOS in Steam's install window (each start does it, too)
     STEAM INSTALL URL          get the folder from a computer that runs tools/serve.py of this expansion

   The folder is STEAM_ROOT if that variable is set, else the first folder STEAM on a volume.
   As an app of SDOSAppBox (tools/make_app.py) see app_start. */
#include "user_api.h"
#include "env_api.h"
#include "storage_space.h"
#include "transport.h"
#include "appbox.h"
#include "fs_metadata.h"
#include "storage_api.h"
#include "desktop_api.h"

#define PATH_CAP 256
#define LINUX_BIN "/SDOS/TERM/TOOLS/LINUX.BIN"
#define ROOT_SCRIPT "/SDOS/env/51-STEAM-ROOT.envscr"
#define VDF_MAX (256U * 1024U)
#define SMALLEST (256ULL * 1024ULL * 1024ULL)      /* no library on smaller volumes */
static const struct KernelApi* k;
static char root[PATH_CAP], home[PATH_CAP];      /* home: the data folder, only as an app */

static void print(const char* s) { k->print(s); }
static usize length(const char* s) { usize n = 0; while (s[n]) n++; return n; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int equal(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return low(*a) == low(*b); }
static int starts(const char* s, const char* with) { while (*with) if (low(*s++) != low(*with++)) return 0; return 1; }
static int exact_start(const char* s, const char* with) { while (*with) if (*s++ != *with++) return 0; return 1; }
/* Adds s to the text in to; what does not fit is left out and makes it return 0. */
static int add(char* to, const char* s, usize max) { usize n = length(to); while (*s && n + 1 < max) to[n++] = *s++; to[n] = 0; return !*s; }
static int join(char* to, const char* a, const char* b) { to[0] = 0; return add(to, a, PATH_CAP) && add(to, b, PATH_CAP); }
static void digits(char* to, unsigned long v, usize max) { char t[24]; int n = 23; t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v); (void)add(to, t + n, max); }
static void number(unsigned long v) { char t[24]; t[0] = 0; digits(t, v, sizeof(t)); print(t); }
static int in_root(const char* name) { char p[PATH_CAP]; return join(p, root, name) && k->fs_is_file(p); }

static int is_steam(const char* folder) { char p[PATH_CAP]; return join(p, folder, "/steam/steamrt64/steam") && k->fs_is_file(p); }
static void find_root(void) {
    static struct EnvRequest e; struct FsMountInfo m;
    e.size = sizeof(e); (void)add(e.name, "STEAM_ROOT", sizeof(e.name));
    if (k->env_control && !k->env_control(ENV_GET, &e, sizeof(e)) && e.value[0]) (void)add(root, e.value, sizeof(root));
    else for (usize i = 0; i < k->fs_get_mount_count(); i++) {
        if (k->fs_get_mount_info(i, &m) < 0) continue;
        root[0] = 0; (void)add(root, m.mount_path, sizeof(root)); usize n = length(root);
        if (n && root[n - 1] == '/') root[n - 1] = 0;
        (void)add(root, "/STEAM", sizeof(root)); if (is_steam(root)) break;
        root[0] = 0;
    }
    for (usize n = length(root); n > 1 && root[n - 1] == '/';) root[--n] = 0;
}
static int need_root(void) {
    if (!root[0]) print("STEAM: no folder with Steam was found.\n  STEAM ROOT FOLDER     if you have one\n  STEAM INSTALL URL     to get one from your PC, see /SDOS/PROGRAMS/STEAM/README.TXT\n");
    else if (is_steam(root)) return 0;
    else { print("STEAM: Steam is not in "); print(root); print(" (steam/steamrt64/steam is missing).\n"); }
    return -1;
}
static int check(int quiet) {
    static const char* const files[] = {"/steam/steamrt64/steam", "/steam/steamrt64/steamui.so", "/steam/steamrt64/steamclient.so", "/steam/steamrt64/steamwebhelper", "/steam/steamrt64/steamwebhelper.sh",
        "/steam/steamrt64/libcef.so", "/lib64/ld-linux-x86-64.so.2", "/lib/x86_64-linux-gnu/libc.so.6", "/lib/x86_64-linux-gnu/libX11.so.6", "/lib/x86_64-linux-gnu/libXrandr.so.2", "/lib/x86_64-linux-gnu/libGL.so.1",
        "/lib/x86_64-linux-gnu/libmallinfo.so", "/lib/x86_64-linux-gnu/libnm.so.0", "/bin/sh", "/bin/bash", "/usr/bin/lsof", "/usr/lib/sdos/unity-player", "/usr/lib/sdos/glibc/libc.so.6",
        "/etc/ssl/certs/ca-certificates.crt", "/etc/fonts/fonts.conf", "/etc/passwd"};
    int missing = 0;
    for (unsigned i = 0; i < sizeof(files) / sizeof(*files); i++) if (!in_root(files[i])) { print("missing: "); print(root); print(files[i]); print("\n"); missing++; }
    if (!k->fs_is_file(LINUX_BIN)) { print("missing: " LINUX_BIN " (expansion linux)\n"); missing++; }
    if (!missing && !quiet) { print(root); print(": nothing important is missing.\n"); }
    return missing;
}

/* --- volumes in Steam's install window ---
   Steam only offers folders that are in its list, libraryfolders.vdf, and it reads that when it starts. */
static usize next_index(const char* t) {
    usize depth = 0, most = 0;
    for (; *t; t++) {
        if (*t == '{') depth++;
        else if (*t == '}') depth -= depth != 0;
        else if (*t == '"') {
            usize v = 0; int all = t[1] != '"'; const char* s = ++t;
            for (; *t && *t != '"'; t++) { if (*t == '\\' && t[1]) t++; if (*t < '0' || *t > '9' || t - s > 6) all = 0; else v = v * 10 + (usize)(*t - '0'); }
            if (depth == 1 && all && v + 1 > most) most = v + 1;
            if (!*t) break;
        }
    }
    return most;
}
static int has_path(const char* t, const char* path) {
    usize n = length(path);
    for (; *t; t++) if (*t == '"') { const char* s = t + 1; usize i = 0; while (i < n && low(s[i]) == low(path[i])) i++; if (i == n && s[n] == '"') return 1; }
    return 0;
}
static int run_already(void) {
    static struct ProcessInfo p;
    for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.state != PROC_STATE_EXITED && p.path[0]) {
        const char* s = p.path + length(p.path); while (s > p.path && s[-1] != '/') s--;
        if (equal(s, "LINUX.BIN")) for (const char* a = p.args; *a; a++) if (exact_start(a, "steamrt64/steam")) return 1;
    }
    return 0;
}
/* The length of the part of a path that names the volume it is on. */
static usize volume_length(const char* path) {
    struct FsMountInfo m; usize best = 0;
    for (usize i = 0; i < k->fs_get_mount_count(); i++) {
        if (k->fs_get_mount_info(i, &m) < 0) continue;
        usize n = length(m.mount_path); while (n && m.mount_path[n - 1] == '/') m.mount_path[--n] = 0;
        if (n > best && starts(path, m.mount_path) && (!path[n] || path[n] == '/')) best = n;
    }
    return best;
}
static int big_enough(const char* at) {
    static struct StorageSpaceRequest r; u32 from = k->uptime_ms(); int rc;
    do { r.size = sizeof(r); r.mount_path[0] = 0; (void)add(r.mount_path, at, sizeof(r.mount_path)); rc = k->storage_control(STORAGE_VOLUME_SPACE, &r, sizeof(r)); if (rc != STORAGE_BUSY) break; k->yield(); } while (k->uptime_ms() - from < 15000U);
    return !rc && r.total_bytes >= SMALLEST;
}
static int make_library(const char* folder, const char* id) {
    char p[PATH_CAP]; static char text[256];
    if (!k->fs_is_dir(folder) && k->fs_mkdir(folder)) return -1;
    if (!join(p, folder, "/steamapps") || (!k->fs_is_dir(p) && k->fs_mkdir(p))) return -1;
    if (!join(p, folder, "/libraryfolder.vdf")) return -1;
    if (k->fs_is_file(p)) return 0;
    text[0] = 0; (void)add(text, "\"libraryfolder\"\n{\n\t\"contentid\"\t\t\"", sizeof(text)); (void)add(text, id, sizeof(text)); (void)add(text, "\"\n\t\"label\"\t\t\"\"\n}\n", sizeof(text));
    return k->fs_write_file(p, text, length(text));
}
static int drives(int quiet) {
    static const char* const lists[] = {"/steam/config/libraryfolders.vdf", "/steam/steamapps/libraryfolders.vdf"};
    char p[PATH_CAP], folder[PATH_CAP], seen[PATH_CAP], id[24]; struct FsMountInfo m; usize got = 0, size = 0, own = volume_length(root); int added = 0;
    char* t = k->mem_alloc(VDF_MAX + 1); if (!t) { print("STEAM: not enough memory.\n"); return -1; }
    t[0] = 0;
    for (unsigned i = 0; i < 2 && !t[0]; i++) if (join(p, root, lists[i]) && k->fs_is_file(p)) {
        if (k->fs_get_file_size(p, &size) || size > VDF_MAX / 2 || k->fs_read_file(p, t, size, &got)) { print("STEAM: cannot read "); print(p); print("\n"); k->mem_free(t); return -1; }
        t[got] = 0;
    }
    if (!t[0]) (void)add(t, "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"/steam\"\n\t\t\"label\"\t\t\"\"\n\t\t\"contentid\"\t\t\"0\"\n\t\t\"totalsize\"\t\t\"0\"\n\t\t\"apps\"\n\t\t{\n\t\t}\n\t}\n}\n", VDF_MAX);
    usize end = length(t); while (end && t[end - 1] != '}') end--;
    if (!end || !starts(t, "\"libraryfolders\"")) { print("STEAM: the list of libraries is damaged, it stays as it is.\n"); k->mem_free(t); return -1; }
    t[--end] = 0; usize index = next_index(t);
    for (usize i = 0; i < k->fs_get_mount_count(); i++) {
        if (k->fs_get_mount_info(i, &m) < 0 || m.mount_path[0] != '/') continue;
        usize n = length(m.mount_path); while (n && m.mount_path[n - 1] == '/') m.mount_path[--n] = 0;
        if (n == own && starts(root, m.mount_path)) continue;             /* that one is "/" for Steam */
        if (!join(folder, m.mount_path, "/SteamLibrary") || !join(seen, "/mnt/host", folder)) continue;
        if (has_path(t, seen)) { if (!quiet) { print("  "); print(folder); print("  is in the list\n"); } continue; }
        if (!big_enough(n ? m.mount_path : "/")) continue;
        id[0] = 0; digits(id, ((unsigned long)k->uptime_ms() << 20) ^ ((unsigned long)m.volume_id * 2654435761UL + i * 7919UL + 1), sizeof(id));
        if (make_library(folder, id)) { if (!quiet) { print("  "); print(folder); print("  cannot be written, left out\n"); } continue; }
        const char* label = m.mount_path + n; while (label > m.mount_path && label[-1] != '/') label--;
        (void)add(t, "\t\"", VDF_MAX); digits(t, index++, VDF_MAX); (void)add(t, "\"\n\t{\n\t\t\"path\"\t\t\"", VDF_MAX); (void)add(t, seen, VDF_MAX);
        (void)add(t, "\"\n\t\t\"label\"\t\t\"", VDF_MAX); (void)add(t, *label ? label : "SDOS", VDF_MAX); (void)add(t, "\"\n\t\t\"contentid\"\t\t\"", VDF_MAX); (void)add(t, id, VDF_MAX);
        (void)add(t, "\"\n\t\t\"totalsize\"\t\t\"0\"\n\t\t\"apps\"\n\t\t{\n\t\t}\n\t}\n", VDF_MAX); added++;
        print("  "); print(folder); print("  added, Steam can install there\n");
    }
    int rc = 0;
    if (added) {
        (void)add(t, "}\n", VDF_MAX); static const char* const need[] = {"/steam/config", "/steam/steamapps"};
        for (unsigned i = 0; i < 2; i++) {
            if (join(p, root, need[i]) && !k->fs_is_dir(p)) (void)k->fs_mkdir(p);
            if (!join(p, root, lists[i]) || k->fs_write_file(p, t, length(t))) { print("STEAM: cannot write "); print(p); print("\n"); rc = -1; }
        }
    }
    k->mem_free(t); return rc;
}

/* --- STEAM INSTALL: MANIFEST has lines "fnv size path", path below the folder --- */
static char host[128], base[256]; static u16 port;
static int tcp(u32 handle, u32 op, void* d, usize n, usize* done, u32 ms) {
    struct NetTransportRequest r = {NET_TRANSPORT_VERSION, handle, 0, 0, {0}, d, n, 0, ms};
    int rc = k->net_transport(op, &r, sizeof(r)); if (done) *done = r.transferred;
    return rc;
}
/* count bytes from an offset (count 0: all of it) in a block of their own, or 0. */
static u8* get_part(const char* path, usize from, usize count, usize* size) {
    struct NetTransportRequest o = {NET_TRANSPORT_VERSION, 0, host, port, {0}, 0, 0, 0, 10000};
    static char q[1024], head[4096]; usize used = 0, end = 0, total = 0, got; int have = 0; u8* body = 0;
    if (k->net_transport(NET_TCP_OPEN, &o, sizeof(o))) return 0;
    q[0] = 0; (void)add(q, "GET ", sizeof(q)); (void)add(q, base, sizeof(q));
    for (usize n = length(q); *path && n + 4 < sizeof(q); path++) {              /* blanks and such as %XX */
        u8 c = (u8)*path; int plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '-' || c == '_';
        if (plain) q[n++] = (char)c; else { q[n++] = '%'; q[n++] = "0123456789ABCDEF"[c >> 4]; q[n++] = "0123456789ABCDEF"[c & 15]; }
        q[n] = 0;
    }
    (void)add(q, " HTTP/1.0\r\nHost: ", sizeof(q)); (void)add(q, host, sizeof(q));
    if (count) { (void)add(q, "\r\nRange: bytes=", sizeof(q)); digits(q, from, sizeof(q)); (void)add(q, "-", sizeof(q)); digits(q, from + count - 1, sizeof(q)); }
    if (!add(q, "\r\nConnection: close\r\n\r\n", sizeof(q)) || tcp(o.handle, NET_TCP_SEND, q, length(q), 0, 10000)) goto out;
    while (!end) {
        got = 0; if (used >= sizeof(head) || tcp(o.handle, NET_TCP_RECV, head + used, sizeof(head) - used, &got, 15000)) goto out;
        used += got; for (usize i = 3; i < used; i++) if (head[i - 3] == '\r' && head[i - 2] == '\n' && head[i - 1] == '\r' && head[i] == '\n') { end = i + 1; break; }
    }
    if (!starts(head, count ? "http/1.0 206" : "http/1.0 200") && !starts(head, count ? "http/1.1 206" : "http/1.1 200")) goto out;
    for (usize i = 1; i + 16 < end; i++) if (head[i - 1] == '\n' && starts(head + i, "content-length:")) { const char* s = head + i + 15; while (*s == ' ') s++; while (*s >= '0' && *s <= '9') { total = total * 10 + (usize)(*s++ - '0'); have = 1; } }
    if (!have || (count && total != count) || !(body = k->mem_alloc(total + 1))) goto out;
    used -= end; if (used > total) used = total;
    for (usize i = 0; i < used; i++) body[i] = (u8)head[end + i];
    while (used < total) { got = 0; int rc = tcp(o.handle, NET_TCP_RECV, body + used, total - used, &got, 15000); if (rc == 1 || rc < 0 || (rc == 2 && !got)) { k->mem_free(body); body = 0; goto out; } used += got; }
    body[total] = 0; *size = total;
out: (void)tcp(o.handle, NET_TCP_CLOSE, 0, 0, 0, 0); return body;
}
static int right(const char* path, usize size, u32 hash) {
    usize n = 0, got = 0; if (!k->fs_is_file(path) || k->fs_get_file_size(path, &n) || n != size) return 0;
    u8* b = k->mem_alloc(65536); if (!b) return 0;
    u32 h = 2166136261U; usize at = 0;
    while (at < size) { if (k->fs_read_area(path, at, b, 65536, &got) || !got) break; for (usize i = 0; i < got; i++) h = (h ^ b[i]) * 16777619U; at += got; }
    k->mem_free(b); return at == size && h == hash;
}
static int fetch(const char* name, const char* path, usize size, u32 hash) {
    enum { PIECE = 2 * 1024 * 1024 }; int first = 1; u32 h = 2166136261U; char d[PATH_CAP]; d[0] = 0;
    for (usize i = 0; path[i] && i + 1 < sizeof(d); i++) { if (i > 1 && path[i] == '/') { d[i] = 0; if (!k->fs_is_dir(d)) (void)k->fs_mkdir(d); } d[i] = path[i]; }
    if (!size) return k->fs_write_file(path, "", 0);
    for (usize at = 0; at < size; at += PIECE) {
        usize n = size - at < PIECE ? size - at : PIECE, got = 0; u8* b = 0;
        for (int i = 0; i < 5 && !b; i++) b = get_part(name, at, n, &got);
        if (!b) return -1;
        for (usize i = 0; i < n; i++) h = (h ^ b[i]) * 16777619U;
        int rc = first ? k->fs_write_file(path, b, n) : k->fs_append_file(path, b, n); first = 0; k->mem_free(b); if (rc) return -1;
    }
    return h == hash ? 0 : -1;
}
/* A name from the list must stay inside the folder. */
static int safe(const char* s) {
    if (s[0] != '/' || length(s) > PATH_CAP - 64) return 0;
    for (; *s; s++) {
        if ((u8)*s < 32 || *s == '\\' || *s == ':') return 0;
        if (s[0] == '/' && (s[1] == '/' || (s[1] == '.' && s[2] == '.' && (!s[3] || s[3] == '/')))) return 0;
    }
    return 1;
}
static int install(const char* url) {
    usize n = 0, size = 0, kept = 0, done = 0, bad = 0, count = 0, at = 0; char p[PATH_CAP];
    if (!root[0]) { print("STEAM: say first where to put it, on a volume with 2 GB free:\n  STEAM ROOT /mnt/NAME/STEAM\n"); return -1; }
    if (!starts(url, "http://")) { print("Usage: STEAM INSTALL http://PC:8000\n"); return -1; }
    if (run_already()) { print("STEAM: close Steam first.\n"); return -1; }
    url += 7; port = 80; while (*url && *url != '/' && *url != ':' && *url != ' ' && n + 1 < sizeof(host)) host[n++] = *url++;
    if (*url == ':') { u32 v = 0; url++; while (*url >= '0' && *url <= '9') v = v * 10 + (u32)(*url++ - '0'); port = (u16)v; }
    n = 0; while (*url && *url != ' ' && n + 1 < sizeof(base)) base[n++] = *url++;
    while (n && base[n - 1] == '/') n--;
    base[n] = 0; char* list = (char*)get_part("/MANIFEST", 0, 0, &size); if (!list) { print("STEAM: no MANIFEST there. Does serve.py run?\n"); return -1; }
    for (usize i = 0; i < size; i++) count += list[i] == '\n';
    for (char* s = list; *s;) {
        u32 h = 0; usize want = 0; for (; (*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'); s++) h = h * 16 + (u32)(*s <= '9' ? *s - '0' : *s - 'a' + 10);
        while (*s == ' ') s++;
        for (; *s >= '0' && *s <= '9'; s++) want = want * 10 + (usize)(*s - '0');
        while (*s == ' ') s++;
        char* name = s; while (*s && *s != '\n') s++;
        if (*s) *s++ = 0;
        at++; if (!safe(name) || !join(p, root, name)) { print("bad name, left out: "); print(name); print("\n"); bad++; continue; }
        if (right(p, want, h)) { kept++; continue; }
        int rc = -1; for (int i = 0; i < 2 && rc; i++) rc = fetch(name, p, want, h);
        if (rc) { bad++; print("FAILED "); } else done++;
        number(at); print("/"); number(count); print("  "); print(name); print("\n");
    }
    k->mem_free(list); print("STEAM: "); number(done); print(" files written, "); number(kept); print(" were right already, "); number(bad); print(" failed.\n");
    if (!bad) print("Type STEAM to start it.\n"); else print("Run the same command again for the failed ones.\n");
    return bad ? -1 : 0;
}

/* --- as an app of SDOSAppBox ---
   The first start asks where Steam goes: STEAM in the data folder of the app, or anywhere else. The file
   folder.txt in the data folder keeps the answer; APPBOX RUN org.sdos.steam FOLDER asks again. */
#define SPACE_NEEDED (2ULL * 1024ULL * 1024ULL * 1024ULL)
static int app_home(void) {
    static struct UserAppRequest r, o; r.size = sizeof(r);          /* an app user sees only itself in this list */
    return k->user_control(USER_APP_LIST, (const struct UserRequest*)&r, (struct UserInfo*)&o, sizeof(o)) == 0 && add(home, o.home, sizeof(home));
}
static int start(const char* options);
/* Somebody clicked the icon twice: another one of this program, started earlier, is still there. */
static int second_copy(void) {
    static struct ProcessInfo p; static char own[sizeof(p.path)]; int me = k->proc_getpid(); usize i;
    for (i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid == me) (void)add(own, p.path, sizeof(own));
    for (i = 0; own[0] && k->proc_list(i, &p) > 0; i++) if (p.pid < me && p.state != PROC_STATE_EXITED && equal(p.path, own)) return 1;
    return 0;
}
static int may(const char* name) { return appbox_request_permission(k, name) == 0; }
static unsigned long long room(const char* at) {
    static struct StorageSpaceRequest r; u32 from = k->uptime_ms(); int rc;
    do { r.size = sizeof(r); r.mount_path[0] = 0; (void)add(r.mount_path, at, sizeof(r.mount_path)); rc = k->storage_control(STORAGE_VOLUME_SPACE, &r, sizeof(r)); if (rc != STORAGE_BUSY) break; k->yield(); } while (k->uptime_ms() - from < 30000U);
    return rc ? 0 : r.free_bytes;
}
static void read_line(char* to, usize max) {
    usize n = 0;
    for (;;) {
        char c = k->read_char();
        if (c == '\n' || c == '\r') break;
        if (c == 8 || c == 127) { if (n) { n--; print("\b \b"); } }
        else if ((u8)c >= 32 && n + 1 < max) { to[n++] = c; k->put_char(c); }
    }
    to[n] = 0; print("\n");
}
static int remember(const char* folder) { char p[PATH_CAP]; return join(p, home, "/folder.txt") ? k->fs_write_file(p, folder, length(folder)) : -1; }
static int key_of(char* to, const char* folder, usize max) { to[0] = 0; return add(to, folder, max); }
static int can_hold(const char* s) { for (; *s; s++) if (*s == ' ' || *s == '\'' || *s == '"') return 0; return 1; }      /* LINUX cannot use others */
/* Asks where Steam goes: the data folder of the app (the usual answer), another drive, any folder, or one that has it already. */
static int choose_folder(int all_files) {
    static struct { char folder[PATH_CAP]; unsigned long long free; int has; } list[12]; static char line[PATH_CAP];
    struct FsMountInfo m; char at[PATH_CAP]; usize own = volume_length(home); int n = 1, usual = -1;
    for (usize i = 0; i < own; i++) at[i] = home[i];
    at[own] = 0; list[0].free = room(own ? at : "/"); if (!join(list[0].folder, home, "/STEAM")) return -1;
    list[0].has = is_steam(list[0].folder);
    if (all_files) for (int full = 1; full >= 0; full--) for (usize i = 0; i < k->fs_get_mount_count() && n < 12; i++) {      /* those with Steam first */
        if (k->fs_get_mount_info(i, &m) < 0 || !can_hold(m.mount_path)) continue;
        usize end = length(m.mount_path); while (end && m.mount_path[end - 1] == '/') m.mount_path[--end] = 0;
        int has = join(at, m.mount_path, "/STEAM") && is_steam(at);
        if (has != full || (!has && !starts(m.mount_path, "/mnt/"))) continue;
        if (!has && k->fs_is_dir(at) && !join(at, m.mount_path, "/SteamApp")) continue;                  /* somebody else's folder */
        (void)key_of(list[n].folder, at, PATH_CAP); list[n].has = has; list[n++].free = room(end ? m.mount_path : "/");
    }
    for (int i = 0; i < n && usual < 0; i++) if (list[i].has || list[i].free >= SPACE_NEEDED) usual = i;
    print("\nWhere should the folder with Steam be? Steam needs 2 GB free, its games need more.\n\n");
    for (int i = 0; i < n; i++) {
        print(i < 9 ? "  " : " "); number((unsigned long)i + 1); print("  "); print(list[i].folder); print(i ? "\n     " : "\n     AppBox data, ");
        number((unsigned long)(list[i].free >> 20)); print(" MB free"); print(list[i].has ? ", has Steam already\n" : list[i].free < SPACE_NEEDED ? ", TOO SMALL\n" : "\n");
    }
    if (all_files) print("  or type another folder, such as /mnt/NAME/GAMES/STEAM\n");
    else print("Other drives need this permission: APPBOX ALLOW org.sdos.steam ACCESS_ALL_FILES\n");
    for (;;) {
        const char* folder = 0; unsigned long long space = 0; int has = 0;
        print("\nNumber or folder"); if (usual >= 0) { print(" (Enter: "); number((unsigned long)usual + 1); print(")"); }
        print(", Q to stop: "); read_line(line, sizeof(line));
        if (equal(line, "q")) return -1;
        if (!line[0] && usual < 0) continue;
        if (line[0] == '/') {
            usize end = length(line); while (end > 1 && line[end - 1] == '/') line[--end] = 0;
            usize volume = volume_length(line); if (!all_files) { print("This app may not use that folder.\n"); continue; }
            if (end < 2 || !can_hold(line)) { print("It must be a folder without blanks or quotes in its name.\n"); continue; }
            if (volume == end) { print("Add a name for the folder, such as /STEAM.\n"); continue; }
            for (usize i = 0; i < volume; i++) at[i] = line[i];
            at[volume] = 0; folder = line; space = room(volume ? at : "/"); has = is_steam(line);
        } else {
            int v = 0; const char* s = line; for (; *s >= '0' && *s <= '9' && v < 100; s++) v = v * 10 + (*s - '0');
            if (!line[0]) v = usual + 1; else if (*s) v = 0;
            if (v < 1 || v > n) { print("Type a number from the list.\n"); continue; }
            folder = list[v - 1].folder; space = list[v - 1].free; has = list[v - 1].has;
        }
        if (!has && space < SPACE_NEEDED) { print("There are only "); number((unsigned long)(space >> 20)); print(" MB free, Steam needs 2 GB.\n"); continue; }
        root[0] = 0; (void)add(root, folder, sizeof(root)); break;
    }
    if (remember(root)) { print("STEAM: cannot write to the data folder.\n"); return -1; }
    print("Steam is in "); print(root); print(".\n"); return 0;
}

/* --- icons on the desktop: Steam's own picture and one icon for each installed game. The pictures are
   copied from Steam's folder: nothing of Valve or of a game comes with this program. --- */
#define GAMES 200
static struct Game { char id[12], name[64]; } games[GAMES]; static int game_count;
static struct FsReadDirRequest dir;
/* The entry at an index of a folder, or 0. */
static const struct FsDirEntry* entry(const char* folder, u32 index) {
    dir.size = sizeof(dir); dir.index = index; dir.path[0] = 0; (void)add(dir.path, folder, sizeof(dir.path));
    return k->storage_control(STORAGE_FS_READ_DIR, &dir, sizeof(dir)) == STORAGE_OK ? &dir.entry : 0;
}
static char* text_of(const char* path) {
    usize size = 0, got = 0; if (!k->fs_is_file(path) || k->fs_get_file_size(path, &size) || size > VDF_MAX) return 0;
    char* t = k->mem_alloc(size + 1); if (!t) return 0;
    if (size && (k->fs_read_file(path, t, size, &got) || got != size)) { k->mem_free(t); return 0; }
    t[size] = 0; return t;
}
/* The value after "key" in Valve's text files, from *at on. */
static int value_of(const char** at, const char* key, char* to, usize max) {
    for (const char* t = *at; *t; t++) if (*t == '"') {
        const char* s = ++t; usize n = length(key); while (*t && *t != '"') { if (*t == '\\' && t[1]) t++; t++; }
        if (!*t) break;
        if ((usize)(t - s) != n || !starts(s, key)) continue;
        for (t++; *t == ' ' || *t == '\t';) t++;
        if (*t != '"') { t--; continue; }
        usize i = 0; for (t++; *t && *t != '"'; t++) { if (*t == '\\' && t[1]) t++; if ((u8)*t >= 32 && (u8)*t < 127 && i + 1 < max) to[i++] = *t; }
        to[i] = 0; *at = *t ? t + 1 : t; return 1;
    }
    return 0;
}
static int copy_picture(const char* from, const char* name) {
    char to[PATH_CAP]; usize size = 0, old = 0, got = 0; if (!join(to, home, "/icons")) return -1;
    if (!k->fs_is_dir(to) && k->fs_mkdir(to)) return -1;
    if (!add(to, "/", sizeof(to)) || !add(to, name, sizeof(to)) || k->fs_get_file_size(from, &size) || !size || size > 1024 * 1024) return -1;
    if (k->fs_is_file(to) && !k->fs_get_file_size(to, &old) && old == size) return 0;
    void* d = k->mem_alloc(size); if (!d) return -1;
    int rc = k->fs_read_file(from, d, size, &got) || got != size || k->fs_write_file(to, d, size) ? -1 : 0; k->mem_free(d); return rc;
}
/* What is no game although Steam lists it like one. */
static int helper(const char* name) { return starts(name, "Steam Linux Runtime") || starts(name, "Steamworks ") || starts(name, "Proton ") || equal(name, "Proton"); }
static void find_games(const char* steamapps) {
    const struct FsDirEntry* e; char p[PATH_CAP], flags[16];
    for (u32 i = 0; game_count < GAMES && (e = entry(steamapps, i)); i++) {
        if (e->is_directory || !starts(e->name, "appmanifest_")) continue;
        if (!join(p, steamapps, "/") || !add(p, e->name, sizeof(p))) continue;
        char* t = text_of(p); if (!t) continue;
        struct Game* g = &games[game_count]; const char *a = t, *b = t, *c = t; unsigned long v = 0; int ok, twice = 0;
        ok = value_of(&a, "appid", g->id, sizeof(g->id)) && value_of(&b, "name", g->name, sizeof(g->name)) && value_of(&c, "StateFlags", flags, sizeof(flags));
        for (const char* s = flags; ok && *s >= '0' && *s <= '9'; s++) v = v * 10 + (unsigned long)(*s - '0');
        for (const char* s = g->id; ok && *s; s++) if (*s < '0' || *s > '9') ok = 0;
        for (int j = 0; ok && j < game_count; j++) twice |= equal(games[j].id, g->id);
        k->mem_free(t); if (ok && !twice && g->id[0] && g->name[0] && (v & 4) && !helper(g->name)) game_count++;        /* 4: completely installed */
    }
}
static void game_picture(const struct Game* g, char* picture, usize max) {
    static char best[PATH_CAP]; char folder[PATH_CAP], name[40]; const struct FsDirEntry* e; int have = 0; picture[0] = 0;
    if (!join(folder, root, "/steam/appcache/librarycache/") || !add(folder, g->id, sizeof(folder))) return;
    for (u32 i = 0; (e = entry(folder, i)); i++) {                       /* the small square one is named after its content */
        usize n = length(e->name); if (e->is_directory || n < 5 || !equal(e->name + n - 4, ".jpg")) continue;
        int is = n == 44 ? 3 : equal(e->name, "library_600x900.jpg") ? 2 : equal(e->name, "header.jpg") ? 1 : 0;
        if (is > have && join(best, folder, "/") && add(best, e->name, sizeof(best))) have = is;
    }
    name[0] = 0; (void)add(name, "game-", sizeof(name)); (void)add(name, g->id, sizeof(name)); (void)add(name, ".jpg", sizeof(name));
    if (have && !copy_picture(best, name)) { (void)add(picture, "~/icons/", max); (void)add(picture, name, max); }
}
static void update_icons(void) {
    static char done[GAMES * 20], now[GAMES * 20], key[32], p[PATH_CAP], at[PATH_CAP], picture[64], args[40]; usize got = 0; char* t;
    picture[0] = 0;
    if (join(p, root, "/steam/public/steam_tray_posix.png") && !copy_picture(p, "steam.png")) (void)add(picture, "~/icons/steam.png", sizeof(picture));
    if (picture[0]) (void)appbox_set_icon(k, "main", "Steam", picture, "");
    game_count = 0; now[0] = 0;
    if (join(p, root, "/steam/steamapps")) find_games(p);
    if (join(p, root, "/steam/steamapps/libraryfolders.vdf") && (t = text_of(p))) {
        for (const char* s = t; value_of(&s, "path", at, sizeof(at));) {            /* as Linux sees them */
            if (equal(at, "/steam")) continue;
            int ok = exact_start(at, "/mnt/host") && (!at[9] || at[9] == '/') ? join(p, at + 9, "/steamapps") : join(p, root, at) && add(p, "/steamapps", sizeof(p));
            if (ok) find_games(p);
        }
        k->mem_free(t);
    }
    for (int i = 0; i < game_count; i++) {
        game_picture(&games[i], picture, sizeof(picture)); key[0] = args[0] = 0; (void)add(key, "game-", sizeof(key)); (void)add(key, games[i].id, sizeof(key));
        (void)add(args, "-applaunch ", sizeof(args)); (void)add(args, games[i].id, sizeof(args));
        if (!appbox_set_icon(k, key, games[i].name, picture, args)) { (void)add(now, key, sizeof(now)); (void)add(now, "\n", sizeof(now)); }
    }
    /* Icons of games that are gone. */
    if (!join(p, home, "/icons/list.txt")) return;
    done[0] = 0; if (k->fs_is_file(p) && !k->fs_read_file(p, done, sizeof(done) - 1, &got)) done[got] = 0;
    int same = 1; for (usize i = 0; same && (done[i] || now[i]); i++) same = done[i] == now[i];
    if (same) return;
    for (const char* s = done; *s;) {
        usize n = 0; while (*s && *s != '\n') { if (n + 1 < sizeof(key)) key[n++] = *s; s++; }
        key[n] = 0; if (*s) s++;
        int still = 0; for (int i = 0; i < game_count; i++) if (n > 5 && equal(games[i].id, key + 5)) still = 1;
        if (n && !still) (void)appbox_remove_icon(k, key);
    }
    (void)k->fs_write_file(p, now, length(now));
}

/* --- a second start --- */
static int is_linux(int pid) {
    static struct ProcessInfo p;
    for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid == pid) { usize n = length(p.path); return n > 9 && equal(p.path + n - 9, "LINUX.BIN"); }
    return 0;
}
/* Steam's biggest window to the front. */
static int show_window(void) {
    struct DeskWindow w = {0}; int best = 0, size = 0, cursor = 0; if (!k->desktop_control) return 0;
    for (;;) {
        w.task = cursor; if (k->desktop_control(DESK_WINDOW_LIST, &w, sizeof(w)) || w.task < cursor) break;
        if (w.w * w.h > size && is_linux(w.pid)) { size = w.w * w.h; best = w.task; }
        cursor = w.task + 1;
    }
    return best && !k->desktop_control(DESK_WINDOW_FOCUS, &best, sizeof(best));
}
static void rest(u32 ms) { if (k->thread_wait) (void)k->thread_wait(0, 0, ms); else k->yield(); }
/* LINUX.BIN gives what is in this file to the running Steam (see handed_look there). */
static int hand_on(const char* options) {
    static char line[64]; char p[PATH_CAP], q[PATH_CAP]; if (!starts(options, "-applaunch ")) return 0;
    line[0] = 0; (void)add(line, "steam -applaunch ", sizeof(line)); usize n = length(line);
    for (const char* s = options + 11; *s >= '0' && *s <= '9' && n + 2 < sizeof(line); s++) line[n++] = *s;
    line[n++] = '\n';
    if (!join(p, root, "/tmp/.sdos-pipe") || !join(q, root, "/tmp/.sdos-pipe.new")) return -1;
    if (k->fs_is_file(p)) (void)k->fs_delete_file(p);
    return k->fs_write_file(q, line, n) || k->fs_rename(q, p) ? -1 : 1;
}
/* 0; -1: something to read stays on the screen until a key; 1: nothing to read */
static int app_start(const char* options) {
    static char line[PATH_CAP]; char p[PATH_CAP]; usize got = 0; int known = 0, again = equal(options, "FOLDER");
    if (!app_home()) { print("STEAM: this app has no data folder.\n"); return -1; }
    (void)join(root, home, "/STEAM");
    if (join(p, home, "/folder.txt") && k->fs_is_file(p) && !k->fs_read_file(p, line, sizeof(line) - 1, &got)) { line[got] = 0; known = 1; if (got) { root[0] = 0; (void)add(root, line, sizeof(root)); } }
    if (second_copy()) {
        if (again) { print("Close Steam first.\n"); return -1; }
        int given = hand_on(options); if (given < 0) { print("The game could not be handed to the running Steam.\n"); return -1; }
        if (given) print("Steam is open already, it starts the game.\n");
        else if (show_window()) return 1;
        else print("Steam is starting already. This takes some minutes.\n");
        rest(3000); return 1;
    }
    if (!may("INTERNET")) { print("Steam cannot work without the internet. To allow it:\n  APPBOX ALLOW org.sdos.steam INTERNET\n"); return -1; }
    int all_files = may("ACCESS_ALL_FILES");
    if (!may("AUDIO")) print("Steam starts without sound.\n");
    if (!all_files) print("Steam can only use its own folder, not your other drives.\n");
    if (again || (!known && !is_steam(root))) { if (choose_folder(all_files)) return 1; if (again) options = ""; }
    if (!all_files && !exact_start(root, home)) { print("Steam is in "); print(root); print(", which this app may not use. To allow it:\n  APPBOX ALLOW org.sdos.steam ACCESS_ALL_FILES\nor choose another folder:\n  APPBOX RUN org.sdos.steam FOLDER\n"); return -1; }
    while (!is_steam(root)) {
        print("\nSteam itself does not come with this app. It goes to "); print(root);
        print("\nand needs 2 GB there. Get it from Valve on your PC and offer it to SDOS as the README of the\nexpansion steam_UNOFFICIAL says (get_client.py, mkroot.sh, serve.py). Then type the address\nof your PC, such as http://192.168.1.2:8000, FOLDER for another folder, or nothing to stop.\n\nAddress: ");
        read_line(line, sizeof(line)); if (!line[0]) return 1;
        if (equal(line, "FOLDER")) { if (choose_folder(all_files)) return 1; continue; }
        if (install(line)) return -1;
    }
    if (join(p, root, "/tmp/.sdos-pipe") && k->fs_is_file(p)) (void)k->fs_delete_file(p);
    update_icons(); return start(options);
}

static int set_folder(const char* folder) {
    static char text[PATH_CAP + 128]; char p[PATH_CAP]; usize n = 0;
    while (folder[n] && n + 1 < sizeof(p)) { p[n] = folder[n]; n++; }
    while (n > 1 && (p[n - 1] == '/' || p[n - 1] == ' ')) n--;
    p[n] = 0;
    for (usize i = 0; i < n; i++) if (p[i] == '\'' || p[i] == ' ') { print("STEAM: LINUX cannot use folders with blanks or quotes in their name.\n"); return -1; }
    if (p[0] != '/' || n < 2) { print("STEAM: write the whole path, such as /mnt/NAME/STEAM.\n"); return -1; }
    text[0] = 0; (void)add(text, "# Written by STEAM ROOT.\nSTEAM_ROOT = '", sizeof(text)); (void)add(text, p, sizeof(text)); (void)add(text, "'\n", sizeof(text));
    if (k->fs_write_file(ROOT_SCRIPT, text, length(text))) { print("STEAM: cannot write " ROOT_SCRIPT " (administrators only).\nFor this terminal only: SET STEAM_ROOT="); print(p); print("\n"); return -1; }
    root[0] = 0; (void)add(root, p, sizeof(root)); (void)k->run_bin_with_args("/SDOS/TERM/TOOLS/ENV.BIN", "RELOAD");
    print("STEAM_ROOT is "); print(root); print(is_steam(root) ? ".\n" : ", Steam is not in it yet: STEAM INSTALL URL.\n"); return 0;
}
static int start(const char* options) {
    static char line[PROC_ARGS_MAX]; char p[PATH_CAP];
    if (need_root()) return -1;
    if (run_already()) { print("STEAM: it is running already.\n"); return -1; }
    if (check(1)) print("STEAM: it may not work without these files.\n");
    (void)drives(1);
    if (!join(p, root, "/steam") || k->cwd_set(p)) { print("STEAM: cannot open its folder.\n"); return -1; }
    line[0] = 0; (void)add(line, "-r ", sizeof(line)); (void)add(line, root, sizeof(line));
    (void)add(line, " -q -m /steam/config/htmlcache -m /steam/logs -m /steam/appcache/httpcache -e LD_PRELOAD=libXrandr.so.2 /steam/steamrt64/steam -skipinitialbootstrap -inhibitbootstrap"
                    " -nobootstrapperupdate -noverifyfiles -norepairfiles -nocrashdialog -no-cef-sandbox -cef-disable-gpu ", sizeof(line));
    if (!add(line, options, sizeof(line))) { print("STEAM: too many options.\n"); return -1; }
    print("Steam starts, this takes some minutes. Closing its window ends it.\n");
    if (!home[0]) return k->run_bin_with_args(LINUX_BIN, line);
    /* As an app: meanwhile, new games get their icons. */
    int pid = k->proc_spawn(LINUX_BIN, line, 1); if (pid <= 0) { print("STEAM: LINUX.BIN did not start.\n"); return -1; }
    for (u32 looked = k->uptime_ms(); is_linux(pid); rest(500)) if (k->uptime_ms() - looked > 20000) { update_icons(); looked = k->uptime_ms(); }
    update_icons(); return 0;
}
void app_main(const struct KernelApi* api) {
    k = api; const char* s = k->get_command_line ? k->get_command_line() : ""; char word[16]; usize n = 0;
    while (*s == ' ') s++;
    const char* rest = s; while (*rest && *rest != ' ') { if (n + 1 < sizeof(word)) word[n++] = *rest; rest++; }
    word[n] = 0; while (*rest == ' ') rest++;
    struct UserInfo who;
    if (!k->user_control(USER_CURRENT, 0, &who, sizeof(who)) && who.uid <= USER_APP_FIRST && who.uid >= USER_APP_LAST) {
        if (app_start(s) < 0) { print("\nPress a key to close this.\n"); (void)k->read_char(); }
        return;
    }
    find_root();
    if (!n || word[0] == '-') (void)start(s);
    else if (equal(word, "ROOT")) { if (*rest) (void)set_folder(rest); else if (root[0]) { print(root); print(is_steam(root) ? "\n" : "  (Steam is not in it)\n"); } else (void)need_root(); }
    else if (equal(word, "CHECK")) { if (!need_root()) (void)check(0); }
    else if (equal(word, "DRIVES")) { if (!need_root()) { if (run_already()) print("STEAM: close Steam first, it would write its own list over it.\n"); else (void)drives(0); } }
    else if (equal(word, "INSTALL")) (void)install(rest);
    else print("STEAM [OPTIONS]        start Steam\nSTEAM ROOT [FOLDER]    show or set the folder it is in\nSTEAM CHECK            what is missing in that folder\n"
               "STEAM DRIVES           offer all volumes in Steam's install window\nSTEAM INSTALL URL      get Steam's files from your PC\nMore in /SDOS/PROGRAMS/STEAM/README.TXT\n");
}
