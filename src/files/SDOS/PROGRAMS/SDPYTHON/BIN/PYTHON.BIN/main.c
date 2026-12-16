#include "user_api.h"
#include "python.h"
#include "console.h"
#include "serial.h"
static unsigned length(const char* s) { unsigned n = 0; while (s && s[n]) n++; return n; }
static int equal(const char* a, const char* b) {
    unsigned i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i];
}
static void* allocate(void* context, unsigned n) { return ((struct Console*)context)->api->mem_alloc(n); }
static void release(void* context, void* p) { ((struct Console*)context)->api->mem_free(p); }
static void write_output(void* context, const char* data, unsigned size) {
    if (py_gui_output(context, data, size)) return;
    const struct KernelApi* api = ((struct Console*)context)->api;
    /* Batch normal text through print, preserving embedded NULs with put_char. */
    while (size) {
        char part[128]; unsigned n = 0;
        while (n < size && n < sizeof(part) - 1 && data[n]) { part[n] = data[n]; n++; }
        part[n] = 0;
        if (n) api->print(part);
        else { api->put_char(*data); n = 1; }
        data += n; size -= n;
    }
}
static int interrupted(void* context) {
    struct Console* c = context;
    if (c->key_capture) return 0;
    if (!c->api->read_char_nonblock) return 0;
    unsigned char ch = (unsigned char)c->api->read_char_nonblock();
    if (ch == 27) return 1;
    if (ch && c->count < sizeof(c->queued)) c->queued[(c->head + c->count++) % sizeof(c->queued)] = (char)ch;
    return 0;
}
static int read_line(void* context, char* data, unsigned capacity) {
    struct Console* c = context; unsigned used = 0;
    if (!c->api->read_char) return -1;
    for (;;) {
        unsigned char ch;
        if (c->count) { ch = (unsigned char)c->queued[c->head]; c->head = (c->head + 1) % sizeof(c->queued); c->count--; }
        else ch = (unsigned char)c->api->read_char();
        if (ch == 27) { c->api->print("\n"); return -2; }
        if (ch == '\n' || ch == '\r') { c->api->print("\n"); data[used] = 0; return (int)used; }
        if (ch == 8 || ch == 127) { if (used) { used--; c->api->put_char('\b'); } continue; }
        if (ch >= 32 && ch < 127 && used + 1 < capacity) { data[used++] = (char)ch; c->api->put_char((char)ch); }
    }
}
static int read_module(void* context, const char* path, char* data, unsigned capacity, unsigned* out) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    usize size = 0;
    if (!api->fs_get_file_size || !api->fs_read_area || api->fs_get_file_size(path, &size)) return -1;
    *out = size; if (!data) return 0;
    if (size > capacity) return -2;
    usize offset = 0;
    while (offset < size) {
        usize amount = size - offset, n = 0; if (amount > 16384) amount = 16384;
        if (api->fs_read_area(path, offset, data + offset, amount, &n) || !n || n > amount) return -1;
        offset += n;
    }
    return 0;
}
static int list_directory(void* context, const char* path, unsigned index, char* name, unsigned capacity) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    struct FsDirEntry entry;
    if (!api->fs_list_dir) return -1;
    if (!api->fs_list_dir(path, index, &entry)) return 1;
    unsigned n = length(entry.name); if (n >= capacity) return -1;
    for (unsigned i = 0; i <= n; i++) name[i] = entry.name[i];
    return 0;
}
static int os_service(void* context, int op, const char* path, const char* second) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    if (op == 1 && api->fs_mkdir) return api->fs_mkdir(path);
    if (op == 2 && api->fs_rmdir) return api->fs_rmdir(path);
    if (op == 3 && api->fs_delete_file) return api->fs_delete_file(path);
    if (op == 4 && api->fs_rename) return api->fs_rename(path, second);
    if (op == 5 && api->fs_is_dir) return api->fs_is_dir(path);
    if (op == 6 && api->fs_is_file) return api->fs_is_file(path);
    if (op == 7 && api->proc_getpid) return api->proc_getpid();
    return -1;
}
static unsigned clock_seconds(void* context) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    struct RtcDateTime t;
    if (!api->rtc_get_time || api->rtc_get_time(&t)) return 0;
    static const unsigned months[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned year = 2000U + t.year, days = 10957;
    if (!t.month || t.month > 12 || !t.day || t.day > 31) return 0;
    for (unsigned y = 2000; y < year; y++) days += 365 + (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
    for (unsigned m = 1; m < t.month; m++) days += months[m-1] + (m == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    return ((days + t.day - 1) * 24 + t.hour) * 3600 + t.minute * 60 + t.second;
}
static void service_poll(void* context) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    if (api->net_poll) api->net_poll();
}
static int library_open(void* context, const char* path) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    return api->lib_open ? api->lib_open(path) : -1;
}
static void* library_export(void* context, int handle, const char* name) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    return api->lib_get_export ? api->lib_get_export(handle, name) : 0;
}
static void library_close(void* context, int handle) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    if (api->lib_close) api->lib_close(handle);
}
static int tcp_service(void* context, int op, const char* host, unsigned port, void* data, unsigned capacity, unsigned* out, unsigned timeout) {
    const struct KernelApi* api = ((struct Console*)context)->api; *out = 0;
    if (op == 0 && api->net_tcp_connect) return api->net_tcp_connect(host, (u16)port, timeout);
    if (op == 1 && api->net_tcp_send) { int rc = api->net_tcp_send(data, capacity); if (!rc) *out = capacity; return rc; }
    if (op == 2 && api->net_tcp_recv) {
        usize received = 0;
        int rc = api->net_tcp_recv(data, capacity, &received, timeout);
        if (received > capacity) return -1;
        *out = (unsigned)received;
        return rc;
    }
    if (op == 3 && api->net_tcp_close) return api->net_tcp_close();
    if (op == 4 && api->net_resolve_host && capacity >= 16) {
        u8 ip[4]; int rc = api->net_resolve_host(host, ip); if (rc) return rc;
        char* text = data; unsigned at = 0;
        for (unsigned i = 0; i < 4; i++) {
            unsigned n = ip[i]; if (i) text[at++] = '.';
            if (n >= 100) text[at++] = (char)('0' + n / 100);
            if (n >= 10) text[at++] = (char)('0' + (n / 10) % 10);
            text[at++] = (char)('0' + n % 10);
        }
        text[at] = 0; *out = at; return 0;
    }
    return -1;
}
/* USB serial through SERIAL.LIB, bound on first use. */
static struct SdosSerial g_serial;
static int g_serial_state;   /* 0 not tried, 1 bound, -1 unavailable */
static int serial_ready(const struct KernelApi* api) {
    if (!g_serial_state) g_serial_state = sdos_serial_bind(api, &g_serial) ? -1 : 1;
    return g_serial_state > 0;
}
static int serial_service(void* context, int op, int handle, unsigned a, unsigned b, void* data, unsigned size) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    if (!serial_ready(api)) return SERIAL_ERROR_UNSUPPORTED;
    if (op == PY_SERIAL_LIST) {
        struct SerialPortInfo info[32]; struct PySerialPort* out = data;
        int n = g_serial.list(info, size < 32 ? (int)size : 32);
        for (int i = 0; i < n; i++) {
            out[i].host = info[i].host; out[i].port = info[i].port;
            out[i].vendor = info[i].vendor; out[i].product = info[i].product;
            out[i].speed = info[i].speed; out[i].serial = info[i].chip != SERIAL_CHIP_NONE;
            unsigned j = 0;
            for (; j + 1 < sizeof(out[i].chip) && info[i].name[j]; j++) out[i].chip[j] = info[i].name[j];
            out[i].chip[j] = 0;
        }
        return n;
    }
    if (op == PY_SERIAL_OPEN) return g_serial.open(a, b, size);
    if (op == PY_SERIAL_WRITE) return g_serial.write(handle, data, size);
    if (op == PY_SERIAL_READ) return g_serial.read(handle, data, size, a);
    if (op == PY_SERIAL_BAUD) return g_serial.set_baud(handle, a);
    if (op == PY_SERIAL_CLOSE) return g_serial.close(handle);
    return SERIAL_ERROR_ARGUMENT;
}
static const char* serial_error_text(void* context, int error) {
    const struct KernelApi* api = ((struct Console*)context)->api;
    if (!serial_ready(api)) return "USB serial is unavailable (cannot load /SDOS/LIBS/USB/SERIAL.LIB)";
    return g_serial.error_text(error);
}
static const struct PyServices os_services = {
    read_module, list_directory, os_service, clock_seconds, service_poll,
    library_open, library_export, library_close, tcp_service, &py_sdos_gui,
    serial_service, serial_error_text
};
static void help(const struct KernelApi* api) {
    api->print("SDPython 0.5 - classes, Tk-style GUI and pygame subset\n");
    api->print("PYTHON /path/script.py\nPYTHON -c print(1 + 2)\n");
    api->print("Example: PYTHON /SDOS/EXAMPLES/PYTHON/HELLO.PY\n");
    api->print("Integers, 64-bit floats, strings, lists, if/while/for, def, print/input.\n");
    api->print("Imports: script directory, /SDOS/PROGRAMS/SDPYTHON/MODULES.\n");
    api->print("Dicts, tuples, bytes, slices, exceptions. Escape stops execution.\n");
    api->print("GUI example: PYTHON /SDOS/EXAMPLES/PYTHON/TKDEMO.PY\n");
}
void app_main(const struct KernelApi* api) {
    if (!api || !api->print) return;
    if (!api->get_command_line || !api->mem_alloc || !api->mem_free || !api->put_char) {
        api->print("PYTHON: required kernel APIs unavailable.\n"); return;
    }
    const char* args = api->get_command_line();
    if (!args) args = "";
    while (*args == ' ' || *args == '\t') args++;
    if (!*args || equal(args, "--help") || equal(args, "-h") || equal(args, "?")) { help(api); return; }
    if (equal(args, "--version")) { api->print("SDPython 0.5 (from-scratch subset, not CPython)\n"); return; }
    if (equal(args, "-c")) { api->print("PYTHON: -c requires Python source code.\n"); return; }
    struct Console console = {0}; console.api = api;
    struct PyHost host = {&console, allocate, release, write_output, read_line, interrupted, &os_services};
    if (args[0] == '-' && args[1] == 'c' && (args[2] == ' ' || args[2] == '\t')) {
        args += 3; while (*args == ' ' || *args == '\t') args++;
        unsigned size = length(args);
        while (size && (args[size - 1] == ' ' || args[size - 1] == '\t')) size--;
        if (size >= 2 && (args[0] == '\'' || args[0] == '"') && args[size - 1] == args[0]) { args++; size -= 2; }
        py_run(&host, args, size, "<command>"); return;
    }
    char path[512]; unsigned size = 0;
    char quote = (*args == '\'' || *args == '"') ? *args++ : 0;
    if (*args != '/') path[size++] = '/';
    while (*args && (quote ? *args != quote : *args != ' ' && *args != '\t')) {
        if (size + 1 >= sizeof(path)) { api->print("PYTHON: path is too long.\n"); return; }
        path[size++] = *args++;
    }
    path[size] = 0;
    if (quote) {
        if (*args != quote) { api->print("PYTHON: missing closing quote.\n"); return; }
        args++;
    }
    while (*args == ' ' || *args == '\t') args++;
    if (*args) { api->print("PYTHON: script arguments are not implemented yet.\n"); return; }
    if (!api->fs_get_file_size || !api->fs_read_area) { api->print("PYTHON: file APIs unavailable.\n"); return; }
    usize file_size = 0;
    if (api->fs_get_file_size(path, &file_size) != 0) { api->print("PYTHON: cannot find script: "); api->print(path); api->print("\n"); return; }
    if (file_size > PY_SOURCE_MAX) { api->print("PYTHON: script exceeds the 64 KiB source limit.\n"); return; }
    char* source = api->mem_alloc(file_size + 1);
    if (!source) { api->print("PYTHON: not enough memory to read script.\n"); return; }
    usize offset = 0;
    while (offset < file_size) {
        usize amount = file_size - offset, read = 0;
        if (amount > 16384U) amount = 16384U;
        if (api->fs_read_area(path, offset, source + offset, amount, &read) != 0 || !read || read > amount) {
            api->print("PYTHON: script read failed.\n"); api->mem_free(source); return;
        }
        offset += read;
    }
    source[file_size] = 0;
    py_run(&host, source, file_size, path);
    api->mem_free(source);
}
