#ifndef SDOS_BROWSER_EXT_CHROMULATOR_H
#define SDOS_BROWSER_EXT_CHROMULATOR_H
/* Chromulator: present the browser as desktop Linux Chromium.
   Included by browser_extensions.h (uses its helpers).

   The only version constant is CHROMULATOR_MAJOR (Chrome stable 158 shipped
   2026-12-01). UA string, sec-ch-ua brands (Chromium's GREASE-brand
   algorithm) and navigator.* are all derived from it.

   Deliberate deviations from real Chromium, so sites keep working:
   - Accept-Encoding is "identity": SDOS has no gzip/deflate/br/zstd content
     decoder (CLIENT.LIB's stream parser rejects any other Content-Encoding).
   - Connection is "close" (no keep-alive pool) and the HTTP clients use
     HTTP/1.1 without h2; TLS ALPN offers only http/1.1.
   - Client hints and Sec-Fetch-* are sent only to potentially trustworthy
     URLs (https, localhost), as Chromium does. */

#define CHROMULATOR_MAJOR 158
#define CHROMULATOR_STR2(x) #x
#define CHROMULATOR_STR(x) CHROMULATOR_STR2(x)
#define CHROMULATOR_UA "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" \
    CHROMULATOR_STR(CHROMULATOR_MAJOR) ".0.0.0 Safari/537.36"

static const char chromulator_accept_document[] =
    "text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,image/apng,*/*;q=0.8,application/signed-exchange;v=b3;q=0.7";
static const char chromulator_accept_image[] = "image/avif,image/webp,image/apng,image/svg+xml,image/*,*/*;q=0.8";
static const char chromulator_accept_style[] = "text/css,*/*;q=0.1";
static const char chromulator_accept_language[] = "en-US,en;q=0.9";

/* Chromium GetGreasedUserAgentBrandVersion/ShuffleBrandList (no
   "Google Chrome" brand: this is Chromium). */
static const char* chromulator_sec_ch_ua(void) {
    static char value[96];
    if (!value[0]) {
        static const char grease_chars[] = " (:-./);=?_";
        static const char* const grease_versions[] = {"8", "99", "24"};
        char grease[64] = "\"Not";
        usize n = 4;
        grease[n++] = grease_chars[CHROMULATOR_MAJOR % 11];
        grease[n++] = 'A';
        grease[n++] = grease_chars[(CHROMULATOR_MAJOR + 1) % 11];
        grease[n] = 0;
        bext_append(grease, sizeof(grease), "Brand\";v=\"");
        bext_append(grease, sizeof(grease), grease_versions[CHROMULATOR_MAJOR % 3]);
        bext_append(grease, sizeof(grease), "\"");
        const char* chromium = "\"Chromium\";v=\"" CHROMULATOR_STR(CHROMULATOR_MAJOR) "\"";
        int chromium_first = CHROMULATOR_MAJOR % 2;
        bext_append(value, sizeof(value), chromium_first ? chromium : grease);
        bext_append(value, sizeof(value), ", ");
        bext_append(value, sizeof(value), chromium_first ? grease : chromium);
    }
    return value;
}

/* Origin as "scheme://host[:port]" (lowercase scheme/host). */
static usize chromulator_origin(const char* url, char* out, usize cap) {
    usize n = 0;
    const char* p = url;
    if (!url || !cap) return 0;
    if (bext_starts_ci(p, "https://")) p += 8;
    else if (bext_starts_ci(p, "http://")) p += 7;
    else { out[0] = 0; return 0; }
    for (const char* s = url; s < p && n + 1U < cap; s++) out[n++] = bext_lower(*s);
    while (*p && *p != '/' && *p != '?' && *p != '#' && n + 1U < cap) {
        if (*p == '@') { n = (usize)(bext_starts_ci(url, "https://") ? 8 : 7); p++; continue; }
        out[n++] = bext_lower(*p++);
    }
    out[n] = 0;
    /* Drop default ports. */
    if (n > 4 && out[n - 4] == ':' && out[n - 3] == '4' && out[n - 2] == '4' && out[n - 1] == '3' && out[4] == 's') out[n -= 4] = 0;
    else if (n > 3 && out[n - 3] == ':' && out[n - 2] == '8' && out[n - 1] == '0' && out[4] == ':') out[n -= 3] = 0;
    return n;
}

static int chromulator_trustworthy(const char* url) {
    char o[300];
    if (bext_starts_ci(url, "https://")) return 1;
    if (!chromulator_origin(url, o, sizeof(o))) return 0;
    const char* h = o + 7;
    return bext_starts_ci(h, "localhost") || bext_starts_ci(h, "127.0.0.1") || bext_starts_ci(h, "[::1]");
}

/* Registrable-domain approximation (no public suffix list): last two labels,
   or last three when the second-to-last label is <= 3 chars (co.uk, com.au). */
static const char* chromulator_site(const char* origin, usize* len) {
    const char* host = origin;
    while (*host && *host != ':') host++;
    host += 3;
    const char* end = host; while (*end && *end != ':') end++;
    const char* dots[3] = {0, 0, 0}; int count = 0;
    for (const char* p = end; p > host; p--) if (p[-1] == '.') { if (count < 3) dots[count] = p - 1; count++; }
    const char* start = host;
    if (count >= 2) {
        start = dots[1] + 1;
        if (dots[0] - start <= 3 && count >= 3) start = dots[2] + 1;
    }
    *len = (usize)(end - start);
    return start;
}

static const char* chromulator_fetch_site(const struct BrowserFetchInfo* info) {
    char a[300], b[300];
    if (!info->initiator || !info->initiator[0]) return "none";
    if (!chromulator_origin(info->initiator, a, sizeof(a)) || !chromulator_origin(info->url, b, sizeof(b))) return "cross-site";
    usize i = 0; while (a[i] && a[i] == b[i]) i++;
    if (a[i] == b[i]) return "same-origin";
    if ((a[4] == 's') != (b[4] == 's')) return "cross-site";
    usize la, lb; const char* sa = chromulator_site(a, &la); const char* sb = chromulator_site(b, &lb);
    if (la != lb) return "cross-site";
    for (i = 0; i < la; i++) if (sa[i] != sb[i]) return "cross-site";
    return "same-site";
}

/* strict-origin-when-cross-origin (Chromium's default referrer policy). */
static void chromulator_referer(const struct BrowserFetchInfo* info, struct BrowserHeaderSink* sink) {
    char a[300], b[300], value[520];
    const char* ref = info->initiator;
    if (!ref || !chromulator_origin(ref, a, sizeof(a)) || !chromulator_origin(info->url, b, sizeof(b))) return;
    if (a[4] == 's' && b[4] != 's') return; /* https -> http downgrade */
    usize i = 0; while (a[i] && a[i] == b[i]) i++;
    value[0] = 0;
    bext_append(value, sizeof(value), a);   /* origin: no userinfo, no default port */
    if (a[i] == b[i]) {
        /* Same origin: full URL without fragment. */
        const char* path = ref + (bext_starts_ci(ref, "https://") ? 8 : 7);
        while (*path && *path != '/' && *path != '?' && *path != '#') path++;
        usize n = bext_len(value);
        if (*path != '/') value[n++] = '/';
        while (*path && *path != '#' && n + 1U < sizeof(value)) value[n++] = *path++;
        value[n] = 0;
    } else {
        bext_append(value, sizeof(value), "/");
    }
    browser_header_add(sink, "Referer", value);
}

static int chromulator_headers(const struct BrowserFetchInfo* info, struct BrowserHeaderSink* sink) {
    int secure = chromulator_trustworthy(info->url);
    int dest = info->destination;
    int navigation = dest == BROWSER_DEST_DOCUMENT || dest == BROWSER_DEST_IFRAME;
    const char* accept = "*/*";
    const char* mode = "no-cors";
    const char* dest_name = "empty";
    switch (dest) {
    case BROWSER_DEST_DOCUMENT: accept = chromulator_accept_document; mode = "navigate"; dest_name = "document"; break;
    case BROWSER_DEST_IFRAME: accept = chromulator_accept_document; mode = "navigate"; dest_name = "iframe"; break;
    case BROWSER_DEST_IMAGE: accept = chromulator_accept_image; dest_name = "image"; break;
    case BROWSER_DEST_SCRIPT: dest_name = "script"; break;
    case BROWSER_DEST_STYLE: accept = chromulator_accept_style; dest_name = "style"; break;
    case BROWSER_DEST_VIDEO: dest_name = "video"; break;
    default: mode = "cors"; break; /* fetch(): this browser only allows same-origin/cors */
    }
    if (navigation) {
        /* Chromium navigation order (after Host, Connection). */
        if (secure) {
            browser_header_add(sink, "sec-ch-ua", chromulator_sec_ch_ua());
            browser_header_add(sink, "sec-ch-ua-mobile", "?0");
            browser_header_add(sink, "sec-ch-ua-platform", "\"Linux\"");
        }
        if ((info->flags & BROWSER_FETCH_UPLOAD) && info->initiator) {
            char origin[300];
            if (chromulator_origin(info->initiator, origin, sizeof(origin))) browser_header_add(sink, "Origin", origin);
        }
        browser_header_add(sink, "Upgrade-Insecure-Requests", "1");
        browser_header_add(sink, "User-Agent", CHROMULATOR_UA);
        browser_header_add(sink, "Accept", accept);
        if (secure) {
            browser_header_add(sink, "Sec-Fetch-Site", chromulator_fetch_site(info));
            browser_header_add(sink, "Sec-Fetch-Mode", mode);
            if (dest == BROWSER_DEST_DOCUMENT && (info->flags & BROWSER_FETCH_USER_ACTIVATED))
                browser_header_add(sink, "Sec-Fetch-User", "?1");
            browser_header_add(sink, "Sec-Fetch-Dest", dest_name);
        }
    } else {
        /* Chromium subresource order. */
        if (secure) browser_header_add(sink, "sec-ch-ua-platform", "\"Linux\"");
        browser_header_add(sink, "User-Agent", CHROMULATOR_UA);
        if (secure) {
            browser_header_add(sink, "sec-ch-ua", chromulator_sec_ch_ua());
            browser_header_add(sink, "sec-ch-ua-mobile", "?0");
        }
        if (!browser_header_present(info->extra, "Accept")) browser_header_add(sink, "Accept", accept);
        if (secure) {
            browser_header_add(sink, "Sec-Fetch-Site", chromulator_fetch_site(info));
            browser_header_add(sink, "Sec-Fetch-Mode", mode);
            browser_header_add(sink, "Sec-Fetch-Dest", dest_name);
        }
    }
    if (info->initiator && (!navigation || info->initiator[0])) chromulator_referer(info, sink);
    browser_header_add(sink, "Accept-Encoding", dest == BROWSER_DEST_VIDEO ? "identity;q=1, *;q=0" : "identity");
    if (!browser_header_present(info->extra, "Accept-Language")) browser_header_add(sink, "Accept-Language", chromulator_accept_language);
    return 1;
}

static int chromulator_tls(const struct BrowserFetchInfo* info) {
    (void)info;
    return BROWSER_TLS_PROFILE_CHROMIUM;
}

/* Same brand algorithm as chromulator_sec_ch_ua(), evaluated in the page. */
static const char chromulator_navigator_js[] =
    "(function(n,M){if(!n)return;var u='" CHROMULATOR_UA "',g=' (:-./);=?_',"
    "b=[{brand:'Not'+g[M%11]+'A'+g[(M+1)%11]+'Brand',version:['8','99','24'][M%3]},"
    "{brand:'Chromium',version:''+M}];if(M%2)b.reverse();"
    "n.userAgent=u;n.appVersion=u.slice(8);n.platform='Linux x86_64';n.vendor='Google Inc.';"
    "n.userAgentData={brands:b,mobile:false,platform:'Linux'};})(globalThis.navigator,"
    CHROMULATOR_STR(CHROMULATOR_MAJOR) ");";
static const char* chromulator_navigator(void) { return chromulator_navigator_js; }

static const struct BrowserExtension browser_ext_chromulator = {
    "chromulator",
    "Chromulator",
    "Identify as desktop Linux Chromium " CHROMULATOR_STR(CHROMULATOR_MAJOR)
    ": User-Agent, client hints, Sec-Fetch, Accept values, header order, navigator and a "
    "Chromium-like TLS ClientHello (still TLS 1.2, HTTP/1.1, no compression).",
    1,
    chromulator_headers,
    chromulator_tls,
    chromulator_navigator,
    0
};

#endif
