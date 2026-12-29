/* The SDOSAppBox service (sdosappbox_api.h). Runs as _system and answers at the port sdos.appbox.

     /data/sdosappbox/state.txt             which user has which app, and the icons
     /data/sdosappbox/apps/ID/VERSION-HASH  the files of an app, once for all who have that version;
                                            HASH is of the .zip, so nobody gets other files under its name
     /data/sdosappbox/tmp                   what is being installed

   One thing at a time: a question on the screen does not stop it, unpacking looks for calls in between. */
#include "user_api.h"
#include "ipc_api.h"
#include "sdosappbox_api.h"
#include "storage_api.h"
#include "fs_metadata.h"
#include "zip_reader.h"

#define ROOT "/data/sdosappbox"
#define APPS USER_APP_FOLDER
#define TEMPORARY ROOT "/tmp"
#define STATE ROOT "/state.txt"
#define STATE_NEW ROOT "/state.new"
#define MANIFEST_MAX 16384U
#define FILE_BUFFER (32U * 1024U * 1024U)      /* or a part of it; each piece of a longer file costs a USB stick a second */
#define UPLOADS 4
#define UPLOAD_MEMORY (48U * 1024U * 1024U)     /* larger .zip files wait on the drive */
#define ASKS 4
#define ICONS 256                               /* of one app */

struct App { u32 uid, auid, granted, refused, later; int terminal;      /* USER_RIGHT_ bits; later: closed, asked again after a restart of the app */
     char id[64], version[32], name[64], folder[128], main[104], args[256], icon[104], groups[128]; };
struct Icon { u32 uid; char id[64], key[32], name[64], icon[256], args[256]; };
struct Sha { u32 h[8], total_high, total_low, used; u8 block[64]; };
enum { FREE, FILLING, ASKING, APPROVED, DONE };         /* DONE: its window has not seen the result yet */
struct Right { u32 bit; const char *name, *text; };
#define ROW(bit, file, permission, text) {bit, permission, text},
static const struct Right rights[] = { USER_RIGHT_LIST(ROW) };
#define RIGHTS (sizeof(rights) / sizeof(rights[0]))
struct Ask { u32 token, call, auid, seen; int pid, prompt; const struct Right* right; };
struct Upload {
    int state, pid, prompt; u32 token, caller, uid, size, got, call, seen; int fresh; u8* data;      /* data: the .zip, or 0: it is the file path */
    char path[64], picture[64], notes[256], rights[256], text[512]; struct Sha sha; struct App app; u32 unpacked, written;
};
static const struct KernelApi* k;
static struct AppBoxCall* mail; static usize mail_size;
static struct App* apps; static usize app_count, app_room;
static struct Icon* icons; static usize icon_count, icon_room;
static struct Upload uploads[UPLOADS];
static struct Ask asks[ASKS];
static u32 generation, next_token;
static struct Zip *zip, *zip_look; static u8* file_buffer;  /* zip: unpacking. Calls in between look into others with zip_look. */ static u32 file_room;

/* ---- text ---- */
static usize length(const char* s) { usize n = 0; while (s[n]) n++; return n; }
static int equal(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int same(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return low(*a) == low(*b); }
static int starts(const char* s, const char* with) { while (*with) if (*s++ != *with++) return 0; return 1; }
static void clear(void* p, usize n) { u8* b = p; while (n--) *b++ = 0; }
static void copy(char* to, const char* from, usize size) { appbox_text(to, from, size); }
static void append(char* to, const char* from, usize size) { usize n = length(to); if (n < size) copy(to + n, from, size - n); }
static void append_number(char* to, u32 v, usize size) { char t[12]; int n = 11; t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v); append(to, t + n, size); }
static int join(char* to, const char* a, const char* b, const char* c, usize size) {
    if (length(a) + length(b) + length(c) >= size) return -1;
    copy(to, a, size); append(to, b, size); append(to, c, size); return 0;
}
static u32 decimal(const char* s) { u32 v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0'); return v; }
static int plain(const char* s) { for (; *s; s++) if ((u8)*s < 32 || *s == 127) return 0; return 1; }
static u32 now(void) { return k->uptime_ms(); }
/* Many small changes to folders at once are slow on USB sticks: collect them. 0 writes them now. */
static int collect(int on) { return k->fs_lazy_writes ? k->fs_lazy_writes(on ? 2 : 0) : 0; }
static void nap(u32 ms) { if (k->thread_wait) (void)k->thread_wait(0, 0, ms); else k->yield(); }

/* ---- SHA-256 ---- */
static u32 turn(u32 x, int n) { return x >> n | x << (32 - n); }
static void sha_block(struct Sha* s) {
    static const u32 K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    u32 w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = (u32)s->block[i * 4] << 24 | (u32)s->block[i * 4 + 1] << 16 | (u32)s->block[i * 4 + 2] << 8 | s->block[i * 4 + 3];
    for (int i = 16; i < 64; i++) w[i] = w[i - 16] + w[i - 7] + (turn(w[i - 15], 7) ^ turn(w[i - 15], 18) ^ w[i - 15] >> 3) + (turn(w[i - 2], 17) ^ turn(w[i - 2], 19) ^ w[i - 2] >> 10);
    for (int i = 0; i < 8; i++) v[i] = s->h[i];
    for (int i = 0; i < 64; i++) {
        u32 a = v[7] + (turn(v[4], 6) ^ turn(v[4], 11) ^ turn(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        u32 b = (turn(v[0], 2) ^ turn(v[0], 13) ^ turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (int j = 7; j; j--) v[j] = v[j - 1];
        v[4] += a; v[0] = a + b;
    }
    for (int i = 0; i < 8; i++) s->h[i] += v[i];
}
static void sha_start(struct Sha* s) {
    static const u32 h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    clear(s, sizeof(*s)); for (int i = 0; i < 8; i++) s->h[i] = h[i];
}
static void sha_add(struct Sha* s, const void* data, u32 n) {
    const u8* p = data;
    s->total_low += n; if (s->total_low < n) s->total_high++;
    while (n--) { s->block[s->used++] = *p++; if (s->used == 64) { sha_block(s); s->used = 0; } }
}
/* The first 16 hexadecimal digits; s is used up. */
static void sha_name(struct Sha* s, char out[17]) {
    static const u8 end = 0x80, zero = 0; u32 high = s->total_high << 3 | s->total_low >> 29, bits = s->total_low << 3; u8 size[8];
    for (int i = 0; i < 4; i++) { size[i] = (u8)(high >> (24 - 8 * i)); size[4 + i] = (u8)(bits >> (24 - 8 * i)); }
    sha_add(s, &end, 1); while (s->used != 56) sha_add(s, &zero, 1);
    sha_add(s, size, 8);
    for (int i = 0; i < 16; i++) out[i] = "0123456789abcdef"[s->h[i / 8] >> (28 - 4 * (i % 8)) & 15];
    out[16] = 0;
}

/* ---- folders ---- */
static int make(const char* path) { return k->fs_is_dir(path) ? 0 : k->fs_mkdir(path); }
/* path has room for longer names. 0 if nothing is left. */
static int delete_tree(char* path, usize size, int depth) {
    static struct FsReadDirRequest r; usize n = length(path); u32 index = 0;
    if (!k->fs_is_dir(path)) return k->fs_is_file(path) ? k->fs_delete_file(path) : 0;
    if (depth > 40) return -1;
    for (;;) {
        clear(&r, sizeof(r)); r.size = sizeof(r); r.index = index; copy(r.path, path, sizeof(r.path));
        int rc = k->storage_control(STORAGE_FS_READ_DIR, &r, sizeof(r));
        if (rc == STORAGE_END) break;
        if (rc != STORAGE_OK) return -1;
        if (equal(r.entry.name, ".") || equal(r.entry.name, "..")) { index++; continue; }
        if (n + 2 + length(r.entry.name) > size) return -1;
        path[n] = '/'; copy(path + n + 1, r.entry.name, size - n - 1);
        rc = r.entry.is_directory ? delete_tree(path, size, depth + 1) : k->fs_delete_file(path);
        path[n] = 0;
        if (rc) return -1;
    }
    return k->fs_rmdir(path);
}
static int delete_folder(const char* path) { char p[1024]; copy(p, path, sizeof(p)); return delete_tree(p, sizeof(p), 0); }

/* ---- users ---- */
static int user_find(const char* name, u32 uid, struct UserInfo* out) {
    struct UserRequest r = {0};
    for (; !k->user_control(USER_LIST, &r, out, sizeof(*out)); r.index++) if (name ? equal(out->name, name) : out->uid == uid) return 0;
    return -1;
}
static int has_word(const char* list, const char* word) {
    usize n = length(word);
    while (*list) {
        while (*list == ' ' || *list == ',') list++;
        usize i = 0; while (list[i] && list[i] != ' ' && list[i] != ',') i++;
        if (i == n && starts(list, word)) return 1;
        list += i;
    }
    return 0;
}
static int installer(const struct IpcMessage* m) {         /* may leave out the question, and act for others */
    struct UserRequest r = {.pid = m->pid}; struct UserInfo u;
    if (m->superadmin) return 1;
    return !k->user_control(USER_PROCESS, &r, &u, sizeof(u)) && u.uid == m->uid && has_word(u.groups, APPBOX_ADMIN_GROUP);
}

/* ---- the list of apps and icons ---- */
static void* more(void* list, usize count, usize* room, usize size) {
    if (count < *room) return list;
    usize next = *room ? *room * 2 : 16; void* p = k->mem_realloc(list, next * size);
    if (p) *room = next;
    return p;
}
static struct App* app_find(u32 uid, const char* id) { for (usize i = 0; i < app_count; i++) if (apps[i].uid == uid && equal(apps[i].id, id)) return &apps[i]; return 0; }
static struct Icon* icon_find(u32 uid, const char* id, const char* key) { for (usize i = 0; i < icon_count; i++) if (icons[i].uid == uid && equal(icons[i].id, id) && equal(icons[i].key, key)) return &icons[i]; return 0; }
struct Out { char* p; usize n, size; };
static void out(struct Out* o, const char* s) { while (*s) { if (o->n < o->size) o->p[o->n] = *s; o->n++; s++; } }
static void out_number(struct Out* o, u32 v) { char t[12]; t[0] = 0; append_number(t, v, sizeof(t)); out(o, t); }
static int save(void) {
    struct Out o = {0, 0, app_count * sizeof(struct App) + icon_count * sizeof(struct Icon) + 256};
    int rc = -1;
    if (!(o.p = k->mem_alloc(o.size))) return -1;
    for (usize i = 0; i < app_count; i++) {
        const struct App* a = &apps[i]; const char* v[] = {a->id, a->version, a->name, a->folder, a->main, a->args, a->icon, a->groups};
        out(&o, "app\t"); out_number(&o, a->uid); out(&o, a->terminal ? "\t1" : "\t0");
        for (unsigned j = 0; j < 8; j++) { out(&o, "\t"); out(&o, v[j]); }
        out(&o, "\t"); out_number(&o, a->granted); out(&o, "\t"); out_number(&o, a->refused);
        out(&o, "\n");
    }
    for (usize i = 0; i < icon_count; i++) {
        const struct Icon* a = &icons[i]; const char* v[] = {a->id, a->key, a->name, a->icon, a->args};
        out(&o, "icon\t"); out_number(&o, a->uid);
        for (unsigned j = 0; j < 5; j++) { out(&o, "\t"); out(&o, v[j]); }
        out(&o, "\n");
    }
    out(&o, "end\n");
    if (o.n <= o.size && !k->fs_write_file(STATE_NEW, o.p, o.n)) {
        if (k->fs_is_file(STATE)) (void)k->fs_delete_file(STATE);
        rc = k->fs_rename(STATE_NEW, STATE);
    }
    k->mem_free(o.p); generation++;
    return rc;
}
static int field(char** at, char* to, usize size) {
    char* s = *at; usize n = 0;
    while (s[n] && s[n] != '\t') n++;
    int last = !s[n]; s[n] = 0; copy(to, s, size); *at = last ? s + n : s + n + 1;
    return n < size;
}
static int load_file(const char* path) {
    usize size = 0, got = 0; int whole = 0;
    if (!k->fs_is_file(path) || k->fs_get_file_size(path, &size)) return -1;
    char* text = k->mem_alloc(size + 1); if (!text) return -1;
    if (size && (k->fs_read_file(path, text, size, &got) || got != size)) { k->mem_free(text); return -1; }
    text[got] = 0; app_count = icon_count = 0;
    for (char* s = text; *s;) {
        char *line = s, kind[8], number[12]; while (*s && *s != '\n') s++; if (*s) *s++ = 0;
        (void)field(&line, kind, sizeof(kind));
        if (equal(kind, "end")) { whole = 1; break; }
        (void)field(&line, number, sizeof(number)); u32 uid = decimal(number);
        if (equal(kind, "app")) {
            struct App* list = more(apps, app_count, &app_room, sizeof(*apps)); if (!list) break;
            apps = list; struct App* a = &apps[app_count]; clear(a, sizeof(*a)); a->uid = uid;
            int ok = field(&line, number, sizeof(number)); a->terminal = number[0] == '1';
            ok = field(&line, a->id, sizeof(a->id)) && ok; ok = field(&line, a->version, sizeof(a->version)) && ok; ok = field(&line, a->name, sizeof(a->name)) && ok;
            ok = field(&line, a->folder, sizeof(a->folder)) && ok; ok = field(&line, a->main, sizeof(a->main)) && ok; ok = field(&line, a->args, sizeof(a->args)) && ok;
            ok = field(&line, a->icon, sizeof(a->icon)) && ok; ok = field(&line, a->groups, sizeof(a->groups)) && ok;
            (void)field(&line, number, sizeof(number)); a->granted = decimal(number); (void)field(&line, number, sizeof(number)); a->refused = decimal(number);    /* older lists have none */
            if (ok && a->id[0] && a->folder[0]) app_count++;
        } else if (equal(kind, "icon")) {
            struct Icon* list = more(icons, icon_count, &icon_room, sizeof(*icons)); if (!list) break;
            icons = list; struct Icon* a = &icons[icon_count]; clear(a, sizeof(*a)); a->uid = uid;
            int ok = field(&line, a->id, sizeof(a->id)); ok = field(&line, a->key, sizeof(a->key)) && ok; ok = field(&line, a->name, sizeof(a->name)) && ok;
            ok = field(&line, a->icon, sizeof(a->icon)) && ok; ok = field(&line, a->args, sizeof(a->args)) && ok;
            if (ok && a->key[0]) icon_count++;
        }
    }
    k->mem_free(text); return whole ? 0 : -1;
}
/* The files of a version go when nobody has it any more. */
static void folder_unused(const char* folder) {
    char path[256], id[64]; usize n = 0;
    for (usize i = 0; i < app_count; i++) if (equal(apps[i].folder, folder)) return;
    if (!folder[0] || join(path, APPS "/", folder, "", sizeof(path))) return;
    (void)collect(1); (void)delete_folder(path); (void)collect(0);
    while (folder[n] && folder[n] != '/' && n + 1 < sizeof(id)) { id[n] = folder[n]; n++; }
    id[n] = 0;
    if (!join(path, APPS "/", id, "", sizeof(path))) (void)k->fs_rmdir(path);       /* only works when it is empty */
}
/* Ends the app user. 0, or -1: a program of it runs. */
static int app_close(struct App* a) {
    struct UserAppRequest r = {.size = sizeof(r), .auid = a->auid};
    if (a->auid && k->user_control(USER_APP_DELETE, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r)) == USER_BUSY) return -1;
    a->auid = a->later = 0; return 0;
}
/* Accounts that are gone: their numbers are not given to others, but the files can go. */
static void forget_users(void) {
    struct UserInfo u; int changed = 0;
    if (user_find(0, 0, &u)) return;                      /* the list cannot be read now */
    for (usize i = 0; i < icon_count;) if (user_find(0, icons[i].uid, &u)) { icons[i] = icons[--icon_count]; changed = 1; } else i++;
    for (usize i = 0; i < app_count;) if (user_find(0, apps[i].uid, &u)) {
        char folder[128]; copy(folder, apps[i].folder, sizeof(folder)); apps[i] = apps[--app_count]; folder_unused(folder); changed = 1;
    } else i++;
    if (changed) (void)save();
}

/* ---- the .zip ---- */
static int zip_get(void* user, u32 at, void* data, u32 n) {
    struct Upload* u = user; usize got = 0;
    if (!u->data) return k->fs_read_area(u->path, at, data, n, &got) || got != n ? -1 : 0;
    if (at > u->size || n > u->size - at) return -1;
    for (u32 i = 0; i < n; i++) ((u8*)data)[i] = u->data[at + i];
    return 0;
}
struct Manifest { char* p; usize n; };
static int manifest_put(void* user, const void* data, u32 n) { struct Manifest* m = user; for (u32 i = 0; i < n; i++) m->p[m->n++] = ((const char*)data)[i]; return 0; }
static int id_ok(const char* s) {
    usize n = 0;
    for (; s[n]; n++) if (!((s[n] >= 'a' && s[n] <= 'z') || (n && ((s[n] >= '0' && s[n] <= '9') || ((s[n] == '.' || s[n] == '-' || s[n] == '_') && s[n - 1] != '.'))))) return 0;
    return n && n < 49 && s[n - 1] != '.';
}
static int version_ok(const char* s) {
    usize n = 0;
    for (; s[n]; n++) if (!((s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') || (n && (s[n] == '.' || s[n] == '-' || s[n] == '_' || s[n] == '+')))) return 0;
    return n && n < 32;
}
#if defined(SDOS_X86_64)
#define MAIN_HERE "MAIN_X86_64"
#elif defined(SDOS_ARM32)
#define MAIN_HERE "MAIN_ARM32"
#else
#define MAIN_HERE "MAIN_I686"
#endif
/* 0, or what is wrong. */
static const char* manifest_read(char* text, struct App* a) {
    int here = 0;
    copy(a->version, "1", sizeof(a->version));
    if ((u8)text[0] == 0xef && (u8)text[1] == 0xbb && (u8)text[2] == 0xbf) text += 3;
    while (*text) {
        char *key = text, *value; while (*text && *text != '\n') text++; if (*text) *text++ = 0;
        while (*key == ' ' || *key == '\t') key++;
        for (value = key; *value && *value != '=';) value++;
        if (!*value || *key == '#' || *key == ';') continue;
        char* end = value; *value++ = 0;
        while (end > key && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        while (*value == ' ' || *value == '\t') value++;
        end = value + length(value); while (end > value && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = 0;
        char* to = 0; usize size = 0;
        if (same(key, "ID")) { to = a->id; size = sizeof(a->id); }
        else if (same(key, "NAME")) { to = a->name; size = sizeof(a->name); }
        else if (same(key, "VERSION")) { to = a->version; size = sizeof(a->version); }
        else if (same(key, MAIN_HERE)) { to = a->main; size = sizeof(a->main); here = 1; }
        else if (same(key, "MAIN") && !here) { to = a->main; size = sizeof(a->main); }
        else if (same(key, "ARGS")) { to = a->args; size = sizeof(a->args); }
        else if (same(key, "ICON")) { to = a->icon; size = sizeof(a->icon); }
        else if (same(key, "PERMISSIONS")) { to = a->groups; size = sizeof(a->groups); }
        else if (same(key, "TERMINAL")) a->terminal = value[0] == '1' || low(value[0]) == 'y';
        if (!to) continue;
        if (length(value) >= size || !plain(value)) return "APPBOX.INI has a value that is too long or has control characters";
        copy(to, value, size);
    }
    if (!id_ok(a->id)) return "ID in APPBOX.INI must have 1 to 48 of a-z 0-9 . - _ and start with a letter";
    if (!version_ok(a->version)) return "VERSION in APPBOX.INI must have 1 to 31 letters, digits, . - _ +";
    if (!a->main[0]) return "APPBOX.INI names no MAIN program for this kind of computer";
    if (!a->name[0]) copy(a->name, a->id, sizeof(a->name));
    if (has_word(a->groups, "superadmin")) return "an app cannot be superadmin";
    return 0;
}
/* Looks through the uploaded file. 0, or what is wrong. */
static const char* examine(struct Upload* u) {
    struct ZipEntry e, info; int found = 0, rc; const char* wrong; char hash[17];
    if (zip_open(zip_look, zip_get, u, u->size)) return "this is not a .zip file, or it is damaged";
    while ((rc = zip_next(zip_look, &e)) > 0) if (!e.folder && same(e.name, "APPBOX.INI")) { info = e; found = 1; }
    if (rc) return "the .zip is damaged, or has names or packing that are not allowed";
    if (!found) return "there is no APPBOX.INI in the .zip: this is no app for SDOSAppBox";
    if (info.size > MANIFEST_MAX) return "APPBOX.INI is too big";
    struct Manifest m = {k->mem_alloc(info.size + 4), 0}; if (!m.p) return "not enough memory";
    clear(&u->app, sizeof(u->app)); rc = zip_extract(zip_look, &info, manifest_put, &m);
    for (int i = 0; i < 4; i++) m.p[info.size + (u32)i] = 0;
    wrong = rc ? "the .zip is damaged" : manifest_read(m.p, &u->app);
    k->mem_free(m.p); if (wrong) return wrong;
    int main_found = 0; found = !u->app.icon[0] || same(u->app.icon, "none"); u->unpacked = 0;
    if (zip_open(zip_look, zip_get, u, u->size)) return "the .zip is damaged";
    while (zip_next(zip_look, &e) > 0) {
        if (e.folder) continue;
        if (same(e.name, u->app.main)) main_found = 1;
        if (same(e.name, u->app.icon)) found = 1;
        if (u->unpacked + e.size < u->unpacked) return "the app is too big";
        u->unpacked += e.size;
    }
    if (!main_found) return "the MAIN program in APPBOX.INI is not in the .zip";
    if (!found) return "the ICON in APPBOX.INI is not in the .zip";
    sha_name(&u->sha, hash);
    if (join(u->app.folder, u->app.id, "/", u->app.version, sizeof(u->app.folder))) return "the ID is too long";
    append(u->app.folder, "-", sizeof(u->app.folder)); append(u->app.folder, hash, sizeof(u->app.folder));
    u->app.uid = u->uid;
    return 0;
}
static int handle(u32 timeout_ms);
struct File { char path[256]; u32 used, chunks; u32 looked; struct Upload* u; };
static int file_put(struct File* f) {
    int rc = f->chunks++ ? k->fs_append_file(f->path, file_buffer, f->used) : k->fs_write_file(f->path, file_buffer, f->used);
    f->used = 0; return rc;
}
static int unpack_put(void* user, const void* data, u32 n) {
    struct File* f = user; f->u->written += n;
    for (const u8* from = data; n;) {
        u32 part = file_room - f->used; if (part > n) part = n;
        u8* to = file_buffer + f->used;
        for (u32 i = 0; i < part; i++) to[i] = from[i];
        f->used += part; from += part; n -= part;
        if (f->used == file_room && file_put(f)) return -1;
    }
    if (now() - f->looked >= 50) { f->looked = now(); (void)collect(1); while (!handle(0)) {} }       /* others need not wait */
    return 0;
}
static const char* unpack(struct Upload* u, const char* to) {
    struct ZipEntry e; struct File f; int rc;
    if (delete_folder(to) || k->fs_mkdir(to)) return "the folder for the app cannot be made";
    if (zip_open(zip, zip_get, u, u->size)) return "the .zip is damaged";
    f.looked = now(); f.u = u; u->written = 0;
    while ((rc = zip_next(zip, &e)) > 0) {
        if (join(f.path, to, "/", e.name, sizeof(f.path))) return "a name in the .zip is too long";
        for (usize i = length(to) + 1; f.path[i]; i++) if (f.path[i] == '/') {
            f.path[i] = 0; rc = make(f.path); f.path[i] = '/';
            if (rc) return "a folder cannot be made; is the drive full?";
        }
        if (e.folder) { if (make(f.path)) return "a folder cannot be made; is the drive full?"; continue; }
        f.used = f.chunks = 0;
        if (zip_extract(zip, &e, unpack_put, &f)) return "a file in the .zip is damaged, or the drive is full";
        if ((f.used || !f.chunks) && file_put(&f)) return "a file cannot be written; is the drive full?";
    }
    return rc ? "the .zip is damaged" : 0;
}

/* ---- answers ---- */
static int reply(u32 call, const struct AppBoxMessage* m) {
    if (&mail->m != m) mail->m = *m;
    mail->ipc.id = call; mail->ipc.length = sizeof(mail->m); mail->ipc.capacity = (u32)(mail_size - sizeof(mail->ipc));
    return k->ipc_control(IPC_REPLY, &mail->ipc, mail_size);
}
static void finish(struct Upload* u, int result, const char* text) {
    static struct AppBoxMessage m;
    clear(&m, sizeof(m)); m.size = sizeof(m); m.op = APPBOX_INSTALL; m.result = result;
    copy(m.id, u->app.id, sizeof(m.id)); copy(m.version, u->app.version, sizeof(m.version)); copy(m.name, u->app.name, sizeof(m.name)); copy(m.text, text, sizeof(m.text));
    if (u->call) (void)reply(u->call, &m);
    if (u->picture[0]) (void)k->fs_delete_file(u->picture);
    if (u->data) { k->mem_free(u->data); u->data = 0; } else (void)k->fs_delete_file(u->path);
    if (u->prompt > 0 && u->state == APPROVED) {            /* its window asks for this in a moment */
        u->state = DONE; u->pid = 0; u->call = 0; u->seen = now(); copy(u->text, result ? text : "", sizeof(u->text)); return;
    }
    if (u->prompt > 0) (void)k->proc_kill(u->prompt);
    clear(u, sizeof(*u));
}
static void install(struct Upload* u) {
    char temporary[64], place[256], parent[256], old[128] = ""; const char* wrong = 0;
    struct App* a = app_find(u->uid, u->app.id);
    if (a && app_close(a)) { finish(u, APPBOX_BUSY, "The app is running. Close it first."); return; }
    if (join(place, APPS "/", u->app.folder, "", sizeof(place)) || join(parent, APPS "/", u->app.id, "", sizeof(parent))) { finish(u, APPBOX_INVALID, "The ID is too long."); return; }
    copy(temporary, u->path, sizeof(temporary)); append(temporary, ".new", sizeof(temporary));
    if (!k->fs_is_dir(place)) {
        for (file_room = FILE_BUFFER; !(file_buffer = k->mem_alloc(file_room)) && file_room > 65536; file_room /= 2) {}
        (void)collect(1); wrong = file_buffer ? unpack(u, temporary) : "not enough memory";
        if (file_buffer) k->mem_free(file_buffer);
        /* All of it is on the drive before the list says that it is there. */
        if (collect(0) && !wrong) wrong = "the drive could not be written";
        if (!wrong && (make(parent) || k->fs_rename(temporary, place))) wrong = "the finished folder cannot be moved to its place";
        if (wrong) {
            char text[256] = "Not installed: "; append(text, wrong, sizeof(text)); append(text, ".", sizeof(text));
            (void)delete_folder(temporary); (void)k->fs_rmdir(parent); finish(u, APPBOX_FAILED, text); return;
        }
    }
    a = app_find(u->uid, u->app.id);                    /* calls in between may have moved it */
    if (a && app_close(a)) { folder_unused(u->app.folder); finish(u, APPBOX_BUSY, "The app is running. Close it first."); return; }
    if (a) { copy(old, a->folder, sizeof(old)); u->app.granted = a->granted; u->app.refused = a->refused; }
    else {
        struct App* list = more(apps, app_count, &app_room, sizeof(*apps));
        if (!list) { folder_unused(u->app.folder); finish(u, APPBOX_FAILED, "Not installed: not enough memory."); return; }
        apps = list; a = &apps[app_count++];
    }
    *a = u->app;
    if (save()) { finish(u, APPBOX_FAILED, "The list of apps could not be saved: the app may be gone after a restart."); return; }
    finish(u, 0, "Installed.");
    folder_unused(old);                                 /* nobody waits for this */
}

/* ---- calls ---- */
static struct Upload* upload_find(const struct IpcMessage* c, u32 token) {
    for (int i = 0; i < UPLOADS; i++) if (uploads[i].state == FILLING && uploads[i].token == token && uploads[i].pid == c->pid && uploads[i].caller == c->uid) return &uploads[i];
    return 0;
}
static int refuse(struct AppBoxMessage* m, int result, const char* text) { copy(m->text, text, sizeof(m->text)); return result; }
/* The user it is about: user in the message, or the caller. */
static int target(const struct IpcMessage* c, struct AppBoxMessage* m, struct UserInfo* u) {
    if (!m->user[0]) return user_find(0, c->owner, u) ? refuse(m, APPBOX_NOT_FOUND, "You have no account.") : 0;
    if (user_find(m->user, 0, u)) return refuse(m, APPBOX_NOT_FOUND, "There is no user with this name.");
    return u->uid == c->owner || installer(c) ? 0 : refuse(m, APPBOX_DENIED, "Only administrators can do this for others.");
}
/* The icon for the question. Without one, or with a big one, the window draws its own. */
static void picture_unpack(struct Upload* u) {
    struct ZipEntry e; char path[64];
    if (!u->app.icon[0] || same(u->app.icon, "none") || zip_open(zip_look, zip_get, u, u->size)) return;
    while (zip_next(zip_look, &e) > 0) {
        if (e.folder || !same(e.name, u->app.icon)) continue;
        if (!e.size || e.size > 262144U) return;
        struct Manifest m = {k->mem_alloc(e.size), 0}; if (!m.p) return;
        copy(path, u->path, sizeof(path)); append(path, ".ico", sizeof(path));
        if (!zip_extract(zip_look, &e, manifest_put, &m) && !k->fs_write_file(path, m.p, e.size)) copy(u->picture, path, sizeof(u->picture));
        k->mem_free(m.p); return;
    }
}
/* A window (or text) on the screen of the program pid. */
static int show(int pid, u32 token) {
    struct UserLaunchOnRequest r = {.size = sizeof(r), .uid = 0, .pid = pid}; struct UserLaunchResult result = {0};
    copy(r.path, APPBOX_PROMPT, sizeof(r.path)); append_number(r.args, token, sizeof(r.args));
    return k->user_control(USER_RUN_ON, (const struct UserRequest*)&r, (struct UserInfo*)&result, sizeof(result)) ? 0 : result.pid;
}
/* 1: the answer comes later. */
static int begin_install(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct UserInfo who;
    struct Upload* u = upload_find(c, m->number);
    if (!u || u->got != u->size) return refuse(m, APPBOX_INVALID, "The file did not arrive completely.");
    int rc = target(c, m, &who); if (rc) return rc;
    u->uid = who.uid; u->call = c->id;
    const char* wrong = examine(u);
    if (wrong) { char text[256] = "Not installed: "; append(text, wrong, sizeof(text)); append(text, ".", sizeof(text)); finish(u, APPBOX_INVALID, text); return 1; }
    const struct App* old = app_find(u->uid, u->app.id);
    if (old && equal(old->folder, u->app.folder)) { finish(u, 0, "This version is already installed."); return 1; }
    if ((m->flags & APPBOX_NO_PROMPT) && installer(c)) { u->state = APPROVED; return 1; }
    struct UserInfo caller = {0}; struct UserRequest p = {.pid = c->pid}; char* t = u->text; usize n = sizeof(u->text);
    copy(t, u->app.name, n); append(t, " ", n); append(t, u->app.version, n); append(t, "\n", n); append(t, u->app.id, n); append(t, "\n\n", n);
    if (u->app.groups[0]) { append(t, "It asks for the rights of: ", n); append(t, u->app.groups, n); append(t, "\n", n); }       /* first: it must not fall off the end */
    if (old) { append(t, "Replaces version ", n); append(t, old->version, n); append(t, " and gets its data.\n", n); } else append(t, "A new app.\n", n);
    append(t, "Size: ", n); append_number(t, u->unpacked / 1024 + 1, n); append(t, " KiB\nFor the user ", n); append(t, who.name, n); append(t, "\n", n);
    if (!k->user_control(USER_PROCESS, &p, &caller, sizeof(caller))) { append(t, c->uid != c->owner ? "Asked for by the app " : "Asked for by ", n); append(t, caller.name, n); append(t, "\n", n); }
    append(t, "It can read its own files and write its own data folder.\n", n);
    /* The window shows the name and the size, and more only where it is not the usual case. */
    char* s = u->notes; n = sizeof(u->notes);
    if (old) { append(s, "Replaces ", n); append(s, old->version, n); append(s, ", gets its data and permissions.\n", n); }
    if (who.uid != c->owner) { append(s, "For the user ", n); append(s, who.name, n); append(s, ".\n", n); }
    if (c->uid != c->owner) { append(s, "Asked for by the app ", n); append(s, caller.name, n); append(s, ".\n", n); }
    if (u->app.groups[0]) { copy(u->rights, "Wants the rights of: ", sizeof(u->rights)); append(u->rights, u->app.groups, sizeof(u->rights)); }
    picture_unpack(u);
    if ((u->prompt = show(c->pid, u->token)) <= 0) { finish(u, APPBOX_FAILED, "Not installed: the question could not be shown."); return 1; }
    u->state = ASKING; u->seen = now();
    return 1;
}
/* ---- permissions ---- */
static int rights_apply(const struct App* a) {
    struct UserAppRequest r = {.size = sizeof(r), .auid = a->auid, .index = a->granted};
    return a->auid ? k->user_control(USER_APP_RIGHTS, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r)) : 0;
}
static const struct Right* right_find(const char* name) { for (usize i = 0; i < RIGHTS; i++) if (same(rights[i].name, name)) return &rights[i]; return 0; }
static struct App* app_calling(const struct IpcMessage* c) { for (usize i = 0; i < app_count; i++) if (c->uid != c->owner && apps[i].auid == c->uid) return &apps[i]; return 0; }
/* answer: 1 yes, 0 no, 2 none. */
static void ask_end(struct Ask* q, u32 answer) {
    static struct AppBoxMessage m; struct App* a = 0;
    for (usize i = 0; i < app_count; i++) if (apps[i].auid == q->auid) a = &apps[i];
    clear(&m, sizeof(m)); m.size = sizeof(m); m.op = APPBOX_PERMISSION; m.result = APPBOX_REFUSED;
    if (a && answer == 2) a->later |= q->right->bit;
    else if (a) {
        if (answer) { a->granted |= q->right->bit; a->refused &= ~q->right->bit; } else { a->refused |= q->right->bit; a->granted &= ~q->right->bit; }
        (void)save(); if (!rights_apply(a) && answer) m.result = 0;
    }
    (void)reply(q->call, &m); if (q->prompt > 0) (void)k->proc_kill(q->prompt);
    clear(q, sizeof(*q));
}
/* An app asks. One question at a time, and none again that was answered: 1, the answer comes later. */
static int permission_ask(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct App* a = app_calling(c); const struct Right* right = right_find(m->key); struct Ask* q = 0;
    if (!a) return refuse(m, APPBOX_DENIED, "Only apps of SDOSAppBox ask for permissions.");
    if (!right) return refuse(m, APPBOX_INVALID, "There is no permission with this name.");
    if (a->granted & right->bit) return rights_apply(a) ? APPBOX_FAILED : 0;
    if ((a->refused | a->later) & right->bit) return APPBOX_REFUSED;
    for (int i = 0; i < ASKS; i++) { if (!asks[i].token) { if (!q) q = &asks[i]; } else if (asks[i].auid == c->uid) return APPBOX_BUSY; }
    if (!q) return APPBOX_BUSY;
    q->token = ++next_token; q->call = c->id; q->auid = c->uid; q->pid = c->pid; q->right = right; q->seen = now();
    if ((q->prompt = show(c->pid, q->token)) <= 0) { clear(q, sizeof(*q)); return refuse(m, APPBOX_FAILED, "The question could not be shown."); }
    return 1;
}
static void question_about(const struct Ask* q, struct AppBoxMessage* m) {
    const struct App* a = 0; for (usize i = 0; i < app_count; i++) if (apps[i].auid == q->auid) a = &apps[i];
    m->flags = 1; copy(m->key, q->right->name, sizeof(m->key)); copy(m->args, q->right->text, sizeof(m->args));
    if (!a) return;
    copy(m->name, a->name, sizeof(m->name)); copy(m->id, a->id, sizeof(m->id));
    if (a->icon[0] && !same(a->icon, "none")) { (void)join(m->icon, APPS "/", a->folder, "/", sizeof(m->icon)); append(m->icon, a->icon, sizeof(m->icon)); }
}
static int permission_change(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct UserInfo u; int rc = target(c, m, &u); if (rc) return rc;
    struct App* a = app_find(u.uid, m->id); const struct Right* right = right_find(m->key);
    if (!a) return refuse(m, APPBOX_NOT_FOUND, "This user has no app with this ID.");
    if (m->op == APPBOX_PERMISSION_SET) {
        if (!right) return refuse(m, APPBOX_INVALID, "There is no permission with this name.");
        a->granted &= ~right->bit; a->refused &= ~right->bit; a->later &= ~right->bit;
        if (m->index == 1) a->granted |= right->bit; else if (!m->index) a->refused |= right->bit;
        if (rights_apply(a) || save()) return refuse(m, APPBOX_FAILED, "The change could not be saved.");
    }
    m->number = a->granted; m->flags = a->refused; copy(m->name, a->name, sizeof(m->name)); return 0;
}
static int open_app(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct UserInfo u; struct UserAppRequest r = {.size = sizeof(r)}; char folder[256], link[256];
    struct App* a = app_find(c->owner, m->id);
    if (c->uid != c->owner) return APPBOX_DENIED;
    if (!a) return refuse(m, APPBOX_NOT_FOUND, "You have no app with this ID.");
    const struct Icon* icon = m->key[0] ? icon_find(c->owner, a->id, m->key) : 0;
    if (user_find(0, c->owner, &u)) return APPBOX_NOT_FOUND;
    int alive = 0;
    if (a->auid) for (r.index = 0; !alive; r.index++) {
        struct UserAppRequest q = {.size = sizeof(q), .index = r.index};
        if (k->user_control(USER_APP_LIST, (const struct UserRequest*)&q, (struct UserInfo*)&q, sizeof(q))) break;
        alive = q.auid == a->auid && q.owner == c->owner;
    }
    if (!alive) {
        a->auid = 0; clear(&r, sizeof(r)); r.size = sizeof(r); r.owner = c->owner;
        /* Two folders in the home. A link there could lead anywhere: nothing is made behind one. */
        if (join(folder, u.home, "/", APPBOX_DATA_FOLDER, sizeof(folder)) || !k->fs_readlink(folder, link, sizeof(link)) || make(folder) ||
            length(folder) + 1 + length(a->id) >= sizeof(folder)) return refuse(m, APPBOX_FAILED, "The data folder of the app cannot be made in your home.");
        append(folder, "/", sizeof(folder)); append(folder, a->id, sizeof(folder));
        if (!k->fs_readlink(folder, link, sizeof(link)) || make(folder)) return refuse(m, APPBOX_FAILED, "The data folder of the app cannot be made in your home.");
        copy(r.name, "app-", sizeof(r.name));
        for (usize i = 0; a->id[i] && i + 5 < sizeof(r.name); i++) { r.name[4 + i] = a->id[i] == '.' ? '-' : a->id[i]; r.name[5 + i] = 0; }
        copy(r.home, folder, sizeof(r.home));
        (void)join(r.grants[0].path, APPS "/", a->folder, "", sizeof(r.grants[0].path)); copy(r.grants[1].path, folder, sizeof(r.grants[1].path)); r.grants[1].write = 1;
        if (k->user_control(USER_APP_CREATE, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r))) return refuse(m, APPBOX_FAILED, "The app user could not be made. Is the app still complete?");
        a->auid = r.auid; a->later = 0; (void)rights_apply(a);
        /* The groups that it asked for, as far as its person has them. */
        for (const char* s = a->groups; *s;) {
            char name[32]; usize n = 0;
            while (*s == ' ' || *s == ',') s++;
            while (*s && *s != ' ' && *s != ',') { if (n + 1 < sizeof(name)) name[n++] = *s; s++; }
            name[n] = 0; if (!n || (!u.superadmin && !has_word(u.groups, name))) continue;
            copy(r.group, name, sizeof(r.group)); (void)k->user_control(USER_APP_GROUP_ADD, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r));
        }
    }
    m->auid = a->auid; m->flags = a->terminal ? APPBOX_TERMINAL : 0; copy(m->args, icon ? icon->args : a->args, sizeof(m->args)); copy(m->name, a->name, sizeof(m->name));
    if (join(m->path, APPS "/", a->folder, "/", sizeof(m->path)) || length(m->path) + length(a->main) >= sizeof(m->path)) return APPBOX_FAILED;
    append(m->path, a->main, sizeof(m->path)); return 0;
}
static int remove_app(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct UserInfo u; char folder[128]; int rc = target(c, m, &u); if (rc) return rc;
    struct App* a = app_find(u.uid, m->id);
    if (!a) return refuse(m, APPBOX_NOT_FOUND, "This user has no app with this ID.");
    if (app_close(a)) return refuse(m, APPBOX_BUSY, "The app is running. Close it first.");
    copy(folder, a->folder, sizeof(folder)); copy(m->name, a->name, sizeof(m->name)); *a = apps[--app_count];
    for (usize i = 0; i < icon_count;) if (icons[i].uid == u.uid && equal(icons[i].id, m->id)) icons[i] = icons[--icon_count]; else i++;
    if (save()) return refuse(m, APPBOX_FAILED, "The list of apps could not be saved: the app may be back after a restart.");
    folder_unused(folder); return refuse(m, 0, "Removed. Its data folder stays.");
}
/* The n-th icon of a user: first those of all apps that did not change theirs, then the others. */
static int icon_list(const struct IpcMessage* c, struct AppBoxMessage* m) {
    u32 index = m->index;
    m->number = generation;
    if (c->uid != c->owner) return APPBOX_DENIED;
    if (index == 0xffffffffU) return APPBOX_NOT_FOUND;
    for (usize i = 0; i < app_count; i++) {
        const struct App* a = &apps[i];
        if (a->uid != c->owner || same(a->icon, "none") || icon_find(a->uid, a->id, "main") || index--) continue;
        copy(m->id, a->id, sizeof(m->id)); copy(m->key, "main", sizeof(m->key)); copy(m->name, a->name, sizeof(m->name)); m->icon[0] = 0;
        if (a->icon[0]) { (void)join(m->icon, APPS "/", a->folder, "/", sizeof(m->icon)); append(m->icon, a->icon, sizeof(m->icon)); }
        return 0;
    }
    for (usize i = 0; i < icon_count; i++) {
        const struct Icon* a = &icons[i];
        if (a->uid != c->owner || index--) continue;
        copy(m->id, a->id, sizeof(m->id)); copy(m->key, a->key, sizeof(m->key)); copy(m->name, a->name, sizeof(m->name)); copy(m->icon, a->icon, sizeof(m->icon));
        return 0;
    }
    return APPBOX_NOT_FOUND;
}
static int inside_path(const char* s) {               /* a relative path that does not leave its folder */
    if (!*s || *s == '/') return 0;
    for (usize i = 0; s[i]; i++) if ((!i || s[i - 1] == '/') && s[i] == '.' && s[i + 1] == '.') return 0;
    return 1;
}
/* Keys become part of a command line on the desktop: nothing that means something there. */
static int key_ok(const char* s) {
    usize n = 0;
    for (; s[n]; n++) if (!((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= '0' && s[n] <= '9') || (n && (s[n] == '-' || s[n] == '_')))) return 0;
    return n > 0;
}
static int icon_change(const struct IpcMessage* c, struct AppBoxMessage* m) {
    struct UserInfo u; struct App* a = app_calling(c); char picture[256] = "";
    if (!a) return refuse(m, APPBOX_DENIED, "Only apps of SDOSAppBox have icons here.");
    if (!key_ok(m->key) || !plain(m->name) || !plain(m->args) || !plain(m->icon)) return APPBOX_INVALID;
    struct Icon* old = icon_find(a->uid, a->id, m->key);
    if (m->op == APPBOX_ICON_REMOVE) {
        if (!old) return APPBOX_NOT_FOUND;
        *old = icons[--icon_count]; return save() ? APPBOX_FAILED : 0;
    }
    if (!m->name[0]) return APPBOX_INVALID;
    if (m->icon[0]) {
        const char* s = m->icon; int data = s[0] == '~' && s[1] == '/';
        if (data) s += 2;
        if (!inside_path(s) || user_find(0, a->uid, &u)) return refuse(m, APPBOX_INVALID, "icon: a file of the app, or ~/FILE in its data folder.");
        if (data ? join(picture, u.home, "/" APPBOX_DATA_FOLDER "/", a->id, sizeof(picture)) : join(picture, APPS "/", a->folder, "", sizeof(picture))) return APPBOX_INVALID;
        if (length(picture) + 1 + length(s) >= sizeof(picture)) return APPBOX_INVALID;
        append(picture, "/", sizeof(picture)); append(picture, s, sizeof(picture));
    }
    if (!old) {
        u32 count = 0; for (usize i = 0; i < icon_count; i++) if (icons[i].uid == a->uid && equal(icons[i].id, a->id)) count++;
        if (count >= ICONS) return refuse(m, APPBOX_FAILED, "An app can have 256 icons.");
        struct Icon* list = more(icons, icon_count, &icon_room, sizeof(*icons)); if (!list) return APPBOX_FAILED;
        icons = list; old = &icons[icon_count++]; clear(old, sizeof(*old)); old->uid = a->uid; copy(old->id, a->id, sizeof(old->id)); copy(old->key, m->key, sizeof(old->key));
    } else if (equal(old->name, m->name) && equal(old->args, m->args) && equal(old->icon, picture)) return 0;
    copy(old->name, m->name, sizeof(old->name)); copy(old->args, m->args, sizeof(old->args)); copy(old->icon, picture, sizeof(old->icon));
    return save() ? APPBOX_FAILED : 0;
}
/* 1: answered later, or nobody to answer. */
static int answer(const struct IpcMessage* c, struct AppBoxMessage* m, const u8* data, u32 size) {
    struct UserInfo u; int rc;
    if (m->op == APPBOX_BEGIN) {
        struct Upload* f = 0; int mine = 0;
        for (int i = 0; i < UPLOADS; i++) { if (!uploads[i].state) { if (!f) f = &uploads[i]; } else if (uploads[i].pid == c->pid) mine = 1; }
        if (!f || mine) return refuse(m, APPBOX_BUSY, "Other apps are being installed. Try again soon.");
        if (m->number < 22) return refuse(m, APPBOX_INVALID, "This is not a .zip file.");
        clear(f, sizeof(*f)); f->token = ++next_token; f->pid = c->pid; f->caller = c->uid; f->size = m->number; f->seen = now(); sha_start(&f->sha);
        copy(f->path, TEMPORARY "/", sizeof(f->path)); append_number(f->path, f->token, sizeof(f->path));
        if (f->size <= UPLOAD_MEMORY) f->data = k->mem_alloc(f->size);
        if (!f->data && k->fs_write_file(f->path, "", 0)) { clear(f, sizeof(*f)); return refuse(m, APPBOX_FAILED, "The drive for apps cannot be written."); }
        f->state = FILLING; m->number = f->token; return 0;
    }
    if (m->op == APPBOX_DATA) {
        struct Upload* f = upload_find(c, m->number);
        if (!f || size > f->size - f->got) return APPBOX_INVALID;
        if (f->data) for (u32 i = 0; i < size; i++) f->data[f->got + i] = data[i];
        else if (size && k->fs_append_file(f->path, data, size)) { f->call = 0; finish(f, APPBOX_FAILED, ""); return refuse(m, APPBOX_FAILED, "The file cannot be stored; is the drive full?"); }
        sha_add(&f->sha, data, size); f->got += size; f->seen = now(); return 0;
    }
    if (m->op == APPBOX_INSTALL) return begin_install(c, m);
    if (m->op == APPBOX_OPEN) return open_app(c, m);
    if (m->op == APPBOX_ICON_LIST) return icon_list(c, m);
    if (m->op == APPBOX_ICON_SET || m->op == APPBOX_ICON_REMOVE) return icon_change(c, m);
    if (m->op == APPBOX_PERMISSION) return permission_ask(c, m);
    if (m->op == APPBOX_QUESTION || m->op == APPBOX_ANSWER) {
        for (int i = 0; i < ASKS; i++) if (asks[i].token && asks[i].token == m->number && asks[i].prompt == c->pid && !c->uid) {
            if (m->op == APPBOX_QUESTION) { question_about(&asks[i], m); return 0; }
            u32 yes = m->index; m->result = 0; (void)reply(c->id, m);
            asks[i].prompt = 0; ask_end(&asks[i], yes); return 1;          /* the window ends by itself */
        }
        for (int i = 0; i < UPLOADS; i++) if (uploads[i].state == ASKING && uploads[i].token == m->number && uploads[i].prompt == c->pid && !c->uid) {
            if (m->op == APPBOX_QUESTION) { copy(m->text, uploads[i].text, sizeof(m->text)); copy(m->name, uploads[i].app.name, sizeof(m->name)); m->index = uploads[i].unpacked;
                copy(m->icon, uploads[i].picture, sizeof(m->icon)); copy(m->args, uploads[i].notes, sizeof(m->args)); copy(m->path, uploads[i].rights, sizeof(m->path)); return 0; }
            if (m->index == 1) uploads[i].state = APPROVED;     /* its window stays and shows the progress */
            else uploads[i].prompt = 0;                          /* it ends by itself */
            m->result = 0; (void)reply(c->id, m);
            if (uploads[i].state != APPROVED) finish(&uploads[i], APPBOX_REFUSED, "Not installed: the answer was no.");
            return 1;
        }
        return APPBOX_DENIED;
    }
    if (m->op == APPBOX_PROGRESS) {
        for (int i = 0; i < UPLOADS; i++) {
            struct Upload* u = &uploads[i];
            if ((u->state != APPROVED && u->state != DONE) || u->token != m->number || u->prompt != c->pid || c->uid) continue;
            /* The last part is for the folders and the list, which are written at the end. */
            u32 part = u->written / (u->unpacked / 950 + 1);
            m->flags = u->state == DONE; m->index = m->flags ? 1000 : part < 950 ? part : 950;
            if (m->flags) { copy(m->text, u->text, sizeof(m->text)); clear(u, sizeof(*u)); }
            return 0;
        }
        return APPBOX_NOT_FOUND;
    }
    if (c->uid != c->owner) return APPBOX_DENIED;        /* an app does not see the others */
    if (m->op == APPBOX_PERMISSION_SET || m->op == APPBOX_PERMISSION_GET) return permission_change(c, m);
    if (m->op == APPBOX_REMOVE) return remove_app(c, m);
    if (m->op != APPBOX_LIST) return APPBOX_INVALID;
    if ((rc = target(c, m, &u))) return rc;
    u32 index = m->index;
    for (usize i = 0; i < app_count; i++) if (apps[i].uid == u.uid && !index--) {
        copy(m->id, apps[i].id, sizeof(m->id)); copy(m->version, apps[i].version, sizeof(m->version)); copy(m->name, apps[i].name, sizeof(m->name));
        (void)join(m->path, APPS "/", apps[i].folder, "", sizeof(m->path)); m->auid = apps[i].auid; return 0;
    }
    return APPBOX_NOT_FOUND;
}
/* Waits for one call. -1: none came. */
static int handle(u32 timeout_ms) {
    struct IpcMessage* c = &mail->ipc; struct AppBoxMessage* m = &mail->m;
    c->size = sizeof(*c); c->timeout_ms = timeout_ms; c->capacity = (u32)(mail_size - sizeof(*c)); copy(c->port, APPBOX_PORT, sizeof(c->port));
    int rc = k->ipc_control(IPC_RECEIVE, c, mail_size);
    if (rc == IPC_NO_PORT) return -2;
    if (rc) return -1;
    struct IpcMessage from = *c; u32 size = c->length;
    if (size < sizeof(*m) || m->size != sizeof(*m)) { clear(m, sizeof(*m)); m->result = APPBOX_INVALID; (void)reply(from.id, m); return 0; }
    m->id[sizeof(m->id) - 1] = m->version[sizeof(m->version) - 1] = m->name[sizeof(m->name) - 1] = m->key[sizeof(m->key) - 1] = m->user[sizeof(m->user) - 1] = 0;
    m->path[sizeof(m->path) - 1] = m->args[sizeof(m->args) - 1] = m->icon[sizeof(m->icon) - 1] = m->text[sizeof(m->text) - 1] = 0;
    rc = answer(&from, m, (const u8*)(m + 1), size - (u32)sizeof(*m));
    if (rc != 1) { m->result = rc; (void)reply(from.id, m); }
    return 0;
}
static int alive(int pid) { struct ProcessInfo p; for (usize i = 0; k->proc_list(i, &p) > 0; i++) if (p.pid == pid && p.state != PROC_STATE_EXITED) return 1; return 0; }
static void look_after(void) {
    for (int i = 0; i < UPLOADS; i++) {
        struct Upload* u = &uploads[i];
        if (u->state == APPROVED) install(u);
        else if (u->state == DONE) { if (!alive(u->prompt) || now() - u->seen > 60000) clear(u, sizeof(*u)); }
        else if (u->state && !alive(u->pid)) { u->call = 0; finish(u, 0, ""); }
        else if (u->state == FILLING && now() - u->seen > 60000) finish(u, 0, "");
        else if (u->state == ASKING && !alive(u->prompt)) finish(u, APPBOX_REFUSED, "Not installed: the question was closed.");
        else if (u->state == ASKING && now() - u->seen > 600000) finish(u, APPBOX_REFUSED, "Not installed: nobody answered.");
    }
    for (int i = 0; i < ASKS; i++) if (asks[i].token && (!alive(asks[i].pid) || !alive(asks[i].prompt) || now() - asks[i].seen > 600000)) ask_end(&asks[i], 2);
}
/* Everybody may read the programs, nobody else the rest; an administrator can change that later. */
static int rule(const char* path, int read) {
    struct UserPermissionRequest r = {.size = sizeof(r)}; copy(r.path, path, sizeof(r.path));
    if (!k->user_control(USER_PERMISSION_GET, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r))) return 0;
    r.index = r.kind = r.id = 0; r.read = read; r.write = 0; r.ring0 = -1;
    return k->user_control(USER_PERMISSION_SET, (const struct UserRequest*)&r, 0, 0);
}
void app_main(const struct KernelApi* api) {
    struct UserInfo self; k = api;
    if (!k->user_control || !k->ipc_control || !k->uptime_ms || !k->storage_control || k->user_control(USER_CURRENT, 0, &self, sizeof(self)) || self.uid) { k->print("SDOSAppBox: this service is started by SDOS as _system.\n"); return; }
    mail_size = sizeof(struct IpcMessage) + IPC_DATA_MAX;
    if (!(mail = k->mem_alloc(mail_size)) || !(zip = k->mem_alloc(sizeof(*zip))) || !(zip_look = k->mem_alloc(sizeof(*zip_look)))) { k->print("SDOSAppBox: not enough memory.\n"); return; }
    clear(mail, sizeof(*mail)); mail->ipc.size = sizeof(mail->ipc); copy(mail->ipc.port, APPBOX_PORT, sizeof(mail->ipc.port));
    int rc = k->ipc_control(IPC_OPEN, &mail->ipc, sizeof(mail->ipc));
    if (rc) { k->print(rc == IPC_TAKEN ? "SDOSAppBox: it runs already.\n" : "SDOSAppBox: the port cannot be opened.\n"); return; }
    if (make("/data") || make(ROOT) || rule(ROOT, 0) || make(APPS) || rule(APPS, 1) || delete_folder(TEMPORARY) || make(TEMPORARY)) { k->print("SDOSAppBox: " ROOT " cannot be prepared.\n"); return; }
    if (load_file(STATE) && load_file(STATE_NEW)) {
        app_count = icon_count = 0;
        if (k->fs_is_file(STATE) || k->fs_is_file(STATE_NEW)) { k->print("SDOSAppBox: " STATE " is damaged. The service stops, to lose nothing.\n"); return; }
    }
    struct UserRequest group = {0}; copy(group.group, APPBOX_ADMIN_GROUP, sizeof(group.group)); (void)k->user_control(USER_GROUP_ADD, &group, 0, 0);     /* or it is there */
    generation = now() + 1; forget_users();
    for (;;) {
        int busy = 0; for (int i = 0; i < UPLOADS; i++) if (uploads[i].state) busy = 1;
        for (int i = 0; i < ASKS; i++) if (asks[i].token) busy = 1;
        if (handle(busy ? 250 : IPC_FOREVER) == -2) nap(100);
        look_after();
    }
}
