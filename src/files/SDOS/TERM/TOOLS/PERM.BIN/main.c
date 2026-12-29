/* PERM: the permission rules of a file or folder (USER_PERMISSION_GET and _SET). */
#include "user_api.h"
static const struct KernelApi* k;
static int equal(const char* a, const char* b) { for (; *a && *b; a++, b++) { char c = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a; if (c != *b) return 0; } return *a == *b; }
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static void copy(char* to, const char* from, usize size) { usize n = 0; while (from[n] && n + 1 < size) { to[n] = from[n]; n++; } to[n] = 0; }
static void number(u32 v) { char t[12]; int n = 11; t[n] = 0; do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v); k->print(t + n); }
static int word(const char** at, char* out, usize size) {
    const char* s = *at; char quote = 0; usize n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return 0;
    if (*s == '"' || *s == '\'') quote = *s++;
    while (*s && (quote ? *s != quote : *s != ' ' && *s != '\t')) { if (n + 1 < size) out[n++] = *s; s++; }
    if (quote && *s) s++;
    out[n] = 0; *at = s; return 1;
}
/* A user (kind 1) or group (2) by name or number: name or id is filled in. */
static int who(u32 kind, char* name, u32* id) {
    struct UserRequest r = {0}; struct UserInfo u;
    for (; r.index < 100000; r.index++) {
        if (k->user_control(kind == 1 ? USER_LIST : USER_GROUP_LIST, &r, &u, sizeof(u))) { if (kind == 2 && r.index < 16) continue; return -1; }
        if (name[0] ? same(u.name, name) : u.uid == *id) { copy(name, u.name, 32); *id = u.uid; return 0; }
    }
    return -1;
}
static void right(const char* name, int value) { if (value >= 0) { k->print(value ? " +" : " -"); k->print(name); } }
void app_main(const struct KernelApi* api) {
    struct UserPermissionRequest r = {.size = sizeof(r), .read = -1, .write = -1, .ring0 = -1}; char kind[32], name[32] = "", item[16]; int any = 0, rc = 0;
    k = api; const char* s = k->get_command_line();
    if (!word(&s, r.path, sizeof(r.path))) goto help;
    if (r.path[0] != '/') { k->print("PERM: the path must start with /.\n"); return; }
    if (!word(&s, kind, sizeof(kind))) {
        for (;; r.index++) {
            rc = k->user_control(USER_PERMISSION_GET, (const struct UserRequest*)&r, (struct UserInfo*)&r, sizeof(r));
            if (rc) break;
            name[0] = 0; k->print(r.kind == 0 ? "EVERYONE" : r.kind == 1 ? "USER " : "GROUP ");
            if (r.kind) { if (!who(r.kind, name, &r.id)) k->print(name); else number(r.id); }
            right("read", r.read); right("write", r.write); right("ring0", r.ring0); k->print("\n");
        }
        if (rc == USER_NOT_FOUND) { if (!r.index) k->print("No rules here: those of the folder above count.\n"); return; }
    } else {
        r.kind = equal(kind, "USER") ? 1 : equal(kind, "GROUP") ? 2 : 0;
        if (!r.kind && !equal(kind, "EVERYONE")) goto help;
        if (r.kind) {
            if (!word(&s, name, sizeof(name))) goto help;
            if (name[0] >= '0' && name[0] <= '9') { for (const char* c = name; *c >= '0' && *c <= '9'; c++) r.id = r.id * 10 + (u32)(*c - '0'); }
            else if (who(r.kind, name, &r.id)) { k->print("PERM: there is no "); k->print(name); k->print(".\n"); return; }
        }
        while (word(&s, item, sizeof(item))) {
            if (equal(item, "REMOVE")) { any = 1; continue; }
            if (item[0] != '+' && item[0] != '-') goto help;
            int* to = equal(item + 1, "READ") ? &r.read : equal(item + 1, "WRITE") ? &r.write : equal(item + 1, "RING0") ? &r.ring0 : 0;
            if (!to) goto help;
            *to = item[0] == '+'; any = 1;
        }
        if (!any) goto help;
        rc = k->user_control(USER_PERMISSION_SET, (const struct UserRequest*)&r, 0, 0);
        if (!rc) { k->print("OK\n"); return; }
    }
    static const char* const errors[] = {"it failed", "administrators only", "this place or rule is not possible", "no such file, folder or rule", "it exists already", "the drive could not be read or written", "busy", "too many rules"};
    k->print("PERM: "); k->print(errors[rc < 0 && rc >= -7 ? -rc : 0]); k->print(".\n"); return;
help:
    k->print("PERM /path                                       list the rules of exactly this path\n"
             "PERM /path EVERYONE|USER name|GROUP name [+|-]read [+|-]write [+|-]ring0\n"
             "PERM /path EVERYONE|USER name|GROUP name REMOVE\n"
             "A rule replaces the one for the same people; what it does not name stays as in the folder above.\n"
             "ring0: to run this program or load this library when it is ring 0 code, e.g.\n"
             "  PERM /SDOS/GUI/GAMES/SNAKE.BIN EVERYONE -ring0\n  PERM /SDOS/GUI/GAMES/SNAKE.BIN USER alice +ring0\nAdministrators can always do everything.\n");
}