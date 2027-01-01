/* Used by fat_volume_test.py: makes a volume in an image file from a PAK, with the code of the installer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fat_volume.h"
#include "pak.h"

static FILE *pak_file, *image;
static int size_of(const char* path, usize* out) { (void)path; fseek(pak_file, 0, SEEK_END); *out = (usize)ftell(pak_file); return 0; }
static int read_area(const char* path, usize at, void* out, usize size, usize* got) {
    (void)path; fseek(pak_file, (long)at, SEEK_SET); *got = fread(out, 1, size, pak_file); return 0;
}
static void* get(usize size) { return malloc(size); }
static int disk_read(void* c, fat_u32 at, fat_u32 count, void* out) { (void)c; fseek(image, (long)at * 512, SEEK_SET); return fread(out, 512, count, image) != count; }
static int disk_write(void* c, fat_u32 at, fat_u32 count, const void* in) { (void)c; fseek(image, (long)at * 512, SEEK_SET); return fwrite(in, 512, count, image) != count; }
static void* fat_get(void* c, fat_size size) { (void)c; return malloc(size); }
static void fat_free(void* c, void* p) { (void)c; free(p); }
static void stop(const char* what, int rc) { printf("%s: %d\n", what, rc); exit(1); }

int main(int argc, char** argv) {
    static struct KernelApi api; static struct Pak pak; static struct PakEntry e; static u8 piece[PAK_PIECE];
    struct FatIo io = {0, disk_read, disk_write, fat_get, fat_free};
    struct FatVolume v; u32 size; int rc;
    if (argc != 5 || !(pak_file = fopen(argv[1], "rb")) || !(image = fopen(argv[2], "r+b"))) return 2;
    api.fs_get_file_size = size_of; api.fs_read_area = read_area; api.mem_alloc = get; api.mem_free = free;
    if ((rc = fat_open(&v, &io, "TEST"))) stop("fat_open", rc);
    if ((rc = pak_open(&pak, &api, "x"))) stop("pak_open", rc);
    while (!(rc = pak_next(&pak, &e))) {
        struct FatTimes times = {e.created, e.modified, e.accessed};
        if ((rc = fat_add(&v, e.path, e.kind == PAK_FOLDER, e.attributes, &times, e.size))) stop(e.path, rc);
        while (!(rc = pak_piece(&pak, piece, &size))) {}
        if (rc != PAK_END) stop("pak_piece", rc);
    }
    if (rc != PAK_END) stop("pak_next", rc);
    static fat_u8 code[512], loader[100 * 512]; fat_u32 sectors = (fat_u32)strtoul(argv[3], 0, 10);
    for (u32 i = 0; i < sizeof(loader); i++) loader[i] = (fat_u8)(i * 7U + (i >> 9));
    for (u32 i = 0; i < 510; i++) code[i] = (fat_u8)(i + 1U);
    code[0] = 0xeb; code[1] = 0x58; code[2] = 0x90;
    if (!(sectors & 128U)) fat_loader(&v, code, loader, 100);
    if ((rc = fat_plan(&v, sectors, 2048, 0x12345678))) stop("fat_plan", rc);
    printf("needs %u MiB\n", fat_mib_needed(&v));
    for (int mode = FAT_WRITE; mode <= FAT_COMPARE; mode++) {
        if (mode == FAT_COMPARE && atol(argv[4])) { u8 b; disk_read(0, (fat_u32)atol(argv[4]), 1, piece); b = piece[7]; piece[7] = (u8)~b; disk_write(0, (fat_u32)atol(argv[4]), 1, piece); }
        if ((rc = pak_open(&pak, &api, "x")) || (rc = fat_begin(&v, mode))) stop("begin", rc);
        while (!(rc = pak_next(&pak, &e))) while (!pak_piece(&pak, piece, &size)) if ((rc = fat_data(&v, piece, size))) stop("fat_data", rc);
        if ((rc = fat_end(&v))) stop("fat_end", rc);
    }
    if ((rc = fat_boot(&v))) stop("fat_boot", rc);
    if (v.code) {
        static fat_u8 back[100 * 512]; disk_read(0, FAT_LOADER, 100, back); disk_read(0, 0, 1, piece);
        if (memcmp(back, loader, sizeof(back)) || memcmp(piece + 90, code + 90, 410) || piece[500] != 32 || piece[501] != 8 || v.reserved < 132) stop("loader", 0);
    }
    fat_close(&v); pak_close(&pak); fclose(image); fclose(pak_file);
    return 0;
}
