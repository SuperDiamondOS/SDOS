#ifndef SDOS_BROWSER_EXTENSIONS_H
#define SDOS_BROWSER_EXTENSIONS_H
/* Browser extension API (in-process, compiled in).

   An extension is a const struct BrowserExtension registered in
   browser_extension_list[] below. Every hook is optional (NULL) and is called
   synchronously from the browser's native code; hooks must be bounded, must
   not allocate long-lived state and must not call back into the network or
   JavaScript. Hooks of enabled extensions run in registry order.

   - request_headers: write identity headers for one outgoing request, in
     wire order, through browser_header_add(). Return 1 when the extension
     wrote the User-Agent (the built-in "SDOS Browser QuickJS" UA is then
     omitted), 0 otherwise. Cookie is always appended by the browser after all
     extension headers; Host/Connection/framing belong to the HTTP client.
   - tls_profile: return BROWSER_TLS_PROFILE_* for the request. The first
     enabled extension returning non-default wins. Applied by BEARSSL.LIB.
   - navigator_script: JavaScript evaluated in the top-level page right after
     WEB.JS initialization (e.g. to make navigator.userAgent agree with the
     User-Agent header). Return NULL for none.
   - page_loaded: notification after a top-level document finished loading.

   Enabled state is persisted in SDOS_BROWSER_DATA "/EXTENS.CFG" as lines of
   "<id>=0|1"; ids not mentioned use default_enabled. The user toggles
   extensions on the about:extensions page (Ctrl+Shift+E). */

#include "user_api.h"
#include "user_home.h"

enum BrowserFetchDestination {
    BROWSER_DEST_DOCUMENT = 0,
    BROWSER_DEST_IFRAME,
    BROWSER_DEST_IMAGE,
    BROWSER_DEST_SCRIPT,
    BROWSER_DEST_STYLE,
    BROWSER_DEST_EMPTY,     /* fetch()/XHR */
    BROWSER_DEST_VIDEO
};
#define BROWSER_FETCH_USER_ACTIVATED 1U  /* navigation started by a click/typing */
#define BROWSER_FETCH_UPLOAD 2U          /* POST/PUT */

struct BrowserFetchInfo {
    const char* url;        /* absolute http(s) URL being requested */
    const char* initiator;  /* document that caused it, NULL if browser UI */
    const char* extra;      /* page-supplied headers that will follow, or NULL */
    int destination;        /* enum BrowserFetchDestination */
    unsigned flags;         /* BROWSER_FETCH_* */
};

struct BrowserHeaderSink {
    char* out;
    usize capacity, used;
    int overflow;
};

#define BROWSER_TLS_PROFILE_DEFAULT 0
#define BROWSER_TLS_PROFILE_CHROMIUM 1

struct BrowserExtension {
    const char* id;          /* [a-z0-9-]+, persistence key */
    const char* name;
    const char* description;
    int default_enabled;
    int (*request_headers)(const struct BrowserFetchInfo* info, struct BrowserHeaderSink* sink);
    int (*tls_profile)(const struct BrowserFetchInfo* info);
    const char* (*navigator_script)(void);
    void (*page_loaded)(const char* url, int status);
};

static char bext_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int bext_starts_ci(const char* s, const char* prefix) {
    while (*prefix) { if (!*s || bext_lower(*s) != bext_lower(*prefix)) return 0; s++; prefix++; }
    return 1;
}

#ifdef SDOS_BROWSER_SVC
/* i686 BROWSER.BIN: the registry, Chromulator and about:extensions live in
   BROWSVC.LIB; these forward to it (browser_svc_client.h). */
static void browser_extensions_load(const struct KernelApi* api);
static usize browser_extensions_headers(const struct BrowserFetchInfo* info, char* out, usize capacity);
static const char* browser_extensions_navigator_script(void);
static void browser_extensions_page_loaded(const char* url, int status);
static void browser_extensions_command(const struct KernelApi* api, const char* url, const char* current);
static void browser_extensions_page(char* out, usize cap);
static int browser_extensions_url(const char* url) {
    return url && bext_starts_ci(url, "about:extensions");
}
#else
static usize bext_len(const char* s) { usize n = 0; while (s && s[n]) n++; return n; }
static void bext_append(char* out, usize cap, const char* text) {
    usize n = bext_len(out);
    while (text && *text && n + 1U < cap) out[n++] = *text++;
    if (n < cap) out[n] = 0;
}

/* Appends "Name: value\r\n". Values with CR/LF/NUL are rejected. */
static int browser_header_add(struct BrowserHeaderSink* sink, const char* name, const char* value) {
    usize n = bext_len(name), v = bext_len(value);
    if (!sink || sink->overflow || !n) return 0;
    for (usize i = 0; i < v; i++) if (value[i] == '\r' || value[i] == '\n') return 0;
    if (sink->used + n + v + 5U > sink->capacity) { sink->overflow = 1; return 0; }
    char* o = sink->out + sink->used;
    for (usize i = 0; i < n; i++) *o++ = name[i];
    *o++ = ':'; *o++ = ' ';
    for (usize i = 0; i < v; i++) *o++ = value[i];
    *o++ = '\r'; *o++ = '\n'; *o = 0;
    sink->used = (usize)(o - sink->out);
    return 1;
}

/* True if a header named `name` occurs in a CRLF header block. */
static int browser_header_present(const char* block, const char* name) {
    const char* p = block;
    usize n = bext_len(name);
    while (p && *p) {
        if (bext_starts_ci(p, name) && p[n] == ':') return 1;
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return 0;
}

#include "browser_ext_chromulator.h"

static const struct BrowserExtension* const browser_extension_list[] = {
    &browser_ext_chromulator,
};
#define BROWSER_EXTENSION_COUNT (sizeof(browser_extension_list) / sizeof(browser_extension_list[0]))
#define BROWSER_EXTENSIONS_FILE SDOS_BROWSER_DATA "/EXTENS.CFG"

static unsigned char browser_ext_enabled[BROWSER_EXTENSION_COUNT];
static int browser_ext_loaded;

static void browser_extensions_defaults(void) {
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++)
        browser_ext_enabled[i] = (unsigned char)(browser_extension_list[i]->default_enabled != 0);
    browser_ext_loaded = 1;
}

static void browser_extensions_load(const struct KernelApi* api) {
    char text[512];
    usize size = 0;
    browser_extensions_defaults();
    if (!api || !api->fs_is_file || !api->fs_read_file || !api->fs_is_file(BROWSER_EXTENSIONS_FILE)) return;
    if (api->fs_read_file(BROWSER_EXTENSIONS_FILE, text, sizeof(text) - 1U, &size) != 0 || size >= sizeof(text)) return;
    text[size] = 0;
    for (const char* p = text; *p;) {
        const char* end = p; while (*end && *end != '\n' && *end != '\r') end++;
        const char* eq = p; while (eq < end && *eq != '=') eq++;
        if (eq < end && eq + 1 < end) {
            for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
                const char* id = browser_extension_list[i]->id;
                usize n = bext_len(id);
                if ((usize)(eq - p) == n && bext_starts_ci(p, id)) browser_ext_enabled[i] = (unsigned char)(eq[1] == '1');
            }
        }
        p = end; while (*p == '\n' || *p == '\r') p++;
    }
}

static int browser_extensions_save(const struct KernelApi* api) {
    char text[512];
    usize used = 0;
    if (!api || !api->fs_write_file) return -1;
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const char* id = browser_extension_list[i]->id;
        usize n = bext_len(id);
        if (used + n + 3U >= sizeof(text)) return -1;
        for (usize k = 0; k < n; k++) text[used++] = id[k];
        text[used++] = '='; text[used++] = browser_ext_enabled[i] ? '1' : '0'; text[used++] = '\n';
    }
    sdos_ensure_home(api);
    return api->fs_write_file(BROWSER_EXTENSIONS_FILE, text, used) ? -1 : 0;
}

static int browser_extension_on(usize i) {
    if (!browser_ext_loaded) browser_extensions_defaults();
    return i < BROWSER_EXTENSION_COUNT && browser_ext_enabled[i];
}

/* Builds the identity part of a request: [control line] extension headers or
   the default User-Agent. Returns bytes written (0 on overflow). */
static usize browser_extensions_headers(const struct BrowserFetchInfo* info, char* out, usize capacity) {
    struct BrowserHeaderSink sink = {out, capacity, 0, 0};
    int profile = BROWSER_TLS_PROFILE_DEFAULT, wrote_ua = 0;
    if (!out || !capacity) return 0;
    out[0] = 0;
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const struct BrowserExtension* e = browser_extension_list[i];
        if (browser_extension_on(i) && e->tls_profile && profile == BROWSER_TLS_PROFILE_DEFAULT)
            profile = e->tls_profile(info);
    }
    /* Private line consumed by CLIENT.LIB/BEARSSL.LIB (see http_request_headers.h). */
    if (profile == BROWSER_TLS_PROFILE_CHROMIUM) browser_header_add(&sink, "X-SDOS-Profile", "chromium");
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const struct BrowserExtension* e = browser_extension_list[i];
        if (browser_extension_on(i) && e->request_headers && e->request_headers(info, &sink)) wrote_ua = 1;
    }
    if (!wrote_ua) browser_header_add(&sink, "User-Agent", "SDOS Browser QuickJS");
    if (sink.overflow) { out[0] = 0; return 0; }
    return sink.used;
}

static const char* browser_extensions_navigator_script(void) {
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const struct BrowserExtension* e = browser_extension_list[i];
        if (browser_extension_on(i) && e->navigator_script) {
            const char* s = e->navigator_script();
            if (s && s[0]) return s;
        }
    }
    return 0;
}

static void browser_extensions_page_loaded(const char* url, int status) {
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const struct BrowserExtension* e = browser_extension_list[i];
        if (browser_extension_on(i) && e->page_loaded) e->page_loaded(url, status);
    }
}

/* ---- about:extensions --------------------------------------------------- */

static int browser_extensions_url(const char* url) {
    return url && bext_starts_ci(url, "about:extensions");
}

/* Applies "?toggle=<id>" from a link on the extensions page itself. A remote
   page cannot reach this: its relative links resolve under its own origin. */
static void browser_extensions_command(const struct KernelApi* api, const char* url, const char* current) {
    const char* q = url;
    if (!browser_extensions_url(current)) return;
    while (*q && !bext_starts_ci(q, "toggle=")) q++;
    if (!*q) return;
    q += 7;
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const char* id = browser_extension_list[i]->id;
        usize n = bext_len(id);
        if (bext_starts_ci(q, id) && (q[n] == 0 || q[n] == '&' || q[n] == '#')) {
            if (!browser_ext_loaded) browser_extensions_defaults();
            browser_ext_enabled[i] = (unsigned char)!browser_ext_enabled[i];
            (void)browser_extensions_save(api);
        }
    }
}

static void browser_extensions_page(char* out, usize cap) {
    if (!cap) return;
    out[0] = 0;
    bext_append(out, cap, "<html><head><title>Extensions</title></head>"
        "<body style=\"color:#202020;background:#F2F4F8\"><h1>Extensions</h1>"
        "<p>Built-in extensions change how this browser identifies itself to web sites. "
        "Changes apply to the next request and are saved in " BROWSER_EXTENSIONS_FILE ".</p><hr>");
    for (usize i = 0; i < BROWSER_EXTENSION_COUNT; i++) {
        const struct BrowserExtension* e = browser_extension_list[i];
        int on = browser_extension_on(i);
        bext_append(out, cap, "<h2>");
        bext_append(out, cap, e->name);
        bext_append(out, cap, on ? " <span style=\"color:#107010\">(enabled)</span>" : " <span style=\"color:#A02020\">(disabled)</span>");
        bext_append(out, cap, "</h2><p>");
        bext_append(out, cap, e->description);
        bext_append(out, cap, "</p><p><a href=\"?toggle=");
        bext_append(out, cap, e->id);
        bext_append(out, cap, on ? "\">Disable " : "\">Enable ");
        bext_append(out, cap, e->name);
        bext_append(out, cap, "</a></p><hr>");
    }
    bext_append(out, cap, "<p>Open this page with Ctrl+Shift+E or by typing about:extensions.</p></body></html>");
}
#endif /* SDOS_BROWSER_SVC */

#endif
