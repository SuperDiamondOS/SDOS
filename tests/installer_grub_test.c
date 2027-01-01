/* Used by installer_grub_test.py: finds the GRUB in an image file and gives it an entry, with the code of the installer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

static FILE* image; static unsigned long long sectors; static u32 written, most;
static int storage(unsigned operation, void* data, usize size) {
    struct StorageRequest* r = data; (void)size;
    if (operation != STORAGE_DISKS || r->index) return STORAGE_END;
    r->info.disk = (struct StorageDiskInfo){.id = 3, .flags = STORAGE_CAPACITY_KNOWN, .native_sector_bytes = 512, .sectors = sectors};
    return 0;
}
int install_raw(struct Installer* in, u32 operation, unsigned long long sector, u32 count, void* data) {
    if (in->disk != 3 || in->generation != 7) { printf("wrong disk\n"); exit(3); }
    if (operation == STORAGE_DISK_CLEAR || !count) return 0;
    if (sector + count > sectors) { printf("outside of the disk\n"); exit(3); }
    fseek(image, (long)sector * 512, SEEK_SET);
    if (operation == STORAGE_DISK_READ) return fread(data, 512, count, image) != count;
    written += count; if (count > most) most = count;
    return fwrite(data, 512, count, image) != count;
}
static void* get(usize size) { return malloc(size); }
static int numbers(const char* path, usize at, void* out, usize size, usize* got) { (void)path; (void)at; memset(out, 0x5a, size); *got = size; return 0; }

int main(int argc, char** argv) {
    static struct KernelApi api; static struct Installer in; struct Grub g;
    if (argc != 2 || !(image = fopen(argv[1], "r+b"))) return 2;
    fseek(image, 0, SEEK_END); sectors = (unsigned long long)ftell(image) / 512U;
    api.storage_control = storage; api.mem_alloc = get; api.mem_free = free; api.fs_read_area = numbers; in.api = &api;
    if (!grub_find(&in, 3, 7, &g)) { printf("none\n"); return 0; }
    if (written) { printf("written while looking\n"); return 3; }
    const char* no = grub_add(&in, &g);
    printf("%s; %u sectors written\n", no ? no : "added", written);
    return fclose(image);
}
