#include "user_api.h"
#include "http_client.h"

#define CURL_URL_MAX 1024U
#define CURL_BODY_MAX 8192U

typedef int (*http_get_fn)(const struct KernelApi*, const char*, char*, usize,
                           usize*);
typedef int (*http_get_ex_fn)(const struct KernelApi*, const char*, char*, usize,
                              usize*, int, int*, char*, usize);
typedef int (*http_request_fn)(const struct KernelApi*, const char*, char*, usize,
                               int, struct HttpResponse*);

/* Applications currently enter through the kernel's shared call stack. Keep
 * response and command buffers in .bss so a network request cannot exhaust it. */
static char g_command_line[1024];
static char g_token[CURL_URL_MAX];
static char g_url[CURL_URL_MAX];
static char g_output_path[128];
static char g_body[CURL_BODY_MAX];
static char g_location[CURL_URL_MAX];

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static void copy_string(char* dst, const char* src, usize cap) {
    usize i = 0;
    if (!dst || cap == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int strings_equal(const char* a, const char* b) {
    usize i = 0;
    while (a && b && a[i] && b[i]) {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a && b && a[i] == 0 && b[i] == 0;
}

static int next_token(char** cursor, char* out, usize cap) {
    char* p;
    usize len = 0;

    if (!cursor || !*cursor || !out || cap == 0U) {
        return 0;
    }
    p = *cursor;
    while (*p && is_space(*p)) {
        p++;
    }
    if (*p == 0) {
        *cursor = p;
        return 0;
    }
    while (p[len] && !is_space(p[len])) {
        len++;
    }
    if (len + 1U > cap) {
        len = cap - 1U;
    }
    {
        usize i;
        for (i = 0; i < len; i++) {
            out[i] = p[i];
        }
    }
    out[len] = 0;
    *cursor = p + len;
    while (**cursor && is_space(**cursor)) {
        (*cursor)++;
    }
    return 1;
}

static int starts_with(const char* text, const char* prefix) {
    usize i = 0;
    while (prefix[i]) {
        if (!text[i] || text[i] != prefix[i]) {
            return 0;
        }
        i++;
    }
    return 1;
}

static void normalize_output_path(void) {
    char normalized[128];

    if (g_output_path[0] == 0 || g_output_path[0] == '/') {
        return;
    }

    normalized[0] = '/';
    copy_string(normalized + 1, g_output_path, sizeof(normalized) - 1U);
    copy_string(g_output_path, normalized, sizeof(g_output_path));
}

static void make_remote_output_path(void) {
    const char* p = g_url;
    const char* path = 0;
    const char* end;
    const char* name;
    usize i;

    while (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#') {
        p++;
    }
    if (p[0] == ':' && p[1] == '/' && p[2] == '/') {
        p += 3;
    }
    while (*p && *p != '/' && *p != '?' && *p != '#') {
        p++;
    }
    if (*p == '/') {
        path = p + 1;
    }

    if (!path || *path == 0 || *path == '?' || *path == '#') {
        copy_string(g_output_path, "/index.html", sizeof(g_output_path));
        return;
    }

    end = path;
    while (*end && *end != '?' && *end != '#') {
        end++;
    }
    name = path;
    for (p = path; p < end; p++) {
        if (*p == '/') {
            name = p + 1;
        }
    }
    if (name >= end || *name == 0) {
        copy_string(g_output_path, "/index.html", sizeof(g_output_path));
        return;
    }

    g_output_path[0] = '/';
    i = 1;
    while (name < end && i + 1U < sizeof(g_output_path)) {
        g_output_path[i++] = *name++;
    }
    g_output_path[i] = 0;
}

static void print_int(const struct KernelApi* api, int value) {
    char digits[16];
    unsigned int v;
    usize len = 0;

    if (value == 0) {
        api->print("0");
        return;
    }
    if (value < 0) {
        api->print("-");
        v = (unsigned int)(-value);
    } else {
        v = (unsigned int)value;
    }
    while (v != 0U && len < sizeof(digits)) {
        digits[len++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (len > 0U) {
        api->put_char(digits[--len]);
    }
}

static void print_usage(const struct KernelApi* api) {
    api->print("Usage: CURL [options] <url>\n");
    api->print("Options:\n");
    api->print("  -L, --location  follow HTTP redirects (up to 8)\n");
    api->print("  -o, --output f  save response body to file f\n");
    api->print("  -O, --remote-name save as the URL's final path name\n");
    api->print("  -v, --verbose   show request URL, status, and redirect target\n");
    api->print("  -h, --help      show this help\n");
    api->print("URLs must use http:// or https://.\n");
}

static void print_failure(const struct KernelApi* api, int rc, const char* url) {
    api->print("CURL request failed.\nHTTP.LIB code: ");
    print_int(api, rc);
    api->print("\n");
    if (rc <= -1000) {
        api->print("TLS error code: ");
        print_int(api, -rc - 1000);
        api->print("\n");
    } else if (rc == -3) {
        api->print("TCP connect failed.\n");
    } else if (rc == -9) {
        api->print("TCP.LIB transport unavailable. Rebuild the kernel and network libraries together.\n");
    } else if (rc == -6) {
        api->print("Too many redirects or invalid Location header.\n");
    } else if (rc == -2) {
        api->print("Bad URL format. Use http://host/path or https://host/path\n");
    }
    if (url && starts_with(url, "https://")) {
        api->print("HTTPS note: verify /SDOS/CONFIG/CA has trusted .DER roots.\n");
    }
}

void app_main(const struct KernelApi* api) {
    char* cursor;
    usize body_len = 0;
    int follow = 0;
    int verbose = 0;
    int remote_name = 0;
    int status = 0;
    int handle = -1;
    int rc;
    int used_extended = 0;
    struct HttpResponse response;
    http_get_fn http_get = 0;
    http_get_ex_fn http_get_ex = 0;
    http_request_fn http_request = 0;

    g_command_line[0] = 0;
    g_token[0] = 0;
    g_url[0] = 0;
    g_output_path[0] = 0;
    g_body[0] = 0;
    g_location[0] = 0;
    if (api->get_command_line) {
        copy_string(g_command_line, api->get_command_line(), sizeof(g_command_line));
    }
    cursor = g_command_line;
    while (next_token(&cursor, g_token, sizeof(g_token))) {
        if (strings_equal(g_token, "?") || strings_equal(g_token, "/?") ||
            strings_equal(g_token, "-h") || strings_equal(g_token, "--help")) {
            print_usage(api);
            return;
        }
        if (strings_equal(g_token, "-L") || strings_equal(g_token, "--location")) {
            follow = 1;
            continue;
        }
        if (strings_equal(g_token, "-v") || strings_equal(g_token, "--verbose")) {
            verbose = 1;
            continue;
        }
        if (strings_equal(g_token, "-O") || strings_equal(g_token, "--remote-name")) {
            remote_name = 1;
            continue;
        }
        if (strings_equal(g_token, "-o") || strings_equal(g_token, "--output")) {
            if (!next_token(&cursor, g_output_path, sizeof(g_output_path))) {
                api->print("CURL: missing file after -o/--output\n");
                return;
            }
            continue;
        }
        if (g_url[0] == 0) {
            copy_string(g_url, g_token, sizeof(g_url));
            continue;
        }
        api->print("CURL: unexpected argument: ");
        api->print(g_token);
        api->print("\n");
        print_usage(api);
        return;
    }

    if (g_url[0] == 0 ||
        (!starts_with(g_url, "http://") && !starts_with(g_url, "https://"))) {
        print_usage(api);
        return;
    }
    if (remote_name) {
        make_remote_output_path();
    } else {
        normalize_output_path();
    }
    if (!api->lib_open || !api->lib_get_export || !api->lib_close) {
        api->print("CURL: dynamic library API unavailable.\n");
        return;
    }
    handle = api->lib_open("/SDOS/LIBS/NET/HTTP/CLIENT.LIB");
    if (handle <= 0) handle = api->lib_open("/SDOS/LIBS/NET/HTTP.LIB");
    if (handle <= 0) {
        api->print("CURL: could not load HTTP/CLIENT.LIB or legacy HTTP.LIB. Loader code: ");
        print_int(api, handle);
        api->print("\n-2: file read failed; -3: library table full; -4: out of memory; -5: invalid library.\n");
        return;
    }
    if (handle > 0) {
        http_get = (http_get_fn)api->lib_get_export(handle, "http_get");
        http_get_ex = (http_get_ex_fn)api->lib_get_export(handle, "http_get_ex");
        http_request = (http_request_fn)api->lib_get_export(handle, "http_request");
    }
    if (!http_request && ((!follow && !http_get) || (follow && !http_get_ex))) {
        api->print("CURL: loaded HTTP.LIB, but required exports are missing.\n");
        if (!http_request) api->print("  missing: http_request\n");
        if (!http_get) api->print("  missing: http_get\n");
        if (!http_get_ex) api->print("  missing: http_get_ex\n");
        if (handle > 0) {
            (void)api->lib_close(handle);
        }
        return;
    }

    if (verbose) {
        api->print("> GET ");
        api->print(g_url);
        api->print("\n");
    }
    if (http_request) {
        rc = http_request(api, g_url, g_body, sizeof(g_body), follow, &response);
        status = response.status;
        body_len = response.body_length;
        copy_string(g_location, response.location, sizeof(g_location));
        if (rc == -5 && !starts_with(g_url, "https://") && http_get) {
            /* Compatibility path for older HTTP.LIB images whose structured
             * export routed plain HTTP through the TLS loader. */
            g_body[0] = 0;
            body_len = 0;
            status = 0;
            g_location[0] = 0;
            rc = http_get(api, g_url, g_body, sizeof(g_body), &body_len);
        }
    } else if ((follow || verbose) && http_get_ex) {
        used_extended = 1;
        rc = http_get_ex(api, g_url, g_body, sizeof(g_body), &body_len, follow,
                         &status, g_location, sizeof(g_location));
    } else {
        rc = http_get(api, g_url, g_body, sizeof(g_body), &body_len);
    }
    if (rc != 0 && used_extended && !follow && http_get) {
        /* Keep verbose mode useful even with an older HTTP.LIB build. */
        g_body[0] = 0;
        g_location[0] = 0;
        body_len = 0;
        status = 0;
        used_extended = 0;
        rc = http_get(api, g_url, g_body, sizeof(g_body), &body_len);
    }
    if (handle > 0) {
        (void)api->lib_close(handle);
    }
    if (rc != 0) {
        print_failure(api, rc, g_url);
        return;
    }

    if (verbose) {
        if (status > 0) {
            api->print("< HTTP status: ");
            print_int(api, status);
            api->print("\n");
        } else {
            api->print("< HTTP status: unavailable (legacy HTTP.LIB path)\n");
        }
        if (g_location[0] != 0) {
            api->print("< Location: ");
            api->print(g_location);
            api->print("\n");
        }
    }
    if (g_output_path[0] != 0) {
        if (!api->fs_write_file || api->fs_write_file(g_output_path, g_body, body_len) != 0) {
            api->print("CURL: response received but output file could not be written.\n");
            return;
        }
        api->print("Saved ");
        print_int(api, (int)body_len);
        api->print(" bytes to ");
        api->print(g_output_path);
        api->print("\n");
        return;
    }
    api->print(g_body);
    if (body_len > 0U && g_body[body_len - 1U] != '\n') {
        api->print("\n");
    }
    if (body_len + 1U >= sizeof(g_body)) {
        api->print("(output truncated at 8191 bytes)\n");
    }
}
