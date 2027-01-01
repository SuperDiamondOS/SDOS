#include "user_api.h"
#include "http_client.h"
#include "http_request_headers.h"
#include "bearssl.h"
#include <time.h>

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define HTTP_TIMEOUT_MS 8000U
#define TCP_IO_TIMEOUT_MS 5000U
#define MAX_URL_HOST 256U
#define MAX_URL_PATH 896U
#define MAX_TRUST_ANCHORS 192U
#define MAX_CERT_FILE_SIZE 4096U
#define MAX_CA_BUNDLE_SIZE 524288U
#define MAX_DN_SIZE 1024U
#define MAX_KEY_SIZE 1024U
#define TLS_IOBUF_SIZE BR_SSL_BUFSIZE_BIDI
#define HTTP_ERR_BAD_ARGS        -1
#define HTTP_ERR_BAD_URL         -2
#define HTTP_ERR_TCP_CONNECT     -3
#define HTTP_ERR_TCP_IO          -4
#define HTTP_ERR_CA_MISSING      -5
#define HTTP_ERR_OUT_OF_MEMORY   -7
#define HTTP_ERR_TLS_BASE        -1000

struct ParsedUrl {
    int https;
    char host[MAX_URL_HOST];
    char path[MAX_URL_PATH];
    u16 port;
};

struct TrustAnchorStorage {
    u8 dn[MAX_DN_SIZE];
    u8 key[MAX_KEY_SIZE];
};

struct DnCollector {
    u8* data;
    usize cap;
    usize len;
    int overflow;
};

struct TcpIoContext {
    const struct KernelApi* api;
    int eof;
    u32 timeout_retries;
    int tls_profile;      /* TLS_PROFILE_* for the first (ClientHello) record */
    int hello_written;
};

static const char* k_ca_paths[] = {
    "/SDOS/CONFIG/CA/ISRGROOTX1.DER",
    "/SDOS/CONFIG/CA/ISRGROOTX2.DER",
    "/SDOS/CONFIG/CA/GTSR1.DER",
    "/SDOS/CONFIG/CA/GLSIGN.DER"
};

static const char k_ca_bundle_path[] = "/SDOS/CONFIG/CA/TLS/BUNDLE.BIN";
static br_x509_trust_anchor* g_tas;
static struct TrustAnchorStorage* g_ta_store;
static usize g_ta_capacity;
static br_ssl_client_context g_tls_sc;
static br_x509_minimal_context g_tls_xc;
static br_sslio_context g_tls_ioc;
static unsigned char g_tls_iobuf[TLS_IOBUF_SIZE];
static u8 g_tls_tmp[1024];

void* memcpy(void* dst, const void* src, size_t n) {
    u8* d = (u8*)dst;
    const u8* s = (const u8*)src;
    size_t i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    u8* d = (u8*)dst;
    const u8* s = (const u8*)src;
    size_t i;
    if (d == s || n == 0U) {
        return dst;
    }
    if (d < s) {
        for (i = 0; i < n; i++) {
            d[i] = s[i];
        }
    } else {
        for (i = n; i > 0U; i--) {
            d[i - 1U] = s[i - 1U];
        }
    }
    return dst;
}

void* memset(void* dst, int v, size_t n) {
    u8* d = (u8*)dst;
    size_t i;
    for (i = 0; i < n; i++) {
        d[i] = (u8)v;
    }
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const u8* p = (const u8*)a;
    const u8* q = (const u8*)b;
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] != q[i]) {
            return (p[i] < q[i]) ? -1 : 1;
        }
    }
    return 0;
}

size_t strlen(const char* s) {
    size_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

void* __memcpy_chk(void* dst, const void* src, size_t n, size_t dstlen) {
    (void)dstlen;
    return memcpy(dst, src, n);
}

void* __memmove_chk(void* dst, const void* src, size_t n, size_t dstlen) {
    (void)dstlen;
    return memmove(dst, src, n);
}

void* __memset_chk(void* dst, int v, size_t n, size_t dstlen) {
    (void)dstlen;
    return memset(dst, v, n);
}

time_t time(time_t* out_time) {
    if (out_time) {
        *out_time = (time_t)0;
    }
    return (time_t)0;
}

br_prng_seeder br_prng_seeder_system(const char** name) {
    (void)name;
    return 0;
}

#include "tls_client_profile.h"
static u8 g_tls_hello[TLS_PROFILE_HELLO_MAX];
static const char* k_alpn_http11[] = {"http/1.1"};

static usize str_len(const char* s) {
    usize n = 0;
    while (s && s[n]) {
        n++;
    }
    return n;
}

static char to_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int str_eq_ci(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (to_lower(a[i]) != to_lower(b[i])) return 0;
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static int starts_with_ci(const char* s, const char* prefix) {
    usize i = 0;
    while (prefix[i]) {
        if (!s[i]) {
            return 0;
        }
        if (to_lower(s[i]) != to_lower(prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static void str_copy(char* dst, const char* src, usize cap) {
    usize i = 0;
    if (cap == 0U) {
        return;
    }
    while (src && src[i] && i + 1U < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int parse_u16(const char* s, u16* out) {
    u32 v = 0;
    int ok = 0;
    while (*s >= '0' && *s <= '9') {
        ok = 1;
        v = v * 10U + (u32)(*s - '0');
        if (v > 65535U) {
            return 0;
        }
        s++;
    }
    if (!ok || *s != 0) {
        return 0;
    }
    *out = (u16)v;
    return 1;
}

static int parse_url(const char* url, struct ParsedUrl* out) {
    const char* p = url;
    const char* host_begin;
    const char* host_end;
    const char* path_begin = 0;
    const char* colon = 0;
    usize host_len;
    usize path_len;
    usize i;

    if (!url || !out) {
        return 0;
    }

    memset(out, 0, sizeof(*out));

    if (starts_with_ci(p, "https://")) {
        out->https = 1;
        out->port = 443U;
        p += 8;
    } else if (starts_with_ci(p, "http://")) {
        out->https = 0;
        out->port = 80U;
        p += 7;
    } else {
        return 0;
    }

    host_begin = p;
    if (*p == '[') {                /* an IPv6 address: its colons do not start the port */
        for (p++; *p != ']'; p++) {
            char c = *p;
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == ':' || c == '.')) return 0;
        }
        p++;
        if (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#') return 0;
    }
    while (*p && *p != '/' && *p != '?' && *p != '#' &&
           *p != ' ' && *p != '\t') {
        if (*p == ':' && !colon) {
            colon = p;
        }
        p++;
    }
    host_end = p;
    if (*p == '/' || *p == '?') {
        path_begin = p;
    }
    if (host_end <= host_begin) {
        return 0;
    }

    if (colon && colon < host_end) {
        char port_buf[8];
        usize plen = (usize)(host_end - colon - 1);
        if (plen == 0U || plen + 1U > sizeof(port_buf)) {
            return 0;
        }
        for (i = 0; i < plen; i++) {
            port_buf[i] = colon[1 + i];
        }
        port_buf[plen] = 0;
        if (!parse_u16(port_buf, &out->port)) {
            return 0;
        }
        host_end = colon;
    }

    host_len = (usize)(host_end - host_begin);
    if (host_len == 0U || host_len + 1U > sizeof(out->host)) {
        return 0;
    }
    for (i = 0; i < host_len; i++) {
        out->host[i] = host_begin[i];
    }
    out->host[host_len] = 0;

    if (!path_begin) {
        out->path[0] = '/';
        out->path[1] = 0;
    } else {
        path_len = 0;
        while (path_begin[path_len] && path_begin[path_len] != '#' &&
               path_begin[path_len] != ' ' && path_begin[path_len] != '\t') {
            path_len++;
        }
        if (path_len + 1U > sizeof(out->path)) {
            return 0;
        }
        if (path_begin[0] == '?') {
            if (path_len + 2U > sizeof(out->path)) {
                return 0;
            }
            out->path[0] = '/';
            for (i = 0; i < path_len; i++) {
                out->path[i + 1U] = path_begin[i];
            }
            out->path[path_len + 1U] = 0;
        } else {
            for (i = 0; i < path_len; i++) {
                out->path[i] = path_begin[i];
            }
            out->path[path_len] = 0;
        }
    }

    return 1;
}

static void dn_append_cb(void* ctx, const void* data, size_t len) {
    struct DnCollector* dc = (struct DnCollector*)ctx;
    size_t i;
    const u8* src = (const u8*)data;
    if (!dc || !data) {
        return;
    }
    for (i = 0; i < len; i++) {
        if (dc->len >= dc->cap) {
            dc->overflow = 1;
            return;
        }
        dc->data[dc->len++] = src[i];
    }
}

static int decode_trust_anchor(const u8* cert, usize cert_len, usize index) {
    br_x509_decoder_context dec;
    br_x509_pkey* pk;
    struct DnCollector dn;
    br_x509_trust_anchor* ta;
    struct TrustAnchorStorage* st;
    usize off = 0;

    if (!cert || cert_len == 0U || cert_len > MAX_CERT_FILE_SIZE ||
        !g_tas || !g_ta_store || index >= g_ta_capacity) {
        return 0;
    }

    st = &g_ta_store[index];
    ta = &g_tas[index];
    memset(st, 0, sizeof(*st));
    memset(ta, 0, sizeof(*ta));

    dn.data = st->dn;
    dn.cap = sizeof(st->dn);
    dn.len = 0;
    dn.overflow = 0;

    br_x509_decoder_init(&dec, dn_append_cb, &dn);
    br_x509_decoder_push(&dec, cert, cert_len);
    if (br_x509_decoder_last_error(&dec) != 0 || dn.overflow || dn.len == 0U) {
        return 0;
    }

    pk = br_x509_decoder_get_pkey(&dec);
    if (!pk) {
        return 0;
    }

    ta->dn.data = st->dn;
    ta->dn.len = dn.len;
    ta->flags = BR_X509_TA_CA;
    ta->pkey.key_type = pk->key_type;

    if (pk->key_type == BR_KEYTYPE_RSA) {
        if (pk->key.rsa.nlen + pk->key.rsa.elen > sizeof(st->key)) {
            return 0;
        }
        memcpy(st->key + off, pk->key.rsa.n, pk->key.rsa.nlen);
        ta->pkey.key.rsa.n = st->key + off;
        ta->pkey.key.rsa.nlen = pk->key.rsa.nlen;
        off += pk->key.rsa.nlen;
        memcpy(st->key + off, pk->key.rsa.e, pk->key.rsa.elen);
        ta->pkey.key.rsa.e = st->key + off;
        ta->pkey.key.rsa.elen = pk->key.rsa.elen;
        return 1;
    }

    if (pk->key_type == BR_KEYTYPE_EC) {
        if (pk->key.ec.qlen > sizeof(st->key)) {
            return 0;
        }
        memcpy(st->key, pk->key.ec.q, pk->key.ec.qlen);
        ta->pkey.key.ec.curve = pk->key.ec.curve;
        ta->pkey.key.ec.q = st->key;
        ta->pkey.key.ec.qlen = pk->key.ec.qlen;
        return 1;
    }

    return 0;
}

static u32 read_le32(const u8* data) {
    return (u32)data[0] | ((u32)data[1] << 8) |
           ((u32)data[2] << 16) | ((u32)data[3] << 24);
}

static void release_trust_anchors(const struct KernelApi* api) {
    if (api && api->mem_free) {
        if (g_tas) api->mem_free(g_tas);
        if (g_ta_store) api->mem_free(g_ta_store);
    }
    g_tas = 0;
    g_ta_store = 0;
    g_ta_capacity = 0U;
}

static int allocate_trust_anchors(const struct KernelApi* api, usize capacity) {
    if (!api || !api->mem_alloc || !api->mem_free || capacity == 0U ||
        capacity > MAX_TRUST_ANCHORS) return 0;
    release_trust_anchors(api);
    g_tas = (br_x509_trust_anchor*)api->mem_alloc(
        capacity * sizeof(br_x509_trust_anchor));
    g_ta_store = (struct TrustAnchorStorage*)api->mem_alloc(
        capacity * sizeof(struct TrustAnchorStorage));
    if (!g_tas || !g_ta_store) {
        release_trust_anchors(api);
        return 0;
    }
    g_ta_capacity = capacity;
    memset(g_tas, 0, capacity * sizeof(br_x509_trust_anchor));
    memset(g_ta_store, 0, capacity * sizeof(struct TrustAnchorStorage));
    return 1;
}

static usize ca_bundle_file_size(const struct KernelApi* api) {
    struct FsDirEntry entry;
    usize i;
    if (!api || !api->fs_list_dir) return 0U;
    for (i = 0U; api->fs_list_dir("/SDOS/CONFIG/CA/TLS", i, &entry); i++) {
        if (!entry.is_directory && str_eq_ci(entry.name, "BUNDLE.BIN")) {
            return entry.size;
        }
    }
    return 0U;
}

static usize load_bundle_trust_anchors(const struct KernelApi* api) {
    usize bundle_size = ca_bundle_file_size(api);
    usize read_size = 0U;
    usize offset = 8U;
    usize loaded = 0U;
    usize i;
    u32 declared_count;
    u8* bundle;
    if (!api || !api->fs_read_file || !api->mem_alloc || !api->mem_free ||
        bundle_size < 12U || bundle_size > MAX_CA_BUNDLE_SIZE) return 0U;
    bundle = (u8*)api->mem_alloc(bundle_size);
    if (!bundle) return 0U;
    if (api->fs_read_file(k_ca_bundle_path, bundle, bundle_size, &read_size) != 0 ||
        read_size != bundle_size || bundle[0] != 'S' || bundle[1] != 'D' ||
        bundle[2] != 'C' || bundle[3] != 'A') {
        api->mem_free(bundle);
        return 0U;
    }
    declared_count = read_le32(bundle + 4U);
    if (declared_count == 0U || declared_count > MAX_TRUST_ANCHORS ||
        !allocate_trust_anchors(api, declared_count)) {
        api->mem_free(bundle);
        return 0U;
    }
    for (i = 0U; i < declared_count; i++) {
        usize cert_size;
        if (offset + 4U > bundle_size) break;
        cert_size = read_le32(bundle + offset);
        offset += 4U;
        if (cert_size == 0U || cert_size > MAX_CERT_FILE_SIZE ||
            offset + cert_size > bundle_size) break;
        if (decode_trust_anchor(bundle + offset, cert_size, loaded)) loaded++;
        offset += cert_size;
    }
    api->mem_free(bundle);
    if (loaded == 0U) release_trust_anchors(api);
    return loaded;
}

static usize load_legacy_trust_anchors(const struct KernelApi* api) {
    u8 cert[MAX_CERT_FILE_SIZE];
    usize cert_len;
    usize i;
    usize count = 0;
    if (!api || !api->fs_read_file ||
        !allocate_trust_anchors(api, sizeof(k_ca_paths) / sizeof(k_ca_paths[0]))) {
        return 0U;
    }
    for (i = 0; i < (sizeof(k_ca_paths) / sizeof(k_ca_paths[0])); i++) {
        cert_len = 0U;
        if (api->fs_read_file(k_ca_paths[i], cert, sizeof(cert), &cert_len) == 0 &&
            decode_trust_anchor(cert, cert_len, count)) {
            count++;
        }
    }
    if (count == 0U) release_trust_anchors(api);
    return count;
}

static usize load_trust_anchors(const struct KernelApi* api) {
    usize count = load_bundle_trust_anchors(api);
    return count != 0U ? count : load_legacy_trust_anchors(api);
}

static int tcp_low_read(void* ctx, unsigned char* data, size_t len) {
    struct TcpIoContext* io = (struct TcpIoContext*)ctx;
    usize got = 0;
    int rc;
    u32 attempt;

    if (!io || !io->api || !io->api->net_tcp_recv || !data || len == 0U) {
        return -1;
    }

    /*
     * TCP receive has a bounded poll timeout. TLS records often arrive in
     * several packets, so one quiet interval is not the same as EOF. Retry
     * here before turning the transport into BearSSL's fatal I/O error.
     */
    for (attempt = 0; attempt < 3U; attempt++) {
        got = 0;
        rc = io->api->net_tcp_recv(data, (usize)len, &got, TCP_IO_TIMEOUT_MS);
        if (rc == 0 && got > 0U) {
            io->timeout_retries = 0;
            return (int)got;
        }
        if (rc == 1) {
            io->eof = 1;
            return -1;
        }
        io->timeout_retries++;
    }
    return -1;
}

static int tcp_low_write(void* ctx, const unsigned char* data, size_t len) {
    struct TcpIoContext* io = (struct TcpIoContext*)ctx;
    if (!io || !io->api || !io->api->net_tcp_send || !data || len == 0U) {
        return -1;
    }
    if (!io->hello_written) {
        io->hello_written = 1;
        if (io->tls_profile == TLS_PROFILE_CHROMIUM) {
            size_t n = tls_profile_rewrite(&g_tls_sc.eng, data, len, g_tls_hello, sizeof(g_tls_hello));
            if (n) {
                /* BearSSL's record is consumed in full; the rewritten one is sent. */
                return io->api->net_tcp_send(g_tls_hello, (usize)n) != 0 ? -1 : (int)len;
            }
        }
    }
    if (io->api->net_tcp_send(data, (usize)len) != 0) {
        return -1;
    }
    return (int)len;
}

static int tls_response_eof(const struct TcpIoContext* io, int err, usize total) {
    /* A clean TLS close_notify is EOF even when TCP has not reported its FIN. */
    return total > 0U && (err == BR_ERR_OK ||
        (err == BR_ERR_IO && (io->eof || io->timeout_retries >= 3U)));
}

static void tls_close_transport(const struct KernelApi* api) {
    /* Never wait for peer shutdown here. br_sslio_close can retry forever
       after close_notify when writing our reply fails on a closed TCP peer. */
    br_ssl_engine_close(&g_tls_sc.eng);
    (void)api->net_tcp_close();
}

/* The keys of the connection come from this alone, so without it there is none. */
static int fill_entropy(const struct KernelApi* api, u8* out, usize out_len) {
    usize got = 0;
    return api->fs_read_file && !api->fs_read_file("/dev/urandom", out, out_len, &got) && got == out_len;
}

static int set_x509_validation_time(const struct KernelApi* api) {
    static const u16 month_days[12] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
    };
    struct RtcDateTime rtc;
    u32 year;
    u32 month;
    u32 day;
    u32 days;
    u32 seconds;
    int leap;

    if (!api || !api->rtc_get_time || api->rtc_get_time(&rtc) != 0) {
        return 0;
    }

    /* The kernel RTC API stores the CMOS year as 0..99, displayed as 2000..2099. */
    year = 2000U + (u32)rtc.year;
    month = (u32)rtc.month;
    day = (u32)rtc.day;
    if (month < 1U || month > 12U || day < 1U || day > 31U ||
        rtc.hour > 23U || rtc.minute > 59U || rtc.second > 60U) {
        return 0;
    }

    leap = ((year % 4U) == 0U && (year % 100U) != 0U) || (year % 400U) == 0U;
    days = year * 365U + (year + 3U) / 4U - (year + 99U) / 100U + (year + 399U) / 400U;
    days += month_days[month - 1U];
    if (leap && month > 2U) {
        days++;
    }
    days += day - 1U;
    seconds = (u32)rtc.hour * 3600U + (u32)rtc.minute * 60U + (u32)rtc.second;

    br_x509_minimal_set_time(&g_tls_xc, days, seconds);
    return 1;
}

static int http_get_over_tcp(const struct KernelApi* api, const struct ParsedUrl* u, char* out, usize out_cap, usize* out_len) {
    static char req[1536];
    usize req_len = 0;
    static const char p1[] = "GET ";
    static const char p2[] = " HTTP/1.0\r\nHost: ";
    static const char p3[] = "\r\n" HTTP_DEFAULT_USER_AGENT
                             "Accept: text/html,application/xhtml+xml,image/png,image/*;q=0.8,*/*;q=0.5\r\n"
                             "Accept-Language: en-US,en;q=0.9\r\n"
                             "Accept-Charset: utf-8\r\n"
                             "Connection: close\r\n\r\n";
    u8 chunk[1024];
    usize total = 0;

    if (!api || !u || !out || !out_len || out_cap < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }

    req_len = str_len(p1) + str_len(u->path) + str_len(p2) + str_len(u->host) + str_len(p3);
    if (req_len + 1U > sizeof(req)) {
        return HTTP_ERR_BAD_ARGS;
    }

    req[0] = 0;
    str_copy(req, p1, sizeof(req));
    str_copy(req + str_len(req), u->path, sizeof(req) - str_len(req));
    str_copy(req + str_len(req), p2, sizeof(req) - str_len(req));
    str_copy(req + str_len(req), u->host, sizeof(req) - str_len(req));
    str_copy(req + str_len(req), p3, sizeof(req) - str_len(req));
    req_len = str_len(req);

    if (api->net_tcp_connect(u->host, u->port, HTTP_TIMEOUT_MS) != 0) {
        return HTTP_ERR_TCP_CONNECT;
    }
    if (api->net_tcp_send(req, req_len) != 0) {
        (void)api->net_tcp_close();
        return HTTP_ERR_TCP_IO;
    }

    while (total + 1U < out_cap) {
        usize got = 0;
        int rc = api->net_tcp_recv(chunk, sizeof(chunk), &got, HTTP_TIMEOUT_MS);
        if (rc == 1) {
            break;
        }
        if (rc != 0) {
            (void)api->net_tcp_close();
            return HTTP_ERR_TCP_IO;
        }
        if (got == 0U) {
            continue;
        }
        if (total + got + 1U > out_cap) {
            got = out_cap - total - 1U;
        }
        memcpy(out + total, chunk, got);
        total += got;
        if (total + 1U >= out_cap) {
            break;
        }
    }

    (void)api->net_tcp_close();
    out[total] = 0;
    *out_len = total;
    return (total > 0U) ? 0 : HTTP_ERR_TCP_IO;
}

static int tls_response_reserve(const struct KernelApi* api, char** data,
                                usize* capacity, usize required) {
    usize next_capacity;
    char* next;
    if (!api || !api->mem_alloc || !api->mem_realloc || !data || !capacity) {
        return 0;
    }
    if (required <= *capacity) {
        return 1;
    }
    next_capacity = *capacity ? *capacity : 4096U;
    while (next_capacity < required) {
        if (next_capacity > 0x7FFFFFFFU) {
            next_capacity = required;
            break;
        }
        next_capacity *= 2U;
    }
    next = *data ? (char*)api->mem_realloc(*data, next_capacity)
                 : (char*)api->mem_alloc(next_capacity);
    if (!next) {
        return 0;
    }
    *data = next;
    *capacity = next_capacity;
    return 1;
}

static void uint_text(usize value, char out[16]) {
    char reverse[16];
    usize used = 0U;
    usize i;
    do {
        reverse[used++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U && used + 1U < sizeof(reverse));
    for (i = 0U; i < used; i++) out[i] = reverse[used - i - 1U];
    out[used] = 0;
}

static int range_starts_with_ci(const char* data, usize length,
                                const char* wanted) {
    usize i;
    usize wanted_length = str_len(wanted);
    if (!data || wanted_length > length) return 0;
    for (i = 0U; i < wanted_length; i++) {
        if (to_lower(data[i]) != to_lower(wanted[i])) return 0;
    }
    return 1;
}

static int range_contains_ci(const char* data, usize length,
                             const char* wanted) {
    usize i;
    usize wanted_length = str_len(wanted);
    if (!data || wanted_length == 0U || wanted_length > length) return 0;
    for (i = 0U; i + wanted_length <= length; i++) {
        if (range_starts_with_ci(data + i, length - i, wanted)) return 1;
    }
    return 0;
}

static int chunked_body_complete(const char* body, usize length) {
    usize at = 0U;
    for (;;) {
        u32 chunk_size = 0U;
        int digits = 0;
        while (at < length && body[at] != '\r') {
            char c = body[at++];
            u32 digit;
            if (c == ';' || c == ' ' || c == '\t') {
                while (at < length && body[at] != '\r') at++;
                break;
            }
            if (c >= '0' && c <= '9') digit = (u32)(c - '0');
            else if (c >= 'a' && c <= 'f') digit = (u32)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = (u32)(c - 'A' + 10);
            else return 0;
            if (chunk_size > 0x0FFFFFFFU) return 0;
            chunk_size = chunk_size * 16U + digit;
            digits = 1;
        }
        if (!digits || at + 1U >= length || body[at] != '\r' ||
            body[at + 1U] != '\n') return 0;
        at += 2U;
        if (chunk_size == 0U) {
            usize trailer_at;
            if (at + 1U < length && body[at] == '\r' &&
                body[at + 1U] == '\n') return 1;
            for (trailer_at = at; trailer_at + 3U < length; trailer_at++) {
                if (body[trailer_at] == '\r' && body[trailer_at + 1U] == '\n' &&
                    body[trailer_at + 2U] == '\r' &&
                    body[trailer_at + 3U] == '\n') return 1;
            }
            return 0;
        }
        if ((usize)chunk_size > length - at) return 0;
        at += (usize)chunk_size;
        if (at + 1U >= length || body[at] != '\r' || body[at + 1U] != '\n') {
            return 0;
        }
        at += 2U;
    }
}

static int http_response_complete(const char* data, usize length) {
    usize header_end = 0U;
    usize line_start;
    usize content_length = 0U;
    int has_content_length = 0;
    int is_chunked = 0;
    usize i;

    if (!data) return 0;
    for (;;) {
        header_end = 0U;
        for (i = 0U; i + 3U < length; i++) {
            if (data[i] == '\r' && data[i + 1U] == '\n' &&
                data[i + 2U] == '\r' && data[i + 3U] == '\n') {
                header_end = i + 4U;
                break;
            }
        }
        if (header_end == 0U) return 0;
        /* HTTP/1.1 servers may send interim 1xx responses (e.g. 103 Early
           Hints) before the final one; they carry no body. */
        if (header_end > 12U && range_starts_with_ci(data, length, "HTTP/1.") &&
            data[8] == ' ' && data[9] == '1' && !(data[10] == '0' && data[11] == '1')) {
            data += header_end;
            length -= header_end;
            continue;
        }
        break;
    }

    line_start = 0U;
    while (line_start + 1U < header_end) {
        usize line_end = line_start;
        const char* value;
        usize value_length;
        while (line_end + 1U < header_end &&
               !(data[line_end] == '\r' && data[line_end + 1U] == '\n')) {
            line_end++;
        }
        if (range_starts_with_ci(data + line_start, line_end - line_start,
                                 "Content-Length:")) {
            usize value_at = line_start + 15U;
            has_content_length = 1;
            content_length = 0U;
            while (value_at < line_end &&
                   (data[value_at] == ' ' || data[value_at] == '\t')) value_at++;
            while (value_at < line_end && data[value_at] >= '0' &&
                   data[value_at] <= '9') {
                usize digit = (usize)(data[value_at++] - '0');
                if (content_length > (0xFFFFFFFFU - digit) / 10U) return 0;
                content_length = content_length * 10U + digit;
            }
        } else if (range_starts_with_ci(data + line_start,
                                        line_end - line_start,
                                        "Transfer-Encoding:")) {
            value = data + line_start + 18U;
            value_length = line_end - line_start - 18U;
            if (range_contains_ci(value, value_length, "chunked")) is_chunked = 1;
        }
        if (line_end + 2U > header_end) break;
        line_start = line_end + 2U;
    }
    if (is_chunked) {
        return chunked_body_complete(data + header_end, length - header_end);
    }
    if (has_content_length) {
        return content_length <= length - header_end;
    }
    return 0;
}

static int tls_write_http_request(const struct ParsedUrl* u,const char* method,
                                  const char* content_type,const void* body,
                                  usize body_length,const char* request_headers) {
    char content_length[16];
    int profile=request_profile(request_headers);
    static const char p2[]=" HTTP/1.0\r\nHost: ";
    static const char p2_profile[]=" HTTP/1.1\r\nHost: ";
    static const char p3[]="\r\n"
        "Accept: text/html,application/xhtml+xml,image/png,image/*;q=0.8,*/*;q=0.5\r\n"
        "Accept-Language: en-US,en;q=0.9\r\n"
        "Accept-Charset: utf-8\r\n";
    static const char p3_profile[]="\r\nConnection: close\r\n";
    if(br_sslio_write_all(&g_tls_ioc,method,str_len(method))!=0||
       br_sslio_write_all(&g_tls_ioc," ",1U)!=0||
       br_sslio_write_all(&g_tls_ioc,u->path,str_len(u->path))!=0||
       br_sslio_write_all(&g_tls_ioc,profile?p2_profile:p2,(profile?sizeof(p2_profile):sizeof(p2))-1U)!=0||
       br_sslio_write_all(&g_tls_ioc,u->host,str_len(u->host))!=0)return -1;
    if(profile&&u->port!=443U) {
        char port[16];uint_text(u->port,port);
        if(br_sslio_write_all(&g_tls_ioc,":",1U)!=0||br_sslio_write_all(&g_tls_ioc,port,str_len(port))!=0)return -1;
    }
    if(br_sslio_write_all(&g_tls_ioc,profile?p3_profile:p3,(profile?sizeof(p3_profile):sizeof(p3))-1U)!=0)return -1;
    if(!request_has_header(request_headers,"User-Agent")&&
       br_sslio_write_all(&g_tls_ioc,HTTP_DEFAULT_USER_AGENT,sizeof(HTTP_DEFAULT_USER_AGENT)-1U)!=0)return -1;
    if(body_length>0U) {
        const char* type=content_type&&content_type[0]?content_type:"application/octet-stream";
        uint_text(body_length,content_length);
        if(br_sslio_write_all(&g_tls_ioc,"Content-Type: ",14U)!=0||
           br_sslio_write_all(&g_tls_ioc,type,str_len(type))!=0||
           br_sslio_write_all(&g_tls_ioc,"\r\nContent-Length: ",18U)!=0||
           br_sslio_write_all(&g_tls_ioc,content_length,str_len(content_length))!=0||
           br_sslio_write_all(&g_tls_ioc,"\r\n",2U)!=0)return -1;
    }
    /* Write caller lines one by one; private control lines never reach the wire. */
    for(const char* p=request_headers;p&&*p;) {
        const char* end=p;while(*end&&*end!='\r'&&*end!='\n')end++;
        if(end>p&&!request_is_control(p,end)&&
           (br_sslio_write_all(&g_tls_ioc,p,(usize)(end-p))!=0||
            br_sslio_write_all(&g_tls_ioc,"\r\n",2U)!=0))return -1;
        p=end;while(*p=='\r'||*p=='\n')p++;
    }
    if((profile?br_sslio_write_all(&g_tls_ioc,"\r\n",2U):
        br_sslio_write_all(&g_tls_ioc,"Connection: close\r\n\r\n",21U))!=0||
       (body_length>0U&&br_sslio_write_all(&g_tls_ioc,body,body_length)!=0)||
       br_sslio_flush(&g_tls_ioc)!=0)return -1;
    return 0;
}

#include "tls_validation.h"
static int https_request_tls(const struct KernelApi* api, const struct ParsedUrl* u,
                             const char* method, const char* content_type,
                             const void* body, usize body_length,
                             const char* request_headers,
                             char** out_data, usize* out_capacity,
                             usize* out_len, int dynamic,const struct HttpRawSink* sink,
                             const struct HttpTlsPolicy* policy) {
    struct TcpIoContext ioctx;
    u8 entropy[64];
    char* out;
    usize out_cap;
    usize total = 0;
    usize ta_count;
    int err;
    int truncated = 0;
    int message_complete = 0;
    struct TlsValidation validation={&tls_validation_vtable,&g_tls_xc,api,0,0,0,0,0};
    if(policy) {
        if(!u||!http_tls_policy_matches(policy,u->host,u->port))return HTTP_ERR_BAD_ARGS;
        validation.exception=http_tls_policy_errors(policy);
    }

    if (!api || !u || !method || !out_data || !out_capacity || !out_len ||
        (body_length > 0U && !body)) {
        return HTTP_ERR_BAD_ARGS;
    }
    out = *out_data;
    out_cap = *out_capacity;
    if (sink) {
        if(!sink->receive)return HTTP_ERR_BAD_ARGS;
    } else if (dynamic) {
        if (!api->mem_free || !tls_response_reserve(api, out_data, out_capacity, 4096U)) {
            return HTTP_ERR_OUT_OF_MEMORY;
        }
        out = *out_data;
        out_cap = *out_capacity;
    } else if (!out || out_cap < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }
    if (!api->net_tcp_connect || !api->net_tcp_send || !api->net_tcp_recv || !api->net_tcp_close) {
        return HTTP_ERR_BAD_ARGS;
    }

    ta_count = load_trust_anchors(api);
    if (ta_count == 0U) {
        return HTTP_ERR_CA_MISSING;
    }
#define TLS_RETURN(value) do { if(validation.cert)api->mem_free(validation.cert); release_trust_anchors(api); return (value); } while (0)

    if (api->net_tcp_connect(u->host, u->port, HTTP_TIMEOUT_MS) != 0) {
        TLS_RETURN(HTTP_ERR_TCP_CONNECT);
    }

    br_ssl_client_init_full(&g_tls_sc, &g_tls_xc, g_tas, ta_count);
    if(policy)br_ssl_engine_set_x509(&g_tls_sc.eng,&validation.vtable);
    br_ssl_engine_set_buffer(&g_tls_sc.eng, g_tls_iobuf, sizeof(g_tls_iobuf), 1);
    if (!set_x509_validation_time(api)) {
        (void)api->net_tcp_close();
        TLS_RETURN(HTTP_ERR_TLS_BASE - BR_ERR_X509_TIME_UNKNOWN);
    }
    if (!fill_entropy(api, entropy, sizeof(entropy))) {
        (void)api->net_tcp_close();
        TLS_RETURN(HTTP_ERR_TLS_BASE - BR_ERR_NO_RANDOM);
    }
    br_ssl_engine_inject_entropy(&g_tls_sc.eng, entropy, sizeof(entropy));
    ioctx.tls_profile = request_profile(request_headers) == HTTP_PROFILE_CHROMIUM ?
                        TLS_PROFILE_CHROMIUM : TLS_PROFILE_NONE;
    ioctx.hello_written = 0;
    if (ioctx.tls_profile == TLS_PROFILE_CHROMIUM) {
        /* Advertised by the rewritten hello as well; BearSSL must know it so a
           server's ALPN reply is accepted. h2 is not implemented. */
        br_ssl_engine_set_protocol_names(&g_tls_sc.eng, k_alpn_http11, 1U);
    }

    if (!br_ssl_client_reset(&g_tls_sc, u->host, 0)) {
        (void)api->net_tcp_close();
        TLS_RETURN(HTTP_ERR_TLS_BASE - BR_ERR_BAD_PARAM);
    }

    ioctx.api = api;
    ioctx.eof = 0;
    ioctx.timeout_retries = 0;
    ioctx.hello_written = 0;
    br_sslio_init(&g_tls_ioc, &g_tls_sc.eng, tcp_low_read, &ioctx, tcp_low_write, &ioctx);

    if (tls_write_http_request(u,method,content_type,body,body_length,request_headers) != 0) {
        err = br_ssl_engine_last_error(&g_tls_sc.eng);
        (void)api->net_tcp_close();
        if (err == BR_ERR_OK) {
            err = BR_ERR_IO;
        }
        TLS_RETURN(HTTP_ERR_TLS_BASE - err);
    }

    for (;;) {
        int rlen = br_sslio_read(&g_tls_ioc, g_tls_tmp, sizeof(g_tls_tmp));
        if (rlen < 0) {
            err = br_ssl_engine_last_error(&g_tls_sc.eng);
            if (tls_response_eof(&ioctx, err, total)) {
                /* Close-delimited HTTP responses are complete after EOF. Some
                   firmware-grade TCP backends lose the final FIN, so a full
                   idle window after receiving data is treated the same way. */
                message_complete = 1;
                break;
            }
            tls_close_transport(api);
            if (err == BR_ERR_OK) {
                err = BR_ERR_IO;
            }
            TLS_RETURN(HTTP_ERR_TLS_BASE - err);
        }
        if (rlen == 0) {
            continue;
        }
        if(sink) {
            if((usize)rlen>0xffffffffU-total) {
                br_ssl_engine_close(&g_tls_sc.eng);(void)api->net_tcp_close();
                TLS_RETURN(HTTP_ERR_OUT_OF_MEMORY);
            }
            int rc=sink->receive(sink->context,g_tls_tmp,(usize)rlen);
            total+=(usize)rlen;
            if(rc<0) {
                br_ssl_engine_close(&g_tls_sc.eng);(void)api->net_tcp_close();
                TLS_RETURN(-8);
            }
            if(rc>0){message_complete=1;break;}
            continue;
        }
        if (total > 0xFFFFFFFEU || (usize)rlen > 0xFFFFFFFEU - total) {
            br_ssl_engine_close(&g_tls_sc.eng);
            (void)api->net_tcp_close();
            TLS_RETURN(HTTP_ERR_OUT_OF_MEMORY);
        }
        if (total + (usize)rlen + 1U > out_cap) {
            if (dynamic) {
                if (!tls_response_reserve(api, out_data, out_capacity,
                                          total + (usize)rlen + 1U)) {
                    br_ssl_engine_close(&g_tls_sc.eng);
                    (void)api->net_tcp_close();
                    TLS_RETURN(HTTP_ERR_OUT_OF_MEMORY);
                }
                out = *out_data;
                out_cap = *out_capacity;
            } else {
                usize take = out_cap - total - 1U;
                if (take > 0U) {
                    memcpy(out + total, g_tls_tmp, take);
                    total += take;
                }
                truncated = 1;
                break;
            }
        }
        memcpy(out + total, g_tls_tmp, (usize)rlen);
        total += (usize)rlen;
        if (http_response_complete(out, total)) {
            message_complete = 1;
            break;
        }
    }

    if(!sink)out[total] = 0;
    *out_data = out;
    *out_capacity = out_cap;
    *out_len = total;

    if (truncated || message_complete) {
        /* The caller's response buffer is intentionally bounded. Do not ask
           br_sslio_close() to read and authenticate the entire remaining
           HTTP body merely to perform a graceful TLS shutdown. Plain HTTP
           already returns the captured prefix in this situation. */
        br_ssl_engine_close(&g_tls_sc.eng);
        (void)api->net_tcp_close();
        TLS_RETURN((total > 0U) ? 0 : (HTTP_ERR_TLS_BASE - BR_ERR_IO));
    }

    tls_close_transport(api);

    if (br_ssl_engine_current_state(&g_tls_sc.eng) == BR_SSL_CLOSED) {
        err = br_ssl_engine_last_error(&g_tls_sc.eng);
        if (err != BR_ERR_OK && err != BR_ERR_RECV_FATAL_ALERT) {
            if (!ioctx.eof || total == 0U) {
                TLS_RETURN(HTTP_ERR_TLS_BASE - err);
            }
        }
    } else if (total == 0U) {
        TLS_RETURN(HTTP_ERR_TLS_BASE - BR_ERR_IO);
    }

    TLS_RETURN((total > 0U) ? 0 : (HTTP_ERR_TLS_BASE - BR_ERR_IO));
#undef TLS_RETURN
}

static int strip_http_headers(char* data, usize data_len, usize* out_len) {
    usize i;
    if (!data || !out_len) {
        return -1;
    }
    for (i = 0; i + 3U < data_len; i++) {
        if (data[i] == '\r' && data[i + 1U] == '\n' && data[i + 2U] == '\r' && data[i + 3U] == '\n') {
            usize body_off = i + 4U;
            usize body_len = data_len - body_off;
            if (body_len > 0U) {
                memmove(data, data + body_off, body_len);
            }
            data[body_len] = 0;
            *out_len = body_len;
            return 0;
        }
    }
    *out_len = data_len;
    return 0;
}

int http_get_impl(const struct KernelApi* api, const char* url, char* out_data, usize out_size, usize* out_len) {
    struct ParsedUrl u;
    usize raw_len = 0;
    int rc;

    if (!api || !url || !out_data || !out_len || out_size < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }
    out_data[0] = 0;
    *out_len = 0;

    if (!parse_url(url, &u)) {
        return HTTP_ERR_BAD_URL;
    }

    if (u.https) {
        char* buffer = out_data;
        usize capacity = out_size;
        rc = https_request_tls(api, &u, "GET", 0, 0, 0U, 0,
                               &buffer, &capacity, &raw_len, 0,0,0);
    } else {
        rc = http_get_over_tcp(api, &u, out_data, out_size, &raw_len);
    }
    if (rc != 0) {
        return rc;
    }

    if (strip_http_headers(out_data, raw_len, out_len) != 0) {
        return HTTP_ERR_TCP_IO;
    }
    return 0;
}

int bearssl_https_get_impl(const struct KernelApi* api, const char* host, u16 port,
                           const char* path, char* out_data, usize out_size,
                           usize* out_len) {
    struct ParsedUrl u;

    if (!api || !host || !path || !out_data || !out_len || out_size < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }

    memset(&u, 0, sizeof(u));
    u.https = 1;
    u.port = port;
    str_copy(u.host, host, sizeof(u.host));
    str_copy(u.path, path, sizeof(u.path));
    {
        char* buffer = out_data;
        usize capacity = out_size;
        return https_request_tls(api, &u, "GET", 0, 0, 0U, 0,
                                 &buffer, &capacity, out_len, 0,0,0);
    }
}

int bearssl_https_get_alloc_impl(const struct KernelApi* api, const char* host,
                                 u16 port, const char* path, char** out_data,
                                 usize* out_capacity, usize* out_len) {
    struct ParsedUrl u;
    int result;
    if (!api || !host || !path || !out_data || !out_capacity || !out_len ||
        !api->mem_alloc || !api->mem_realloc || !api->mem_free) {
        return HTTP_ERR_BAD_ARGS;
    }
    *out_data = 0;
    *out_capacity = 0U;
    *out_len = 0U;
    memset(&u, 0, sizeof(u));
    u.https = 1;
    u.port = port;
    str_copy(u.host, host, sizeof(u.host));
    str_copy(u.path, path, sizeof(u.path));
    result = https_request_tls(api, &u, "GET", 0, 0, 0U, 0,
                               out_data, out_capacity, out_len, 1,0,0);
    if (result != 0 && *out_data) {
        api->mem_free(*out_data);
        *out_data = 0;
        *out_capacity = 0U;
        *out_len = 0U;
    }
    return result;
}

int bearssl_https_policy_impl(const struct KernelApi* api, const char* host,
                                  u16 port, const char* path, const char* method,
                                  const char* content_type, const void* body,
                                  usize body_length, const char* request_headers,
                                  char** out_data, usize* out_capacity,
                                  usize* out_len, const struct HttpTlsPolicy* policy) {
    struct ParsedUrl u;
    int result;
    if (!api || !host || !path || !method || !out_data || !out_capacity ||
        !out_len || (body_length > 0U && !body) || !api->mem_alloc ||
        !api->mem_realloc || !api->mem_free) {
        return HTTP_ERR_BAD_ARGS;
    }
    *out_data = 0;
    *out_capacity = 0U;
    *out_len = 0U;
    memset(&u, 0, sizeof(u));
    u.https = 1;
    u.port = port;
    str_copy(u.host, host, sizeof(u.host));
    str_copy(u.path, path, sizeof(u.path));
    result = https_request_tls(api, &u, method, content_type, body, body_length,
                               request_headers,
                               out_data, out_capacity, out_len, 1,0,policy);
    if (result != 0 && *out_data) {
        api->mem_free(*out_data);
        *out_data = 0;
        *out_capacity = 0U;
        *out_len = 0U;
    }
    return result;
}

int bearssl_https_request_ex_impl(const struct KernelApi* api,const char* host,u16 port,
    const char* path,const char* method,const char* type,const void* body,usize length,
    const char* headers,char** data,usize* capacity,usize* size) {
    return bearssl_https_policy_impl(api,host,port,path,method,type,body,length,headers,data,capacity,size,0);
}

int bearssl_https_request_impl(const struct KernelApi* api, const char* host,
                               u16 port, const char* path, const char* method,
                               const char* content_type, const void* body,
                               usize body_length, char** out_data,
                               usize* out_capacity, usize* out_len) {
    return bearssl_https_request_ex_impl(api, host, port, path, method,
                                         content_type, body, body_length, 0,
                                         out_data, out_capacity, out_len);
}

int bearssl_stream_policy_impl(const struct KernelApi* api,const char* host,u16 port,
    const char* path,const char* headers,const struct HttpRawSink* sink,const struct HttpTlsPolicy* policy) {
    struct ParsedUrl u;char* data=0;usize capacity=0,length=0;
    if(!api || !host || !path || !sink || !sink->receive)return HTTP_ERR_BAD_ARGS;
    memset(&u,0,sizeof(u));u.https=1;u.port=port;
    str_copy(u.host,host,sizeof(u.host));str_copy(u.path,path,sizeof(u.path));
    return https_request_tls(api,&u,"GET",0,0,0U,headers,&data,&capacity,&length,0,sink,policy);
}
int bearssl_https_stream_impl(const struct KernelApi* api,const char* host,u16 port,
                              const char* path,const char* headers,const struct HttpRawSink* sink) {
    return bearssl_stream_policy_impl(api,host,port,path,headers,sink,0);
}
