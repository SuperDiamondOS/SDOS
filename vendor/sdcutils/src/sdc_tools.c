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

int sdc_asm_main(int argc, char** argv) {
    struct Args a = parse(argc, argv, 0);
    if (a.version) { sdc_out("SDC_ASM_COMPILER " SDC_VERSION " (x86_64, NASM-style syntax, SDOS app output)\n"); return 0; }
    if (a.help || !a.input || a.bad) {
        sdc_out("SDC_ASM_COMPILER " SDC_VERSION ": x86_64 assembler for SDOS apps\n"
                "  SDCASM HELLO.ASM           assemble HELLO.BIN in the current folder\n"
                "  SDCASM A.ASM -o OUT.BIN    choose the output\n"
                "NASM-style Intel syntax. Output is an SDOS app (ELF64 object with a\n"
                "global _start, called with struct KernelApi* in rdi). API_<function>\n"
                "offsets into KernelApi are built in (%include \"SDOSAPI.INC\" is optional).\n");
        return a.bad ? 1 : 0;
    }
    char* source = 0; sdc_size size = 0;
    if (sdc_read_file(a.input, &source, &size)) { sdc_err("SDCASM: cannot read "); sdc_err(a.input); sdc_err("\n"); return 1; }
    char output[256];
    if (a.output) { sdc_size n = sdc_strlen(a.output); if (n >= sizeof(output)) n = sizeof(output) - 1; sdc_copy(output, a.output, n); output[n] = 0; }
    else out_name(a.input, sdc_host_bin_ext(), output, sizeof(output));
    struct SdcBuf object = {0}, errors = {0};
    int count = sdc_assemble(source, size, a.input, &object, &errors);
    sdc_free(source);
    report("SDCASM", &errors);
    int rc = count ? 1 : write_output("SDCASM", output, &object);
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
