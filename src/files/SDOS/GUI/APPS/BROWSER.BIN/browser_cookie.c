#include "browser_cookie.h"
#include "user_home.h"

#define COOKIE_STORE_PATH SDOS_BROWSER_DATA "/COOKIES.JSN"
#define COOKIE_MAX 64U
#define COOKIE_JSON_MAX 131072U
#define COOKIE_ORIGIN_MAX 320U
#define COOKIE_HOST_MAX 256U
#define COOKIE_PATH_MAX 256U
#define COOKIE_NAME_MAX 64U
#define COOKIE_VALUE_MAX 512U
#define COOKIE_EXPIRES_MAX 128U
#define COOKIE_SAMESITE_MAX 16U
#define COOKIE_INPUT_MAX 4096U

struct CookieUrl {
    int secure;
    char origin[COOKIE_ORIGIN_MAX];
    char host[COOKIE_HOST_MAX];
    const char* path;
    usize path_length;
};

struct BrowserCookie {
    char origin[COOKIE_ORIGIN_MAX];
    char name[COOKIE_NAME_MAX];
    char value[COOKIE_VALUE_MAX];
    char domain[COOKIE_HOST_MAX];
    char path[COOKIE_PATH_MAX];
    char expires[COOKIE_EXPIRES_MAX];
    char same_site[COOKIE_SAMESITE_MAX];
    int max_age;
    int secure;
    int http_only;
    int host_only;
    unsigned long long deadline;
};

static struct BrowserCookie* g_cookies;
static usize g_cookie_count;
static int (*g_cookie_clock)(struct RtcDateTime*);

static usize text_len(const char* text) {
    usize length = 0U;
    while (text && text[length]) length++;
    return length;
}

static char lower_char(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static int text_equal_ci(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (lower_char(a[i]) != lower_char(b[i])) return 0;
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static int span_equal_ci(const char* begin, const char* end, const char* text) {
    usize i = 0U;
    if (!begin || !end || !text) return 0;
    while (begin + i < end && text[i]) {
        if (lower_char(begin[i]) != lower_char(text[i])) return 0;
        i++;
    }
    return begin + i == end && text[i] == 0;
}

static int text_equal(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static int span_equal(const char* begin, const char* end, const char* text) {
    usize i = 0U;
    if (!begin || !end || !text) return 0;
    while (begin + i < end && text[i]) {
        if (begin[i] != text[i]) return 0;
        i++;
    }
    return begin + i == end && text[i] == 0;
}

static int starts_ci(const char* text, const char* prefix) {
    while (*prefix) {
        if (!*text || lower_char(*text++) != lower_char(*prefix++)) return 0;
    }
    return 1;
}

static usize bounded_length(const char* text, usize limit) {
    usize n = 0U;
    if (!text) return limit + 1U;
    while (n <= limit && text[n]) n++;
    return n;
}

static int checked_span(char* out, usize capacity, const char* begin, const char* end) {
    while (begin < end && (*begin == ' ' || *begin == '\t')) begin++;
    while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) end--;
    if ((usize)(end - begin) >= capacity) return 0;
    usize i = 0U;
    while (begin < end) out[i++] = *begin++;
    out[i] = 0;
    return 1;
}

static void text_copy(char* out, const char* text, usize capacity) {
    usize i = 0U;
    if (!out || capacity == 0U) return;
    while (text && text[i] && i + 1U < capacity) {
        out[i] = text[i];
        i++;
    }
    out[i] = 0;
}

static int parse_url(const char* url, struct CookieUrl* out) {
    const char* authority;
    const char* authority_end;
    const char* host_end;
    const char* port;
    usize length;
    usize i;
    if (!url || !out || bounded_length(url, COOKIE_INPUT_MAX) > COOKIE_INPUT_MAX) return 0;
    out->secure = 0;
    if (starts_ci(url, "http://")) {
        authority = url + 7;
    } else if (starts_ci(url, "https://")) {
        out->secure = 1;
        authority = url + 8;
    } else {
        return 0;
    }
    authority_end = authority;
    while (*authority_end && *authority_end != '/' &&
           *authority_end != '?' && *authority_end != '#') authority_end++;
    if (authority_end == authority) return 0;
    length = (usize)(authority_end - url);
    if (length + 1U > sizeof(out->origin)) return 0;
    for (i = 0U; i < length; i++) out->origin[i] = lower_char(url[i]);
    out->origin[length] = 0;
    host_end = authority;
    if (*authority == '[') {
        host_end++;
        while (host_end < authority_end && *host_end != ']') {
            char c = lower_char(*host_end++);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || c == ':' || c == '.')) return 0;
        }
        if (host_end == authority_end || host_end == authority + 1U) return 0;
        host_end++;
    } else {
        while (host_end < authority_end && *host_end != ':') {
            char c = lower_char(*host_end++);
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return 0;
        }
    }
    port = host_end;
    if (port < authority_end) {
        unsigned int number = 0U;
        if (*port++ != ':' || port == authority_end) return 0;
        while (port < authority_end) {
            if (*port < '0' || *port > '9') return 0;
            number = number * 10U + (unsigned int)(*port++ - '0');
            if (number > 65535U) return 0;
        }
    }
    length = (usize)(host_end - authority);
    if (length == 0U || length + 1U > sizeof(out->host)) return 0;
    for (i = 0U; i < length; i++) out->host[i] = lower_char(authority[i]);
    out->host[length] = 0;
    if (out->host[0] != '[') {
        if (out->host[0] == '.' || out->host[0] == '-' || out->host[length - 1U] == '-') return 0;
        for (i = 1U; i < length; i++)
            if ((out->host[i] == '.' && (out->host[i - 1U] == '.' || out->host[i - 1U] == '-')) ||
                (out->host[i] == '-' && out->host[i - 1U] == '.')) return 0;
    }
    out->path = *authority_end == '/' ? authority_end : "/";
    length = 0U;
    while (out->path[length] && out->path[length] != '?' && out->path[length] != '#') {
        unsigned char c = (unsigned char)out->path[length++];
        if (c <= 32U || c == 127U || c == '\\') return 0;
    }
    out->path_length = length;
    return 1;
}

static int default_cookie_path(const char* request_path, usize length, char* out,
                               usize capacity) {
    if (!request_path || request_path[0] != '/' || length <= 1U) {
        text_copy(out, "/", capacity);
        return 1;
    }
    while (length > 1U && request_path[length - 1U] != '/') length--;
    if (length <= 1U) {
        text_copy(out, "/", capacity);
        return 1;
    }
    return checked_span(out, capacity, request_path, request_path + length - 1U);
}

static int leap_year(unsigned int year) { return year % 4U == 0U && (year % 100U != 0U || year % 400U == 0U); }

static unsigned long long date_seconds(unsigned int year, unsigned int month, unsigned int day,
                                      unsigned int hour, unsigned int minute, unsigned int second) {
    static const u8 days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned long long total = 0U;
    unsigned int y, m;
    if (year < 1601U || year > 9999U || month < 1U || month > 12U || day < 1U ||
        day > (unsigned int)days[month - 1U] + (month == 2U && leap_year(year) ? 1U : 0U) ||
        hour > 23U || minute > 59U || second > 59U) return 0U;
    if (year < 1970U) return 1U;
    for (y = 1970U; y < year; y++) total += leap_year(y) ? 366U : 365U;
    for (m = 1U; m < month; m++) total += days[m - 1U] + (m == 2U && leap_year(year) ? 1U : 0U);
    total = ((total + day - 1U) * 24U + hour) * 3600U + minute * 60U + second;
    return total ? total : 1U;
}

static unsigned long long cookie_now(void) {
    struct RtcDateTime t;
    if (!g_cookie_clock || g_cookie_clock(&t) != 0 || t.year > 99U) return 0U;
    return date_seconds(2000U + t.year, t.month, t.day, t.hour, t.minute, t.second);
}

static int date_delimiter(unsigned char c) {
    return c == 9U || (c >= 32U && c <= 47U) || (c >= 59U && c <= 64U) ||
           (c >= 91U && c <= 96U) || (c >= 123U && c <= 126U);
}

static int date_number(const char** p, const char* end, unsigned int limit, unsigned int* value) {
    unsigned int n = 0U, digits = 0U;
    while (*p < end && **p >= '0' && **p <= '9') {
        if (++digits > limit) return 0;
        n = n * 10U + (unsigned int)(*(*p)++ - '0');
    }
    if (!digits) return 0;
    *value = n;
    return 1;
}

static unsigned long long cookie_date(const char* value) {
    static const char* months[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    unsigned int year = 0U, month = 0U, day = 0U, h = 0U, m = 0U, s = 0U;
    int have_time = 0, have_day = 0, have_year = 0;
    const char* p = value;
    while (*p) {
        const char* end; const char* q; unsigned int a, b, c, i;
        while (*p && date_delimiter((unsigned char)*p)) p++;
        if (!*p) break;
        end = p; while (*end && !date_delimiter((unsigned char)*end)) end++;
        q = p;
        if (!have_time && date_number(&q, end, 2U, &a) && q < end && *q++ == ':' &&
            date_number(&q, end, 2U, &b) && q < end && *q++ == ':' && date_number(&q, end, 2U, &c) &&
            (q == end || *q < '0' || *q > '9')) { h = a; m = b; s = c; have_time = 1; p = end; continue; }
        q = p;
        if (!have_day && date_number(&q, end, 2U, &a) && (q == end || *q < '0' || *q > '9')) {
            day = a; have_day = 1; p = end; continue;
        }
        if (!month && end - p >= 3) {
            for (i = 0U; i < 12U; i++) if (span_equal_ci(p, p + 3U, months[i])) { month = i + 1U; break; }
            if (month) { p = end; continue; }
        }
        q = p;
        if (!have_year && date_number(&q, end, 4U, &a) && q - p >= 2 && (q == end || *q < '0' || *q > '9')) {
            year = a; have_year = 1;
        }
        p = end;
    }
    if (!have_time || !have_day || !have_year || !month) return 0U;
    if (year <= 69U) year += 2000U; else if (year <= 99U) year += 1900U;
    return date_seconds(year, month, day, h, m, s);
}

static int expired(const struct BrowserCookie* cookie) {
    unsigned long long now;
    if (!cookie->deadline) return cookie->max_age == 0;
    now = cookie_now();
    return now && cookie->deadline <= now;
}

static int path_matches(const char* request, usize request_length, const char* path) {
    usize length = text_len(path);
    if (!length || length > request_length || !span_equal(request, request + length, path)) return 0;
    return path[length - 1U] == '/' || length == request_length || request[length] == '/';
}

static int domain_matches(const char* host, const char* domain) {
    usize host_len = text_len(host);
    usize domain_len = text_len(domain);
    usize i;
    if (domain_len == 0U || host_len < domain_len) return 0;
    int numeric = domain[0] == '[' ? 1 : 0;
    if (!numeric) {
        numeric = 1;
        for (i = 0U; i < domain_len; i++) if ((domain[i] < '0' || domain[i] > '9') && domain[i] != '.') { numeric = 0; break; }
    }
    if (numeric && host_len != domain_len) return 0;
    for (i = 0U; i < domain_len; i++) {
        if (lower_char(host[host_len - domain_len + i]) !=
            lower_char(domain[i])) return 0;
    }
    return host_len == domain_len || host[host_len - domain_len - 1U] == '.';
}

static int cookie_matches(const struct BrowserCookie* cookie,
                          const struct CookieUrl* url) {
    if (!cookie || !url || !cookie->name[0]) return 0;
    if (expired(cookie)) return 0;
    if (cookie->deadline && !cookie_now()) return 0; /* Unknown wall time cannot expose finite cookies. */
    if (cookie->secure && !url->secure) return 0;
    if (cookie->host_only) {
        if (!text_equal_ci(cookie->domain, url->host)) return 0;
    } else if (!domain_matches(url->host, cookie->domain)) {
        return 0;
    }
    return path_matches(url->path, url->path_length, cookie->path);
}

static int cookie_index(const struct BrowserCookie* wanted) {
    usize i;
    for (i = 0U; i < g_cookie_count; i++) {
        if (text_equal(g_cookies[i].name, wanted->name) &&
            text_equal_ci(g_cookies[i].domain, wanted->domain) &&
            text_equal(g_cookies[i].path, wanted->path)) return (int)i;
    }
    return -1;
}

static void remove_cookie(usize index) {
    if (!g_cookies || index >= g_cookie_count) return;
    while (index + 1U < g_cookie_count) {
        g_cookies[index] = g_cookies[index + 1U];
        index++;
    }
    g_cookie_count--;
}

static void store_cookie(const struct BrowserCookie* cookie) {
    int index;
    usize i;
    if (!g_cookies || !cookie || !cookie->name[0]) return;
    index = cookie_index(cookie);
    if (cookie->max_age == 0) {
        if (index >= 0) remove_cookie((usize)index);
        return;
    }
    if (index >= 0) {
        g_cookies[index] = *cookie;
        return;
    }
    if (g_cookie_count >= COOKIE_MAX) {
        for (i = 1U; i < g_cookie_count; i++) g_cookies[i - 1U] = g_cookies[i];
        g_cookie_count--;
    }
    g_cookies[g_cookie_count++] = *cookie;
}

static int parse_signed_int(const char* text, int* out) {
    int sign = 1;
    int value = 0;
    int any = 0;
    if (!text || !out) return 0;
    if (*text == '-') { sign = -1; text++; }
    while (*text >= '0' && *text <= '9') {
        any = 1;
        if (value > 214748364 || (value == 214748364 && *text > '7')) value = 2147483647;
        else value = value * 10 + (*text - '0');
        text++;
    }
    if (!any || *text) return 0;
    *out = value * sign;
    return 1;
}

static int safe_cookie_pair(const char* name, const char* value) {
    usize i;
    if (!name || !name[0] || !value) return 0;
    for (i = 0U; name[i]; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '!' || c == '#' || c == '$' || c == '%' || c == '&' || c == '\'' || c == '*' ||
              c == '+' || c == '-' || c == '.' || c == '^' || c == '_' || c == '`' || c == '|' || c == '~')) return 0;
    }
    usize length = text_len(value), begin = 0U;
    if (length >= 2U && value[0] == '"' && value[length - 1U] == '"') { begin = 1U; length--; }
    for (i = begin; i < length; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c < 33U || c > 126U || c == '"' || c == ',' || c == ';' || c == '\\') return 0;
    }
    return 1;
}

static int parse_cookie(const char* url_text, const char* begin, const char* end,
                        struct BrowserCookie* result, int document) {
    struct CookieUrl url;
    struct BrowserCookie cookie;
    const char* token_end;
    const char* equals;
    const char* cursor;
    usize i;
    int has_domain = 0, has_path = 0, root_path = 0, has_age = 0;
    if (!parse_url(url_text, &url) || !begin || !end || begin >= end || (usize)(end - begin) > COOKIE_INPUT_MAX) return 0;
    for (const char* p = begin; p < end; p++) if ((unsigned char)*p < 32U && *p != '\t') return 0;
    for (i = 0U; i < sizeof(cookie); i++) ((u8*)&cookie)[i] = 0U;
    text_copy(cookie.origin, url.origin, sizeof(cookie.origin));
    text_copy(cookie.domain, url.host, sizeof(cookie.domain));
    cookie.host_only = 1;
    cookie.max_age = -1;
    token_end = begin;
    while (token_end < end && *token_end != ';') token_end++;
    equals = begin;
    while (equals < token_end && *equals != '=') equals++;
    if (equals == token_end) return 0;
    if (!checked_span(cookie.name, sizeof(cookie.name), begin, equals) ||
        !checked_span(cookie.value, sizeof(cookie.value), equals + 1U, token_end)) return 0;
    if (!safe_cookie_pair(cookie.name, cookie.value)) return 0;
    cursor = token_end;
    while (cursor < end) {
        const char* attr_begin;
        const char* attr_end;
        const char* attr_equals;
        char attr_name[32];
        char attr_value[COOKIE_PATH_MAX];
        while (cursor < end && (*cursor == ';' || *cursor == ' ' || *cursor == '\t')) cursor++;
        attr_begin = cursor;
        while (cursor < end && *cursor != ';') cursor++;
        attr_end = cursor;
        attr_equals = attr_begin;
        while (attr_equals < attr_end && *attr_equals != '=') attr_equals++;
        if (!checked_span(attr_name, sizeof(attr_name), attr_begin, attr_equals)) continue;
        if (text_equal_ci(attr_name, "secure")) cookie.secure = 1;
        else if (text_equal_ci(attr_name, "httponly")) cookie.http_only = 1;
        else if (text_equal_ci(attr_name, "partitioned")) return 0; /* No trusted partition key in this API. */
        else if (attr_equals < attr_end) {
            attr_value[0] = 0;
            if (!text_equal_ci(attr_name, "domain") && !text_equal_ci(attr_name, "path") &&
                !text_equal_ci(attr_name, "expires") && !text_equal_ci(attr_name, "max-age") &&
                !text_equal_ci(attr_name, "samesite")) continue;
            if (!checked_span(attr_value, sizeof(attr_value), attr_equals + 1U, attr_end)) return 0;
            if (text_equal_ci(attr_name, "domain")) {
                const char* domain = attr_value[0] == '.' ? attr_value + 1U : attr_value;
                has_domain = 1;
                if (!domain_matches(url.host, domain)) return 0;
                for (i = 0U; domain[i]; i++) {
                    char c = lower_char(domain[i]);
                    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) return 0;
                }
                if (!i || domain[0] == '.' || domain[i - 1U] == '.') return 0;
                if (document && !text_equal_ci(url.host, domain)) return 0;
                text_copy(cookie.domain, domain, sizeof(cookie.domain));
                for (i = 0U; cookie.domain[i]; i++) cookie.domain[i] = lower_char(cookie.domain[i]);
                cookie.host_only = document ? 1 : 0;
            } else if (text_equal_ci(attr_name, "path")) {
                for (i = 0U; attr_value[i]; i++) if ((unsigned char)attr_value[i] < 32U || (unsigned char)attr_value[i] > 126U) return 0;
                has_path = attr_value[0] == '/'; root_path = text_equal(attr_value, "/");
                if (has_path) text_copy(cookie.path, attr_value, sizeof(cookie.path));
                else cookie.path[0] = 0;
            } else if (text_equal_ci(attr_name, "expires")) {
                if (text_len(attr_value) >= sizeof(cookie.expires)) return 0;
                text_copy(cookie.expires, attr_value, sizeof(cookie.expires));
            } else if (text_equal_ci(attr_name, "max-age")) {
                int age;
                if (parse_signed_int(attr_value, &age)) { has_age = 1; cookie.max_age = age <= 0 ? 0 : age; }
            } else if (text_equal_ci(attr_name, "samesite")) {
                if (text_equal_ci(attr_value, "None") || text_equal_ci(attr_value, "Lax") || text_equal_ci(attr_value, "Strict"))
                    text_copy(cookie.same_site, attr_value, sizeof(cookie.same_site));
            }
        }
    }
    if (!has_path && !default_cookie_path(url.path, url.path_length, cookie.path, sizeof(cookie.path))) return 0;
    if (cookie.secure && !url.secure) return 0;
    if (document && cookie.http_only) return 0;
    if (text_equal_ci(cookie.same_site, "None") && !cookie.secure) return 0;
    if (starts_ci(cookie.name, "__Secure-") && !cookie.secure) return 0;
    if (starts_ci(cookie.name, "__Host-") && (!cookie.secure || has_domain || !root_path)) return 0;
    if ((starts_ci(cookie.name, "__Http-") || starts_ci(cookie.name, "__Host-Http-")) &&
        (!cookie.secure || !cookie.http_only)) return 0;
    if (has_age && cookie.max_age > 0) {
        unsigned long long now = cookie_now();
        if (!now) return 0;
        if (cookie.max_age > 34560000) cookie.max_age = 34560000; /* 400-day lifetime cap. */
        cookie.deadline = now + (unsigned int)cookie.max_age;
    } else if (!has_age) {
        cookie.deadline = cookie_date(cookie.expires);
    }
    if (cookie.deadline && cookie_now() && cookie.deadline <= cookie_now()) cookie.max_age = 0;
    for (i = 0U; i < g_cookie_count; i++) {
        const struct BrowserCookie* old = &g_cookies[i];
        if (expired(old) || !text_equal(old->name, cookie.name)) continue;
        if (document && old->http_only && text_equal_ci(old->domain, cookie.domain) && text_equal(old->path, cookie.path)) return 0;
        if (!url.secure && old->secure &&
            (domain_matches(old->domain, cookie.domain) || domain_matches(cookie.domain, old->domain)) &&
            path_matches(cookie.path, text_len(cookie.path), old->path)) return 0;
    }
    *result = cookie;
    return 1;
}

static int parse_set_cookie(const char* url, const char* begin, const char* end) {
    struct BrowserCookie cookie;
    if (!parse_cookie(url, begin, end, &cookie, 0)) return 0;
    store_cookie(&cookie);
    return 1;
}

static int append_raw(char* out, usize capacity, usize* used,
                      const char* text, usize length) {
    usize i;
    if (!out || !used || *used + length + 1U > capacity) return 0;
    for (i = 0U; i < length; i++) out[(*used)++] = text[i];
    out[*used] = 0;
    return 1;
}

static int append_text(char* out, usize capacity, usize* used, const char* text) {
    return append_raw(out, capacity, used, text, text_len(text));
}

static int append_json_string(char* out, usize capacity, usize* used,
                              const char* text) {
    static const char hex[] = "0123456789ABCDEF";
    usize i;
    if (!append_text(out, capacity, used, "\"")) return 0;
    for (i = 0U; text && text[i]; i++) {
        unsigned char c = (unsigned char)text[i];
        char escaped[7];
        if (c == '"' || c == '\\') {
            escaped[0] = '\\'; escaped[1] = (char)c; escaped[2] = 0;
            if (!append_text(out, capacity, used, escaped)) return 0;
        } else if (c >= 32U && c < 127U) {
            if (!append_raw(out, capacity, used, (const char*)&text[i], 1U)) return 0;
        } else {
            escaped[0] = '\\'; escaped[1] = 'u'; escaped[2] = '0'; escaped[3] = '0';
            escaped[4] = hex[c >> 4]; escaped[5] = hex[c & 15U]; escaped[6] = 0;
            if (!append_text(out, capacity, used, escaped)) return 0;
        }
    }
    return append_text(out, capacity, used, "\"");
}

static int append_int(char* out, usize capacity, usize* used, int value) {
    char reverse[16];
    char number[16];
    usize count = 0U;
    usize at = 0U;
    unsigned int magnitude;
    if (value < 0) {
        if (!append_text(out, capacity, used, "-")) return 0;
        magnitude = (unsigned int)(-(value + 1)) + 1U;
    } else magnitude = (unsigned int)value;
    do { reverse[count++] = (char)('0' + magnitude % 10U); magnitude /= 10U; }
    while (magnitude && count < sizeof(reverse));
    while (count) number[at++] = reverse[--count];
    number[at] = 0;
    return append_text(out, capacity, used, number);
}

static int append_deadline(char* out, usize capacity, usize* used, unsigned long long value) {
    static const char hex[] = "0123456789abcdef";
    char text[17];
    unsigned int i;
    for (i = 0U; i < 16U; i++) text[i] = hex[(unsigned int)((value >> ((15U - i) * 4U)) & 15U)];
    text[16] = 0;
    return append_json_string(out, capacity, used, text);
}

static int save_store(const struct KernelApi* api) {
    char* json;
    usize used = 0U;
    usize i;
    usize j;
    int first_origin = 1;
    if (!api || !api->mem_alloc || !api->mem_free || !api->fs_write_file) return 0;
    json = (char*)api->mem_alloc(COOKIE_JSON_MAX);
    if (!json) return 0;
    json[0] = 0;
    if (!append_text(json, COOKIE_JSON_MAX, &used, "{\"version\":1,\"origins\":[")) goto failed;
    for (i = 0U; i < g_cookie_count; i++) {
        int already_written = 0;
        int first_cookie = 1;
        for (j = 0U; j < i; j++) {
            if (text_equal_ci(g_cookies[j].origin, g_cookies[i].origin)) already_written = 1;
        }
        if (already_written) continue;
        if (!first_origin && !append_text(json, COOKIE_JSON_MAX, &used, ",")) goto failed;
        first_origin = 0;
        if (!append_text(json, COOKIE_JSON_MAX, &used, "{\"origin\":" ) ||
            !append_json_string(json, COOKIE_JSON_MAX, &used, g_cookies[i].origin) ||
            !append_text(json, COOKIE_JSON_MAX, &used, ",\"cookies\":[")) goto failed;
        for (j = 0U; j < g_cookie_count; j++) {
            const struct BrowserCookie* c = &g_cookies[j];
            if (!text_equal_ci(c->origin, g_cookies[i].origin)) continue;
            if (!first_cookie && !append_text(json, COOKIE_JSON_MAX, &used, ",")) goto failed;
            first_cookie = 0;
            if (!append_text(json, COOKIE_JSON_MAX, &used, "{\"origin\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->origin) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"name\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->name) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"value\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->value) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"domain\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->domain) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"path\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->path) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"expires\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->expires) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"sameSite\":") ||
                !append_json_string(json, COOKIE_JSON_MAX, &used, c->same_site) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"maxAge\":") ||
                !append_int(json, COOKIE_JSON_MAX, &used, c->max_age) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"expiresAtHex\":") ||
                !append_deadline(json, COOKIE_JSON_MAX, &used, c->deadline) ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"secure\":") ||
                !append_text(json, COOKIE_JSON_MAX, &used, c->secure ? "true" : "false") ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"httpOnly\":") ||
                !append_text(json, COOKIE_JSON_MAX, &used, c->http_only ? "true" : "false") ||
                !append_text(json, COOKIE_JSON_MAX, &used, ",\"hostOnly\":") ||
                !append_text(json, COOKIE_JSON_MAX, &used, c->host_only ? "true}" : "false}")) goto failed;
        }
        if (!append_text(json, COOKIE_JSON_MAX, &used, "]}")) goto failed;
    }
    if (!append_text(json, COOKIE_JSON_MAX, &used, "]}\n")) goto failed;
    sdos_ensure_home(api);
    i = api->fs_write_file(COOKIE_STORE_PATH, json, used) == 0;
    api->mem_free(json);
    return (int)i;
failed:
    api->mem_free(json);
    return 0;
}

static const char* find_text(const char* begin, const char* end, const char* wanted) {
    usize length = text_len(wanted);
    const char* p;
    if (!begin || !end || !wanted || length == 0U) return 0;
    for (p = begin; p + length <= end; p++) {
        usize i;
        for (i = 0U; i < length && p[i] == wanted[i]; i++) {}
        if (i == length) return p;
    }
    return 0;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int json_string_field(const char* begin, const char* end,
                             const char* key, char* out, usize capacity) {
    char token[48];
    usize token_used = 0U;
    const char* p;
    usize used = 0U;
    token[token_used++] = '"';
    while (*key && token_used + 3U < sizeof(token)) token[token_used++] = *key++;
    token[token_used++] = '"'; token[token_used++] = ':'; token[token_used] = 0;
    p = find_text(begin, end, token);
    if (!p) return 0;
    p += token_used;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p >= end || *p++ != '"') return 0;
    while (p < end && *p != '"') {
        char c = *p++;
        if (c == '\\' && p < end) {
            c = *p++;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'u' && p + 3U < end && p[0] == '0' && p[1] == '0') {
                int hi = hex_value(p[2]);
                int lo = hex_value(p[3]);
                if (hi < 0 || lo < 0) return 0;
                c = (char)((hi << 4) | lo);
                p += 4U;
            }
        }
        if (!c || used + 1U >= capacity) return 0;
        out[used++] = c;
    }
    if (p >= end || capacity == 0U) return 0;
    out[used] = 0;
    return 1;
}

static int json_int_field(const char* begin, const char* end,
                          const char* key, int fallback) {
    char token[48];
    char value[24];
    usize used = 0U;
    const char* p;
    int parsed;
    token[used++] = '"';
    while (*key && used + 3U < sizeof(token)) token[used++] = *key++;
    token[used++] = '"'; token[used++] = ':'; token[used] = 0;
    p = find_text(begin, end, token);
    if (!p) return fallback;
    p += used;
    used = 0U;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    while (p < end && (*p == '-' || (*p >= '0' && *p <= '9')) &&
           used + 1U < sizeof(value)) value[used++] = *p++;
    value[used] = 0;
    return parse_signed_int(value, &parsed) ? parsed : fallback;
}

static int json_bool_field(const char* begin, const char* end,
                           const char* key, int fallback) {
    char token[48];
    usize used = 0U;
    const char* p;
    token[used++] = '"';
    while (*key && used + 3U < sizeof(token)) token[used++] = *key++;
    token[used++] = '"'; token[used++] = ':'; token[used] = 0;
    p = find_text(begin, end, token);
    if (!p) return fallback;
    p += used;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p + 4U <= end && p[0] == 't' && p[1] == 'r' && p[2] == 'u' && p[3] == 'e') return 1;
    if (p + 5U <= end && p[0] == 'f' && p[1] == 'a' && p[2] == 'l' && p[3] == 's' && p[4] == 'e') return 0;
    return fallback;
}

static const char* json_object_end(const char* begin, const char* end) {
    const char* p;
    unsigned int depth = 0U;
    int quoted = 0;
    int escaped = 0;
    for (p = begin; p < end; p++) {
        if (quoted) {
            if (escaped) escaped = 0;
            else if (*p == '\\') escaped = 1;
            else if (*p == '"') quoted = 0;
            continue;
        }
        if (*p == '"') quoted = 1;
        else if (*p == '{') depth++;
        else if (*p == '}' && depth > 0U && --depth == 0U) return p;
    }
    return 0;
}

static void load_json(const char* json, usize length) {
    const char* begin = json;
    const char* end = json + length;
    const char* name;
    while ((name = find_text(begin, end, "\"name\":")) != 0 &&
           g_cookie_count < COOKIE_MAX) {
        const char* object_begin = name;
        const char* object_end;
        struct BrowserCookie cookie;
        usize i;
        while (object_begin > json && *object_begin != '{') object_begin--;
        if (*object_begin != '{') break;
        object_end = json_object_end(object_begin, end);
        if (!object_end) break;
        for (i = 0U; i < sizeof(cookie); i++) ((u8*)&cookie)[i] = 0U;
        cookie.max_age = -1;
        if (json_string_field(object_begin, object_end, "origin", cookie.origin, sizeof(cookie.origin)) &&
            json_string_field(object_begin, object_end, "name", cookie.name, sizeof(cookie.name)) &&
            json_string_field(object_begin, object_end, "value", cookie.value, sizeof(cookie.value)) &&
            json_string_field(object_begin, object_end, "domain", cookie.domain, sizeof(cookie.domain)) &&
            json_string_field(object_begin, object_end, "path", cookie.path, sizeof(cookie.path)) &&
            safe_cookie_pair(cookie.name, cookie.value)) {
            (void)json_string_field(object_begin, object_end, "expires", cookie.expires, sizeof(cookie.expires));
            (void)json_string_field(object_begin, object_end, "sameSite", cookie.same_site, sizeof(cookie.same_site));
            cookie.max_age = json_int_field(object_begin, object_end, "maxAge", -1);
            cookie.secure = json_bool_field(object_begin, object_end, "secure", 0);
            cookie.http_only = json_bool_field(object_begin, object_end, "httpOnly", 0);
            cookie.host_only = json_bool_field(object_begin, object_end, "hostOnly", 1);
            char deadline[17];
            int valid = 1, has_deadline = json_string_field(object_begin, object_end, "expiresAtHex", deadline, sizeof(deadline));
            if (has_deadline) {
                if (text_len(deadline) != 16U) valid = 0;
                else for (i = 0U; i < 16U; i++) {
                    int digit = hex_value(deadline[i]);
                    if (digit < 0) { valid = 0; break; }
                    cookie.deadline = (cookie.deadline << 4U) | (unsigned int)digit;
                }
            } else if (cookie.max_age > 0) valid = 0; /* Legacy Max-Age has no creation time; do not renew it. */
            else cookie.deadline = cookie_date(cookie.expires);
            if (cookie.max_age < -1 || (cookie.max_age > 0 && !cookie.deadline)) valid = 0;
            if (starts_ci(cookie.name, "__Secure-") && !cookie.secure) valid = 0;
            if (starts_ci(cookie.name, "__Host-") && (!cookie.secure || !cookie.host_only || !text_equal(cookie.path, "/"))) valid = 0;
            if ((starts_ci(cookie.name, "__Http-") || starts_ci(cookie.name, "__Host-Http-")) && (!cookie.secure || !cookie.http_only)) valid = 0;
            struct CookieUrl origin;
            if (!parse_url(cookie.origin, &origin) || cookie.path[0] != '/' ||
                (cookie.secure && !origin.secure) || !domain_matches(origin.host, cookie.domain) ||
                (cookie.host_only && !text_equal_ci(origin.host, cookie.domain))) valid = 0;
            if (valid && cookie.max_age != 0 && !expired(&cookie)) g_cookies[g_cookie_count++] = cookie;
        }
        begin = object_end + 1U;
    }
}

int browser_cookies_load(const struct KernelApi* api) {
    char* json;
    usize length = 0U;
    if (!api || !api->mem_alloc || !api->mem_free) return 0;
    if (g_cookies) api->mem_free(g_cookies);
    g_cookies = (struct BrowserCookie*)api->mem_alloc(
        COOKIE_MAX * sizeof(struct BrowserCookie));
    g_cookie_count = 0U;
    g_cookie_clock = api->rtc_get_time;
    if (!g_cookies) return 0;
    json = (char*)api->mem_alloc(COOKIE_JSON_MAX);
    if (!json) return 1;
    const char* path=COOKIE_STORE_PATH;
    if(api->fs_is_file&&!api->fs_is_file(path)){
        struct UserInfo user;int root=!api->user_control||(!api->user_control(USER_CURRENT,0,&user,sizeof(user))&&user.uid==1);
        if(root)path="/SDOS/GUI/CONFIG/COOKIES.JSN";
    }
    if (api->fs_read_file &&
        api->fs_read_file(path, json, COOKIE_JSON_MAX - 1U,
                          &length) == 0 && length < COOKIE_JSON_MAX) {
        json[length] = 0;
        load_json(json, length);
    }
    api->mem_free(json);
    return 1;
}

void browser_cookies_shutdown(const struct KernelApi* api) {
    if (g_cookies && api && api->mem_free) api->mem_free(g_cookies);
    g_cookies = 0;
    g_cookie_count = 0U;
    g_cookie_clock = 0;
}

static usize build_cookie_string(const char* url_text, char* out, usize out_size, int document) {
    struct CookieUrl url;
    usize used = 0U, count = 0U, needed = 0U, i, j, order[COOKIE_MAX];
    if (!out || out_size == 0U) return 0U;
    out[0] = 0;
    if (!g_cookies || !parse_url(url_text, &url)) return 0U;
    for (i = 0U; i < g_cookie_count; i++) {
        const struct BrowserCookie* c = &g_cookies[i];
        if ((document && c->http_only) || !cookie_matches(c, &url)) continue;
        needed += text_len(c->name) + 1U + text_len(c->value) + (count ? 2U : 0U);
        j = count;
        while (j && text_len(g_cookies[order[j - 1U]].path) < text_len(c->path)) { order[j] = order[j - 1U]; j--; }
        order[j] = i; count++;
    }
    if (!count) return 0U;
    if (document && needed >= out_size) return 0U;
    if (!document && out_size < 11U) return 0U;
    if (!document) (void)append_text(out, out_size, &used, "Cookie: ");
    for (i = 0U; i < count; i++) {
        const struct BrowserCookie* c = &g_cookies[order[i]];
        /* HTTP's legacy fixed-size buffer may omit trailing cookies, but never
           emit half a value or an unterminated header. Document reads are full. */
        if (!document && used + (i ? 2U : 0U) + text_len(c->name) + 1U + text_len(c->value) + 3U > out_size) break;
        if (i) (void)append_text(out, out_size, &used, "; ");
        (void)append_text(out, out_size, &used, c->name);
        (void)append_text(out, out_size, &used, "=");
        (void)append_text(out, out_size, &used, c->value);
    }
    if (!document) {
        if (used == 8U) { out[0] = 0; return 0U; }
        (void)append_text(out, out_size, &used, "\r\n");
    }
    return used;
}

usize browser_cookies_build_header(const char* url, char* out, usize out_size) {
    return build_cookie_string(url, out, out_size, 0);
}

usize browser_cookies_get_document(const char* url, char* out, usize out_size) {
    return build_cookie_string(url, out, out_size, 1);
}

int browser_cookies_set_document(const struct KernelApi* api, const char* url, const char* value) {
    struct BrowserCookie cookie, previous;
    usize length = bounded_length(value, COOKIE_INPUT_MAX), count, i;
    int index;
    if (!value || !length || length > COOKIE_INPUT_MAX) return 0;
    if (!api || !api->mem_alloc || !api->mem_free || !api->fs_write_file) return -1;
    if (!g_cookies && !browser_cookies_load(api)) return -1;
    if (!parse_cookie(url, value, value + length, &cookie, 1)) return 0;
    for (i = 0U; i < g_cookie_count;) { if (expired(&g_cookies[i])) remove_cookie(i); else i++; }
    index = cookie_index(&cookie); count = g_cookie_count;
    if (index < 0 && (cookie.max_age == 0 || count >= COOKIE_MAX)) return 0;
    if (index >= 0) previous = g_cookies[index];
    store_cookie(&cookie);
    if (save_store(api)) return 1;
    if (index < 0) g_cookie_count = count;
    else {
        if (cookie.max_age == 0) {
            for (i = count - 1U; i > (usize)index; i--) g_cookies[i] = g_cookies[i - 1U];
            g_cookie_count = count;
        }
        g_cookies[index] = previous;
    }
    return -1;
}

int browser_cookies_store_response(const struct KernelApi* api,
                                   const char* fallback_url,
                                   const char* headers,
                                   usize headers_length) {
    const char* cursor = headers;
    const char* end = headers ? headers + headers_length : 0;
    char header_url[COOKIE_INPUT_MAX + 1U];
    const char* current_url = fallback_url;
    int changed = 0;
    if (!api || !headers || !fallback_url) return 0;
    if (!g_cookies && !browser_cookies_load(api)) return 0;
    while (cursor < end) {
        const char* line_end = cursor;
        const char* colon;
        while (line_end < end && *line_end != '\r' && *line_end != '\n') line_end++;
        colon = cursor;
        while (colon < line_end && *colon != ':') colon++;
        if (colon < line_end && span_equal_ci(cursor, colon, "X-SDOS-URL")) {
            current_url = checked_span(header_url, sizeof(header_url), colon + 1U, line_end) ? header_url : 0;
        } else if (colon < line_end && span_equal_ci(cursor, colon, "Set-Cookie")) {
            const char* value = colon + 1U;
            while (value < line_end && (*value == ' ' || *value == '\t')) value++;
            changed |= parse_set_cookie(current_url, value, line_end);
        }
        while (line_end < end && (*line_end == '\r' || *line_end == '\n')) line_end++;
        cursor = line_end;
    }
    if (changed) (void)save_store(api);
    return changed;
}
