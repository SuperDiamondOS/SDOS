/* Command-line front ends shared by every host (SDOS wrappers, Linux
   binaries). File names: without -o the output goes to the current folder,
   named after the input with the host's app extension (.BIN on SDOS, .bin
   on Linux). */
#include "sdc.h"

const char* sdc_host_bin_ext(void);   /* host layer */

static void out_name(const char* input, const char* ext, char* out, sdc_size size) {
    const char* base = input;
    for (const char* p = input; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    sdc_size n = sdc_strlen(base), dot = n;
    for (sdc_size i = 0; i < n; i++) if (base[i] == '.') dot = i;
    if (!dot) dot = n;
    sdc_size e = sdc_strlen(ext);
    if (dot + e + 1 > size) dot = size - e - 1;
    sdc_copy(out, base, dot); sdc_copy(out + dot, ext, e + 1);
}
static void report(const char* tool, struct SdcBuf* errors) {
    if (errors->len) sdc_err(sdc_buf_cstr(errors));
    if (errors->failed) { sdc_err(tool); sdc_err(": out of memory\n"); }
}
static int write_output(const char* tool, const char* path, struct SdcBuf* data) {
    if (data->failed) { sdc_err(tool); sdc_err(": out of memory\n"); return 1; }
    if (sdc_write_file(path, data->data, data->len)) {
        sdc_err(tool); sdc_err(": cannot write "); sdc_err(path); sdc_err("\n");
        return 1;
    }
    sdc_out(tool); sdc_out(": wrote "); sdc_out(path); sdc_out("\n");
    return 0;
}
static const char* option_value(int argc, char** argv, int* i, const char* s, int skip) {
    if (s[skip]) return s + skip;
    if (*i + 1 < argc) return argv[++*i];
    return 0;
}
/* The target a tool compiles for by default: on SDOS the machine it runs on;
   the Linux tools are cross tools for x86_64. */
static int default_target(void) {
#if defined(__SDOS__) && defined(SDOS_ARM32)
    return SDC_ARM32;
#elif defined(__SDOS__) && !defined(SDOS_X86_64)
    return SDC_I686;
#else
    return SDC_X86_64;
#endif
}
/* --target=x86_64|i686|arm32, -m32, -m64, -mcpu=, -march=. Returns 1 when s
   is one of them, -1 for an unknown target. */
static int target_option(const char* s, int* target, int* arm_arch) {
    if (sdc_strneq(s, "--target=", 9)) {
        s += 9;
        if (sdc_streq(s, "x86_64")) *target = SDC_X86_64;
        else if (sdc_streq(s, "i686") || sdc_streq(s, "i386")) *target = SDC_I686;
        else if (sdc_streq(s, "arm32") || sdc_streq(s, "arm") || sdc_strneq(s, "arm-", 4)) *target = SDC_ARM32;   /* arm-none-eabi */
        else return -1;
        return 1;
    }
    if (sdc_streq(s, "-m32")) { if (*target != SDC_ARM32) *target = SDC_I686; return 1; }
    if (sdc_streq(s, "-m64")) { *target = SDC_X86_64; return 1; }
    if (sdc_strneq(s, "-mcpu=", 6)) { *arm_arch = sdc_strneq(s + 6, "cortex-a", 8) ? 7 : 6; return 1; }
    if (sdc_strneq(s, "-march=armv", 11)) { *arm_arch = s[11] >= '7' && s[11] <= '9' ? 7 : 6; return 1; }
    return 0;
}
static int format_of(const char* f, int* bits) {
    if (sdc_streq(f, "elf64") || sdc_streq(f, "elf")) { if (f[3] == 0) { *bits = 32; return SDC_FMT_ELF32; } return SDC_FMT_ELF64; }
    if (sdc_streq(f, "elf32")) return SDC_FMT_ELF32;
    if (sdc_streq(f, "bin")) return SDC_FMT_BIN;
    if (sdc_streq(f, "sdos")) return SDC_FMT_SDOS;
    return -1;
}

int sdc_asm_main(int argc, char** argv) {
    static const char* defines[256]; static const char* includes[2048]; static const char* forced[16]; int nforced = 0;
    struct SdcAsmOptions o; sdc_fill(&o, 0, sizeof(o));
    o.defines = defines; o.includes = includes;
    const char* input = 0; const char* output_arg = 0; int object = 0;
    int help = 0, version = 0, bad = 0, quiet = 0, format_set = 0, targeted;
    o.target = default_target();
    for (int i = 1; i < argc; i++) {
        const char* s = argv[i];
        if (sdc_streq(s, "-o") || (s[0] == '-' && s[1] == 'o' && s[2])) output_arg = option_value(argc, argv, &i, s, 2);
        else if (sdc_streq(s, "-h") || sdc_streq(s, "--help") || sdc_streq(s, "-?")) help = 1;
        else if (sdc_streq(s, "-v") || sdc_streq(s, "--version")) version = 1;
        else if (sdc_streq(s, "-q") || sdc_streq(s, "--quiet")) quiet = 1;
        else if ((sdc_strneq(s, "--target=", 9) || sdc_strneq(s, "-mcpu=", 6) || sdc_strneq(s, "-march=", 7)) &&
                 (targeted = target_option(s, &o.target, &o.arm_arch)) != 0) {
            if (targeted < 0) { sdc_err("SDCASM: unknown target (x86_64, i686, arm32)\n"); bad = 1; }
        }
        else if (sdc_streq(s, "-c")) object = 1;
        else if (sdc_streq(s, "-isystem") || sdc_streq(s, "-iquote") || sdc_streq(s, "-idirafter")) {
            if (i + 1 < argc && o.nincludes < 2048) includes[o.nincludes++] = argv[++i];
        }
        else if (o.target == SDC_ARM32 && sdc_streq(s, "-include")) { if (i + 1 < argc && nforced < 16) forced[nforced++] = argv[++i]; }
        /* arm32: a build passes .S files with the C compiler's options */
        else if (o.target == SDC_ARM32 && ((s[0] == '-' && s[1] == 'f' && s[2] && format_of(s + 2, &(int){0}) < 0) || sdc_streq(s, "-marm") ||
                 sdc_streq(s, "-mno-unaligned-access") || sdc_streq(s, "-mfloat-abi=soft") || sdc_streq(s, "-mno-movt") ||
                 sdc_strneq(s, "-std=", 5) || sdc_strneq(s, "-nostd", 6) || (s[0] == '-' && s[1] == 'U'))) {}
        else if (s[0] == '-' && s[1] == 'f') {
            const char* f = option_value(argc, argv, &i, s, 2); int bits = 0;
            int fmt = f ? format_of(f, &bits) : -1;
            if (fmt < 0) { sdc_err("SDCASM: unknown format (sdos, elf64, elf32, bin)\n"); bad = 1; }
            else { o.format = fmt; format_set = 1; if (bits) o.bits = bits; }
        } else if (sdc_strneq(s, "--format=", 9)) {
            int bits = 0, fmt = format_of(s + 9, &bits);
            if (fmt < 0) { sdc_err("SDCASM: unknown format\n"); bad = 1; } else { o.format = fmt; format_set = 1; }
        } else if (sdc_streq(s, "-m32")) { if (!format_set) o.format = SDC_FMT_ELF32; o.bits = 32; format_set = 1; if (o.target == SDC_X86_64) o.target = SDC_I686; }
        else if (sdc_streq(s, "-m64")) { if (!format_set) o.format = SDC_FMT_ELF64; o.bits = 64; format_set = 1; o.target = SDC_X86_64; }
        else if (sdc_streq(s, "-m16")) { o.bits = 16; }
        else if (sdc_streq(s, "-masm=att") || sdc_streq(s, "--syntax=att") || sdc_streq(s, "--att")) o.att = 1;
        else if (sdc_streq(s, "-masm=intel") || sdc_streq(s, "--syntax=intel") || sdc_streq(s, "--intel")) o.att = 0;
        else if (s[0] == '-' && (s[1] == 'D' || s[1] == 'd')) {
            const char* d = option_value(argc, argv, &i, s, 2);
            if (d && o.ndefines < 256) defines[o.ndefines++] = d;
        } else if (s[0] == '-' && (s[1] == 'I' || s[1] == 'i')) {
            const char* d = option_value(argc, argv, &i, s, 2);
            if (d && o.nincludes < 2048) includes[o.nincludes++] = d;
        } else if (sdc_streq(s, "-F") || sdc_streq(s, "-l") || sdc_streq(s, "-L") || sdc_streq(s, "-P") || sdc_streq(s, "-MF")) { i++; }
        else if (s[0] == '-' && (s[1] == 'g' || s[1] == 'w' || s[1] == 'W' || s[1] == 'O' || s[1] == 'X' || s[1] == 'F')) {}
        else if (s[0] == '-' && s[1]) { sdc_err("SDCASM: unknown option "); sdc_err(s); sdc_err("\n"); bad = 1; }
        else if (!input) input = s;
        else { sdc_err("SDCASM: only one input file is supported: "); sdc_err(s); sdc_err("\n"); bad = 1; }
    }
    if (object && !format_set) o.format = o.target == SDC_X86_64 ? SDC_FMT_ELF64 : SDC_FMT_ELF32;
    /* an ELF format names its machine too */
    if (o.target != SDC_ARM32 && o.format == SDC_FMT_ELF64) o.target = SDC_X86_64;
    if (version) { sdc_out("SDC_ASM_COMPILER " SDC_VERSION " (x86 16/32/64-bit: NASM-style or AT&T syntax; arm32: GNU syntax; sdos, elf64, elf32, bin)\n"); return 0; }
    if (help || !input || bad) {
        sdc_out("SDC_ASM_COMPILER " SDC_VERSION ": x86 (16/32/64-bit) and arm32 assembler\n"
                "  SDCASM HELLO.ASM              assemble an SDOS app (HELLO.BIN) in the current folder\n"
                "  SDCASM A.ASM -o OUT.BIN       choose the output\n"
                "  --target=x86_64|i686|arm32    the machine to assemble for\n"
                "  -f sdos|elf64|elf32|bin       output: SDOS app (default), ELF objects, flat binary\n"
                "  -m32 / -m64 / -c              ELF32 / ELF64 object / object for the target\n"
                "  -masm=att | -masm=intel       AT&T (GNU as) or NASM-style Intel syntax (default)\n"
                "  -D NAME[=VALUE]  -I DIR/      defines and include folders, as in NASM\n"
                "SDOS apps: global _start is called with struct KernelApi* in rdi (i686: [esp+4],\n"
                "arm32: r0); API_<function> offsets into KernelApi are built in\n"
                "(%include \"SDOSAPI.INC\" is optional).\n"
                "arm32 code is GNU syntax (A32, ARMv6/v7 without VFP); NASM syntax is x86 only.\n");
        return bad ? 1 : 0;
    }
    char* source = 0; sdc_size size = 0;
    if (sdc_read_file(input, &source, &size)) { sdc_err("SDCASM: cannot read "); sdc_err(input); sdc_err("\n"); return 1; }
    char output[512];
    if (output_arg) { sdc_size n = sdc_strlen(output_arg); if (n >= sizeof(output)) n = sizeof(output) - 1; sdc_copy(output, output_arg, n); output[n] = 0; }
    else out_name(input, o.format == SDC_FMT_SDOS ? sdc_host_bin_ext() : o.format == SDC_FMT_BIN ? ".bin" : ".o", output, sizeof(output));
    struct SdcBuf code = {0}, errors = {0};
    int count = 0; sdc_size length = sdc_strlen(input);
    if (o.target == SDC_ARM32 && length > 2 && input[length - 2] == '.' && input[length - 1] == 'S') {   /* .S: C preprocessor first, as gcc does */
        struct SdcCppOptions cpp; sdc_fill(&cpp, 0, sizeof(cpp));
        struct SdcBuf text = {0};
        static const char* cpp_defines[257];
        cpp.target = o.target; cpp.arm_arch = o.arm_arch; cpp.includes = includes; cpp.nincludes = o.nincludes; cpp.defines = cpp_defines;
        cpp_defines[cpp.ndefines++] = "__ASSEMBLER__";
        for (int i = 0; i < o.ndefines; i++) cpp_defines[cpp.ndefines++] = defines[i];
        o.ndefines = 0; cpp.assembler = 1; cpp.forced = forced; cpp.nforced = nforced;
        count = sdc_preprocess(source, size, input, &cpp, &text, &errors);
        if (!count) count = sdc_assemble_ex(text.data, text.len, input, &o, &code, &errors);
        sdc_buf_free(&text);
    } else count = sdc_assemble_ex(source, size, input, &o, &code, &errors);
    sdc_free(source);
    report("SDCASM", &errors);
    int rc;
    if (count) rc = 1;
    else if (quiet || o.format != SDC_FMT_SDOS) {
        rc = code.failed || sdc_write_file(output, code.data, code.len);
        if (rc) { sdc_err("SDCASM: cannot write "); sdc_err(output); sdc_err("\n"); }
    } else rc = write_output("SDCASM", output, &code);
    sdc_buf_free(&code); sdc_buf_free(&errors);
    return rc;
}

/* gcc options that take a separate value and do not matter to SDCC */
static int skips_value(const char* s) {
    static const char* const list[] = {"-MF", "-MT", "-MQ", "-iprefix", "-imacros", "-x", "-Xlinker", "-T", 0};
    for (int i = 0; list[i]; i++) if (sdc_streq(s, list[i])) return 1;
    return 0;
}

int sdc_cc_main(int argc, char** argv) {
    /* SDOS builds pass one -I per header folder: hundreds of them */
    static const char* defines[256]; static const char* includes[2048]; static const char* forced[16];
    static char undefs[64][64];
    struct SdcCcOptions o; sdc_fill(&o, 0, sizeof(o));
    o.cpp.defines = defines; o.cpp.includes = includes; o.cpp.forced = forced;
    const char* input = 0; const char* output_arg = 0;
    int help = 0, version = 0, bad = 0, assembly_only = 0, preprocess_only = 0, nundefs = 0, targeted;
    o.cpp.target = default_target();
    for (int i = 1; i < argc; i++) {
        const char* s = argv[i];
        if (sdc_streq(s, "-o") || (s[0] == '-' && s[1] == 'o' && s[2])) output_arg = option_value(argc, argv, &i, s, 2);
        else if (sdc_streq(s, "-S")) assembly_only = 1;
        else if (sdc_streq(s, "-E")) preprocess_only = 1;
        else if (sdc_streq(s, "-c")) o.object = 1;
        else if (sdc_streq(s, "-h") || sdc_streq(s, "--help") || sdc_streq(s, "-?")) help = 1;
        else if (sdc_streq(s, "-v") || sdc_streq(s, "--version")) version = 1;
        else if (s[0] == '-' && s[1] == 'D') { const char* d = option_value(argc, argv, &i, s, 2); if (d && o.cpp.ndefines < 256) defines[o.cpp.ndefines++] = d; }
        else if (s[0] == '-' && s[1] == 'U') {
            const char* d = option_value(argc, argv, &i, s, 2);
            if (d && nundefs < 64 && o.cpp.ndefines < 256) {
                sdc_size n = sdc_strlen(d); if (n > 62) n = 62;
                undefs[nundefs][0] = '!'; sdc_copy(undefs[nundefs] + 1, d, n); undefs[nundefs][n + 1] = 0;
                defines[o.cpp.ndefines++] = undefs[nundefs++];
            }
        }
        else if (s[0] == '-' && s[1] == 'I') { const char* d = option_value(argc, argv, &i, s, 2); if (d && o.cpp.nincludes < 2048) includes[o.cpp.nincludes++] = d; }
        else if (sdc_streq(s, "-iquote") || sdc_streq(s, "-isystem") || sdc_streq(s, "-idirafter")) {
            if (i + 1 < argc && o.cpp.nincludes < 2048) includes[o.cpp.nincludes++] = argv[++i];
        }
        else if (sdc_strneq(s, "-isystem", 8) || sdc_strneq(s, "-iquote", 7)) {
            if (o.cpp.nincludes < 2048) includes[o.cpp.nincludes++] = s + (s[2] == 's' ? 8 : 7);
        }
        else if (sdc_streq(s, "-include")) { if (i + 1 < argc && o.cpp.nforced < 16) forced[o.cpp.nforced++] = argv[++i]; }
        else if ((targeted = target_option(s, &o.cpp.target, &o.cpp.arm_arch)) != 0) {
            if (targeted < 0) { sdc_err("SDCC: unknown target (x86_64, i686, arm32)\n"); bad = 1; }
        }
        else if (skips_value(s)) i++;
        /* code generation, warning, language and dependency options: accepted, ignored */
        else if (s[0] == '-' && (s[1] == 'f' || s[1] == 'W' || s[1] == 'O' || s[1] == 'g' || s[1] == 'm' || s[1] == 'M' ||
                                 sdc_strneq(s, "-std=", 5) || sdc_strneq(s, "-no", 3) || sdc_streq(s, "-pipe") || sdc_streq(s, "-w") || sdc_streq(s, "-pedantic") ||
                                 sdc_streq(s, "-static") || sdc_streq(s, "-ansi"))) {}
        else if (s[0] == '-' && s[1]) { sdc_err("SDCC: unknown option "); sdc_err(s); sdc_err("\n"); bad = 1; }
        else if (!input) input = s;
        else { sdc_err("SDCC: only one input file is supported: "); sdc_err(s); sdc_err("\n"); bad = 1; }
    }
    if (version) { sdc_out("SDC_C_COMPILER " SDC_VERSION " (C subset; x86_64, i686, arm32; SDOS apps or ELF objects with -c)\n"); return 0; }
    if (help || !input || bad) {
        sdc_out("SDC_C_COMPILER " SDC_VERSION ": a small C compiler for SDOS\n"
                "  SDCC HELLO.C               compile an SDOS app (HELLO.BIN) in the current folder\n"
                "  SDCC A.C -o OUT.BIN        choose the output\n"
                "  SDCC -S A.C                write the assembly (A.ASM) instead\n"
                "  SDCC -c A.C -o A.O         an ELF object (no runtime), like gcc -c\n"
                "  SDCC -E A.C                preprocess only\n"
                "  --target=x86_64|i686|arm32 the machine to compile for (also -m64, -m32);\n"
                "                             -mcpu=cortex-a... selects ARMv7 instead of ARMv6\n"
                "  -I DIR  -D NAME[=VALUE]  -U NAME  -include FILE   as in gcc; other gcc options are ignored\n"
                "C subset: no floating point or function pointers. Apps get printf, malloc and\n"
                "string functions built in, and api->name(...) calls any KernelApi function.\n");
        return bad ? 1 : 0;
    }
    char* source = 0; sdc_size size = 0;
    if (sdc_read_file(input, &source, &size)) { sdc_err("SDCC: cannot read "); sdc_err(input); sdc_err("\n"); return 1; }
    char output[512];
    const char* ext = sdc_host_bin_ext();
    if (output_arg) { sdc_size n = sdc_strlen(output_arg); if (n >= sizeof(output)) n = sizeof(output) - 1; sdc_copy(output, output_arg, n); output[n] = 0; }
    else out_name(input, preprocess_only ? ".i" : assembly_only ? (ext[1] == 'B' ? ".ASM" : ".asm") : o.object ? ".o" : ext, output, sizeof(output));
    struct SdcBuf assembly = {0}, errors = {0}, object = {0};
    int rc = 1;
    if (preprocess_only) {
        int count = sdc_preprocess(source, size, input, &o.cpp, &assembly, &errors);
        if (!count) { if (output_arg) rc = write_output("SDCC", output, &assembly); else { sdc_out(sdc_buf_cstr(&assembly)); rc = 0; } }
        sdc_free(source);
        report("SDCC", &errors);
        sdc_buf_free(&assembly); sdc_buf_free(&errors);
        return rc;
    }
    int count = sdc_compile_c_ex(source, size, input, &o, &assembly, &errors);
    sdc_free(source);
    if (!count && assembly_only) rc = write_output("SDCC", output, &assembly);
    else if (!count) {
        struct SdcAsmOptions ao; sdc_fill(&ao, 0, sizeof(ao));
        ao.target = o.cpp.target; ao.arm_arch = o.cpp.arm_arch;
        ao.format = !o.object ? SDC_FMT_SDOS : ao.target == SDC_X86_64 ? SDC_FMT_ELF64 : SDC_FMT_ELF32;
        count = sdc_assemble_ex(assembly.data, assembly.len, "<generated assembly>", &ao, &object, &errors);
        if (count) sdc_buf_str(&errors, "SDCC: internal error: the generated assembly did not assemble (try -S)\n");
        else if (o.object) {
            rc = object.failed || sdc_write_file(output, object.data, object.len);
            if (rc) { sdc_err("SDCC: cannot write "); sdc_err(output); sdc_err("\n"); }
        } else rc = write_output("SDCC", output, &object);
    }
    report("SDCC", &errors);
    sdc_buf_free(&assembly); sdc_buf_free(&errors); sdc_buf_free(&object);
    return rc;
}
