#include "user_api.h"

#define CW 25
#define CH 17
#define CX 12
#define CY 7
#define CR 6

static void memory_set(char* p, char v, usize n) {
    usize i;
    for (i = 0; i < n; i++) {
        p[i] = v;
    }
}

static int is_leap(int year_full) {
    return (year_full % 4) == 0;
}

static int dim(int y, int m) {
    static const int dm[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m == 2) {
        return is_leap(y) ? 29 : 28;
    }
    return dm[m - 1];
}

static u32 to_epoch_2000(const struct RtcDateTime* t) {
    int y = 2000 + t->year;
    int m;
    int yy;
    u32 days = 0;

    for (yy = 2000; yy < y; yy++) {
        days += is_leap(yy) ? 366 : 365;
    }
    for (m = 1; m < (int)t->month; m++) {
        days += dim(y, m);
    }
    days += (u32)t->day - 1U;

    return days * 86400U + (u32)t->hour * 3600U + (u32)t->minute * 60U + (u32)t->second;
}

static void from_epoch_2000(u32 sec, struct RtcDateTime* t) {
    int y = 2000;
    int m = 1;
    u32 days;

    days = sec / 86400U;
    sec %= 86400U;

    while (days >= (is_leap(y) ? 366 : 365)) {
        days -= (is_leap(y) ? 366 : 365);
        y++;
    }

    while (days >= dim(y, m)) {
        days -= dim(y, m);
        m++;
    }

    t->year = (u8)(y - 2000);
    t->month = (u8)m;
    t->day = (u8)(days + 1);
    t->hour = (u8)(sec / 3600U);
    sec %= 3600U;
    t->minute = (u8)(sec / 60U);
    t->second = (u8)(sec % 60U);
}

static void put2(char* out, u8 v) {
    out[0] = (char)('0' + (v / 10));
    out[1] = (char)('0' + (v % 10));
}

static void fmt_time(const struct RtcDateTime* t, char out[20]) {
    put2(out + 0, t->year);
    out[2] = '/';
    put2(out + 3, t->month);
    out[5] = '/';
    put2(out + 6, t->day);
    out[8] = ' ';
    put2(out + 9, t->hour);
    out[11] = ':';
    put2(out + 12, t->minute);
    out[14] = ':';
    put2(out + 15, t->second);
    out[17] = 0;
}

static void draw_point(char canvas[CH][CW], int x, int y, char c) {
    if (x >= 0 && x < CW && y >= 0 && y < CH) {
        canvas[y][x] = c;
    }
}

static void draw_line(char canvas[CH][CW], int x0, int y0, int x1, int y1, char c) {
    int dx = x1 - x0;
    int dy = y1 - y0;
    int steps = dx >= 0 ? dx : -dx;
    int ady = dy >= 0 ? dy : -dy;
    int i;

    if (ady > steps) {
        steps = ady;
    }
    if (steps == 0) {
        draw_point(canvas, x0, y0, c);
        return;
    }

    for (i = 0; i <= steps; i++) {
        int x = x0 + dx * i / steps;
        int y = y0 + dy * i / steps;
        draw_point(canvas, x, y, c);
    }
}

static void draw_clock_face(char canvas[CH][CW], const struct RtcDateTime* t) {
    static const int ring_x[12] = {0, 3, 5, 6, 5, 3, 0, -3, -5, -6, -5, -3};
    static const int ring_y[12] = {-6, -5, -3, 0, 3, 5, 6, 5, 3, 0, -3, -5};
    int x, y;
    int sec_idx;
    int min_idx;
    int hour_idx;
    int secx, secy, minx, miny, hourx, houry;

    memory_set((char*)canvas, ' ', CW * CH);

    for (y = 0; y < CH; y++) {
        for (x = 0; x < CW; x++) {
            int dx = x - CX;
            int dy = y - CY;
            int d2 = dx * dx + dy * dy;
            if (d2 >= (CR - 1) * (CR - 1) && d2 <= (CR + 1) * (CR + 1)) {
                canvas[y][x] = 'o';
            }
        }
    }

    sec_idx = (int)(t->second / 5U) % 12;
    min_idx = (int)(t->minute / 5U) % 12;
    hour_idx = (int)(((t->hour % 12U) * 60U + t->minute) / 60U) % 12;

    secx = CX + ring_x[sec_idx];
    secy = CY + ring_y[sec_idx];
    minx = CX + (ring_x[min_idx] * 5) / 6;
    miny = CY + (ring_y[min_idx] * 5) / 6;
    hourx = CX + (ring_x[hour_idx] * 3) / 6;
    houry = CY + (ring_y[hour_idx] * 3) / 6;

    draw_line(canvas, CX, CY, hourx, houry, 'H');
    draw_line(canvas, CX, CY, minx, miny, 'M');
    draw_line(canvas, CX, CY, secx, secy, 'S');
    draw_point(canvas, CX, CY, '@');
}

static void render(const struct KernelApi* api, const struct RtcDateTime* show, int offset_sec) {
    char canvas[CH][CW];
    int y;
    char ts[20];

    draw_clock_face(canvas, show);
    api->clear();
    api->print("CLOCK.BIN  LEFT/RIGHT: -/+1 min  UP/DOWN: -/+1 hour  S: set RTC  R: reset  Q: quit\n\n");

    for (y = 0; y < CH; y++) {
        int x;
        for (x = 0; x < CW; x++) {
            api->put_char(canvas[y][x]);
        }
        api->put_char('\n');
    }

    fmt_time(show, ts);
    api->print("\n");
    api->print(ts);
    api->print("  offset=");
    if (offset_sec < 0) {
        api->print("-");
        offset_sec = -offset_sec;
    }
    {
        unsigned int m = (unsigned int)(offset_sec / 60);
        char d[24];
        int i = 0;
        if (m == 0) {
            api->print("0");
        } else {
            while (m > 0 && i < 20) {
                d[i++] = (char)('0' + (m % 10U));
                m /= 10U;
            }
            while (i > 0) {
                api->put_char(d[--i]);
            }
        }
    }
    api->print(" min\n");
}

void app_main(const struct KernelApi* api) {
    struct RtcDateTime now;
    struct RtcDateTime show;
    u32 base_now;
    int offset = 0;
    int running = 1;
    volatile unsigned int tick;

    if (!api->rtc_get_time || api->rtc_get_time(&now) != 0) {
        api->clear();
        api->print("RTC read failed.\n");
        return;
    }

    while (running) {
        char c = 0;

        if (api->rtc_get_time(&now) != 0) {
            break;
        }
        int base_signed;
        base_now = to_epoch_2000(&now);
        base_signed = (int)base_now + offset;
        if (base_signed < 0) {
            base_signed = 0;
        }
        from_epoch_2000((u32)base_signed, &show);
        render(api, &show, offset);

        for (tick = 0; tick < 400000; tick++) {
            if (api->read_char_nonblock) {
                c = api->read_char_nonblock();
            }
            if (c != 0) {
                break;
            }
        }

        if (c == 'q' || c == 'Q') {
            running = 0;
        } else if (c == KEY_LEFT) {
            offset -= 60;
        } else if (c == KEY_RIGHT) {
            offset += 60;
        } else if (c == KEY_UP) {
            offset -= 3600;
        } else if (c == KEY_DOWN) {
            offset += 3600;
        } else if (c == 'r' || c == 'R') {
            offset = 0;
        } else if (c == 's' || c == 'S') {
            if (api->rtc_set_time) {
                (void)api->rtc_set_time(&show);
                offset = 0;
            }
        }
    }
}
