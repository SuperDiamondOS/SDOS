/* TCC: TinyCC on SDOS (x86_64). See README.TXT in /SDOS/PROGRAMS/SDCUTILS/TCC.

   TCC HELLO.C                 build HELLO.BIN in the current folder (CD)
   TCC -o ~/X.BIN a.c b.c      build an app from several files
   (relative paths start in the current folder, ~ is /home/<user>; / needs root)
   TCC -c a.c -o /A.O          object file only
   TCC -E a.c                  preprocess to the terminal
   TCC -v / -h                 version / full TinyCC help

   An SDOS executable is a relocatable ELF object (tcc -r) that the kernel
   links at load time and always runs at ring 3. The driver adds the SDOS
   runtime (lib/sdcrt.c: _start, a small libc, setjmp; lib/va_list.c and
   lib/libtcc1.c: TinyCC's varargs and arithmetic helpers), so
   programs may use either int main(int argc, char** argv) with <stdio.h>,
   or void app_main(const struct KernelApi* api) with <user_api.h>. */
#include "user_api.h"
#include "sdos_libc.h"

int tcc_main(int argc, char** argv);

#define TCCDIR "/SDOS/PROGRAMS/SDCUTILS/TCC"
#define MAX_ARGS 160

static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int ends_with_ci(const char* s, const char* suffix) {
    unsigned long n = 0, m = 0; while (s[n]) n++; while (suffix[m]) m++;
    if (m > n) return 0;
    for (unsigned long i = 0; i < m; i++) {
        char a = s[n - m + i], b = suffix[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
    }
    return 1;
}

/* Rewrite the command line into what TinyCC needs to produce an SDOS app. */
static int sdos_driver(int argc, char** argv) {
    static char* args[MAX_ARGS];
    static char output[FS_NAME_MAX];
    int n = 0, link = 1, has_output = 0, has_input = 0;
    const char* first_source = 0;
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (same(a, "-c") || same(a, "-E") || same(a, "-r") || same(a, "-v") || same(a, "-vv") || same(a, "-h") ||
            same(a, "-hh") || same(a, "--help") || same(a, "-ar") || same(a, "-M") || same(a, "-MM") ||
            same(a, "-dumpversion") || same(a, "-print-search-dirs") || same(a, "-dumpmachine")) link = 0;
        if (same(a, "-o")) { has_output = 1; i++; continue; }
        if (a[0] == '-') {
            /* options taking a separate value */
            if ((same(a, "-I") || same(a, "-D") || same(a, "-U") || same(a, "-L") || same(a, "-l") ||
                 same(a, "-include") || same(a, "-isystem") || same(a, "-B") || same(a, "-x")) && i + 1 < argc) i++;
            continue;
        }
        has_input = 1;
        if (!first_source && (ends_with_ci(a, ".c") || ends_with_ci(a, ".s") || ends_with_ci(a, ".S"))) first_source = a;
    }
    args[n++] = argv[0];
    args[n++] = "-D__SDOS__";
    args[n++] = "-DSDOS_X86_64";
    if (link && has_input) {
        args[n++] = "-nostdlib";
        args[n++] = "-r";
        if (!has_output && first_source) {
            /* .../HELLO.C -> <current folder>/HELLO.BIN */
            char name[FS_NAME_MAX]; unsigned long len = 0;
            const char* base = first_source;
            for (const char* p = first_source; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
            while (base[len] && len + 5 < sizeof(name)) { name[len] = base[len]; len++; }
            while (len && name[len - 1] != '.') len--;
            if (len) len--; else while (base[len] && len + 5 < sizeof(name)) { name[len] = base[len]; len++; }
            const char* ext = ".BIN"; for (int k = 0; ext[k]; k++) name[len++] = ext[k];
            name[len] = 0;
            sdos_absolute_path(name, output, sizeof(output));
            args[n++] = "-o"; args[n++] = output;
        }
    }
    for (int i = 1; i < argc && n < MAX_ARGS - 4; i++) args[n++] = argv[i];
    if (link && has_input) {
        args[n++] = TCCDIR "/lib/sdcrt.c";
        args[n++] = TCCDIR "/lib/va_list.c";
        args[n++] = TCCDIR "/lib/libtcc1.c";
    }
    args[n] = 0;
    int rc = tcc_main(n, args);
    if (link && has_input && !rc) {
        sdos_api->print("TCC: wrote ");
        if (has_output) for (int i = 1; i + 1 < argc; i++) if (same(argv[i], "-o")) { char full[FS_NAME_MAX]; sdos_absolute_path(argv[i + 1], full, sizeof(full)); sdos_api->print(full); }
        if (!has_output) sdos_api->print(output);
        sdos_api->print("\n");
    }
    return rc;
}

void app_main(const struct KernelApi* api) {
    const char* args = api->get_command_line ? api->get_command_line() : "";
    while (*args == ' ') args++;
    if (!*args) {
        api->print("TinyCC for SDOS (x86_64).\n"
                   "  TCC HELLO.C               build HELLO.BIN in the current folder, run it with HELLO\n"
                   "  TCC A.C -o ~/APP.BIN      choose the output file\n"
                   "  TCC -o ~/X.BIN a.c b.c    build from several files\n"
                   "  TCC -c a.c                object file;  TCC -E a.c  preprocess\n"
                   "  TCC -h                    all TinyCC options\n"
                   "Examples: /SDOS/PROGRAMS/SDCUTILS/EXAMPLES/C (also for SDCC)\n");
        return;
    }
    (void)sdos_run_main(api, sdos_driver, "tcc");
}
