#include "gpudisp.h"

#define MAX_PROVIDERS 16U
#define MAX_OUTPUTS 64U
#define MAX_FILES 256U
struct Provider {
    const struct GpuDisplayProvider *api;
    int handle, healthy;
    char name[256];
};
struct Output {
    unsigned int provider, local_key, index;
    struct GpuDisplayOutput info;
};
static struct GpuDisplayHost host;
static struct Provider providers[MAX_PROVIDERS];
static struct Output outputs[MAX_OUTPUTS];
static unsigned int provider_count, output_count;
static int initialized, discovered, discovery_status;

static void copy(char *d, const char *s, unsigned int capacity) {
    unsigned int i = 0;
    for (; i + 1 < capacity && s[i]; ++i) d[i] = s[i];
    d[i] = 0;
}
static unsigned int length(const char *s) {
    unsigned int n = 0;
    while (s[n]) ++n;
    return n;
}
static int equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static int library_name(const char *s) {
    unsigned int n = length(s);
    if (n < 5 || n > 255) return 0;
    for (unsigned int i = 0; i < n; ++i)
        if (s[i] == '/' || s[i] == '\\' || s[i] == ':') return 0;
    return s[n-4] == '.' && (s[n-3] | 32) == 'l' &&
        (s[n-2] | 32) == 'i' && (s[n-1] | 32) == 'b';
}
int gpudisp_init(const struct GpuDisplayHost *h) {
    if (!h || h->size < sizeof(*h) || !h->list_library || !h->open_library ||
        !h->get_export || !h->close_library) return GPUDISP_ERR_ARGUMENT;
    if (initialized) return GPUDISP_OK;
    host = *h;
    initialized = 1;
    return GPUDISP_OK;
}
static int discover(void) {
    for (unsigned int i = 0; i < MAX_FILES; ++i) {
        char name[256] = {0}, path[288] = "/SDOS/DRIVERS/GPU/";
        int rc = host.list_library(i, name, sizeof(name));
        if (rc <= 0) return rc < 0 ? GPUDISP_ERR_DEVICE : GPUDISP_OK;
        name[255] = 0;
        if (!library_name(name)) continue;
        unsigned int p;
        for (p = 0; p < provider_count; ++p)
            if (equal(name, providers[p].name)) break;
        if (p < provider_count) continue;
        if (provider_count == MAX_PROVIDERS) return GPUDISP_ERR_CAPACITY;
        copy(path + 18, name, sizeof(path) - 18);
        /* No code from rendering-only libraries is called. Valid connector
           providers remain pinned even when all their monitors are unplugged. */
        int handle = host.open_library(path);
        if (handle <= 0) continue;
        const struct GpuDisplayProvider *(*get)(void) =
            (const struct GpuDisplayProvider *(*)(void))host.get_export(handle, "gpu_ports_api");
        const struct GpuDisplayProvider *api = get ? get() : 0;
        if (!api || api->abi_version != GPUDISP_ABI_VERSION || api->size < sizeof(*api) ||
            !api->count || !api->info || !api->refresh || !api->present || !api->set_mode) {
            host.close_library(handle);
            continue;
        }
        int (*init)(const struct GpuDisplayHost *) =
            (int (*)(const struct GpuDisplayHost *))host.get_export(handle, "gpu_ports_init");
        if (init && init(&host)) { host.close_library(handle); continue; }
        providers[p].api = api;
        providers[p].handle = handle;
        copy(providers[p].name, name, sizeof(providers[p].name));
        ++provider_count;
    }
    return GPUDISP_ERR_CAPACITY;
}
static int refresh(void) {
    if (!initialized) return GPUDISP_ERR_DEVICE;
    if (!discovered) {
        discovery_status = discover();
        discovered = discovery_status != GPUDISP_ERR_DEVICE;
    }
    int status = discovery_status;
    for (unsigned int n = 0; n < output_count; ++n) outputs[n].info.connected = 0;
    for (unsigned int p = 0; p < provider_count; ++p) {
        struct Provider *d = &providers[p];
        int rc = d->api->refresh();
        d->healthy = rc == GPUDISP_OK || rc == GPUDISP_ERR_CAPACITY;
        if (!d->healthy) continue;
        unsigned int count = d->api->count();
        if (count > MAX_OUTPUTS) { count = MAX_OUTPUTS; status = GPUDISP_ERR_CAPACITY; }
        for (unsigned int i = 0; i < count; ++i) {
            struct GpuDisplayOutput info = {0};
            if (d->api->info(i, &info) || info.size != sizeof(info)) continue;
            unsigned int n;
            for (n = 0; n < output_count; ++n)
                if (outputs[n].provider == p && outputs[n].local_key == info.key) break;
            if (n == output_count) {
                if (output_count == MAX_OUTPUTS) { status = GPUDISP_ERR_CAPACITY; continue; }
                outputs[n].provider = p;
                outputs[n].local_key = info.key;
                ++output_count;
            }
            outputs[n].index = i;
            info.key = n + 1; /* Provider-local keys may collide across GPUs. */
            info.name[sizeof(info.name)-1] = 0;
            outputs[n].info = info;
        }
    }
    /* One absent/broken driver must not hide the remaining working displays. */
    return status == GPUDISP_ERR_CAPACITY ? status : GPUDISP_OK;
}
static unsigned int count(void) { return output_count; }
static int info(unsigned int index, struct GpuDisplayOutput *out) {
    if (index >= output_count || !out) return GPUDISP_ERR_ARGUMENT;
    *out = outputs[index].info;
    return GPUDISP_OK;
}
static int set_mode(unsigned int index, unsigned int w, unsigned int h, int enabled) {
    if (index >= output_count) return GPUDISP_ERR_ARGUMENT;
    struct Output *o = &outputs[index];
    struct Provider *p = &providers[o->provider];
    if (!p->healthy || (enabled && !o->info.connected)) return GPUDISP_ERR_DEVICE;
    int rc = p->api->set_mode(o->index, w, h, enabled);
    struct GpuDisplayOutput updated = {0};
    if (!p->api->info(o->index, &updated) && updated.size == sizeof(updated)) {
        updated.key = o->info.key;
        updated.name[sizeof(updated.name)-1] = 0;
        o->info = updated;
    }
    return rc;
}
static int check_mode(unsigned int index, unsigned int w, unsigned int h) {
    if (index >= output_count) return GPUDISP_ERR_ARGUMENT;
    struct Output *o = &outputs[index];
    const struct GpuDisplayProvider *p = providers[o->provider].api;
    return p->check_mode ? p->check_mode(o->index, w, h) : GPUDISP_ERR_MODE;
}
static int present(unsigned int index, const unsigned char *pixels, unsigned int stride,
                   int x, int y, int w, int h, const unsigned int *palette) {
    if (index >= output_count) return GPUDISP_ERR_ARGUMENT;
    struct Output *o = &outputs[index];
    if (!o->info.connected || !o->info.enabled) return GPUDISP_ERR_DISABLED;
    return providers[o->provider].api->present(o->index, pixels, stride, x, y, w, h, palette);
}
static const struct GpuDisplayProvider api = {
    GPUDISP_ABI_VERSION, sizeof(api), count, info, set_mode, present, refresh, check_mode
};
const struct GpuDisplayProvider *gpudisp_api(void) { return &api; }
