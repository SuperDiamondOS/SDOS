#include "http_client.h"
#include "stream_parser.h"
#include "http_request_headers.h"
#include "../../TCP.LIB/tcp.h"

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define HTTP_TIMEOUT_MS 8000U
#define MAX_URL_HOST 256U
#define MAX_URL_PATH 896U
#define HTTP_ERR_BAD_ARGS -1
#define HTTP_ERR_BAD_URL -2
#define HTTP_ERR_TCP_CONNECT -3
#define HTTP_ERR_TCP_IO -4
#define HTTP_ERR_TLS_LOAD -5
#define HTTP_ERR_TOO_MANY_REDIRECTS -6
#define HTTP_ERR_OUT_OF_MEMORY -7
#define MAX_URL 1024U
#define HTTP_REQUEST_MAX 8192U
#define HTTP_RAW_SIZE 16384U
#define HTTP_MAX_REDIRECTS 8U
#define HTTPS_MAX_ATTEMPTS 2U
#define HTTP_ERR_TLS_BASE -1000

struct ParsedUrl {
    int https;
    char host[MAX_URL_HOST];
    char path[MAX_URL_PATH];
    u16 port;
};

/* Keep the raw response in library storage instead of a user stack. */
static char g_http_raw[HTTP_RAW_SIZE];

void* memcpy(void* dst, const void* src, usize n) {
    u8* d = (u8*)dst;
    const u8* s = (const u8*)src;
    usize i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, usize n) {
    u8* d = (u8*)dst;
    const u8* s = (const u8*)src;
    usize i;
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

void* memset(void* dst, int value, usize n) {
    u8* d = (u8*)dst;
    usize i;
    for (i = 0; i < n; i++) {
        d[i] = (u8)value;
    }
    return dst;
}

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

static int starts_with_ci(const char* s, const char* prefix) {
    usize i = 0;
    while (prefix[i]) {
        if (!s[i] || to_lower(s[i]) != to_lower(prefix[i])) {
            return 0;
        }
        i++;
    }
    return 1;
}

static int strings_equal_ci(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (to_lower(a[i]) != to_lower(b[i])) return 0;
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static void str_copy(char* dst, const char* src, usize cap) {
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

static int parse_u16(const char* s, u16* out) {
    u32 value = 0;
    int found = 0;
    if (!s || !out) {
        return 0;
    }
    while (*s >= '0' && *s <= '9') {
        found = 1;
        value = value * 10U + (u32)(*s - '0');
        if (value > 65535U) {
            return 0;
        }
        s++;
    }
    if (!found || *s != 0) {
        return 0;
    }
    *out = (u16)value;
    return 1;
}

static int parse_url(const char* url, struct ParsedUrl* out) {
    const char* p;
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
    /* Never interpret an ambiguous authority or inject a request-line/header. */
    for(const unsigned char* c=(const unsigned char*)url;*c;c++)
        if(*c<=32||*c==127||*c=='\\')return 0;
    memset(out, 0, sizeof(*out));
    p = url;
    if (starts_with_ci(p, "https://")) {
        out->https = 1;
        out->port = 443U;
        p += 8;
    } else if (starts_with_ci(p, "http://")) {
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
        if(*p=='@')return 0;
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
        usize port_len = (usize)(host_end - colon - 1U);
        if (port_len == 0U || port_len + 1U > sizeof(port_buf)) {
            return 0;
        }
        for (i = 0; i < port_len; i++) {
            port_buf[i] = colon[i + 1U];
        }
        port_buf[port_len] = 0;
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
        if (path_begin[0] == '?') {
            if (path_len + 2U > sizeof(out->path)) {
                return 0;
            }
            out->path[0] = '/';
            for (i = 0; i < path_len; i++) {
                out->path[i + 1U] = path_begin[i];
            }
            out->path[path_len + 1U] = 0;
            return 1;
        }
        if (path_len + 1U > sizeof(out->path)) {
            return 0;
        }
        for (i = 0; i < path_len; i++) {
            out->path[i] = path_begin[i];
        }
        out->path[path_len] = 0;
    }
    return 1;
}

static int response_status(const char* data, usize data_len) {
    usize i = 0;
    int value;

    if (!data || data_len < 12U || data[0] != 'H' || data[1] != 'T' ||
        data[2] != 'T' || data[3] != 'P' || data[4] != '/') {
        return 0;
    }
    while (i < data_len && data[i] != ' ') {
        if (data[i] == '\r' || data[i] == '\n') {
            return 0;
        }
        i++;
    }
    if (i + 3U >= data_len || data[i] != ' ' ||
        data[i + 1U] < '0' || data[i + 1U] > '9' ||
        data[i + 2U] < '0' || data[i + 2U] > '9' ||
        data[i + 3U] < '0' || data[i + 3U] > '9') {
        return 0;
    }
    value = (data[i + 1U] - '0') * 100;
    value += (data[i + 2U] - '0') * 10;
    value += data[i + 3U] - '0';
    return value;
}

static int text_equal_ci(const char* a, const char* b, usize len) {
    usize i;
    for (i = 0; i < len; i++) {
        if (to_lower(a[i]) != to_lower(b[i])) {
            return 0;
        }
    }
    return 1;
}

static int response_location(const char* data, usize data_len,
                             char* out, usize out_cap) {
    usize header_end = 0;
    usize line_start = 0;
    usize i;

    if (!data || !out || out_cap == 0U) {
        return 0;
    }
    out[0] = 0;
    for (i = 0; i + 3U < data_len; i++) {
        if (data[i] == '\r' && data[i + 1U] == '\n' &&
            data[i + 2U] == '\r' && data[i + 3U] == '\n') {
            header_end = i;
            break;
        }
    }
    if (header_end == 0U) {
        return 0;
    }

    while (line_start < header_end) {
        usize line_end = line_start;
        usize value_start;
        usize value_end;
        while (line_end + 1U < header_end &&
               !(data[line_end] == '\r' && data[line_end + 1U] == '\n')) {
            line_end++;
        }
        if (line_end >= 9U && text_equal_ci(data + line_start, "Location:", 9U)) {
            value_start = line_start + 9U;
            while (value_start < line_end &&
                   (data[value_start] == ' ' || data[value_start] == '\t')) {
                value_start++;
            }
            value_end = line_end;
            while (value_end > value_start &&
                   (data[value_end - 1U] == ' ' || data[value_end - 1U] == '\t')) {
                value_end--;
            }
            if (value_end <= value_start || value_end - value_start + 1U > out_cap) {
                return 0;
            }
            for (i = value_start; i < value_end; i++) {
                out[i - value_start] = data[i];
            }
            out[value_end - value_start] = 0;
            return 1;
        }
        if (line_end + 1U >= header_end) {
            break;
        }
        line_start = line_end + 2U;
    }
    return 0;
}

static int header_contains_ci(const char* data, usize length,
                              const char* wanted) {
    usize wanted_length = str_len(wanted);
    usize i;
    if (!data || wanted_length == 0U || wanted_length > length) return 0;
    for (i = 0U; i + wanted_length <= length; i++) {
        if (text_equal_ci(data + i, wanted, wanted_length)) return 1;
    }
    return 0;
}

static int decode_chunked_body(const char* body, usize body_length,
                               char* out, usize out_cap, usize* out_len) {
    usize at = 0U;
    usize used = 0U;
    if (!body || !out || !out_len || out_cap < 2U) return 0;
    for (;;) {
        usize chunk_size = 0U;
        int digits = 0;
        while (at < body_length && body[at] != '\r') {
            char c = body[at++];
            usize digit;
            if (c == ';' || c == ' ' || c == '\t') {
                while (at < body_length && body[at] != '\r') at++;
                break;
            }
            if (c >= '0' && c <= '9') digit = (usize)(c - '0');
            else if (c >= 'a' && c <= 'f') digit = (usize)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = (usize)(c - 'A' + 10);
            else return 0;
            if (chunk_size > (0xFFFFFFFFU - digit) / 16U) return 0;
            chunk_size = chunk_size * 16U + digit;
            digits = 1;
        }
        if (!digits || at + 1U >= body_length || body[at] != '\r' ||
            body[at + 1U] != '\n') return 0;
        at += 2U;
        if (chunk_size == 0U) {
            out[used] = 0;
            *out_len = used;
            return 1;
        }
        if (chunk_size > body_length - at) return 0;
        if (used + chunk_size >= out_cap) chunk_size = out_cap - used - 1U;
        if (chunk_size > 0U) memmove(out + used, body + at, chunk_size);
        used += chunk_size;
        at += chunk_size;
        if (used + 1U >= out_cap) {
            out[used] = 0;
            *out_len = used;
            return 1;
        }
        if (at + 1U >= body_length || body[at] != '\r' || body[at + 1U] != '\n') {
            return 0;
        }
        at += 2U;
    }
}

static int strip_http_headers(char* data, usize data_len,
                              char* out, usize out_cap, usize* out_len) {
    usize i;
    usize body_offset = 0;
    usize body_len;
    int chunked;

    if (!data || !out || !out_len || out_cap < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }
    for (i = 0; i + 3U < data_len; i++) {
        if (data[i] == '\r' && data[i + 1U] == '\n' &&
            data[i + 2U] == '\r' && data[i + 3U] == '\n') {
            body_offset = i + 4U;
            break;
        }
    }
    chunked = header_contains_ci(data, body_offset, "Transfer-Encoding: chunked");
    body_len = data_len - body_offset;
    if (chunked && decode_chunked_body(data + body_offset, body_len,
                                       out, out_cap, out_len)) {
        return 0;
    }
    if (body_len >= out_cap) {
        body_len = out_cap - 1U;
    }
    if (body_len > 0U) {
        memmove(out, data + body_offset, body_len);
    }
    out[body_len] = 0;
    *out_len = body_len;
    return 0;
}

static void append_text(char* out, usize cap, const char* text) {
    usize used;
    usize i;

    if (!out || cap == 0U || !text) {
        return;
    }
    used = str_len(out);
    for (i = 0; text[i] && used + 1U < cap; i++) {
        out[used++] = text[i];
    }
    out[used] = 0;
}

static void append_uint(char* out, usize cap, usize value) {
    char digits[16];
    usize used = 0U;
    do {
        digits[used++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U && used < sizeof(digits));
    while (used > 0U) {
        char one[2];
        one[0] = digits[--used];
        one[1] = 0;
        append_text(out, cap, one);
    }
}

static int build_origin(const struct ParsedUrl* url, char* out, usize cap) {
    char port[8];
    usize pos;
    u16 value;

    if (!url || !out || cap == 0U) {
        return 0;
    }
    out[0] = 0;
    append_text(out, cap, url->https ? "https://" : "http://");
    append_text(out, cap, url->host);
    if ((!url->https && url->port != 80U) || (url->https && url->port != 443U)) {
        pos = sizeof(port) - 1U;
        port[pos] = 0;
        value = url->port;
        do {
            if (pos == 0U) {
                return 0;
            }
            port[--pos] = (char)('0' + (value % 10U));
            value = (u16)(value / 10U);
        } while (value != 0U);
        append_text(out, cap, ":");
        append_text(out, cap, port + pos);
    }
    return str_len(out) + 1U <= cap;
}

static int resolve_redirect(const struct ParsedUrl* current,
                            const char* location, char* out, usize cap) {
    char origin[MAX_URL];
    usize base_len;
    usize i;

    if (!current || !location || !location[0] || !out || cap == 0U) {
        return 0;
    }
    out[0] = 0;
    if (starts_with_ci(location, "http://") || starts_with_ci(location, "https://")) {
        str_copy(out, location, cap);
        return str_len(out) + 1U <= cap;
    }
    if (!build_origin(current, origin, sizeof(origin))) {
        return 0;
    }
    if (location[0] == '/' && location[1] == '/') {
        append_text(out, cap, current->https ? "https:" : "http:");
        append_text(out, cap, location);
        return str_len(out) + 1U <= cap;
    }
    append_text(out, cap, origin);
    if (location[0] == '/') {
        append_text(out, cap, location);
        return str_len(out) + 1U <= cap;
    }

    base_len = str_len(current->path);
    while (base_len > 0U && current->path[base_len - 1U] != '/') {
        base_len--;
    }
    if (base_len == 0U) {
        append_text(out, cap, "/");
    } else {
        for (i = 0; i < base_len; i++) {
            char one[2];
            one[0] = current->path[i];
            one[1] = 0;
            append_text(out, cap, one);
        }
    }
    append_text(out, cap, location);
    return str_len(out) + 1U <= cap;
}

static int http_get_over_tcp(const struct KernelApi* api,
                             const struct ParsedUrl* url,
                             char* out, usize out_cap, usize* out_len) {
    static char request[HTTP_REQUEST_MAX];
    u8 chunk[1024];
    usize total = 0;
    usize request_len;
    const char* prefix = "GET ";
    const char* middle = " HTTP/1.0\r\nHost: ";
    const char* suffix = "\r\n" HTTP_DEFAULT_USER_AGENT
                         "Accept-Language: en-US,en;q=0.9\r\n"
                         "Connection: close\r\n\r\n";

    if (!api || !url || !out || !out_len || out_cap < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }
    request[0] = 0;
    str_copy(request, prefix, sizeof(request));
    str_copy(request + str_len(request), url->path, sizeof(request) - str_len(request));
    str_copy(request + str_len(request), middle, sizeof(request) - str_len(request));
    str_copy(request + str_len(request), url->host, sizeof(request) - str_len(request));
    if(url->port!=80){append_text(request,sizeof(request),":");append_uint(request,sizeof(request),url->port);}
    str_copy(request + str_len(request), suffix, sizeof(request) - str_len(request));
    request_len = str_len(request);
    if (request_len + 1U > sizeof(request)) {
        return HTTP_ERR_BAD_ARGS;
    }
    if (!api->net_tcp_connect || api->net_tcp_connect(url->host, url->port, HTTP_TIMEOUT_MS) != 0) {
        return HTTP_ERR_TCP_CONNECT;
    }
    if (!api->net_tcp_send || api->net_tcp_send(request, request_len) != 0) {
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
    }
    (void)api->net_tcp_close();
    out[total] = 0;
    *out_len = total;
    return total > 0U ? 0 : HTTP_ERR_TCP_IO;
}

static int dynamic_reserve(const struct KernelApi* api, char** data,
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

static usize raw_header_size(const char* raw, usize raw_len) {
    usize i;
    if (!raw) return 0U;
    for (i = 0U; i + 3U < raw_len; i++) {
        if (raw[i] == '\r' && raw[i + 1U] == '\n' &&
            raw[i + 2U] == '\r' && raw[i + 3U] == '\n') {
            return i + 4U;
        }
    }
    return 0U;
}

static int response_append_headers(const struct KernelApi* api,
                                   struct HttpResponse* response,
                                   const char* request_url,
                                   const char* raw, usize raw_len) {
    static const char marker[] = "X-SDOS-URL: ";
    usize header_len = raw_header_size(raw, raw_len);
    usize marker_len = sizeof(marker) - 1U;
    usize url_len = str_len(request_url);
    usize required;
    char* dst;
    if (!api || !response || !request_url || header_len == 0U) return 1;
    if (response->headers_length > 0xFFFFFFFEU - marker_len - url_len -
                                   header_len - 3U) return 0;
    required = response->headers_length + marker_len + url_len + 2U +
               header_len + 1U;
    if (!dynamic_reserve(api, &response->headers,
                         &response->headers_capacity, required)) return 0;
    dst = response->headers + response->headers_length;
    memcpy(dst, marker, marker_len);
    dst += marker_len;
    memcpy(dst, request_url, url_len);
    dst += url_len;
    *dst++ = '\r';
    *dst++ = '\n';
    memcpy(dst, raw, header_len);
    dst += header_len;
    *dst = 0;
    response->headers_length = required - 1U;
    response->headers_owned = 1;
    return 1;
}

static int http_request_over_tcp_alloc(const struct KernelApi* api,
                                       const struct ParsedUrl* url,
                                       const char* method,
                                       const char* content_type,
                                       const void* body, usize body_length,
                                       const char* request_headers,
                                       char** out, usize* out_capacity,
                                       usize* out_len,const struct HttpRawSink* sink) {
    static char request[HTTP_REQUEST_MAX];
    u8 chunk[1024];
    usize total = 0U;
    usize request_len;
    const char* middle = " HTTP/1.0\r\nHost: ";
    const char* suffix = "\r\n"
                          "Accept: text/html,application/xhtml+xml,image/png,image/*;q=0.8,*/*;q=0.5\r\n"
                          "Accept-Language: en-US,en;q=0.9\r\n"
                          "Accept-Charset: utf-8\r\n";

    if (!api || !url || !method || !out || !out_capacity || !out_len ||
        (body_length > 0U && !body) || !api->mem_free ||
        (!sink && !dynamic_reserve(api, out, out_capacity, 4096U))) {
        return HTTP_ERR_OUT_OF_MEMORY;
    }
    if(!api->net_tcp_connect || !api->net_tcp_send || !api->net_tcp_recv || !api->net_tcp_close)
        return HTTP_ERR_BAD_ARGS;
    int profile=request_profile(request_headers);
    request[0] = 0;
    append_text(request, sizeof(request), method);
    append_text(request, sizeof(request), " ");
    append_text(request, sizeof(request), url->path);
    append_text(request, sizeof(request), profile ? " HTTP/1.1\r\nHost: " : middle);
    append_text(request, sizeof(request), url->host);
    if(url->port!=80){append_text(request,sizeof(request),":");append_uint(request,sizeof(request),url->port);}
    append_text(request, sizeof(request), profile ? "\r\nConnection: close\r\n" : suffix);
    if(!request_has_header(request_headers,"User-Agent"))
        append_text(request,sizeof(request),HTTP_DEFAULT_USER_AGENT);
    if (body_length > 0U || strings_equal_ci(method,"POST") || strings_equal_ci(method,"PUT")) {
        if(body_length||!request_has_header(request_headers,"Content-Type")) {
            append_text(request, sizeof(request), "Content-Type: ");
            append_text(request, sizeof(request), content_type && content_type[0] ?
                        content_type : "application/octet-stream");
            append_text(request, sizeof(request), "\r\n");
        }
        if(body_length||!request_has_header(request_headers,"Content-Length")) {
            append_text(request, sizeof(request), "Content-Length: ");
            append_uint(request, sizeof(request), body_length);
            append_text(request, sizeof(request), "\r\n");
        }
    }
    if (request_headers && request_headers[0]) {
        usize used = str_len(request);
        /* Control lines (X-SDOS-Profile) are consumed here, never sent. */
        if (request_public_headers(request_headers, request + used,
                                   sizeof(request) - used) == (usize)-1) {
            return HTTP_ERR_BAD_ARGS;
        }
    }
    append_text(request, sizeof(request), profile ? "\r\n" : "Connection: close\r\n\r\n");
    request_len = str_len(request);
    if (request_len + 1U >= sizeof(request)) {
        return HTTP_ERR_BAD_ARGS;
    }
    if (!api->net_tcp_connect || api->net_tcp_connect(url->host, url->port, HTTP_TIMEOUT_MS) != 0) {
        return HTTP_ERR_TCP_CONNECT;
    }
    if (!api->net_tcp_send || api->net_tcp_send(request, request_len) != 0) {
        (void)api->net_tcp_close();
        return HTTP_ERR_TCP_IO;
    }
    if (body_length > 0U && api->net_tcp_send(body, body_length) != 0) {
        (void)api->net_tcp_close();
        return HTTP_ERR_TCP_IO;
    }
    for (;;) {
        usize got = 0U;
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
        if(sink) {
            if(got>0xffffffffU-total){(void)api->net_tcp_close();return HTTP_ERR_OUT_OF_MEMORY;}
            int consumed=sink->receive(sink->context,chunk,got);
            total+=got;
            if(consumed<0){(void)api->net_tcp_close();return -8;}
            if(consumed>0)break;
            continue;
        }
        if (total > 0xFFFFFFFEU || got > 0xFFFFFFFEU - total ||
            !dynamic_reserve(api, out, out_capacity, total + got + 1U)) {
            (void)api->net_tcp_close();
            return HTTP_ERR_OUT_OF_MEMORY;
        }
        memcpy(*out + total, chunk, got);
        total += got;
    }
    (void)api->net_tcp_close();
    if(!sink)(*out)[total] = 0;
    *out_len = total;
    return total > 0U ? 0 : HTTP_ERR_TCP_IO;
}

typedef int (*bearssl_https_get_fn)(const struct KernelApi* api,
                                    const char* host, u16 port,
                                    const char* path, char* out_data,
                                    usize out_size, usize* out_len);
typedef int (*bearssl_https_request_fn)(const struct KernelApi* api,
                                        const char* host, u16 port,
                                        const char* path, const char* method,
                                        const char* content_type,
                                        const void* body, usize body_length,
                                        char** out_data, usize* out_capacity,
                                        usize* out_len);
typedef int (*bearssl_https_ex_fn)(const struct KernelApi* api,
                                   const char* host, u16 port,
                                   const char* path, const char* method,
                                   const char* content_type,
                                   const void* body, usize body_length,
                                   const char* request_headers,
                                   char** out_data, usize* out_capacity,
                                   usize* out_len);

static int fetch_raw(const struct KernelApi* api, const struct ParsedUrl* parsed,
                     usize* out_len) {
    int result;

    if (!api || !parsed || !out_len) {
        return HTTP_ERR_BAD_ARGS;
    }
    if (parsed->https) {
        usize attempt;
        if (!api->lib_open || !api->lib_get_export || !api->lib_close) {
            return HTTP_ERR_TLS_LOAD;
        }
        result = HTTP_ERR_TLS_LOAD;
        for (attempt = 0; attempt < HTTPS_MAX_ATTEMPTS; attempt++) {
            int handle = api->lib_open("/SDOS/LIBS/BEARSSL.LIB");
            bearssl_https_get_fn https_get;

            if (handle <= 0) {
                return HTTP_ERR_TLS_LOAD;
            }
            https_get = (bearssl_https_get_fn)
                        api->lib_get_export(handle, "bearssl_https_get");
            if (!https_get) {
                (void)api->lib_close(handle);
                return HTTP_ERR_TLS_LOAD;
            }
            *out_len = 0;
            result = https_get(api, parsed->host, parsed->port, parsed->path,
                               g_http_raw, sizeof(g_http_raw), out_len);
            (void)api->lib_close(handle);
            if (result == 0 || result > HTTP_ERR_TLS_BASE) {
                break;
            }
        }
    } else {
        result = http_get_over_tcp(api, parsed, g_http_raw, sizeof(g_http_raw), out_len);
    }
    return result;
}

static int fetch_raw_alloc(const struct KernelApi* api,
                           const struct ParsedUrl* parsed,
                           const char* method, const char* content_type,
                           const void* body, usize body_length,
                           const char* request_headers, char** out,
                           usize* out_capacity, usize* out_len, const struct HttpTlsPolicy* policy) {
    int result;
    if (!api || !parsed || !out || !out_capacity || !out_len || !api->mem_free) {
        return HTTP_ERR_BAD_ARGS;
    }
    if (!parsed->https) {
        return http_request_over_tcp_alloc(api, parsed, method, content_type,
                                           body, body_length, request_headers, out,
                                           out_capacity, out_len,0);
    }
    if (!api->lib_open || !api->lib_get_export || !api->lib_close) {
        return HTTP_ERR_TLS_LOAD;
    }
    /* The TLS core already transmits arbitrary methods and non-empty bodies.
       Supply explicit framing for an empty upload without changing its ABI. */
    static char empty_upload_headers[HTTP_REQUEST_MAX];
    if(!body_length&&(strings_equal_ci(method,"POST")||strings_equal_ci(method,"PUT"))) {
        usize n=str_len(request_headers);
        const char* type=content_type&&content_type[0]?content_type:"application/octet-stream";
        usize type_length=str_len(type);
        if(n>=sizeof(empty_upload_headers)-64||type_length>=sizeof(empty_upload_headers)-n-64)return HTTP_ERR_BAD_ARGS;
        str_copy(empty_upload_headers,request_headers?request_headers:"",sizeof(empty_upload_headers));
        if(n&&empty_upload_headers[n-1]!='\n')append_text(empty_upload_headers,sizeof(empty_upload_headers),"\r\n");
        if(!request_has_header(request_headers,"Content-Type")) {
            append_text(empty_upload_headers,sizeof(empty_upload_headers),"Content-Type: ");
            append_text(empty_upload_headers,sizeof(empty_upload_headers),type);
            append_text(empty_upload_headers,sizeof(empty_upload_headers),"\r\n");
        }
        if(!request_has_header(request_headers,"Content-Length"))
            append_text(empty_upload_headers,sizeof(empty_upload_headers),"Content-Length: 0\r\n");
        request_headers=empty_upload_headers;
    }
    result = HTTP_ERR_TLS_LOAD;
    {
        usize attempt;
        /* A closed TLS connection may have delivered a POST before failing.
           Never silently replay non-idempotent requests. */
        usize attempts=strings_equal_ci(method,"GET")?HTTPS_MAX_ATTEMPTS:1U;
        for (attempt = 0U; attempt < attempts; attempt++) {
            int handle = api->lib_open("/SDOS/LIBS/BEARSSL.LIB");
            bearssl_https_request_fn https_request;
            bearssl_https_ex_fn https_request_ex;
            if (handle <= 0) {
                return HTTP_ERR_TLS_LOAD;
            }
            https_request = (bearssl_https_request_fn)
                            api->lib_get_export(handle, "bearssl_https_request");
            https_request_ex = (bearssl_https_ex_fn)
                               api->lib_get_export(handle, "bearssl_https_ex");
            if (!https_request || (request_headers && request_headers[0] &&
                                   !https_request_ex)) {
                (void)api->lib_close(handle);
                return HTTP_ERR_TLS_LOAD;
            }
            *out_len = 0U;
            if (policy) {
                typedef int (*tls_policy_fn)(const struct KernelApi*,const char*,u16,const char*,
                    const char*,const char*,const void*,usize,const char*,char**,usize*,usize*,const struct HttpTlsPolicy*);
                tls_policy_fn checked=(tls_policy_fn)api->lib_get_export(handle,"bearssl_https_policy");
                result=checked?checked(api,parsed->host,parsed->port,parsed->path,method,content_type,
                    body,body_length,request_headers,out,out_capacity,out_len,policy):HTTP_ERR_TLS_LOAD;
            } else if (https_request_ex && request_headers && request_headers[0]) {
                result = https_request_ex(api, parsed->host, parsed->port,
                                          parsed->path, method, content_type,
                                          body, body_length, request_headers,
                                          out, out_capacity, out_len);
            } else {
                result = https_request(api, parsed->host, parsed->port,
                                       parsed->path, method, content_type,
                                       body, body_length, out, out_capacity,
                                       out_len);
            }
            (void)api->lib_close(handle);
            if (result == 0 || result > HTTP_ERR_TLS_BASE || http_tls_certificate_error(result)) {
                break;
            }
            if (*out) {
                api->mem_free(*out);
                *out = 0;
                *out_capacity = 0U;
            }
        }
    }
    return result;
}

static int request_fixed(const struct KernelApi* api, const char* url,
                      char* out_data, usize out_size, int follow_redirects,
                      struct HttpResponse* out_response) {
    char current_url[MAX_URL];
    char next_url[MAX_URL];
    char location[MAX_URL];
    struct ParsedUrl parsed;
    usize raw_len = 0;
    usize redirects = 0;
    usize out_len = 0;
    int result;
    int status;

    if (!out_response) {
        return HTTP_ERR_BAD_ARGS;
    }
    out_response->status = 0;
    out_response->error = HTTP_ERR_BAD_ARGS;
    out_response->body_length = 0;
    out_response->redirects = 0;
    out_response->location[0] = 0;
    out_response->final_url[0] = 0;
    out_response->body = out_data;
    out_response->body_capacity = out_size;
    out_response->body_owned = 0;
    out_response->headers = 0;
    out_response->headers_length = 0U;
    out_response->headers_capacity = 0U;
    out_response->headers_owned = 0;

    if (!api || !url || !out_data || out_size < 2U) {
        return HTTP_ERR_BAD_ARGS;
    }
    out_data[0] = 0;
    if (str_len(url) + 1U > sizeof(current_url)) {
        out_response->error = HTTP_ERR_BAD_URL;
        return HTTP_ERR_BAD_URL;
    }
    str_copy(current_url, url, sizeof(current_url));

    for (;;) {
        if (!parse_url(current_url, &parsed)) {
            out_response->error = HTTP_ERR_BAD_URL;
            return HTTP_ERR_BAD_URL;
        }
        str_copy(out_response->final_url, current_url,
                 sizeof(out_response->final_url));
        /* Keep the transport choice tied to the URL on every redirect. This
         * prevents a stale ParsedUrl flag from sending plain HTTP through the
         * BearSSL loader. */
        parsed.https = starts_with_ci(current_url, "https://") ? 1 : 0;
        if (parsed.https) {
            result = fetch_raw(api, &parsed, &raw_len);
        } else {
            /* Plain HTTP must never depend on the TLS library. Keep this
             * branch explicit so a malformed or stale scheme flag cannot
             * turn an HTTP request into a BearSSL load failure. */
            result = http_get_over_tcp(api, &parsed, g_http_raw,
                                       sizeof(g_http_raw), &raw_len);
        }
        if (result != 0) {
            out_response->error = result;
            return result;
        }
        status = response_status(g_http_raw, raw_len);
        out_response->status = status;
        location[0] = 0;
        if (status >= 300 && status <= 399) {
            (void)response_location(g_http_raw, raw_len, location, sizeof(location));
        }
        str_copy(out_response->location, location, sizeof(out_response->location));
        if (!follow_redirects ||
            !(status == 301 || status == 302 || status == 303 ||
              status == 307 || status == 308) || location[0] == 0) {
            result = strip_http_headers(g_http_raw, raw_len, out_data, out_size, &out_len);
            out_response->body_length = out_len;
            out_response->error = result;
            return result;
        }
        if (redirects >= HTTP_MAX_REDIRECTS ||
            !resolve_redirect(&parsed, location, next_url, sizeof(next_url))) {
            out_response->error = HTTP_ERR_TOO_MANY_REDIRECTS;
            return HTTP_ERR_TOO_MANY_REDIRECTS;
        }
        str_copy(current_url, next_url, sizeof(current_url));
        redirects++;
        out_response->redirects = redirects;
    }
}

void http_response_free_impl(const struct KernelApi* api,
                             struct HttpResponse* response) {
    if (!response) {
        return;
    }
    if (response->body_owned && response->body && api && api->mem_free) {
        api->mem_free(response->body);
    }
    if (response->headers_owned && response->headers && api && api->mem_free) {
        api->mem_free(response->headers);
    }
    response->body = 0;
    response->body_capacity = 0U;
    response->body_length = 0U;
    response->body_owned = 0;
    response->headers = 0;
    response->headers_length = 0U;
    response->headers_capacity = 0U;
    response->headers_owned = 0;
}

static int request_decimal(const char** cursor,const char* end,usize* value) {
    const char* p=*cursor;usize n=0;
    if(p==end||*p<'0'||*p>'9')return 0;
    while(p<end&&*p>='0'&&*p<='9') {
        unsigned digit=(unsigned)(*p++-'0');
        if(n>((usize)-1-digit)/10U)return 0;
        n=n*10U+digit;
    }
    *value=n;*cursor=p;return 1;
}
static int request_range_valid(const char* headers,const char* method,usize body_length) {
    if(!headers)return 1;
    usize length=0;while(length<HTTP_REQUEST_MAX&&headers[length])length++;
    if(length==HTTP_REQUEST_MAX)return 0;
    const char* p=headers;const char* limit=headers+length;unsigned ranges=0,lengths=0,types=0;
    while(p<limit) {
        const char* end=p;while(end<limit&&*end!='\r'&&*end!='\n')end++;
        const char* colon=p;while(colon<end&&*colon!=':')colon++;
        if(!body_length&&colon<end&&stream_name(p,(usize)(colon-p),"Content-Type")) {
            if(++types>1)return 0;
        }
        if(!body_length&&colon<end&&stream_name(p,(usize)(colon-p),"Content-Length")) {
            const char* value=colon+1;while(value<end&&(*value==' '||*value=='\t'))value++;
            usize size;
            if(++lengths>1||!request_decimal(&value,end,&size)||size)return 0;
            while(value<end&&(*value==' '||*value=='\t'))value++;
            if(value!=end)return 0;
        }
        if(colon<end&&stream_name(p,(usize)(colon-p),"Content-Range")) {
            if(++ranges>1||strings_equal_ci(method,"GET")||!body_length)return 0;
            const char* value=colon+1;while(value<end&&(*value==' '||*value=='\t'))value++;
            if(end-value<6||!stream_name(value,5,"bytes")||(value[5]!=' '&&value[5]!='\t'))return 0;
            value+=6;while(value<end&&(*value==' '||*value=='\t'))value++;
            usize first,last,total;
            if(!request_decimal(&value,end,&first)||value==end||*value++!='-'||
               !request_decimal(&value,end,&last)||value==end||*value++!='/'||
               last<first||last-first!=body_length-1)return 0;
            if(value<end&&*value=='*')value++;
            else if(!request_decimal(&value,end,&total)||total<=last)return 0;
            while(value<end&&(*value==' '||*value=='\t'))value++;
            if(value!=end)return 0;
        }
        p=end;while(p<limit&&(*p=='\r'||*p=='\n'))p++;
    }
    return 1;
}
static int request_redirect_headers(const char* in,char* out,usize capacity,int drop_body,int cross_origin,int keep_range) {
    usize used=0;
    while(in&&*in) {
        const char* end=in;while(*end&&*end!='\r'&&*end!='\n')end++;
        const char* next=end;while(*next=='\r'||*next=='\n')next++;
        const char* colon=in;while(colon<end&&*colon!=':')colon++;
        usize name=(usize)(colon-in);
        int range=stream_name(in,name,"Content-Range");
        int body_header=range||stream_name(in,name,"Content-Type")||stream_name(in,name,"Content-Length")||
            stream_name(in,name,"Content-Encoding")||stream_name(in,name,"Transfer-Encoding");
        /* Browser identity is not a credential: keep it across origins so a
           redirected request still describes the same client. */
        int identity=stream_name(in,name,"User-Agent")||stream_name(in,name,HTTP_PROFILE_HEADER)||
            stream_name(in,name,"Accept")||stream_name(in,name,"Accept-Language")||
            stream_name(in,name,"Accept-Encoding")||stream_name(in,name,"Upgrade-Insecure-Requests")||
            (name>=6&&stream_name(in,6,"sec-ch"))||(name>=10&&stream_name(in,10,"Sec-Fetch-"));
        int keep=cross_origin?(identity||(!drop_body&&range)||(keep_range&&stream_name(in,name,"Range"))):!(drop_body&&body_header);
        if(keep&&end>in) {
            usize size=(usize)(end-in);if(size+3>capacity-used)return 0;
            memmove(out+used,in,size);used+=size;out[used++]='\r';out[used++]='\n';
        }
        in=next;
    }
    out[used]=0;return 1;
}
/* HTTP/1.1 (profile) requests may receive interim 1xx responses before the
   final one. They have no body; drop them so status/headers/body are final. */
static usize response_skip_informational(char* raw, usize raw_len) {
    unsigned n;
    for (n = 0U; n < 16U && raw; n++) {
        int status = response_status(raw, raw_len);
        usize header = raw_header_size(raw, raw_len);
        if (status < 100 || status > 199 || status == 101 || !header) break;
        memmove(raw, raw + header, raw_len - header);
        raw_len -= header;
        raw[raw_len] = 0;
    }
    return raw_len;
}

static int request_allocated(const struct KernelApi* api,
                               const char* method, const char* url,
                               const char* content_type,
                               const void* body, usize body_length,
                               const char* request_headers,
                               int follow_redirects,
                               struct HttpResponse* out_response, const struct HttpTlsPolicy* policy) {
    char current_url[MAX_URL];
    char next_url[MAX_URL];
    char location[MAX_URL];
    struct ParsedUrl parsed;
    char* raw = 0;
    usize raw_capacity = 0U;
    usize raw_len = 0U;
    usize redirects = 0U;
    usize body_len = 0U;
    int result;
    int status;
    int send_body;
    const char* active_method;
    char redirected_headers[HTTP_REQUEST_MAX];
    const char* active_headers = request_headers;
    int restricted_redirects=policy!=0;

    if (!out_response) {
        return HTTP_ERR_BAD_ARGS;
    }
    out_response->status = 0;
    out_response->error = HTTP_ERR_BAD_ARGS;
    out_response->body_length = 0U;
    out_response->redirects = 0U;
    out_response->location[0] = 0;
    out_response->final_url[0] = 0;
    out_response->body = 0;
    out_response->body_capacity = 0U;
    out_response->body_owned = 0;
    out_response->headers = 0;
    out_response->headers_length = 0U;
    out_response->headers_capacity = 0U;
    out_response->headers_owned = 0;
    if (!api || !api->mem_alloc || !api->mem_realloc || !api->mem_free ||
        !method || !url || (body_length > 0U && !body)) {
        return HTTP_ERR_BAD_ARGS;
    }
    if(!strings_equal_ci(method,"GET")&&!strings_equal_ci(method,"POST")&&!strings_equal_ci(method,"PUT"))
        return out_response->error=HTTP_ERR_BAD_ARGS;
    if(policy&&!http_tls_policy_valid(policy))
        return out_response->error=HTTP_ERR_BAD_ARGS;
    active_method=strings_equal_ci(method,"PUT")?"PUT":strings_equal_ci(method,"POST")?"POST":"GET";
    if(!request_range_valid(request_headers,active_method,body_length))return out_response->error=HTTP_ERR_BAD_ARGS;
    if (str_len(url) + 1U > sizeof(current_url)) {
        out_response->error = HTTP_ERR_BAD_URL;
        return HTTP_ERR_BAD_URL;
    }
    str_copy(current_url, url, sizeof(current_url));

    for (;;) {
        if (!parse_url(current_url, &parsed)) {
            result = HTTP_ERR_BAD_URL;
            break;
        }
        str_copy(out_response->final_url, current_url,
                 sizeof(out_response->final_url));
        if(policy&&!parsed.https){result=HTTP_ERR_BAD_URL;break;}
        parsed.https = starts_with_ci(current_url, "https://") ? 1 : 0;
        send_body=!strings_equal_ci(active_method,"GET");
        result = fetch_raw_alloc(api, &parsed, active_method,
                                 content_type, send_body ? body : 0,
                                 send_body ? body_length : 0U,
                                 active_headers,
                                 &raw, &raw_capacity, &raw_len,
                                 parsed.https&&http_tls_policy_matches(policy,parsed.host,parsed.port)?policy:0);
        if (result != 0) {
            break;
        }
        raw_len = response_skip_informational(raw, raw_len);
        if (!response_append_headers(api, out_response, current_url,
                                     raw, raw_len)) {
            result = HTTP_ERR_OUT_OF_MEMORY;
            break;
        }
        status = response_status(raw, raw_len);
        out_response->status = status;
        location[0] = 0;
        if (status >= 300 && status <= 399) {
            (void)response_location(raw, raw_len, location, sizeof(location));
        }
        str_copy(out_response->location, location, sizeof(out_response->location));
        if (!follow_redirects ||
            !(status == 301 || status == 302 || status == 303 ||
              status == 307 || status == 308) || location[0] == 0) {
            result = strip_http_headers(raw, raw_len, raw, raw_capacity, &body_len);
            if (result != 0) {
                break;
            }
            if (body_len < raw_capacity - 1U) {
                char* exact = (char*)api->mem_realloc(raw, body_len + 1U);
                if (exact) {
                    raw = exact;
                    raw_capacity = body_len + 1U;
                }
            }
            out_response->body = raw;
            out_response->body_capacity = raw_capacity;
            out_response->body_length = body_len;
            out_response->body_owned = 1;
            out_response->error = 0;
            return 0;
        }
        if (redirects >= HTTP_MAX_REDIRECTS ||
            !resolve_redirect(&parsed, location, next_url, sizeof(next_url))) {
            result = HTTP_ERR_TOO_MANY_REDIRECTS;
            break;
        }
        api->mem_free(raw);
        raw = 0;
        raw_capacity = 0U;
        raw_len = 0U;
        struct ParsedUrl redirected;
        if(!parse_url(next_url,&redirected)){result=HTTP_ERR_BAD_URL;break;}
        if(restricted_redirects&&!redirected.https){result=HTTP_ERR_BAD_URL;break;}
        int cross_origin=!strings_equal_ci(parsed.host,redirected.host)||parsed.https!=redirected.https||parsed.port!=redirected.port;
        if(cross_origin)policy=0;
        int drop_body=status==303||((status==301||status==302)&&strings_equal_ci(active_method,"POST"));
        if(restricted_redirects&&cross_origin&&!drop_body&&!strings_equal_ci(active_method,"GET")) {
            result=HTTP_ERR_BAD_URL;break;
        }
        if(active_headers&&(cross_origin||drop_body)) {
            if(!request_redirect_headers(active_headers,redirected_headers,sizeof(redirected_headers),drop_body,cross_origin,0)) {
                result=HTTP_ERR_BAD_ARGS;break;
            }
            active_headers=redirected_headers;
        }
        str_copy(current_url, next_url, sizeof(current_url));
        if(drop_body)active_method="GET";
        redirects++;
        out_response->redirects = redirects;
    }

    if (raw) {
        api->mem_free(raw);
    }
    out_response->error = result;
    return result;
}

static int request_streamed(const struct KernelApi* api,const char* url,
                             const char* request_headers,int follow_redirects,
                             const struct HttpStreamSink* sink,struct HttpResponse* response,
                             const struct HttpTlsPolicy* policy) {
    if(!api || !api->mem_alloc || !api->mem_free || !sink || !sink->data || !url || !response)return -1;
    memset(response,0,sizeof(*response));
    if(policy&&!http_tls_policy_valid(policy))return response->error=HTTP_ERR_BAD_ARGS;
    int restricted_redirects=policy!=0;
    if(str_len(url)>=MAX_URL)return response->error=HTTP_ERR_BAD_URL;
    struct HttpWireStream* wire=api->mem_alloc(sizeof(*wire));
    if(!wire)return response->error=HTTP_ERR_OUT_OF_MEMORY;
    char current[MAX_URL],next[MAX_URL];
    char* redirected_headers=0;
    str_copy(current,url,sizeof(current));
    const char* active_headers=request_headers;
    int rc=0;
    for(;;) {
        struct ParsedUrl parsed;
        if(!parse_url(current,&parsed)){rc=HTTP_ERR_BAD_URL;break;}
        if(restricted_redirects&&!parsed.https){rc=HTTP_ERR_BAD_URL;break;}
        str_copy(response->final_url,current,sizeof(response->final_url));
        if(response->headers_owned)api->mem_free(response->headers);
        response->headers=0;response->headers_length=response->headers_capacity=0;response->headers_owned=0;
        response->body_length=0;response->location[0]=0;
        memset(wire,0,sizeof(*wire));wire->api=api;wire->sink=sink;wire->response=response;
        wire->follow_redirects=follow_redirects;
        struct HttpRawSink raw={wire,stream_receive};
        if(parsed.https) {
            if(!api->lib_open || !api->lib_get_export || !api->lib_close){rc=HTTP_ERR_TLS_LOAD;break;}
            int handle=api->lib_open("/SDOS/LIBS/BEARSSL.LIB");
            if(handle<=0){rc=HTTP_ERR_TLS_LOAD;break;}
            int (*fetch)(const struct KernelApi*,const char*,u16,const char*,const char*,const struct HttpRawSink*)=
                (int (*)(const struct KernelApi*,const char*,u16,const char*,const char*,const struct HttpRawSink*))
                api->lib_get_export(handle,"bearssl_https_stream");
            if(http_tls_policy_matches(policy,parsed.host,parsed.port)) {
                typedef int (*tls_stream_policy_fn)(const struct KernelApi*,const char*,u16,const char*,const char*,const struct HttpRawSink*,const struct HttpTlsPolicy*);
                tls_stream_policy_fn checked=(tls_stream_policy_fn)api->lib_get_export(handle,"bearssl_stream_policy");
                rc=checked?checked(api,parsed.host,parsed.port,parsed.path,active_headers,&raw,policy):HTTP_ERR_TLS_LOAD;
            } else rc=fetch?fetch(api,parsed.host,parsed.port,parsed.path,active_headers,&raw):HTTP_ERR_TLS_LOAD;
            api->lib_close(handle);
        } else {
            char* unused=0;usize capacity=0,length=0;
            rc=http_request_over_tcp_alloc(api,&parsed,"GET",0,0,0U,active_headers,&unused,&capacity,&length,&raw);
        }
        if(wire->error)rc=wire->error;
        if(rc)break;
        rc=stream_finish(wire);if(rc)break;
        if(!wire->redirect || !follow_redirects)break;
        if(response->redirects>=HTTP_MAX_REDIRECTS ||
           !resolve_redirect(&parsed,response->location,next,sizeof(next))){rc=HTTP_ERR_TOO_MANY_REDIRECTS;break;}
        struct ParsedUrl target;
        if(!parse_url(next,&target)){rc=HTTP_ERR_BAD_URL;break;}
        if(!strings_equal_ci(parsed.host,target.host) || parsed.port!=target.port || parsed.https!=target.https) {
            policy=0;
            if(!redirected_headers)redirected_headers=api->mem_alloc(HTTP_REQUEST_MAX);
            if(!redirected_headers){rc=HTTP_ERR_OUT_OF_MEMORY;break;}
            /* Keep identity and media ranges, never cross-origin credentials. */
            if(!request_redirect_headers(active_headers,redirected_headers,HTTP_REQUEST_MAX,1,1,1)) {
                rc=HTTP_ERR_BAD_ARGS;break;
            }
            active_headers=redirected_headers;
        }
        str_copy(current,next,sizeof(current));response->redirects++;
    }
    if(redirected_headers)api->mem_free(redirected_headers);
    api->mem_free(wire);response->error=rc;return rc;
}

#include "async_client.h"

struct ClientTransport {
    struct KernelApi api;
    int handle;
    int (*release)(void);
};
static int transport_acquire(const struct KernelApi* api,struct ClientTransport* transport,
                              struct HttpResponse* response) {
    if(!response)return HTTP_ERR_BAD_ARGS;
    memset(response,0,sizeof(*response));
    if(!api||!api->lib_open||!api->lib_get_export||!api->lib_close)
        return response->error=HTTP_ERR_TRANSPORT_LOAD;
    transport->handle=api->lib_open(SDOS_TCP_LIBRARY);
    if(transport->handle<=0)return response->error=HTTP_ERR_TRANSPORT_LOAD;
    int (*bind)(const struct KernelApi*,struct KernelApi*)=
        (int (*)(const struct KernelApi*,struct KernelApi*))api->lib_get_export(transport->handle,"tcp_facade");
    transport->release=(int (*)(void))api->lib_get_export(transport->handle,"tcp_release");
    int rc=bind&&transport->release?bind(api,&transport->api):HTTP_ERR_TRANSPORT_LOAD;
    if(rc){api->lib_close(transport->handle);transport->handle=0;response->error=rc;}
    return rc;
}
static void transport_release(const struct KernelApi* api,struct ClientTransport* transport) {
    transport->release();api->lib_close(transport->handle);
}
int http_request_impl(const struct KernelApi* api,const char* url,char* data,usize capacity,
                       int follow,struct HttpResponse* response) {
    struct ClientTransport transport;
    int rc=transport_acquire(api,&transport,response);if(rc)return rc;
    rc=request_fixed(&transport.api,url,data,capacity,follow,response);
    transport_release(api,&transport);return rc;
}
int http_request_ex_alloc_impl(const struct KernelApi* api,const char* method,const char* url,
    const char* type,const void* body,usize length,const char* headers,int follow,struct HttpResponse* response) {
    struct ClientTransport transport;
    int rc=transport_acquire(api,&transport,response);if(rc)return rc;
    rc=request_allocated(&transport.api,method,url,type,body,length,headers,follow,response,0);
    transport_release(api,&transport);return rc;
}
int http_request_policy_impl(const struct KernelApi* api,const char* method,const char* url,
    const char* type,const void* body,usize length,const char* headers,int follow,struct HttpResponse* response,
    const struct HttpTlsPolicy* policy) {
    struct HttpTlsPolicy snapshot;if(policy){snapshot=*policy;policy=&snapshot;}
    struct ClientTransport transport;
    int rc=transport_acquire(api,&transport,response);if(rc)return rc;
    rc=request_allocated(&transport.api,method,url,type,body,length,headers,follow,response,policy);
    transport_release(api,&transport);return rc;
}
int http_request_stream_impl(const struct KernelApi* api,const char* url,const char* headers,int follow,
                            const struct HttpStreamSink* sink,struct HttpResponse* response) {
    struct ClientTransport transport;
    int rc=transport_acquire(api,&transport,response);if(rc)return rc;
    rc=request_streamed(&transport.api,url,headers,follow,sink,response,0);
    transport_release(api,&transport);return rc;
}
int http_stream_policy_impl(const struct KernelApi* api,const char* url,const char* headers,int follow,
    const struct HttpStreamSink* sink,struct HttpResponse* response,const struct HttpTlsPolicy* policy) {
    struct HttpTlsPolicy snapshot;if(policy){snapshot=*policy;policy=&snapshot;}
    struct ClientTransport transport;
    int rc=transport_acquire(api,&transport,response);if(rc)return rc;
    rc=request_streamed(&transport.api,url,headers,follow,sink,response,policy);
    transport_release(api,&transport);return rc;
}

int http_request_body_alloc_impl(const struct KernelApi* api,
                                 const char* method, const char* url,
                                 const char* content_type,
                                 const void* body, usize body_length,
                                 int follow_redirects,
                                 struct HttpResponse* out_response) {
    return http_request_ex_alloc_impl(api, method, url, content_type,
                                      body, body_length, 0,
                                      follow_redirects, out_response);
}

int http_request_alloc_impl(const struct KernelApi* api, const char* url,
                            int follow_redirects,
                            struct HttpResponse* out_response) {
    return http_request_body_alloc_impl(api, "GET", url, 0, 0, 0U,
                                        follow_redirects, out_response);
}

int http_get_ex_impl(const struct KernelApi* api, const char* url,
                     char* out_data, usize out_size, usize* out_len,
                     int follow_redirects, int* out_status,
                     char* out_location, usize location_cap) {
    struct HttpResponse response;
    int result;

    if (!out_len) {
        return HTTP_ERR_BAD_ARGS;
    }
    result = http_request_impl(api, url, out_data, out_size,
                               follow_redirects, &response);
    *out_len = response.body_length;
    if (out_status) {
        *out_status = response.status;
    }
    if (out_location && location_cap > 0U) {
        str_copy(out_location, response.location, location_cap);
    }
    return result;
}

int http_get_impl(const struct KernelApi* api, const char* url,
                  char* out_data, usize out_size, usize* out_len) {
    struct HttpResponse response;
    int result;

    if (!out_len) {
        return HTTP_ERR_BAD_ARGS;
    }
    result = http_request_impl(api, url, out_data, out_size, 0, &response);
    *out_len = response.body_length;
    return result;
}
