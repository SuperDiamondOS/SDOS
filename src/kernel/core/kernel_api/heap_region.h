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

/* The next piece of RAM above 4 GiB, in whole 2 MiB pages; 0 at the end.
   Pieces that overlap anything reserved are left out. */
static int memory_high_ram(const struct KernelExtApi* api, usize* index, unsigned long long* base, unsigned long long* size) {
    const unsigned long long four = 1ULL << 32, mask = 0x1fffffULL;
    if (!api || !api->memory_map || api->memory_map_count > 256U) return 0;
    while (*index < api->memory_map_count) {
        const struct KernelMemoryRange* r = &api->memory_map[(*index)++];
        unsigned long long low = ((unsigned long long)r->base_high << 32) | r->base_low;
        unsigned long long high = low + (((unsigned long long)r->length_high << 32) | r->length_low);
        int clear = r->type == 1U && high > low;
        if (low < four) low = four;
        low = (low + mask) & ~mask; high &= ~mask;
        if (!clear || high <= low) continue;
        for (usize j = 0; j < api->memory_map_count; j++) {
            const struct KernelMemoryRange* x = &api->memory_map[j];
            unsigned long long a = ((unsigned long long)x->base_high << 32) | x->base_low;
            unsigned long long b = a + (((unsigned long long)x->length_high << 32) | x->length_low);
            if (x->type != 1U && a < high && b > low) clear = 0;
        }
        if (!clear) continue;
        *base = low; *size = high - low;
        return 1;
    }
    return 0;
}

#ifdef __i386__
/* The largest piece of 32-bit address space with neither RAM nor devices, for
   RAM above 4 GiB. Stays below 0xE0000000, where chipsets keep their own
   registers. pci(bus, slot, function, register) reads configuration space. */
struct AddressWindow { u32 low, high; };
static u32 window_take(struct AddressWindow* list, u32 count, u32 low, u32 high) {
    for (u32 i = 0; i < count;) {
        struct AddressWindow w = list[i];
        if (high <= w.low || low >= w.high) { i++; continue; }
        list[i] = list[--count];
        if (low > w.low && count < 64U) list[count++] = (struct AddressWindow){w.low, low};
        if (high < w.high && count < 64U) list[count++] = (struct AddressWindow){high, w.high};
        i = 0;
    }
    return count;
}
static void memory_free_window(const struct KernelExtApi* api, u32 (*pci)(u8, u8, u8, u8), u32* base, u32* size) {
    struct AddressWindow list[64] = {{0x10000000U, 0xE0000000U}};
    u32 count = 1;
    *base = *size = 0;
    if (!api || !api->memory_map || api->memory_map_count > 256U) return;
    for (usize i = 0; i < api->memory_map_count; i++) {
        const struct KernelMemoryRange* r = &api->memory_map[i];
        if (r->base_high) continue;
        u32 end = r->length_high || r->length_low > 0xFFFFFFFFU - r->base_low ? 0xFFFFFFFFU : r->base_low + r->length_low;
        count = window_take(list, count, r->base_low, end);
    }
    for (u32 bus = 0; bus < 256U; bus++) for (u32 slot = 0; slot < 32U; slot++) for (u32 f = 0; f < 8U; f++) {
        if ((pci((u8)bus, (u8)slot, (u8)f, 0) & 0xffffU) == 0xffffU) { if (!f) break; continue; }
        u32 type = pci((u8)bus, (u8)slot, (u8)f, 0x0c) >> 16;
        u32 bars = (type & 0x7fU) == 0U ? 6U : (type & 0x7fU) == 1U ? 2U : 0U;
        for (u32 i = 0; i < bars; i++) {
            u32 bar = pci((u8)bus, (u8)slot, (u8)f, (u8)(0x10U + i * 4U));
            if (bar & 1U) continue;
            u32 wide = (bar & 6U) == 4U, high = wide ? pci((u8)bus, (u8)slot, (u8)f, (u8)(0x14U + i * 4U)) : 0U;
            i += wide; bar &= ~15U;
            if (high || !bar) continue;
            /* A device's memory starts at a multiple of its size. */
            u32 room = bar & (0U - bar);
            if (room > 0x20000000U) room = 0x20000000U;
            count = window_take(list, count, bar & ~0x1fffffU, room > 0xFFFFFFFFU - bar ? 0xFFFFFFFFU : bar + room);
        }
        if ((type & 0x7fU) == 1U) for (u32 i = 0x20U; i <= 0x24U; i += 4U) {   /* behind a bridge */
            u32 w = pci((u8)bus, (u8)slot, (u8)f, (u8)i), low = (w & 0xfff0U) << 16, high = w | 0xfffffU;
            if (low <= high) count = window_take(list, count, low, high == 0xFFFFFFFFU ? high : high + 1U);
        }
        if (!f && !(type & 0x80U)) break;
    }
    for (u32 i = 0; i < count; i++) {
        u32 low = (list[i].low + 0x1fffffU) & ~0x1fffffU, high = list[i].high & ~0x1fffffU;
        if (high > low && high - low > *size) { *base = low; *size = high - low; }
    }
}
#endif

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
