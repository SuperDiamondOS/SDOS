/* SDOS host layer for the SDC tools, linked into the SDCASM.BIN and
   SDCC.BIN wrappers. Paths go straight to the KernelApi, which resolves
   relative paths against the current folder and "~" to home. */
#include "sdc.h"
#include "user_api.h"

static const struct KernelApi* api;

void* sdc_alloc(sdc_size size) { return api->mem_alloc(size ? size : 1); }
void sdc_free(void* pointer) { if (pointer) api->mem_free(pointer); }
const char* sdc_host_bin_ext(void) { return ".BIN"; }
void sdc_out(const char* text) { api->print(text); }
void sdc_err(const char* text) { api->print(text); }

int sdc_read_file(const char* path, char** data, sdc_size* size) {
    usize n = 0;
    if (!api->fs_is_file(path) || api->fs_get_file_size(path, &n)) return -1;
    char* buffer = sdc_alloc(n + 1);
    if (!buffer) return -1;
    usize got = 0;
    if (api->fs_read_file(path, buffer, n, &got)) { sdc_free(buffer); return -1; }
    buffer[got] = 0;
    *data = buffer; *size = got;
    return 0;
}
int sdc_write_file(const char* path, const void* data, sdc_size size) {
    return api->fs_write_file(path, data, size) ? -1 : 0;
}

/* Splits the command line ("..." groups words) and runs a tool. */
int sdc_sdos_run(const struct KernelApi* kernel, int (*tool)(int, char**), char* name) {
    static char line[1024];
    static char* argv[64];
    api = kernel;
    const char* source = api->get_command_line ? api->get_command_line() : "";
    sdc_size n = 0;
    while (source && source[n] && n + 1 < sizeof(line)) { line[n] = source[n]; n++; }
    line[n] = 0;
    int argc = 0;
    argv[argc++] = name;
    char* p = line;
    while (*p && argc < 63) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (*p == '"') { p++; argv[argc++] = p; while (*p && *p != '"') p++; }
        else { argv[argc++] = p; while (*p && *p != ' ') p++; }
        if (*p) *p++ = 0;
    }
    argv[argc] = 0;
    return tool(argc, argv);
}

/* GCC may emit calls to these even in freestanding code. */
void* memcpy(void* dst, const void* src, unsigned long n) { sdc_copy(dst, src, n); return dst; }
void* memmove(void* dst, const void* src, unsigned long n) { sdc_copy(dst, src, n); return dst; }
void* memset(void* dst, int v, unsigned long n) { sdc_fill(dst, v, n); return dst; }
int memcmp(const void* a, const void* b, unsigned long n) {
    const unsigned char* x = a; const unsigned char* y = b;
    for (unsigned long i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
