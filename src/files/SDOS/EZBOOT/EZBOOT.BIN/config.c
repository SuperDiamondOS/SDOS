#include "ezboot.h"

int ez_equal(const char* a, const char* b) {
    if (!a || !b) return a == b;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

void ez_copy(char* dst, const char* src, usize cap) {
    usize n = 0;
    if (!cap) return;
    while (src[n] && n + 1 < cap) { dst[n] = src[n]; n++; }
    dst[n] = 0;
}

void ez_wipe(void* p, usize n) {
    volatile u8* bytes = p;
    while (n--) *bytes++ = 0;
}

static void space(const char** p) {
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') ++*p;
}

static int string(const char** p, char* out, usize cap) {
    usize n = 0;
    if (**p != '"') return -1;
    ++*p;
    while (**p && **p != '"') {
        char c = *(*p)++;
        if (c == '\\') {
            c = **p;
            if (c != '"' && c != '\\' && c != '/') return -1;
            ++*p;
        }
        if ((u8)c < 32 || n + 1 >= cap) return -1;
        out[n++] = c;
    }
    if (**p != '"') return -1;
    ++*p;
    out[n] = 0;
    return 0;
}

/* Flat string-valued objects only. Never expose a value from invalid JSON. */
int ez_json_string(const char* json, const char* wanted, char* out, usize cap) {
    char key[64], value[512], selected[512], seen[16][64];
    unsigned count = 0;
    int found = 0;
    if (!out || !cap) return -1;
    *out = 0;
    if (!json || !wanted) return -1;
    const char* p = json;
    space(&p);
    if (*p != '{') return -1;
    p++;
    space(&p);
    if (*p != '}') for (;;) {
        if (count == 16 || string(&p, key, sizeof(key))) return -1;
        for (unsigned i = 0; i < count; i++)
            if (ez_equal(seen[i], key)) return -1;
        ez_copy(seen[count++], key, sizeof(key));
        space(&p);
        if (*p != ':') return -1;
        p++;
        space(&p);
        if (string(&p, value, sizeof(value))) return -1;
        if (ez_equal(key, wanted)) {
            usize n = 0;
            while (value[n]) n++;
            if (n >= cap) return -1;
            ez_copy(selected, value, sizeof(selected));
            found = 1;
        }
        space(&p);
        if (*p == '}') break;
        if (*p != ',') return -1;
        p++;
        space(&p);
    }
    p++;
    space(&p);
    if (*p) return -1;
    if (found) ez_copy(out, selected, cap);
    return found;
}

static int fits(const char* text, usize cap) {
    if (!text) return 0;
    for (usize i = 0; i < cap; i++) if (!text[i]) return 1;
    return 0;
}

int ez_launch(const struct KernelApi* a, u32 uid, const char* path, const char* args) {
    struct UserLaunchRequest request = {.size = sizeof(request), .uid = uid};
    struct UserLaunchResult result = {0};
    if (!args) args = "";
    if (!a || !a->user_control || !fits(path, sizeof(request.path)) ||
        path[0] != '/' || !fits(args, sizeof(request.args))) return USER_INVALID;
    ez_copy(request.path, path, sizeof(request.path));
    ez_copy(request.args, args, sizeof(request.args));
    int rc = a->user_control(USER_RUN_AS, (const struct UserRequest*)&request,
                             (struct UserInfo*)&result, sizeof(result));
    ez_wipe(&request, sizeof(request));
    if (rc) return rc;
    if (result.size != sizeof(result) || result.uid != uid || result.pid <= 0)
        return USER_IO_ERROR;
    return result.pid;
}
