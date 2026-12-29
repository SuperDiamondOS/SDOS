#ifndef SDC_H
#define SDC_H
/* SDC utilities: SDC_ASM_COMPILER (an assembler) and SDC_C_COMPILER (a small
   C compiler) for x86_64, i686 and arm32, shared by every host.

   Everything under src/ is freestanding C: no libc, no OS calls. A host
   layer supplies memory, files and console output (hosts/linux uses stdio,
   hosts/sdos uses the SDOS KernelApi). Both tools produce SDOS apps with a
   global _start that is called with struct KernelApi*:
     x86_64  ELF64 relocatable object the loader links; ring 3, api in rdi
     i686    ELF32 image at address 0 with its relocations; ring 3 when
             _start carries the 'SDR3' tag, api at [esp+4]
     arm32   the same image format, A32 code, api in r0 */

#include <stdarg.h>
typedef unsigned long sdc_size;
typedef unsigned char sdc_u8;
typedef long long sdc_i64;
typedef unsigned long long sdc_u64;

enum { SDC_X86_64, SDC_I686, SDC_ARM32 };   /* targets */

/* ---- host layer (hosts/<host>/) ---------------------------------------- */
void* sdc_alloc(sdc_size size);            /* uninitialised, 0 on failure */
void sdc_free(void* pointer);
/* Reads a whole file plus a terminating NUL. 0 on success. */
int sdc_read_file(const char* path, char** data, sdc_size* size);
int sdc_write_file(const char* path, const void* data, sdc_size size);
void sdc_out(const char* text);            /* standard output */
void sdc_err(const char* text);            /* diagnostics */

/* ---- helpers (src/sdc_util.c) ------------------------------------------ */
struct SdcBuf { char* data; sdc_size len, cap; int failed; };
void sdc_buf_put(struct SdcBuf* b, const void* data, sdc_size size);
void sdc_buf_byte(struct SdcBuf* b, int byte);
void sdc_buf_str(struct SdcBuf* b, const char* text);
void sdc_buf_num(struct SdcBuf* b, sdc_i64 value);
void sdc_buf_hex(struct SdcBuf* b, sdc_u64 value);
void sdc_buf_zero(struct SdcBuf* b, sdc_size size);
/* printf subset: %s %c %d (int) %D (sdc_i64) %x (sdc_u64 hex) %% */
void sdc_buf_fmt(struct SdcBuf* b, const char* format, ...);
void sdc_buf_vfmt(struct SdcBuf* b, const char* format, va_list args);
const char* sdc_buf_cstr(struct SdcBuf* b);   /* NUL-terminated view */
void sdc_buf_free(struct SdcBuf* b);
sdc_size sdc_strlen(const char* s);
int sdc_streq(const char* a, const char* b);
int sdc_strieq(const char* a, const char* b);
int sdc_strneq(const char* a, const char* b, sdc_size n);
void sdc_copy(void* dst, const void* src, sdc_size size);
void sdc_fill(void* dst, int value, sdc_size size);
void* sdc_zalloc(sdc_size size);
/* Grows *array (element size elem) to hold at least need elements. */
int sdc_grow(void** array, int* capacity, int need, sdc_size elem);

/* ---- assembler (src/sdc_asm.c) ----------------------------------------- */
enum { SDC_FMT_SDOS, SDC_FMT_ELF64, SDC_FMT_ELF32, SDC_FMT_BIN };
struct SdcAsmOptions {
    int target;                    /* SDC_X86_64 (0), SDC_I686 or SDC_ARM32 */
    int arm_arch;                  /* arm32: 6 (0 too) or 7 */
    int format;                    /* SDC_FMT_* */
    int bits;                      /* x86: 0: 64 or 32 for sdos/elf64/elf32, 16 for bin */
    int att;                       /* 1: AT&T (GNU as) syntax instead of NASM-style Intel */
    const char* const* defines;    /* "NAME" or "NAME=VALUE" */
    int ndefines;
    const char* const* includes;   /* %include search prefixes (like nasm -I) */
    int nincludes;
};
/* Assembles source into *out (format per options). Diagnostics are appended
   to *errors. Returns the number of errors. */
int sdc_assemble_ex(const char* source, sdc_size size, const char* name, const struct SdcAsmOptions* options,
                    struct SdcBuf* out, struct SdcBuf* errors);
/* NASM-style Intel syntax to an SDOS app object (sdos format, 64-bit). */
int sdc_assemble(const char* source, sdc_size size, const char* name, struct SdcBuf* out, struct SdcBuf* errors);

/* ---- C preprocessor (src/sdc_cpp.c) ------------------------------------ */
struct SdcCppOptions {
    int target;                    /* SDC_*: predefined macros and built-in headers; the code SDCC generates */
    int arm_arch;                  /* arm32: 6 (0 too) or 7 */
    int assembler;                 /* assembly source: '#' and unknown characters pass through */
    const char* const* defines;    /* "NAME", "NAME=VALUE", or "!NAME" to undefine */
    int ndefines;
    const char* const* includes;   /* -I folders, searched in order */
    int nincludes;
    const char* const* forced;     /* -include files */
    int nforced;
};
/* Preprocesses C into *out, with "# LINE "FILE"" markers. Returns the error count. */
int sdc_preprocess(const char* source, sdc_size size, const char* name, const struct SdcCppOptions* options,
                   struct SdcBuf* out, struct SdcBuf* errors);

/* ---- C compiler (src/sdc_cc.c) ----------------------------------------- */
struct SdcCcOptions {
    struct SdcCppOptions cpp;
    int object;                    /* 1: a plain ELF object (-c): no runtime, no main, extern/global symbols */
};
/* Compiles C into assembly text for sdc_assemble. Returns the error count. */
int sdc_compile_c(const char* source, sdc_size size, const char* name, struct SdcBuf* assembly, struct SdcBuf* errors);
int sdc_compile_c_ex(const char* source, sdc_size size, const char* name, const struct SdcCcOptions* options,
                     struct SdcBuf* assembly, struct SdcBuf* errors);

/* ---- command-line tools (src/sdc_tools.c) ------------------------------ */
int sdc_asm_main(int argc, char** argv);
int sdc_cc_main(int argc, char** argv);

#define SDC_VERSION "0.1"
#endif
