/* The second block of RAM for the heap (heap_region.h), with the memory map of a Lenovo G510. How the heaps share the work
   is tested in a VM with this map: build/qemu-tests/ts/regiontest.py. */
#include <assert.h>
#include <stdio.h>
#include "heap_region.h"
int main(void) {
    struct KernelMemoryRange map[] = {
        {0, 0, 0x9d400, 0, 1, 1}, {0x9d400, 0, 0x2c00, 0, 2, 1}, {0xe0000, 0, 0x20000, 0, 2, 1}, {0x100000, 0, 0x7c260000, 0, 1, 1},
        {0x7c360000, 0, 0x1400000, 0, 2, 1}, {0x7d760000, 0, 0x1f35f000, 0, 1, 1}, {0x9cabf000, 0, 0x400000, 0, 2, 1},
        {0x9d000000, 0, 0x2a00000, 0, 2, 1}, {0xe0000000U, 0, 0x10000000, 0, 2, 1}, {0, 1, 0x5f600000, 0, 1, 1}};
    struct KernelExtApi boot = {.memory_map = map, .memory_map_count = sizeof(map) / sizeof(map[0])};
    u32 base = 1, size = 2, more = 0, more_size = 0;
    heap_choose_region(&boot, &base, &size); assert(base == 0x4000000 && size == 0x78360000);
    heap_choose_region_from(&boot, base + size, &more, &more_size); assert(more == 0x7d760000 && more_size == 0x1f35f000);
    boot.memory_map_count = 5; more = more_size = 0; heap_choose_region_from(&boot, base + size, &more, &more_size); assert(!more && !more_size);
    puts("PASS: both blocks of RAM below 4 GiB are found, reserved memory between and behind them is not"); return 0;
}
