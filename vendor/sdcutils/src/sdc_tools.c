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
struct Args { const char* input; const char* output; int assembly_only, help, version, bad; };
static struct Args parse(int argc, char** argv, int allow_s) {
    struct Args a = {0, 0, 0, 0, 0, 0};
    for (int i = 1; i < argc; i++) {
        const char* s = argv[i];
        if (sdc_streq(s, "-o") && i + 1 < argc) a.output = argv[++i];
        else if (s[0] == '-' && s[1] == 'o' && s[2]) a.output = s + 2;
        else if (allow_s && sdc_streq(s, "-S")) a.assembly_only = 1;
        else if (sdc_streq(s, "-h") || sdc_streq(s, "--help") || sdc_streq(s, "-?")) a.help = 1;
        else if (sdc_streq(s, "-v") || sdc_streq(s, "--version")) a.version = 1;
        else if (s[0] == '-' && s[1]) {
            sdc_err("unknown option "); sdc_err(s); sdc_err("\n"); a.bad = 1;
        } else if (!a.input) a.input = s;
        else { sdc_err("only one input file is supported: "); sdc_err(s); sdc_err("\n"); a.bad = 1; }
    }
    return a;
}

static const char* option_value(int argc, char** argv, int* i, const char* s, int skip) {
    if (s[skip]) return s + skip;
    if (*i + 1 < argc) return argv[++*i];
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
    static const char* defines[64]; static const char* includes[32];
    struct SdcAsmOptions o; sdc_fill(&o, 0, sizeof(o));
    o.defines = defines; o.includes = includes;
    const char* input = 0; const char* output_arg = 0;
    int help = 0, version = 0, bad = 0, quiet = 0, format_set = 0;
    for (int i = 1; i < argc; i++) {
        const char* s = argv[i];
        if (sdc_streq(s, "-o") || (s[0] == '-' && s[1] == 'o' && s[2])) output_arg = option_value(argc, argv, &i, s, 2);
        else if (sdc_streq(s, "-h") || sdc_streq(s, "--help") || sdc_streq(s, "-?")) help = 1;
        else if (sdc_streq(s, "-v") || sdc_streq(s, "--version")) version = 1;
        else if (sdc_streq(s, "-q") || sdc_streq(s, "--quiet")) quiet = 1;
        else if (s[0] == '-' && s[1] == 'f') {
            const char* f = option_value(argc, argv, &i, s, 2); int bits = 0;
            int fmt = f ? format_of(f, &bits) : -1;
            if (fmt < 0) { sdc_err("SDCASM: unknown format (sdos, elf64, elf32, bin)\n"); bad = 1; }
            else { o.format = fmt; format_set = 1; if (bits) o.bits = bits; }
        } else if (sdc_strneq(s, "--format=", 9)) {
            int bits = 0, fmt = format_of(s + 9, &bits);
            if (fmt < 0) { sdc_err("SDCASM: unknown format\n"); bad = 1; } else { o.format = fmt; format_set = 1; }
        } else if (sdc_streq(s, "-m32")) { if (!format_set) o.format = SDC_FMT_ELF32; o.bits = 32; format_set = 1; }
        else if (sdc_streq(s, "-m64")) { if (!format_set) o.format = SDC_FMT_ELF64; o.bits = 64; format_set = 1; }
        else if (sdc_streq(s, "-m16")) { o.bits = 16; }
        else if (sdc_streq(s, "-masm=att") || sdc_streq(s, "--syntax=att") || sdc_streq(s, "--att")) o.att = 1;
        else if (sdc_streq(s, "-masm=intel") || sdc_streq(s, "--syntax=intel") || sdc_streq(s, "--intel")) o.att = 0;
        else if (s[0] == '-' && (s[1] == 'D' || s[1] == 'd')) {
            const char* d = option_value(argc, argv, &i, s, 2);
            if (d && o.ndefines < 64) defines[o.ndefines++] = d;
        } else if (s[0] == '-' && (s[1] == 'I' || s[1] == 'i')) {
            const char* d = option_value(argc, argv, &i, s, 2);
            if (d && o.nincludes < 32) includes[o.nincludes++] = d;
        } else if (sdc_streq(s, "-F") || sdc_streq(s, "-l") || sdc_streq(s, "-L") || sdc_streq(s, "-P") || sdc_streq(s, "-MF")) { i++; }
        else if (s[0] == '-' && (s[1] == 'g' || s[1] == 'w' || s[1] == 'W' || s[1] == 'O' || s[1] == 'X' || s[1] == 'F')) {}
        else if (s[0] == '-' && s[1]) { sdc_err("SDCASM: unknown option "); sdc_err(s); sdc_err("\n"); bad = 1; }
        else if (!input) input = s;
        else { sdc_err("SDCASM: only one input file is supported: "); sdc_err(s); sdc_err("\n"); bad = 1; }
    }
    if (version) { sdc_out("SDC_ASM_COMPILER " SDC_VERSION " (x86 16/32/64-bit; NASM-style or AT&T syntax; sdos, elf64, elf32, bin)\n"); return 0; }
    if (help || !input || bad) {
        sdc_out("SDC_ASM_COMPILER " SDC_VERSION ": x86 assembler (16/32/64-bit)\n"
                "  SDCASM HELLO.ASM              assemble an SDOS app (HELLO.BIN) in the current folder\n"
                "  SDCASM A.ASM -o OUT.BIN       choose the output\n"
                "  -f sdos|elf64|elf32|bin       output: SDOS app (default), ELF objects, flat binary\n"
                "  -m32 / -m64                   ELF32 / ELF64 object\n"
                "  -masm=att | -masm=intel       AT&T (GNU as) or NASM-style Intel syntax (default)\n"
                "  -D NAME[=VALUE]  -I DIR/      defines and include folders, as in NASM\n"
                "SDOS apps: global _start is called with struct KernelApi* in rdi; API_<function>\n"
                "offsets into KernelApi are built in (%include \"SDOSAPI.INC\" is optional).\n");
        return bad ? 1 : 0;
    }
    char* source = 0; sdc_size size = 0;
    if (sdc_read_file(input, &source, &size)) { sdc_err("SDCASM: cannot read "); sdc_err(input); sdc_err("\n"); return 1; }
    char output[512];
    if (output_arg) { sdc_size n = sdc_strlen(output_arg); if (n >= sizeof(output)) n = sizeof(output) - 1; sdc_copy(output, output_arg, n); output[n] = 0; }
    else out_name(input, o.format == SDC_FMT_SDOS ? sdc_host_bin_ext() : o.format == SDC_FMT_BIN ? ".bin" : ".o", output, sizeof(output));
    struct SdcBuf object = {0}, errors = {0};
    int count = sdc_assemble_ex(source, size, input, &o, &object, &errors);
    sdc_free(source);
    report("SDCASM", &errors);
    int rc;
    if (count) rc = 1;
    else if (quiet || o.format != SDC_FMT_SDOS) {
        rc = object.failed || sdc_write_file(output, object.data, object.len);
        if (rc) { sdc_err("SDCASM: cannot write "); sdc_err(output); sdc_err("\n"); }
    } else rc = write_output("SDCASM", output, &object);
    sdc_buf_free(&object); sdc_buf_free(&errors);
    return rc;
}

int sdc_cc_main(int argc, char** argv) {
    struct Args a = parse(argc, argv, 1);
    if (a.version) { sdc_out("SDC_C_COMPILER " SDC_VERSION " (C subset, x86_64, SDOS app output)\n"); return 0; }
    if (a.help || !a.input || a.bad) {
        sdc_out("SDC_C_COMPILER " SDC_VERSION ": a small C compiler for SDOS apps\n"
                "  SDCC HELLO.C               compile HELLO.BIN in the current folder\n"
                "  SDCC A.C -o OUT.BIN        choose the output\n"
                "  SDCC -S A.C                write the assembly (A.ASM) instead\n"
                "C subset: no floating point or function pointers; printf, malloc, string\n"
                "functions are built in, and api->name(...) calls any KernelApi function.\n");
        return a.bad ? 1 : 0;
    }
    char* source = 0; sdc_size size = 0;
    if (sdc_read_file(a.input, &source, &size)) { sdc_err("SDCC: cannot read "); sdc_err(a.input); sdc_err("\n"); return 1; }
    char output[256];
    if (a.output) { sdc_size n = sdc_strlen(a.output); if (n >= sizeof(output)) n = sizeof(output) - 1; sdc_copy(output, a.output, n); output[n] = 0; }
    else {
        const char* ext = sdc_host_bin_ext();
        out_name(a.input, a.assembly_only ? (ext[1] == 'B' ? ".ASM" : ".asm") : ext, output, sizeof(output));
    }
    struct SdcBuf assembly = {0}, errors = {0}, object = {0};
    int count = sdc_compile_c(source, size, a.input, &assembly, &errors);
    sdc_free(source);
    int rc = 1;
    if (!count && a.assembly_only) rc = write_output("SDCC", output, &assembly);
    else if (!count) {
        count = sdc_assemble(assembly.data, assembly.len, "<generated assembly>", &object, &errors);
        if (count) sdc_buf_str(&errors, "SDCC: internal error: the generated assembly did not assemble (try -S)\n");
        else rc = write_output("SDCC", output, &object);
    }
    report("SDCC", &errors);
    sdc_buf_free(&assembly); sdc_buf_free(&errors); sdc_buf_free(&object);
    return rc;
}
