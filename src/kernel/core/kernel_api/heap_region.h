#ifndef SDOS_HEAP_REGION_H
#define SDOS_HEAP_REGION_H
#include "kernel_ext_api.h"

/* Only use firmware-declared RAM, outside the boot/kernel reservation and
   relocated process slots. Reserved entries take precedence over usable ones. */
static void heap_choose_region_from(const struct KernelExtApi* api, u32 lowest, u32* base, u32* size) {
    u32 best_base = 0U, best_size = 0U;
    if (!api || !api->memory_map || api->memory_map_count > 256U) return;
    for (usize i = 0; i < api->memory_map_count; i++) {
        const struct KernelMemoryRange* r = &api->memory_map[i];
        if (r->type != 1U || r->base_high || (!r->length_low && !r->length_high)) continue;
        u32 start = r->base_low < lowest ? lowest : r->base_low;
        u32 end = r->length_high || r->length_low > 0xF0000000U - r->base_low ?
                  0xF0000000U : r->base_low + r->length_low;
        if (r->base_low >= 0xF0000000U || start >= end) continue;
        /* Find the largest gap in this usable entry without assuming map order. */
        while (start < end) {
            u32 stop = end, next = end;
            for (usize j = 0; j <= api->memory_map_count; j++) {
                u32 low, high;
                if (j == api->memory_map_count) {
                    low = api->app_memory_base;
                    high = api->app_memory_size > 0xFFFFFFFFU-low ? 0xFFFFFFFFU : low+api->app_memory_size;
                } else {
                    const struct KernelMemoryRange* x = &api->memory_map[j];
                    if (x->type == 1U || x->base_high) continue;
                    low = x->base_low;
                    high = x->length_high || x->length_low > 0xFFFFFFFFU-low ?
                           0xFFFFFFFFU : low+x->length_low;
                }
                if (high <= start || low >= end || high <= low) continue;
                if (low <= start) {stop=start; next=high; break;}
                if (low < stop) {stop=low; next=high;}
            }
            u32 aligned = (start + 4095U) & ~4095U;
            u32 bytes = (stop & ~4095U) > aligned ? (stop & ~4095U)-aligned : 0U;
            /* The complete eligible range below 0xF0000000, up to the next reserved hole. */
            if (bytes > best_size) {best_base=aligned; best_size=bytes;}
            if (next <= start) break;
            start=next;
        }
    }
    if (best_size >= 32U*1024U*1024U) {*base=best_base; *size=best_size;}
}
static void heap_choose_region(const struct KernelExtApi* api, u32* base, u32* size) {
    heap_choose_region_from(api, 0x04000000U, base, size);
}

/* Whether the firmware's map says [low, high) (below 4 GiB) is ordinary RAM. */
static int memory_is_ram(const struct KernelExtApi* api, u32 low, u32 high) {
    int inside = 0;
    if (!api || !api->memory_map || api->memory_map_count > 256U) return 0;
    for (usize i = 0; i < api->memory_map_count; i++) {
        const struct KernelMemoryRange* r = &api->memory_map[i];
        u32 end;
        if (r->base_high || r->base_low >= high) continue;
        end = r->length_high || r->length_low > 0xFFFFFFFFU - r->base_low ?
              0xFFFFFFFFU : r->base_low + r->length_low;
        if (end <= low) continue;
        if (r->type != 1U) return 0;
        if (r->base_low <= low && end >= high) inside = 1;
    }
    return inside;
}
#endif
