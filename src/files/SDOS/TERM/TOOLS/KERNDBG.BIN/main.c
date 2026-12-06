#include "user_api.h"

#define REPORT_CAP 60000U
#define PATH_CAP 128U

static char g_report[REPORT_CAP];
static char g_output_path[PATH_CAP];
static usize g_report_len;
static int g_report_truncated;

static int is_space(char c) {
    return c == ' ' || c == '\t';
}

static void report_char(char c) {
    if (g_report_len + 64U >= REPORT_CAP) {
        g_report_truncated = 1;
        return;
    }
    g_report[g_report_len++] = c;
    g_report[g_report_len] = 0;
}

static void report_text(const char* text) {
    while (text && *text) {
        report_char(*text++);
    }
}

static void report_uint(u32 value) {
    char digits[16];
    usize count = 0;

    if (value == 0U) {
        report_char('0');
        return;
    }
    while (value > 0U && count < sizeof(digits)) {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    while (count > 0U) {
        report_char(digits[--count]);
    }
}

static void report_int(int value) {
    if (value < 0) {
        report_char('-');
        report_uint((u32)(-value));
    } else {
        report_uint((u32)value);
    }
}

static void report_hex32(u32 value) {
    static const char hex[] = "0123456789ABCDEF";
    int shift;

    report_text("0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        report_char(hex[(value >> (u32)shift) & 0x0FU]);
    }
}

static void report_hex8(u8 value) {
    static const char hex[] = "0123456789ABCDEF";
    report_char(hex[(value >> 4) & 0x0FU]);
    report_char(hex[value & 0x0FU]);
}

static void report_bool(int value) {
    report_text(value ? "yes" : "no");
}

static void report_api(const char* name, int present) {
    report_text("  ");
    report_text(name);
    report_text(" = ");
    report_bool(present);
    report_char('\n');
}

static void copy_token(char* output, usize capacity, const char* start, usize length) {
    usize i;

    if (length + 1U > capacity) {
        length = capacity - 1U;
    }
    for (i = 0; i < length; i++) {
        output[i] = start[i];
    }
    output[length] = 0;
}

static int parse_output_path(const char* command_line) {
    const char* p = command_line;
    const char* path;
    usize length = 0;

    while (p && is_space(*p)) {
        p++;
    }
    if (!p || *p == 0) {
        return 0;
    }
    if (p[0] != '-' || (p[1] != 'o' && p[1] != 'O')) {
        return -1;
    }
    p += 2;
    while (is_space(*p)) {
        p++;
    }
    if (*p == 0) {
        return -1;
    }
    path = p;
    while (p[length] && !is_space(p[length])) {
        length++;
    }
    p += length;
    while (is_space(*p)) {
        p++;
    }
    if (*p != 0 || length == 0U || length + 1U > PATH_CAP) {
        return -1;
    }
    copy_token(g_output_path, sizeof(g_output_path), path, length);
    return 1;
}

static void report_file(const struct KernelApi* api, const char* path, int directory) {
    report_text("  ");
    report_text(path);
    report_text(" = ");
    if (directory) {
        if (!api->fs_is_dir) {
            report_text("API unavailable\n");
        } else {
            report_text(api->fs_is_dir(path) ? "directory\n" : "missing\n");
        }
    } else if (!api->fs_is_file) {
        report_text("API unavailable\n");
    } else {
        report_text(api->fs_is_file(path) ? "file\n" : "missing\n");
    }
}

static void report_library(const struct KernelApi* api, const char* path,
                           const char* const* exports, usize export_count) {
    int handle;
    usize i;

    report_text("  ");
    report_text(path);
    report_text("\n");
    if (!api->lib_open || !api->lib_get_export || !api->lib_close) {
        report_text("    library API unavailable\n");
        return;
    }
    handle = api->lib_open(path);
    report_text("    handle = ");
    report_int(handle);
    report_char('\n');
    if (handle <= 0) {
        report_text("    OPEN FAILED\n");
        return;
    }
    for (i = 0; i < export_count; i++) {
        void* address = api->lib_get_export(handle, exports[i]);
        report_text("    ");
        report_text(exports[i]);
        report_text(" = ");
        if (address) {
            report_text("FOUND at ");
            report_hex32((u32)(unsigned long)address);
            report_char('\n');
        } else {
            report_text("MISSING\n");
        }
    }
    report_text("    close = ");
    report_int(api->lib_close(handle));
    report_char('\n');
}

static void report_network(const struct KernelApi* api) {
    struct NetInfo info;
    struct NetDebugInfo debug;
    usize i;

    report_text("NETWORK\n");
    if (!api->net_get_info) {
        report_text("  net_get_info API unavailable\n");
        return;
    }
    if (api->net_get_info(&info) != 0) {
        report_text("  net_get_info failed\n");
        return;
    }
    report_text("  available = ");
    report_bool(info.available);
    report_text("\n  MAC = ");
    for (i = 0; i < 6U; i++) {
        if (i > 0U) {
            report_char(':');
        }
        report_hex8(info.mac[i]);
    }
    report_text("\n  RX packets = ");
    report_uint(info.rx_packets);
    report_text("\n  TX packets = ");
    report_uint(info.tx_packets);
    report_char('\n');

    if (!api->net_get_debug) {
        report_text("  net_get_debug API unavailable\n");
        return;
    }
    if (api->net_get_debug(&debug) != 0) {
        report_text("  net_get_debug failed\n");
        return;
    }
    report_text("  I/O base = ");
    report_hex32(debug.io_base);
    report_text("\n  CR = ");
    report_hex32(debug.cr);
    report_text("\n  ISR = ");
    report_hex32(debug.isr);
    report_text("\n  CAPR = ");
    report_hex32(debug.capr);
    report_text("\n  RX offset = ");
    report_hex32(debug.rx_offset);
    report_text("\n  Last RX status = ");
    report_hex32(debug.last_rx_status);
    report_text("\n  Last RX length = ");
    report_uint(debug.last_rx_length);
    report_text("\n  RX errors = ");
    report_uint(debug.rx_errors);
    report_text("\n  RX overflows = ");
    report_uint(debug.rx_overflows);
    report_text("\n\n");
}

static void report_video_and_input(const struct KernelApi* api) {
    struct VideoInfo video;
    struct MouseState mouse;
    usize count;
    usize i;

    report_text("VIDEO AND INPUT\n");
    if (api->video_get_info && api->video_get_info(&video) == 0) {
        report_text("  mode = ");
        report_int(video.mode);
        report_text("\n  size = ");
        report_int(video.width);
        report_char('x');
        report_int(video.height);
        report_text("\n  bpp = ");
        report_int(video.bpp);
        report_text("\n  backend = ");
        report_int(video.backend);
        report_char('\n');
    } else {
        report_text("  video_get_info unavailable or failed\n");
    }
    if (api->mouse_get_state && api->mouse_get_state(&mouse) == 0) {
        report_text("  mouse = x:");
        report_int(mouse.x);
        report_text(" y:");
        report_int(mouse.y);
        report_text(" dx:");
        report_int(mouse.dx);
        report_text(" dy:");
        report_int(mouse.dy);
        report_text(" buttons:");
        report_hex32(mouse.buttons);
        report_char('\n');
    } else {
        report_text("  mouse unavailable or failed\n");
    }

    if (!api->gpu_refresh || !api->gpu_get_count || !api->gpu_get_info) {
        report_text("  GPU APIs unavailable\n\n");
        return;
    }
    api->gpu_refresh();
    count = api->gpu_get_count();
    report_text("  GPU driver count = ");
    report_uint((u32)count);
    report_char('\n');
    for (i = 0; i < count; i++) {
        struct GpuInfo gpu;
        if (api->gpu_get_info(i, &gpu) != 0) {
            continue;
        }
        report_text("    ");
        report_uint((u32)i);
        report_text(": ");
        report_text(gpu.name);
        report_text(" active=");
        report_bool(gpu.active);
        report_text(" available=");
        report_bool(gpu.available);
        report_text(" builtin=");
        report_bool(gpu.is_builtin);
        report_text(" path=");
        report_text(gpu.driver_path);
        report_char('\n');
    }
    report_char('\n');

    if (!api->display_refresh || !api->display_get_count ||
        !api->display_get_info) {
        report_text("  Display-adapter APIs unavailable\n\n");
        return;
    }
    api->display_refresh();
    count = api->display_get_count();
    report_text("  Display-adapter driver count = ");
    report_uint((u32)count);
    report_char('\n');
    for (i = 0; i < count; i++) {
        struct DisplayAdapterInfo display;
        if (api->display_get_info(i, &display) != 0) {
            continue;
        }
        report_text("    ");
        report_uint((u32)i);
        report_text(": ");
        report_text(display.name);
        report_text(" active=");
        report_bool(display.active);
        report_text(" available=");
        report_bool(display.available);
        report_text(" builtin=");
        report_bool(display.is_builtin);
        report_text(" path=");
        report_text(display.driver_path);
        report_char('\n');
    }
    report_char('\n');
}

static void report_mounts(const struct KernelApi* api) {
    usize count;
    usize i;

    report_text("MOUNTS\n");
    if (!api->fs_get_mount_count || !api->fs_get_mount_info) {
        report_text("  mount APIs unavailable\n\n");
        return;
    }
    count = api->fs_get_mount_count();
    report_text("  count = ");
    report_uint((u32)count);
    report_char('\n');
    for (i = 0; i < count; i++) {
        struct FsMountInfo mount;
        if (!api->fs_get_mount_info(i, &mount)) {
            report_text("  mount info failed for index ");
            report_uint((u32)i);
            report_char('\n');
            continue;
        }
        report_text("  ");
        report_text(mount.mount_path);
        report_text(" disk=");
        report_text(mount.disk_name);
        report_text(" disk-id=");
        report_uint(mount.disk_id);
        report_text(" uuid=");
        report_text(mount.part_uuid);
        report_text(" volume=");
        report_hex32(mount.volume_id);
        report_text(" lba=");
        report_hex32(mount.partition_start_lba);
        report_char('\n');
    }
    report_char('\n');
}

static void report_rtc(const struct KernelApi* api) {
    struct RtcDateTime rtc;

    report_text("RTC\n  ");
    if (!api->rtc_get_time || api->rtc_get_time(&rtc) != 0) {
        report_text("rtc_get_time unavailable or failed\n\n");
        return;
    }
    report_uint(2000U + rtc.year);
    report_char('/');
    report_uint(rtc.month);
    report_char('/');
    report_uint(rtc.day);
    report_char(' ');
    report_uint(rtc.hour);
    report_char(':');
    report_uint(rtc.minute);
    report_char(':');
    report_uint(rtc.second);
    report_text("\n\n");
}

static const char* process_state_name(int state) {
    if (state == PROC_STATE_READY) {
        return "READY";
    }
    if (state == PROC_STATE_RUNNING) {
        return "RUNNING";
    }
    if (state == PROC_STATE_EXITED) {
        return "EXITED";
    }
    return "UNKNOWN";
}

static void report_processes(const struct KernelApi* api) {
    usize index = 0;

    report_text("PROCESSES\n");
    if (!api->proc_list) {
        report_text("  proc_list API unavailable\n\n");
        return;
    }
    while (1) {
        struct ProcessInfo process;
        if (!api->proc_list(index, &process)) {
            break;
        }
        report_text("  PID=");
        report_int(process.pid);
        report_text(" PPID=");
        report_int(process.ppid);
        report_text(" STATE=");
        report_text(process_state_name(process.state));
        report_text(" BG=");
        report_bool(process.is_background);
        report_text(" EXIT=");
        report_int(process.exit_code);
        report_text(" PATH=");
        report_text(process.path);
        report_text(" ARGS=");
        report_text(process.args);
        report_char('\n');
        index++;
    }
    if (index == 0U) {
        report_text("  none\n");
    }
    report_char('\n');
}

static void report_api_presence(const struct KernelApi* api) {
    report_text("API PRESENCE\n");
    report_api("print", api->print != 0);
    report_api("clear", api->clear != 0);
    report_api("put_char", api->put_char != 0);
    report_api("read_char", api->read_char != 0);
    report_api("read_char_nonblock", api->read_char_nonblock != 0);
    report_api("set_color", api->set_color != 0);
    report_api("get_color", api->get_color != 0);
    report_api("power_shutdown", api->power_shutdown != 0);
    report_api("power_reboot", api->power_reboot != 0);
    report_api("power_suspend", api->power_suspend != 0);
    report_api("power_hibernate", api->power_hibernate != 0);
    report_api("fs_read_file", api->fs_read_file != 0);
    report_api("fs_write_file", api->fs_write_file != 0);
    report_api("fs_append_file", api->fs_append_file != 0);
    report_api("fs_delete_file", api->fs_delete_file != 0);
    report_api("fs_mkdir", api->fs_mkdir != 0);
    report_api("fs_rmdir", api->fs_rmdir != 0);
    report_api("fs_rename", api->fs_rename != 0);
    report_api("fs_is_dir", api->fs_is_dir != 0);
    report_api("fs_is_file", api->fs_is_file != 0);
    report_api("fs_get_mount_count", api->fs_get_mount_count != 0);
    report_api("fs_get_mount_info", api->fs_get_mount_info != 0);
    report_api("fs_list_dir", api->fs_list_dir != 0);
    report_api("run_bin", api->run_bin != 0);
    report_api("run_bin_with_args", api->run_bin_with_args != 0);
    report_api("get_command_line", api->get_command_line != 0);
    report_api("proc_spawn", api->proc_spawn != 0);
    report_api("proc_kill", api->proc_kill != 0);
    report_api("proc_list", api->proc_list != 0);
    report_api("proc_getpid", api->proc_getpid != 0);
    report_api("lib_open", api->lib_open != 0);
    report_api("lib_get_export", api->lib_get_export != 0);
    report_api("lib_close", api->lib_close != 0);
    report_api("rtc_get_time", api->rtc_get_time != 0);
    report_api("rtc_set_time", api->rtc_set_time != 0);
    report_api("net_get_info", api->net_get_info != 0);
    report_api("net_send_test", api->net_send_test != 0);
    report_api("net_poll", api->net_poll != 0);
    report_api("net_resolve_host", api->net_resolve_host != 0);
    report_api("net_ping_host", api->net_ping_host != 0);
    report_api("net_get_debug", api->net_get_debug != 0);
    report_api("video_set_mode", api->video_set_mode != 0);
    report_api("video_set_mode_ex", api->video_set_mode_ex != 0);
    report_api("video_get_info", api->video_get_info != 0);
    report_api("video_clear", api->video_clear != 0);
    report_api("video_put_pixel", api->video_put_pixel != 0);
    report_api("video_fill_rect", api->video_fill_rect != 0);
    report_api("video_draw_text", api->video_draw_text != 0);
    report_api("video_set_palette_rgb", api->video_set_palette_rgb != 0);
    report_api("video_blit_320x200", api->video_blit_320x200 != 0);
    report_api("mouse_get_state", api->mouse_get_state != 0);
    report_api("mouse_set_bounds", api->mouse_set_bounds != 0);
    report_api("gpu_refresh", api->gpu_refresh != 0);
    report_api("gpu_get_count", api->gpu_get_count != 0);
    report_api("gpu_get_info", api->gpu_get_info != 0);
    report_api("gpu_set_active", api->gpu_set_active != 0);
    report_api("net_http_get", api->net_http_get != 0);
    report_api("term_exec_capture", api->term_exec_capture != 0);
    report_api("net_tcp_connect", api->net_tcp_connect != 0);
    report_api("net_tcp_send", api->net_tcp_send != 0);
    report_api("net_tcp_recv", api->net_tcp_recv != 0);
    report_api("net_tcp_close", api->net_tcp_close != 0);
    report_api("video_blit_rect", api->video_blit_rect != 0);
    report_api("video_blit_frame", api->video_blit_frame != 0);
    report_api("display_refresh", api->display_refresh != 0);
    report_api("display_get_count", api->display_get_count != 0);
    report_api("display_get_info", api->display_get_info != 0);
    report_api("display_set_active", api->display_set_active != 0);
}

static void generate_report(const struct KernelApi* api) {
    static const char* http_exports[] = {
        "http_get", "http_get_ex", "http_request", "http_request_alloc",
        "http_request_body_alloc", "http_request_ex_alloc",
        "http_response_free"
    };
    static const char* bearssl_exports[] = {
        "bearssl_api", "bearssl_https_get", "bearssl_https_get_alloc",
        "bearssl_https_request", "bearssl_https_ex"
    };
    static const char* image_exports[] = {
        "image_api", "image_probe", "image_decode", "image_destroy"
    };
    static const char* mp4_exports[] = {
        "media_api", "mp4_probe", "mp4_get_video_info"
    };
    static const char* h264_exports[] = {
        "media_api", "h264_probe", "h264_read_sps"
    };

    g_report_len = 0;
    g_report_truncated = 0;
    g_report[0] = 0;

    report_text("KERNEL DEBUG\n");
    report_text("Current PID = ");
    if (api->proc_getpid) {
        report_int(api->proc_getpid());
    } else {
        report_text("unavailable");
    }
    report_text("\n\nFILESYSTEM\n");
    report_file(api, "/SDOS/LIBS/NET/HTTP.LIB", 0);
    report_file(api, "/SDOS/LIBS/BEARSSL.LIB", 0);
    report_file(api, "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB", 0);
    report_file(api, "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB", 0);
    report_file(api, "/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB", 0);
    report_file(api, "/SDOS/LIBS/MEDIA/VIDEO/CODEC/H264.LIB", 0);
    report_file(api, "/SDOS/CONFIG/CA", 1);
    report_file(api, "/SDOS/CONFIG/CA/TLS", 1);
    report_file(api, "/SDOS/CONFIG/CA/TLS/BUNDLE.BIN", 0);
    report_file(api, "/SDOS/CONFIG/CA/ISRGROOTX1.DER", 0);
    report_file(api, "/SDOS/CONFIG/CA/ISRGROOTX2.DER", 0);
    report_file(api, "/SDOS/CONFIG/CA/GTSR1.DER", 0);
    report_file(api, "/SDOS/CONFIG/CA/GLSIGN.DER", 0);

    report_text("\nLIBRARY LOADER\n");
    report_library(api, "/SDOS/LIBS/NET/HTTP.LIB", http_exports,
                   sizeof(http_exports) / sizeof(http_exports[0]));
    report_library(api, "/SDOS/LIBS/BEARSSL.LIB", bearssl_exports,
                   sizeof(bearssl_exports) / sizeof(bearssl_exports[0]));
    report_library(api, "/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB", image_exports,
                   sizeof(image_exports) / sizeof(image_exports[0]));
    report_library(api, "/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB", image_exports,
                   sizeof(image_exports) / sizeof(image_exports[0]));
    report_library(api, "/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB", mp4_exports,
                   sizeof(mp4_exports) / sizeof(mp4_exports[0]));
    report_library(api, "/SDOS/LIBS/MEDIA/VIDEO/CODEC/H264.LIB", h264_exports,
                   sizeof(h264_exports) / sizeof(h264_exports[0]));
    report_char('\n');

    report_network(api);
    report_video_and_input(api);
    report_mounts(api);
    report_rtc(api);
    report_processes(api);
    report_api_presence(api);

    if (g_report_truncated) {
        static const char marker[] = "\n[ KERNELDBG OUTPUT TRUNCATED ]\n";
        usize i = 0;
        while (marker[i] && g_report_len + 1U < REPORT_CAP) {
            g_report[g_report_len++] = marker[i++];
        }
        g_report[g_report_len] = 0;
    }
}

void app_main(const struct KernelApi* api) {
    const char* command_line = "";
    int output_mode;

    if (!api || !api->print) {
        return;
    }
    if (api->get_command_line) {
        command_line = api->get_command_line();
    }
    output_mode = parse_output_path(command_line);
    if (output_mode < 0) {
        api->print("Usage: KERNELDBG [-o /path/to/report.txt]\n");
        return;
    }

    generate_report(api);
    if (output_mode == 0) {
        api->print(g_report);
        return;
    }
    if (!api->fs_write_file ||
        api->fs_write_file(g_output_path, g_report, g_report_len) != 0) {
        api->print("KERNELDBG: report write failed.\n");
        return;
    }
    api->print("KERNELDBG: wrote the complete report to ");
    api->print(g_output_path);
    api->print(" (bytes: ");
    {
        char digits[16];
        usize count = 0;
        u32 value = (u32)g_report_len;
        if (value == 0U) {
            api->print("0");
        } else {
            while (value > 0U && count < sizeof(digits)) {
                digits[count++] = (char)('0' + (value % 10U));
                value /= 10U;
            }
            while (count > 0U) {
                char one[2];
                one[0] = digits[--count];
                one[1] = 0;
                api->print(one);
            }
        }
    }
    api->print(").\n");
}
