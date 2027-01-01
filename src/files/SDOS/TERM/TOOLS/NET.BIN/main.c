#include "user_api.h"
#include "../../../LIBS/NET/TCP.LIB/transport.h"

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static int strings_equal_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (to_upper(*a) != to_upper(*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;
    if (max_len == 0) {
        return;
    }
    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static int starts_with_ci(const char* text, const char* prefix) {
    while (*prefix) {
        if (*text == 0) {
            return 0;
        }
        if (to_upper(*text) != to_upper(*prefix)) {
            return 0;
        }
        text++;
        prefix++;
    }
    return 1;
}

static usize string_length(const char* s) {
    usize len = 0;
    while (s[len]) {
        len++;
    }
    return len;
}

static const char* skip_spaces(const char* s) {
    while (*s && is_space(*s)) {
        s++;
    }
    return s;
}

static void print_int(const struct KernelApi* api, int value) {
    char buf[16];
    usize pos = 0;
    unsigned int v;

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
    while (v > 0 && pos < sizeof(buf)) {
        buf[pos++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (pos > 0) {
        api->put_char(buf[--pos]);
    }
}

static void print_hex8(const struct KernelApi* api, u8 value) {
    static const char hex[] = "0123456789ABCDEF";
    char out[3];
    out[0] = hex[(value >> 4) & 0x0F];
    out[1] = hex[value & 0x0F];
    out[2] = 0;
    api->print(out);
}

static void print_hex16(const struct KernelApi* api, u16 value) {
    static const char hex[] = "0123456789ABCDEF";
    char out[5];
    out[0] = hex[(value >> 12) & 0x0F];
    out[1] = hex[(value >> 8) & 0x0F];
    out[2] = hex[(value >> 4) & 0x0F];
    out[3] = hex[value & 0x0F];
    out[4] = 0;
    api->print(out);
}

static void print_hex32(const struct KernelApi* api, u32 value) {
    static const char hex[] = "0123456789ABCDEF";
    char out[9];
    int i;
    for (i = 0; i < 8; i++) {
        out[7 - i] = hex[value & 0x0F];
        value >>= 4;
    }
    out[8] = 0;
    api->print(out);
}

static int next_token(char** cursor, char* out, usize out_size) {
    char* p = *cursor;
    usize len = 0;

    p = (char*)skip_spaces(p);
    if (*p == 0) {
        out[0] = 0;
        *cursor = p;
        return 0;
    }

    while (*p && !is_space(*p) && len + 1 < out_size) {
        out[len++] = *p++;
    }
    out[len] = 0;

    while (*p && !is_space(*p)) {
        p++;
    }
    *cursor = p;
    return 1;
}

static void print_ipv4(const struct KernelApi* api, const u8 ip[4]) {
    print_int(api, (int)ip[0]);
    api->print(".");
    print_int(api, (int)ip[1]);
    api->print(".");
    print_int(api, (int)ip[2]);
    api->print(".");
    print_int(api, (int)ip[3]);
}

static int parse_u32(const char* s, u32* out_value) {
    u32 value = 0;
    int found = 0;
    while (*s >= '0' && *s <= '9') {
        found = 1;
        value = value * 10U + (u32)(*s - '0');
        s++;
    }
    if (!found || *s != 0) {
        return 0;
    }
    *out_value = value;
    return 1;
}

static void show_ping_help(const struct KernelApi* api) {
    api->print("Usage: NET PING [-n count] [-w timeout_ms] <host>\n");
    api->print("  -n count       Number of echo requests to send (1-100)\n");
    api->print("  -w timeout_ms  Timeout in milliseconds (1-60000)\n");
    api->print("  ?              Show this help\n");
}

static void show_dns_help(const struct KernelApi* api) {
    api->print("Usage: NET DNS <host>\n");
}

/* 240.x.x.x stands for an IPv6 address. */
static void print_address(const struct KernelApi* api,const u8 ip[4]) {
    char text[64];struct NetTransportRequest r={.version=NET_TRANSPORT_VERSION,.data=text,.length=sizeof(text)};
    for(unsigned i=0;i<4;i++)r.address[i]=ip[i];
    if(ip[0]==240U&&api->net_transport&&!api->net_transport(NET_IPV6_TEXT,&r,sizeof(r)))api->print(text);
    else print_ipv4(api,ip);
}

static void show_setdns_help(const struct KernelApi* api) {
    api->print("Usage: NET SETDNS <IPv4 resolver | AUTO>\n");
    api->print("  Admin required. Applies until reboot, including adapter changes.\n");
    api->print("  AUTO restores DHCP DNS, or the adapter's static default.\n");
}

static int parse_resolver(const char* text,u8 address[4]) {
    for(unsigned i=0;i<4;i++) {
        unsigned value=0,digits=0;
        while(*text>='0'&&*text<='9') {
            if(++digits>3)return 0;
            value=value*10U+(unsigned)(*text++-'0');
        }
        if(!digits||value>255)return 0;
        address[i]=(u8)value;
        if(i<3) {if(*text++!='.')return 0;}
        else if(*text)return 0;
    }
    return net_dns_address_valid(address);
}

static void set_dns(const struct KernelApi* api,char* cursor) {
    char target[128],extra[2];
    struct NetTransportRequest request={.version=NET_TRANSPORT_VERSION};
    if(!next_token(&cursor,target,sizeof(target))||next_token(&cursor,extra,sizeof(extra))||
       strings_equal_ci(target,"?")||strings_equal_ci(target,"/?")) {
        show_setdns_help(api);return;
    }
    u32 operation=NET_DNS_SET;
    if(strings_equal_ci(target,"AUTO"))operation=NET_DNS_AUTO;
    else if(!parse_resolver(target,request.address)) {
        api->print("Invalid DNS resolver. Use a unicast IPv4 address, not a hostname.\n");return;
    }
    int rc=api->net_transport?api->net_transport(operation,&request,sizeof(request)):NET_TRANSPORT_UNSUPPORTED;
    if(rc) {
        if(rc==NET_TRANSPORT_PERMISSION)api->print("SETDNS requires admin permission.\n");
        else if(rc==NET_TRANSPORT_UNSUPPORTED)api->print("DNS configuration unavailable. Rebuild kernel and network driver together.\n");
        else {api->print("SETDNS failed: ");print_int(api,rc);api->print("\n");}
        return;
    }
    api->print("DNS resolver: ");print_ipv4(api,request.address);
    api->print(request.handle==NET_DNS_MANUAL?" (manual)\n":" (automatic)\n");
    if(!net_dns_address_valid(request.address))api->print("Waiting for a DHCP-provided DNS resolver.\n");
}

static void show_curl_help(const struct KernelApi* api) {
    api->print("Usage: NET CURL <host/path | http://host/path | https://host/path> [-o /path/file]\n");
    api->print("Notes:\n");
    api->print("  - Uses /SDOS/LIBS/NET/HTTP/CLIENT.LIB export: http_get\n");
    api->print("  - HTTPS validates server certificates using /SDOS/CONFIG/CA/*.DER roots.\n");
    api->print("  - Body is printed to console unless -o is used.\n");
    api->print("  - For curl-style redirect following, use: CURL -L <url>\n");
}

static void show_debug(const struct KernelApi* api) {
    struct NetDebugInfo dbg={0};
    struct NetInfo info;
    u8 i;

    if (!api->net_get_debug || api->net_get_debug(&dbg) != 0 || !dbg.available) {
        api->print("NIC: unavailable\n");
        dbg.driver[sizeof(dbg.driver)-1]=0;dbg.device_status[sizeof(dbg.device_status)-1]=0;
        if(dbg.device_status[0]){api->print(dbg.driver);api->print(": ");api->print(dbg.device_status);api->print("\n");}
        return;
    }

    if (api->net_get_info && api->net_get_info(&info) == 0 && info.available) {
        api->print("NIC: "); api->print(dbg.driver); api->print("\nMAC: ");
        for (i = 0; i < 6; i++) {
            if (i != 0) {
                api->put_char(':');
            }
            print_hex8(api, info.mac[i]);
        }
        api->print("\n");
        api->print("RX packets: ");
        print_int(api, (int)info.rx_packets);
        api->print("  TX packets: ");
        print_int(api, (int)info.tx_packets);
        api->print("\n");
    }

    api->print("IO base: 0x");
    print_hex16(api, dbg.io_base);
    api->print("\nCR: 0x");
    print_hex8(api, dbg.cr);
    api->print("  ISR(last): 0x");
    print_hex16(api, dbg.isr);
    api->print("  CAPR: 0x");
    print_hex16(api, dbg.capr);
    api->print("\n");
    api->print("RX offset: 0x");
    print_hex32(api, dbg.rx_offset);
    api->print("  Last RX status: 0x");
    print_hex16(api, dbg.last_rx_status);
    api->print("  Last RX len: ");
    print_int(api, (int)dbg.last_rx_length);
    api->print("\n");
    api->print("RX errors: ");
    print_int(api, (int)dbg.rx_errors);
    api->print("  RX overflows: ");
    print_int(api, (int)dbg.rx_overflows);
    api->print("\n");
    if(dbg.mmio_base) {
        api->print("MMIO: 0x"); print_hex32(api,dbg.mmio_base);
        api->print("  Link Mbps: "); print_int(api,(int)dbg.link_mbps);
        api->print("\n"); api->print(dbg.device_status); api->print("\n");
    }
    api->print("IP: "); print_ipv4(api,dbg.ip);
    api->print("  Gateway: "); print_ipv4(api,dbg.gateway);
    api->print("\nDNS: "); print_address(api,dbg.dns); api->print("\n");
    struct NetTransportRequest dns={.version=NET_TRANSPORT_VERSION};
    if(api->net_transport&&!api->net_transport(NET_DNS_GET,&dns,sizeof(dns)))
        api->print(dns.handle==NET_DNS_MANUAL?"DNS mode: manual\n":"DNS mode: automatic (DHCP or static default)\n");
    if(dbg.ipv4_configuration==2) api->print("IPv4: DHCP lease acquired.\n");
    else if(dbg.ipv4_configuration==1) api->print("IPv4: static configuration (DHCP not required).\n");
    else if(dbg.ip[0]) api->print("IPv4: configured (driver did not report address source).\n");
    else api->print("IPv4: not configured yet. The next PING/DNS/HTTP request retries DHCP.\n");
    char six[320]="";struct NetTransportRequest own={.version=NET_TRANSPORT_VERSION,.data=six,.length=sizeof(six)};
    if(api->net_transport&&!api->net_transport(NET_IPV6_TEXT,&own,sizeof(own)))
        api->print(six[0]?six:"IPv6: no address yet.\n");
}

static void print_tls_error_hint(const struct KernelApi* api, int tls_err, const char* url) {
    api->print("TLS error code: ");
    print_int(api, tls_err);
    api->print("\n");

    if (tls_err == 56) {
        api->print("TLS: certificate host name mismatch.\n");
        api->print("Tip: github.io root usually uses wildcard certs for subdomains.\n");
        api->print("Try a full host like https://pages.github.io/\n");
        return;
    }
    if (tls_err == 62) {
        api->print("TLS: certificate chain is not trusted by installed roots.\n");
        api->print("Check /SDOS/CONFIG/CA/*.DER.\n");
        return;
    }
    if (tls_err == 53 || tls_err == 54) {
        api->print("TLS: certificate time validation failed.\n");
        api->print("Check RTC clock and certificate validity window.\n");
        return;
    }
    if (tls_err == 31) {
        api->print("TLS I/O error (connection reset/closed during handshake or read).\n");
        return;
    }
    if (tls_err >= 256 && tls_err < 512) {
        api->print("TLS peer sent fatal alert.\n");
        return;
    }
    if (tls_err >= 512 && tls_err < 768) {
        api->print("TLS stack sent fatal alert.\n");
        return;
    }

    api->print("TLS handshake/validation failed.\n");
    (void)url;
}

static void show_status(const struct KernelApi* api) {
    struct NetInfo info;
    u8 i;

    if (!api->net_get_info || api->net_get_info(&info) != 0 || !info.available) {
        api->print("NIC: unavailable\n");
        return;
    }

    struct NetDebugInfo debug;
    api->print("NIC: ");
    if(api->net_get_debug && api->net_get_debug(&debug)==0) api->print(debug.driver);
    api->print("\nMAC: ");
    for (i = 0; i < 6; i++) {
        if (i != 0) {
            api->put_char(':');
        }
        print_hex8(api, info.mac[i]);
    }
    api->print("\nRX packets: ");
    print_int(api, (int)info.rx_packets);
    api->print("\nTX packets: ");
    print_int(api, (int)info.tx_packets);
    api->print("\n");
    api->print("ICMP echo reply: enabled\n");
}

void app_main(const struct KernelApi* api) {
    char cmdline[128];
    char* cursor;
    char command[32];

    const char* input=api->get_command_line?api->get_command_line():"";
    if(!input)input="";
    if(string_length(input)>=sizeof(cmdline)) {
        api->print("NET command line too long.\n");return;
    }
    string_copy(cmdline,input,sizeof(cmdline));
    cursor = cmdline;

    if (api->net_poll) {
        api->net_poll();
    }

    if (!next_token(&cursor, command, sizeof(command))) {
        show_status(api);
        return;
    }

    if(strings_equal_ci(command,"SETDNS")) {
        set_dns(api,cursor);return;
    }

    if (strings_equal_ci(command, "SENDTEST")) {
        if (!api->net_send_test || api->net_send_test() != 0) {
            api->print("Failed to send test frame.\n");
            return;
        }
        if (api->net_poll) {
            api->net_poll();
        }
        api->print("Sent test Ethernet frame.\n");
        show_status(api);
        return;
    }

    if (strings_equal_ci(command, "PING")) {
        char host[64] = {0};
        char token[64];
        u32 count = 4;
        u32 timeout_ms = 4000;
        u32 sent = 0;
        u32 received = 0;
        u32 min_rtt = 0xFFFFFFFFU;
        u32 max_rtt = 0;
        u32 sum_rtt = 0;
        u32 i;
        int shown_header = 0;

        while (next_token(&cursor, token, sizeof(token))) {
            if (strings_equal_ci(token, "?") || strings_equal_ci(token, "/?")) {
                show_ping_help(api);
                return;
            }
            if (strings_equal_ci(token, "-n")) {
                u32 v;
                if (!next_token(&cursor, token, sizeof(token)) || !parse_u32(token, &v) || v < 1U || v > 100U) {
                    api->print("Invalid -n value. Use 1..100\n");
                    return;
                }
                count = v;
                continue;
            }
            if (strings_equal_ci(token, "-w")) {
                u32 v;
                if (!next_token(&cursor, token, sizeof(token)) || !parse_u32(token, &v) || v < 1U || v > 60000U) {
                    api->print("Invalid -w value. Use 1..60000\n");
                    return;
                }
                timeout_ms = v;
                continue;
            }
            if (token[0] == '-' || token[0] == '/') {
                api->print("Unknown option: ");
                api->print(token);
                api->print("\n");
                show_ping_help(api);
                return;
            }
            if (host[0] == 0) {
                string_copy(host, token, sizeof(host));
            }
        }

        if (host[0] == 0) {
            show_ping_help(api);
            return;
        }

        if (!api->net_ping_host) {
            api->print("PING API not available.\n");
            return;
        }

        for (i = 0; i < count; i++) {
            u32 rtt = 0;
            u8 ip[4];
            u8 ttl = 0;
            int rc = api->net_ping_host(host, timeout_ms, &rtt, ip, &ttl);
            sent++;

            if (rc == NET_PING_RESOLVE_FAILED) {
                api->print("Ping request could not find host ");
                api->print(host);
                api->print(".\n");
                return;
            }
            if (rc == NET_PING_NO_NIC) {
                api->print("No network adapter available.\n");
                return;
            }

            if (!shown_header) {
                api->print("Pinging ");
                api->print(host);
                api->print(" [");
                print_address(api, ip);
                api->print("] with 32 bytes of data:\n");
                shown_header = 1;
            }

            if (rc == NET_PING_OK) {
                received++;
                if (rtt < min_rtt) {
                    min_rtt = rtt;
                }
                if (rtt > max_rtt) {
                    max_rtt = rtt;
                }
                sum_rtt += rtt;

                api->print("Reply from ");
                print_address(api, ip);
                api->print(": bytes=32 time=");
                if (rtt <= 1U) {
                    api->print("<1ms");
                } else {
                    print_int(api, (int)rtt);
                    api->print("ms");
                }
                api->print(" TTL=");
                print_int(api, (int)ttl);
                api->print("\n");
            } else if (rc == NET_PING_TIMEOUT) {
                api->print("Request timed out.\n");
            } else {
                api->print("Ping failed.\n");
            }
        }

        api->print("\nPing statistics for ");
        api->print(host);
        api->print(":\n");
        api->print("    Packets: Sent = ");
        print_int(api, (int)sent);
        api->print(", Received = ");
        print_int(api, (int)received);
        api->print(", Lost = ");
        print_int(api, (int)(sent - received));
        api->print(" (");
        if (sent == 0) {
            print_int(api, 0);
        } else {
            print_int(api, (int)(((sent - received) * 100U) / sent));
        }
        api->print("% loss)\n");

        if (received > 0) {
            api->print("Approximate round trip times in milli-seconds:\n");
            api->print("    Minimum = ");
            print_int(api, (int)min_rtt);
            api->print("ms, Maximum = ");
            print_int(api, (int)max_rtt);
            api->print("ms, Average = ");
            print_int(api, (int)(sum_rtt / received));
            api->print("ms\n");
        }
        return;
    }

    if (strings_equal_ci(command, "DNS")) {
        char host[64];
        u8 ip[4];
        if (!next_token(&cursor, host, sizeof(host))) {
            show_dns_help(api);
            return;
        }
        if (!api->net_resolve_host) {
            api->print("DNS resolve API unavailable.\n");
            return;
        }
        if (api->net_resolve_host(host, ip) != 0) {
            api->print("DNS resolve failed for ");
            api->print(host);
            api->print("\n");
            return;
        }
        api->print("Resolved ");
        api->print(host);
        api->print(" -> ");
        print_address(api, ip);
        api->print("\n");
        return;
    }

    if (strings_equal_ci(command, "DEBUG")) {
        show_debug(api);
        return;
    }

    if (strings_equal_ci(command, "CURL")) {
        char token[96];
        char url[192] = {0};
        char normalized_url[192] = {0};
        char out_path[128] = {0};
        char body[4096];
        usize body_len = 0;
        int rc;
        int lib_handle = -1;
        int (*http_get_lib)(const struct KernelApi*, const char*, char*, usize, usize*) = 0;

        while (next_token(&cursor, token, sizeof(token))) {
            if (strings_equal_ci(token, "?") || strings_equal_ci(token, "/?")) {
                show_curl_help(api);
                return;
            }
            if (strings_equal_ci(token, "-o")) {
                if (!next_token(&cursor, out_path, sizeof(out_path))) {
                    api->print("CURL: missing path after -o\n");
                    return;
                }
                continue;
            }
            if (url[0] == 0) {
                string_copy(url, token, sizeof(url));
                continue;
            }
            api->print("CURL: unexpected argument: ");
            api->print(token);
            api->print("\n");
            show_curl_help(api);
            return;
        }

        if (url[0] == 0) {
            show_curl_help(api);
            return;
        }

        if (!starts_with_ci(url, "http://") && !starts_with_ci(url, "https://")) {
            string_copy(normalized_url, "https://", sizeof(normalized_url));
            string_copy(normalized_url + string_length(normalized_url), url, sizeof(normalized_url) - string_length(normalized_url));
        } else {
            string_copy(normalized_url, url, sizeof(normalized_url));
        }

        if (api->lib_open && api->lib_get_export) {
            lib_handle = api->lib_open("/SDOS/LIBS/NET/HTTP/CLIENT.LIB");
            if (lib_handle <= 0) lib_handle = api->lib_open("/SDOS/LIBS/NET/HTTP.LIB");
            if (lib_handle > 0) {
                http_get_lib = (int (*)(const struct KernelApi*, const char*, char*, usize, usize*))
                    api->lib_get_export(lib_handle, "http_get");
            }
        }

        if (!http_get_lib) {
            api->print("CURL: missing HTTP/CLIENT.LIB (or legacy HTTP.LIB) or http_get export.\n");
            if (lib_handle > 0 && api->lib_close) {
                (void)api->lib_close(lib_handle);
            }
            return;
        }

        rc = http_get_lib(api, normalized_url, body, sizeof(body), &body_len);

        if (lib_handle > 0 && api->lib_close) {
            (void)api->lib_close(lib_handle);
        }

        if (rc != 0) {
            api->print("CURL request failed.\n");
            api->print("HTTP.LIB code: ");
            print_int(api, rc);
            api->print("\n");
            if (rc <= -1000) {
                int tls_err = -rc - 1000;
                print_tls_error_hint(api, tls_err, normalized_url);
            } else if (rc == -5) {
                api->print("HTTPS trust store is missing. Install roots in /SDOS/CONFIG/CA/*.DER\n");
            } else if (rc == -3) {
                api->print("TCP connect failed.\n");
            } else if (rc == -9) {
                api->print("TCP.LIB transport unavailable. Rebuild the kernel and network libraries together.\n");
            } else if (rc == -2) {
                api->print("Bad URL format. Use http://host/path or https://host/path\n");
            } else if (starts_with_ci(normalized_url, "https://")) {
                api->print("HTTPS note: verify /SDOS/CONFIG/CA has trusted .DER roots.\n");
            }
            return;
        }

        if (out_path[0] != 0) {
            if (!api->fs_write_file || api->fs_write_file(out_path, body, body_len) != 0) {
                api->print("CURL fetched data but failed to write output file.\n");
                return;
            }
            api->print("CURL saved ");
            print_int(api, (int)body_len);
            api->print(" bytes to ");
            api->print(out_path);
            api->print("\n");
            return;
        }

        api->print(body);
        if (body_len > 0 && body[body_len - 1] != '\n') {
            api->print("\n");
        }
        if (body_len + 1U >= sizeof(body)) {
            api->print("(output truncated at 4095 bytes)\n");
        }
        return;
    }

    api->print("NET.BIN commands: SENDTEST | PING <host> | DNS <host> | SETDNS <IPv4|AUTO> | CURL <url> | DEBUG\n");
    if (string_length(command) != 0) {
        api->print("Tip: this build supports real ICMP echo and replies.\n");
    }
}
