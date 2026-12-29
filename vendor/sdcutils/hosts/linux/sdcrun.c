/* sdcrun: runs an SDOS app (what SDCASM, SDCC, NASM and TCC -r produce) on
   Linux, to test compiler output without booting SDOS. A 64-bit build runs
   x86_64 apps, a 32-bit one (gcc -m32: sdcrun32) i686 apps.

     sdcrun HELLO.bin [arguments...]

   i686 apps are ELF32 images linked at 0 with their relocations, loaded as
   in kernel/core/library/library.c. An x86_64 app, an ELF64 relocatable object, is linked the way the SDOS loader does it
   (kernel/arch_specific/x86_64/elf.c: sections in file order, COMMON after
   them, a GOT for GOTPCREL) and _start is called with a struct KernelApi*.
   Console, files, memory, time and the command line work; every other
   KernelApi function stops the program with a message. */
#define _GNU_SOURCE
#include <elf.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "user_api.h"

typedef uint64_t u64;
static char command_line[4096];
static u8 color = 7;

static void api_print(const char* s) { fputs(s, stdout); fflush(stdout); }
static void api_clear(void) { fputs("\033[2J\033[H", stdout); fflush(stdout); }
static void api_put_char(char c) { putchar(c); fflush(stdout); }
static char api_read_char(void) { int c = getchar(); return c == EOF ? 0 : (char)c; }
static char api_read_char_nonblock(void) { return 0; }
static void api_set_color(u8 c) { color = c; }
static u8 api_get_color(void) { return color; }
static int api_fs_read_file(const char* path, void* data, usize max, usize* out) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    usize n = fread(data, 1, max, f);
    fclose(f);
    if (out) *out = n;
    return 0;
}
static int write_mode(const char* path, const void* data, usize size, const char* mode) {
    FILE* f = fopen(path, mode);
    if (!f) return -1;
    int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok ? 0 : -1;
}
static int api_fs_write_file(const char* path, const void* data, usize size) { return write_mode(path, data, size, "wb"); }
static int api_fs_append_file(const char* path, const void* data, usize size) { return write_mode(path, data, size, "ab"); }
static int api_fs_delete_file(const char* path) { return unlink(path) ? -1 : 0; }
static int api_fs_mkdir(const char* path) { return mkdir(path, 0777) ? -1 : 0; }
static int api_fs_rmdir(const char* path) { return rmdir(path) ? -1 : 0; }
static int api_fs_rename(const char* a, const char* b) { return rename(a, b) ? -1 : 0; }
static int api_fs_is_dir(const char* path) { struct stat s; return !stat(path, &s) && S_ISDIR(s.st_mode); }
static int api_fs_is_file(const char* path) { struct stat s; return !stat(path, &s) && S_ISREG(s.st_mode); }
static int api_fs_get_file_size(const char* path, usize* out) {
    struct stat s;
    if (stat(path, &s) || !S_ISREG(s.st_mode)) return -1;
    *out = (usize)s.st_size;
    return 0;
}
static const char* api_get_command_line(void) { return command_line; }
static int api_proc_getpid(void) { return (int)getpid(); }
static void* api_mem_alloc(usize n) { return malloc(n ? n : 1); }
static void* api_mem_realloc(void* p, usize n) { return realloc(p, n ? n : 1); }
static void api_mem_free(void* p) { free(p); }
static void api_yield(void) { sched_yield(); }
static u32 api_uptime_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (u32)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
static int api_rtc_get_time(struct RtcDateTime* out) {
    time_t now = time(0);
    struct tm tm;
    localtime_r(&now, &tm);
    memset(out, 0, sizeof(*out));
    out->year = (u8)(tm.tm_year % 100); out->month = (u8)(tm.tm_mon + 1); out->day = (u8)tm.tm_mday;
    out->hour = (u8)tm.tm_hour; out->minute = (u8)tm.tm_min; out->second = (u8)tm.tm_sec;
    return 0;
}
static int api_cwd_get(char* out, usize size) { return getcwd(out, size) ? 0 : -1; }
static int api_cwd_set(const char* path) { return chdir(path) ? -1 : 0; }
static void api_unsupported(void) {
    fputs("\nsdcrun: the app called a KernelApi function that sdcrun does not provide on Linux\n", stderr);
    exit(70);
}

static int fits(u64 at, u64 n, u64 size) { return at <= size && n <= size - at; }
#if __SIZEOF_POINTER__ == 4
static void* load(const u8* file, usize length) {
    const Elf32_Ehdr* h = (const Elf32_Ehdr*)file;
    if (length < sizeof(*h) || memcmp(h->e_ident, ELFMAG, 4) || h->e_ident[EI_CLASS] != ELFCLASS32 || h->e_machine != EM_386 ||
        (h->e_type != ET_EXEC && h->e_type != ET_DYN) || !fits(h->e_shoff, (u64)h->e_shnum * sizeof(Elf32_Shdr), length)) {
        fputs("sdcrun: not an SDOS i686 app (ELF32 image)\n", stderr);
        return 0;
    }
    const Elf32_Shdr* sections = (const Elf32_Shdr*)(file + h->e_shoff);
    usize size = 0;
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf32_Shdr* s = &sections[i];
        if (!(s->sh_flags & SHF_ALLOC)) continue;
        if ((s->sh_addralign && s->sh_addr % s->sh_addralign) || (s->sh_type != SHT_NOBITS && !fits(s->sh_offset, s->sh_size, length))) {
            fputs("sdcrun: bad section\n", stderr);
            return 0;
        }
        if (s->sh_addr + s->sh_size > size) size = s->sh_addr + s->sh_size;
    }
    u8* base = mmap(0, size + 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) { perror("sdcrun: mmap"); return 0; }
    for (unsigned i = 0; i < h->e_shnum; i++)
        if ((sections[i].sh_flags & SHF_ALLOC) && sections[i].sh_type != SHT_NOBITS) memcpy(base + sections[i].sh_addr, file + sections[i].sh_offset, sections[i].sh_size);
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf32_Shdr* r = &sections[i];
        if (r->sh_type != SHT_REL || !(sections[r->sh_info].sh_flags & SHF_ALLOC)) continue;
        const Elf32_Rel* e = (const Elf32_Rel*)(file + r->sh_offset);
        const Elf32_Sym* symbols = (const Elf32_Sym*)(file + sections[r->sh_link].sh_offset);
        for (usize j = 0; j < r->sh_size / sizeof(*e); j++) {
            unsigned type = ELF32_R_TYPE(e[j].r_info), section = symbols[ELF32_R_SYM(e[j].r_info)].st_shndx;
            u32* at = (u32*)(base + e[j].r_offset);
            if (!fits(e[j].r_offset, 4, size) || !section) { fputs("sdcrun: bad relocation\n", stderr); return 0; }
            if (type == R_386_RELATIVE || (type == R_386_32 && section != SHN_ABS)) *at += (u32)base;
            else if (type != R_386_PC32 && type != R_386_32) { fprintf(stderr, "sdcrun: unsupported relocation type %u\n", type); return 0; }
        }
    }
    return base + h->e_entry;
}
#else
static void* load(const u8* file, usize length) {
    const Elf64_Ehdr* h = (const Elf64_Ehdr*)file;
    if (length < sizeof(*h) || memcmp(h->e_ident, ELFMAG, 4) || h->e_ident[EI_CLASS] != ELFCLASS64 ||
        h->e_machine != EM_X86_64 || h->e_type != ET_REL || !fits(h->e_shoff, (u64)h->e_shnum * sizeof(Elf64_Shdr), length)) {
        fputs("sdcrun: not an SDOS x86_64 app object (ELF64 relocatable)\n", stderr);
        return 0;
    }
    const Elf64_Shdr* sections = (const Elf64_Shdr*)(file + h->e_shoff);
    const Elf64_Shdr* symtab = 0;
    for (unsigned i = 0; i < h->e_shnum; i++) if (sections[i].sh_type == SHT_SYMTAB) symtab = &sections[i];
    if (!symtab) { fputs("sdcrun: no symbol table\n", stderr); return 0; }
    const Elf64_Sym* symbols = (const Elf64_Sym*)(file + symtab->sh_offset);
    usize count = symtab->sh_size / sizeof(Elf64_Sym);
    const char* names = (const char*)file + sections[symtab->sh_link].sh_offset;
    u64* place = calloc(h->e_shnum + count, sizeof(u64));
    u64* common = place + h->e_shnum;
    usize size = 0, got_slots = 0;
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf64_Shdr* s = &sections[i];
        if (!(s->sh_flags & SHF_ALLOC) || !s->sh_size) continue;
        usize a = s->sh_addralign ? s->sh_addralign : 1;
        size = (size + a - 1) & ~(a - 1); place[i] = size; size += s->sh_size;
    }
    for (usize i = 0; i < count; i++) {
        if (symbols[i].st_shndx != SHN_COMMON) continue;
        usize a = symbols[i].st_value ? symbols[i].st_value : 8;
        size = (size + a - 1) & ~(a - 1); common[i] = size; size += symbols[i].st_size;
    }
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf64_Shdr* r = &sections[i];
        if (r->sh_type != SHT_RELA) continue;
        const Elf64_Rela* e = (const Elf64_Rela*)(file + r->sh_offset);
        for (usize j = 0; j < r->sh_size / sizeof(*e); j++) {
            unsigned t = ELF64_R_TYPE(e[j].r_info);
            if (t == R_X86_64_GOTPCREL || t == R_X86_64_GOTPCRELX || t == R_X86_64_REX_GOTPCRELX) got_slots++;
        }
    }
    size = (size + 7) & ~7UL; usize got = size; size += got_slots * 8;
    /* below 2 GiB so 32-bit absolute relocations work like on SDOS */
    u8* base = mmap((void*)0x10000000, size + 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (base == MAP_FAILED) { perror("sdcrun: mmap"); return 0; }
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf64_Shdr* s = &sections[i];
        if ((s->sh_flags & SHF_ALLOC) && s->sh_type != SHT_NOBITS && s->sh_size) memcpy(base + place[i], file + s->sh_offset, s->sh_size);
    }
    usize used = 0;
    for (unsigned i = 0; i < h->e_shnum; i++) {
        const Elf64_Shdr* r = &sections[i];
        if (r->sh_type != SHT_RELA || !(sections[r->sh_info].sh_flags & SHF_ALLOC)) continue;
        const Elf64_Rela* e = (const Elf64_Rela*)(file + r->sh_offset);
        for (usize j = 0; j < r->sh_size / sizeof(*e); j++) {
            unsigned type = ELF64_R_TYPE(e[j].r_info);
            const Elf64_Sym* sym = &symbols[ELF64_R_SYM(e[j].r_info)];
            u64 S;
            if (type == R_X86_64_NONE) continue;
            if (sym->st_shndx == SHN_UNDEF) {
                if (ELF64_ST_BIND(sym->st_info) != STB_WEAK && ELF64_R_SYM(e[j].r_info)) {
                    fprintf(stderr, "sdcrun: undefined symbol %s\n", names + sym->st_name);
                    return 0;
                }
                S = 0;
            } else if (sym->st_shndx == SHN_ABS) S = sym->st_value;
            else if (sym->st_shndx == SHN_COMMON) S = (u64)(base + common[sym - symbols]);
            else S = (u64)(base + place[sym->st_shndx] + sym->st_value);
            u8* at = base + place[r->sh_info] + e[j].r_offset;
            u64 P = (u64)at; long A = e[j].r_addend;
            if (type == R_X86_64_64) *(u64*)at = S + A;
            else if (type == R_X86_64_PC64) *(u64*)at = S + A - P;
            else if (type == R_X86_64_PC32 || type == R_X86_64_PLT32) *(u32*)at = (u32)(S + A - P);
            else if (type == R_X86_64_32 || type == R_X86_64_32S) *(u32*)at = (u32)(S + A);
            else if (type == R_X86_64_GOTPCREL || type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX) {
                u64* slot = (u64*)(base + got + used++ * 8); *slot = S;
                *(u32*)at = (u32)((u64)slot + A - P);
            } else { fprintf(stderr, "sdcrun: unsupported relocation type %u\n", type); return 0; }
        }
    }
    for (usize i = 1; i < count; i++) {
        if (ELF64_ST_BIND(symbols[i].st_info) == STB_GLOBAL && symbols[i].st_shndx && symbols[i].st_shndx < h->e_shnum &&
            !strcmp(names + symbols[i].st_name, "_start"))
            return base + place[symbols[i].st_shndx] + symbols[i].st_value;
    }
    fputs("sdcrun: the object has no global _start\n", stderr);
    return 0;
}
#endif

int main(int argc, char** argv) {
    if (argc < 2) { fputs("usage: sdcrun APP.bin [arguments...]\n", stderr); return 2; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8* file = malloc((size_t)n);
    if (!file || fread(file, 1, (size_t)n, f) != (size_t)n) { fputs("sdcrun: cannot read the app\n", stderr); return 1; }
    fclose(f);
    usize at = 0;
    for (int i = 2; i < argc; i++) {
        usize k = strlen(argv[i]);
        if (at + k + 2 >= sizeof(command_line)) break;
        if (at) command_line[at++] = ' ';
        memcpy(command_line + at, argv[i], k); at += k;
    }
    command_line[at] = 0;
    static struct KernelApi api;
    void** slots = (void**)&api;
    for (usize i = 0; i < sizeof(api) / sizeof(void*); i++) slots[i] = (void*)api_unsupported;
    api.print = api_print; api.clear = api_clear; api.put_char = api_put_char;
    api.read_char = api_read_char; api.read_char_nonblock = api_read_char_nonblock;
    api.set_color = api_set_color; api.get_color = api_get_color;
    api.fs_read_file = api_fs_read_file; api.fs_write_file = api_fs_write_file; api.fs_append_file = api_fs_append_file;
    api.fs_delete_file = api_fs_delete_file; api.fs_mkdir = api_fs_mkdir; api.fs_rmdir = api_fs_rmdir;
    api.fs_rename = api_fs_rename; api.fs_is_dir = api_fs_is_dir; api.fs_is_file = api_fs_is_file;
    api.fs_get_file_size = api_fs_get_file_size; api.get_command_line = api_get_command_line;
    api.proc_getpid = api_proc_getpid; api.mem_alloc = api_mem_alloc; api.mem_realloc = api_mem_realloc;
    api.mem_free = api_mem_free; api.yield = api_yield; api.uptime_ms = api_uptime_ms;
    api.rtc_get_time = api_rtc_get_time; api.cwd_get = api_cwd_get; api.cwd_set = api_cwd_set;
    void (*entry)(const struct KernelApi*) = (void (*)(const struct KernelApi*))load(file, (usize)n);
    if (!entry) return 1;
    entry(&api);
    fflush(stdout);
    return 0;
}
