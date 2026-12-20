/* NASM: the Netwide Assembler 2.16.03 on SDOS (x86_64).

   NASM HELLO.ASM                   assemble HELLO.BIN in the current folder
   NASM -f elf64 A.ASM -o ~/A.BIN   choose the output
   NASM -f bin boot.asm             flat binary BOOT.IMG
   NASM -h                          all options

   Differences from stock NASM: the format defaults to elf64 (an SDOS app)
   instead of bin, and without -o the output goes to the current folder as
   NAME.BIN (elf64), NAME.IMG (bin) or NAME.O (other formats).

   An SDOS app made by NASM is an ELF64 relocatable object with a global
   _start; the kernel links it at load time and runs it at ring 3 with
   struct KernelApi* in rdi. /SDOS/PROGRAMS/SDCUTILS/NASM/INCLUDE/SDOSAPI.INC
   (on the include path) has %define API_<name> offsets for every KernelApi
   function. Relative paths start in the current folder, ~ is home. */
#include "user_api.h"
#include "../TCC.BIN/sdos_libc.h"

int nasm_main(int argc, char** argv);

#define NASMDIR "/SDOS/PROGRAMS/SDCUTILS/NASM"

static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int starts(const char* a, const char* prefix) { while (*prefix && *a == *prefix) { a++; prefix++; } return !*prefix; }

static int driver(int argc, char** argv) {
    static char* args[160];
    static char output[FS_NAME_MAX];
    const char* format = 0;
    const char* input = 0;
    int has_output = 0, info_only = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (same(a, "-f") && i + 1 < argc) { format = argv[++i]; continue; }
        if (starts(a, "-f") && a[2]) { format = a + 2; continue; }
        if (same(a, "-o")) { has_output = 1; i++; continue; }
        if (starts(a, "-o") && a[2]) { has_output = 1; continue; }
        if (same(a, "-h") || same(a, "-v") || same(a, "--help") || same(a, "--version") || same(a, "-hf") ||
            same(a, "-E") || same(a, "-e") || same(a, "-M") || same(a, "-MG")) info_only = 1;
        /* options with a separate value */
        if ((same(a, "-I") || same(a, "-i") || same(a, "-P") || same(a, "-p") || same(a, "-D") || same(a, "-d") ||
             same(a, "-U") || same(a, "-u") || same(a, "-l") || same(a, "-W") || same(a, "-w") || same(a, "-F") ||
             same(a, "-X") || same(a, "-L") || same(a, "-MF") || same(a, "-MT") || same(a, "-MQ") ||
             same(a, "--prefix") || same(a, "--suffix") || same(a, "--pragma") || same(a, "--before") ||
             same(a, "--limit-passes")) && i + 1 < argc) { i++; continue; }
        if (a[0] != '-' && !input) input = a;
    }
    int n = 0;
    args[n++] = argv[0];
    args[n++] = "-I" NASMDIR "/INCLUDE/";
    if (!format) { format = "elf64"; args[n++] = "-f"; args[n++] = "elf64"; }
    if (!has_output && input && !info_only) {
        const char* base = input;
        for (const char* p = input; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
        char name[FS_NAME_MAX]; unsigned long len = 0;
        while (base[len] && len + 6 < sizeof(name)) { name[len] = base[len]; len++; }
        unsigned long dot = len; while (dot && name[dot - 1] != '.') dot--;
        if (dot) len = dot - 1;
        const char* ext = same(format, "elf64") ? ".BIN" : same(format, "bin") ? ".IMG" : ".O";
        for (int k = 0; ext[k]; k++) name[len++] = ext[k];
        name[len] = 0;
        sdos_absolute_path(name, output, sizeof(output));
        args[n++] = "-o"; args[n++] = output;
    }
    for (int i = 1; i < argc && n < 158; i++) args[n++] = argv[i];
    args[n] = 0;
    int rc = nasm_main(n, args);
    if (!rc && input && !info_only) {
        char full[FS_NAME_MAX];
        if (has_output) {
            for (int i = 1; i < argc; i++) {
                if (same(argv[i], "-o") && i + 1 < argc) sdos_absolute_path(argv[i + 1], full, sizeof(full));
                else if (starts(argv[i], "-o") && argv[i][2]) sdos_absolute_path(argv[i] + 2, full, sizeof(full));
            }
        }
        sdos_api->print("NASM: wrote ");
        sdos_api->print(has_output ? full : output);
        sdos_api->print("\n");
    }
    return rc;
}

void app_main(const struct KernelApi* api) {
    const char* args = api->get_command_line ? api->get_command_line() : "";
    while (*args == ' ') args++;
    if (!*args) {
        api->print("NASM 2.16.03 for SDOS (x86_64).\n"
                   "  NASM HELLO.ASM                  HELLO.BIN in the current folder, run it with HELLO\n"
                   "  NASM A.ASM -o ~/A.BIN           choose the output\n"
                   "  NASM -f bin BOOT.ASM            flat binary BOOT.IMG\n"
                   "  NASM -h                         all options\n"
                   "Format defaults to elf64 (an SDOS app). %include \"SDOSAPI.INC\" gives\n"
                   "API_<function> offsets into KernelApi.\n"
                   "Examples: /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/ASM (also for SDCASM)\n");
        return;
    }
    (void)sdos_run_main(api, driver, "nasm");
}
