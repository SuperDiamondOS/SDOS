#include "gui_common.h"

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

static void append_text(char* dst, usize max_len, const char* src) {
    usize n = 0;
    while (dst[n]) {
        n++;
    }
    while (*src && n + 1 < max_len) {
        dst[n++] = *src++;
    }
    dst[n] = 0;
}

static void append_uint(char* dst, usize max_len, u32 value) {
    char digits[12];
    usize pos = 0;
    usize n = 0;
    while (dst[n]) {
        n++;
    }
    if (value == 0) {
        if (n + 1 < max_len) {
            dst[n++] = '0';
            dst[n] = 0;
        }
        return;
    }
    while (value > 0 && pos < sizeof(digits)) {
        digits[pos++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (pos > 0 && n + 1 < max_len) {
        dst[n++] = digits[--pos];
    }
    dst[n] = 0;
}

static void append_hex2(char* dst, usize max_len, u8 value) {
    static const char hex[] = "0123456789ABCDEF";
    usize n = 0;
    while (dst[n]) {
        n++;
    }
    if (n + 2 >= max_len) {
        return;
    }
    dst[n++] = hex[(value >> 4) & 0x0F];
    dst[n++] = hex[value & 0x0F];
    dst[n] = 0;
}

static void append_ipv4(char* dst, usize max_len, const u8 ip[4]) {
    append_uint(dst, max_len, ip[0]);
    append_text(dst, max_len, ".");
    append_uint(dst, max_len, ip[1]);
    append_text(dst, max_len, ".");
    append_uint(dst, max_len, ip[2]);
    append_text(dst, max_len, ".");
    append_uint(dst, max_len, ip[3]);
}

static void clamp_window(int* x, int* y, int w, int h, int vw, int vh) {
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x + w > vw) {
        *x = vw - w;
    }
    if (*y + h > vh) {
        *y = vh - h;
    }
}

static void draw_ui(struct GuiCanvas* c, int wx, int wy, int ww, int wh, const struct NetInfo* info, const char* status) {
    char line[96];

    gui_clear(c, 0);
    gui_fill_rect(c, 0, 0, c->view_w, c->view_h, 17);
    gui_draw_window(c, wx, wy, ww, wh, "GUI NET");

    line[0] = 0;
    append_text(line, sizeof(line), "NIC: ");
    append_text(line, sizeof(line), info->available ? "RTL8139" : "Unavailable");
    gui_draw_text(c, wx + 8, wy + 18, 223, line);

    line[0] = 0;
    append_text(line, sizeof(line), "MAC: ");
    append_hex2(line, sizeof(line), info->mac[0]); append_text(line, sizeof(line), ":");
    append_hex2(line, sizeof(line), info->mac[1]); append_text(line, sizeof(line), ":");
    append_hex2(line, sizeof(line), info->mac[2]); append_text(line, sizeof(line), ":");
    append_hex2(line, sizeof(line), info->mac[3]); append_text(line, sizeof(line), ":");
    append_hex2(line, sizeof(line), info->mac[4]); append_text(line, sizeof(line), ":");
    append_hex2(line, sizeof(line), info->mac[5]);
    gui_draw_text(c, wx + 8, wy + 28, 151, line);

    line[0] = 0;
    append_text(line, sizeof(line), "RX: ");
    append_uint(line, sizeof(line), info->rx_packets);
    append_text(line, sizeof(line), "   TX: ");
    append_uint(line, sizeof(line), info->tx_packets);
    gui_draw_text(c, wx + 8, wy + 38, 151, line);

    gui_fill_rect(c, wx + 8, wy + 54, 64, 14, 34);
    gui_draw_text(c, wx + 16, wy + 57, 231, "SENDTEST");
    gui_fill_rect(c, wx + 78, wy + 54, 54, 14, 60);
    gui_draw_text(c, wx + 95, wy + 57, 231, "PING");
    gui_fill_rect(c, wx + 136, wy + 54, 50, 14, 52);
    gui_draw_text(c, wx + 153, wy + 57, 231, "DNS");
    gui_fill_rect(c, wx + 190, wy + 54, 66, 14, 90);
    gui_draw_text(c, wx + 196, wy + 57, 231, "REFRESH");
    gui_fill_rect(c, wx + ww - 52, wy + 54, 44, 14, 124);
    gui_draw_text(c, wx + ww - 42, wy + 57, 231, "CLOSE");
    gui_fill_rect(c, wx + ww - 12, wy + 4, 8, 8, 124);
    gui_draw_text(c, wx + ww - 10, wy + 4, 231, "X");

    gui_draw_text(c, wx + 8, wy + wh - 22, 229, "PING target: 10.0.2.2   DNS target: google.com");
    gui_draw_text(c, wx + 8, wy + wh - 12, 196, status && status[0] ? status : "Ready.");
}

void app_main(const struct KernelApi* api) {
    int view_w = GUI_DEFAULT_WIDTH;
    int view_h = GUI_DEFAULT_HEIGHT;
    int mouse_x = GUI_DEFAULT_WIDTH / 2;
    int mouse_y = GUI_DEFAULT_HEIGHT / 2;
    int prev_left = 0;
    int running = 1;
    char status[96];
    struct GuiCanvas canvas;
    int wx = 18;
    int wy = 18;
    int ww;
    int wh;
    int dragging = 0;
    int drag_off_x = 0;
    int drag_off_y = 0;

    if (!api->video_set_mode || !api->mouse_get_state || !api->read_char_nonblock || !api->net_get_info) {
        api->print("GUI NET APIs unavailable.\n");
        return;
    }

    status[0] = 0;
    gui_load_resolution(api, &view_w, &view_h);
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 36;
    wh = canvas.view_h - 36;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);

    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        gui_canvas_close(&canvas);
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 36;
    wh = canvas.view_h - 36;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    gui_sync_mouse_bounds(&canvas);
    mouse_x = canvas.screen_w / 2;
    mouse_y = canvas.screen_h / 2;

    while (running) {
        struct NetInfo info;
        struct GuiMouseInput mouse_input;
        char key = api->read_char_nonblock();

        if (api->net_poll) {
            api->net_poll();
        }

        if (api->net_get_info(&info) != 0) {
            info.available = 0;
            info.mac[0] = info.mac[1] = info.mac[2] = info.mac[3] = info.mac[4] = info.mac[5] = 0;
            info.rx_packets = info.tx_packets = 0;
        }

        if (gui_mouse_sample(&canvas, api,
                             prev_left ? MOUSE_BTN_LEFT : 0,
                             &mouse_input) == 0) {
            int rel_x = mouse_input.view_x;
            int rel_y = mouse_input.view_y;
            int left_down = (mouse_input.buttons & MOUSE_BTN_LEFT) != 0;
            mouse_x = mouse_input.screen_x;
            mouse_y = mouse_input.screen_y;

            if (left_down && !prev_left && gui_in_rect(rel_x, rel_y, wx + 2, wy + 2, ww - 4, 12)) {
                dragging = 1;
                drag_off_x = rel_x - wx;
                drag_off_y = rel_y - wy;
            } else if (!left_down) {
                dragging = 0;
            }

            if (dragging) {
                wx = rel_x - drag_off_x;
                wy = rel_y - drag_off_y;
                clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
            }

            if (left_down && !prev_left) {
                if (gui_in_rect(rel_x, rel_y, wx + ww - 12, wy + 4, 8, 8)) {
                    running = 0;
                } else if (gui_in_rect(rel_x, rel_y, wx + 8, wy + 54, 64, 14)) {
                    if (api->net_send_test && api->net_send_test() == 0) {
                        string_copy(status, "Sent test Ethernet frame.", sizeof(status));
                    } else {
                        string_copy(status, "Send test failed.", sizeof(status));
                    }
                } else if (gui_in_rect(rel_x, rel_y, wx + 78, wy + 54, 54, 14)) {
                    if (api->net_ping_host) {
                        u32 rtt = 0;
                        u8 ip[4];
                        u8 ttl = 0;
                        int rc = api->net_ping_host("10.0.2.2", 1500, &rtt, ip, &ttl);
                        if (rc == NET_PING_OK) {
                            status[0] = 0;
                            append_text(status, sizeof(status), "Reply ");
                            append_ipv4(status, sizeof(status), ip);
                            append_text(status, sizeof(status), " ");
                            append_uint(status, sizeof(status), rtt);
                            append_text(status, sizeof(status), "ms TTL=");
                            append_uint(status, sizeof(status), ttl);
                        } else if (rc == NET_PING_TIMEOUT) {
                            string_copy(status, "Ping timeout.", sizeof(status));
                        } else if (rc == NET_PING_NO_NIC) {
                            string_copy(status, "No network adapter.", sizeof(status));
                        } else {
                            string_copy(status, "Ping failed.", sizeof(status));
                        }
                    } else {
                        string_copy(status, "Ping API unavailable.", sizeof(status));
                    }
                } else if (gui_in_rect(rel_x, rel_y, wx + 136, wy + 54, 50, 14)) {
                    if (api->net_resolve_host) {
                        u8 ip[4];
                        if (api->net_resolve_host("google.com", ip) == 0) {
                            status[0] = 0;
                            append_text(status, sizeof(status), "google.com -> ");
                            append_ipv4(status, sizeof(status), ip);
                        } else {
                            string_copy(status, "DNS resolve failed.", sizeof(status));
                        }
                    } else {
                        string_copy(status, "DNS API unavailable.", sizeof(status));
                    }
                } else if (gui_in_rect(rel_x, rel_y, wx + 190, wy + 54, 66, 14)) {
                    string_copy(status, "Refreshed.", sizeof(status));
                } else if (gui_in_rect(rel_x, rel_y, wx + ww - 52, wy + 54, 44, 14)) {
                    running = 0;
                }
            }
            prev_left = left_down;
        }

        if (key == 'q' || key == 'Q' || key == 27) {
            running = 0;
        } else if (key == '1') {
            if (api->net_send_test && api->net_send_test() == 0) {
                string_copy(status, "Sent test Ethernet frame.", sizeof(status));
            } else {
                string_copy(status, "Send test failed.", sizeof(status));
            }
        } else if (key == '2') {
            if (api->net_ping_host) {
                u32 rtt = 0;
                u8 ip[4];
                u8 ttl = 0;
                int rc = api->net_ping_host("10.0.2.2", 1500, &rtt, ip, &ttl);
                if (rc == NET_PING_OK) {
                    status[0] = 0;
                    append_text(status, sizeof(status), "Reply ");
                    append_ipv4(status, sizeof(status), ip);
                    append_text(status, sizeof(status), " ");
                    append_uint(status, sizeof(status), rtt);
                    append_text(status, sizeof(status), "ms TTL=");
                    append_uint(status, sizeof(status), ttl);
                } else if (rc == NET_PING_TIMEOUT) {
                    string_copy(status, "Ping timeout.", sizeof(status));
                } else {
                    string_copy(status, "Ping failed.", sizeof(status));
                }
            }
        } else if (key == '3') {
            if (api->net_resolve_host) {
                u8 ip[4];
                if (api->net_resolve_host("google.com", ip) == 0) {
                    status[0] = 0;
                    append_text(status, sizeof(status), "google.com -> ");
                    append_ipv4(status, sizeof(status), ip);
                } else {
                    string_copy(status, "DNS resolve failed.", sizeof(status));
                }
            }
        }

        draw_ui(&canvas, wx, wy, ww, wh, &info, status);
        gui_draw_mouse(&canvas, mouse_x, mouse_y);
        gui_present(&canvas);
        gui_idle(api);
    }
    gui_canvas_close(&canvas);
}
