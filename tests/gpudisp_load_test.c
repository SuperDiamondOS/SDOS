#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/files/SDOS/DRIVERS/DISPADAP/GPUDISP.LIB/gpudisp.h"
#ifdef SDOS_X86_64
#include "platform64.h"
#include "kernel_api.h"
#else
#include "../src/kernel/core/library/library.c"
#endif

static const char *fixture;
static unsigned int allocations;
static void *allocate(usize size) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef SDOS_X86_64
    flags |= MAP_32BIT;
#endif
    usize *p = mmap(NULL, size + 16, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
    if (p == MAP_FAILED) return NULL;
    *p = size + 16; ++allocations;
    return (unsigned char *)p + 16;
}
static void release(void *p) {
    if (!p) return;
    usize *start = (usize *)((unsigned char *)p - 16);
    --allocations; assert(!munmap(start, *start));
}
#ifdef SDOS_X86_64
void *alloc64(usize size) { return allocate(size); }
void free64(void *p) { release(p); }
#else
void *kernel_api_mem_alloc(usize size) { return allocate(size); }
void *kernel_api_image_alloc(usize size) { return allocate(size); }
void kernel_api_mem_free(void *p) { release(p); }
#endif
int fat32_get_file_size(const char *path, usize *size) {
    (void)path;
    FILE *f = fopen(fixture, "rb"); if (!f) return -1;
    assert(!fseek(f, 0, SEEK_END)); *size = (usize)ftell(f); fclose(f); return 0;
}
int fat32_read_file(const char *path, void *p, usize capacity, usize *size) {
    (void)path;
    FILE *f = fopen(fixture, "rb"); if (!f) return -1;
    *size = (usize)fread(p, 1, capacity, f); fclose(f); return 0;
}
int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3); fixture = argv[1];
    const char* symbol=argc==3?argv[2]:"gpu_ports_api";
    for (unsigned int attempt = 0; attempt < 2; ++attempt) {
        const struct GpuDisplayProvider *(*entry)(void);
        unsigned char *base;
        usize size;
#ifdef SDOS_X86_64
        struct Image64 image;
        assert(!image_load64("/GPUDISP.LIB", &image, 1));
        entry = image_export64(&image, symbol);
        base = image.base; size = image.size;
#else
        int handle = kernel_api_lib_open_owned("/GPUDISP.LIB", 0);
        assert(handle > 0);
        entry = kernel_api_lib_get_export(handle, symbol);
        base = lookup(handle)->base; size = lookup(handle)->size;
#endif
        assert(entry);
        const struct GpuDisplayProvider *api = entry();
        assert((usize)api >= (usize)base && (usize)api + sizeof(*api) <= (usize)base + size);
        assert(api->abi_version == 1 && api->size == sizeof(*api));
        usize pointers[] = {(usize)api->count, (usize)api->info, (usize)api->set_mode,
                            (usize)api->present, (usize)api->refresh, (usize)api->check_mode};
        for (unsigned int i = 0; i < sizeof(pointers) / sizeof(pointers[0]); ++i)
            assert(pointers[i] >= (usize)base && pointers[i] < (usize)base + size);
        assert(api->count() == 0);
        assert(api->check_mode(0, 640, 480) == GPUDISP_ERR_ARGUMENT);
        struct GpuDisplayOutput out;
        assert(api->info(0, &out) == GPUDISP_ERR_ARGUMENT);
        assert(api->set_mode(0, 640, 480, 1) == GPUDISP_ERR_ARGUMENT);
        assert(api->present(0, NULL, 640, 0, 0, 1, 1, NULL) == GPUDISP_ERR_ARGUMENT);
        /* refresh intentionally not called: this host process has no PCI I/O rights. */
#ifdef SDOS_X86_64
        free64(image.allocation);
#else
        assert(!kernel_api_lib_close(handle));
#endif
        assert(!allocations);
    }
    puts("PASS: GPUDISP native loader, KLIB export, relocated provider callbacks, clean unload");
    return 0;
}
