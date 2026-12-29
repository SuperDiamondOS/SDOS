/* SDC_C_COMPILER: a small C compiler that emits assembly for SDC_ASM_COMPILER.

   The language is a practical subset of C:
     types      void, char, short, int, long (long long), signed/unsigned,
                pointers, arrays (also multi-dimensional), struct, union,
                enum, typedef; const/volatile/static/extern/register/inline
                are accepted
     statements if/else, while, do, for, switch/case/default, break,
                continue, return, blocks, asm("instruction")
     expressions all C operators except floating point, and struct values
                passed to or returned from functions; function pointers
                (int (*fp)(int), calls through pointers and struct members)
     functions  up to 6 parameters; "..." makes a function variadic and
                __va(n) reads its n-th register argument (0 = first)
     preprocessor  apps: #define NAME value (no parameters), #ifdef/#ifndef/
                #if <number>/#else/#endif/#undef; #include is ignored: the
                runtime below is always there
   SDOS access: the built-in pointer "api" is the struct KernelApi* the app
   was started with, so api->print("hi\n") calls KernelApi.print. Every
   KernelApi function is available by name.

   Object mode (sdcc -c, SdcCcOptions.object): the full C preprocessor in
   sdc_cpp.c runs first, there is no runtime or "api" built-in, and the
   output is a plain ELF64 object: non-static functions and variables are
   global symbols under their C names, undefined ones are extern. GNU
   __attribute__, __extension__ and _Static_assert are skipped. This is how
   the default build makes SDOS itself with it (files it cannot compile yet fall back
   to gcc, or clang for arm32).

   Targets (SdcCcOptions.cpp.target): x86_64, i686 and arm32. The x86_64
   code generation below is a simple stack machine (rax accumulator,
   temporaries on the stack), System V calling convention, rbp frames; the
   32-bit targets have theirs in sdc_cc32.h. */
#include "sdc.h"
#include "sdc_api_table.h"

/* ---- runtime: compiled in front of every program ----------------------- */
static const char prelude_types64[] =
"typedef unsigned long size_t; typedef long ssize_t; typedef long intptr_t; typedef unsigned long uintptr_t;\n"
"typedef signed char int8_t; typedef unsigned char uint8_t; typedef short int16_t; typedef unsigned short uint16_t;\n"
"typedef int int32_t; typedef unsigned int uint32_t; typedef long int64_t; typedef unsigned long uint64_t;\n";
static const char prelude_types32[] =
"typedef unsigned int size_t; typedef int ssize_t; typedef int intptr_t; typedef unsigned int uintptr_t;\n"
"typedef signed char int8_t; typedef unsigned char uint8_t; typedef short int16_t; typedef unsigned short uint16_t;\n"
"typedef int int32_t; typedef unsigned int uint32_t; typedef long long int64_t; typedef unsigned long long uint64_t;\n";
static const char prelude_exit[] =
"typedef int bool;\n"
"int main();\n"
"static long __sdc_exit_code;\n";
static const char* const prelude_exits[] = {
"void exit(int code) { __sdc_exit_code = code; asm(\"mov rsp, [rel __sdc_exit_sp]\"); asm(\"pop rbp\"); asm(\"ret\"); }\n",
"void exit(int code) { __sdc_exit_code = code; asm(\"mov esp, [__sdc_exit_sp]\"); asm(\"pop ebp\"); asm(\"ret\"); }\n",
"void exit(int code) { __sdc_exit_code = code; asm(\"ldr r0, =__sdc_exit_sp\"); asm(\"ldr sp, [r0]\"); asm(\"pop {r11, pc}\"); }\n"};
static const char prelude_common[] =
"int putchar(int c) { api->put_char(c); return c; }\n"
"int puts(char* s) { api->print(s); api->put_char(10); return 0; }\n"
"size_t strlen(char* s) { size_t n = 0; while (s[n]) n++; return n; }\n"
"int strcmp(char* a, char* b) { while (*a && *a == *b) { a++; b++; } return *(unsigned char*)a - *(unsigned char*)b; }\n"
"int strncmp(char* a, char* b, size_t n) { while (n && *a && *a == *b) { a++; b++; n--; } return n ? *(unsigned char*)a - *(unsigned char*)b : 0; }\n"
"char* strcpy(char* d, char* s) { char* r = d; while ((*d++ = *s++)); return r; }\n"
"char* strcat(char* d, char* s) { strcpy(d + strlen(d), s); return d; }\n"
"void* memset(void* p, int v, size_t n) { char* q = p; while (n--) *q++ = v; return p; }\n"
"void* memcpy(void* d, void* s, size_t n) { char* a = d; char* b = s; while (n--) *a++ = *b++; return d; }\n"
"int memcmp(void* x, void* y, size_t n) { unsigned char* a = x; unsigned char* b = y; while (n--) { if (*a != *b) return *a - *b; a++; b++; } return 0; }\n"
"void* malloc(size_t n) { return api->mem_alloc(n); }\n"
"void* calloc(size_t n, size_t m) { void* p = api->mem_alloc(n * m); if (p) memset(p, 0, n * m); return p; }\n"
"void* realloc(void* p, size_t n) { return api->mem_realloc(p, n); }\n"
"void free(void* p) { if (p) api->mem_free(p); }\n"
"int getchar(void) { return api->read_char(); }\n"
"int abs(int v) { return v < 0 ? -v : v; }\n"
"int atoi(char* s) { int v = 0; int neg = 0; while (*s == ' ') s++; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;\n"
"  while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return neg ? -v : v; }\n"
"static char __sdc_out[256]; static int __sdc_out_n;\n"
"static void __sdc_flush(void) { if (__sdc_out_n) { __sdc_out[__sdc_out_n] = 0; api->print(__sdc_out); __sdc_out_n = 0; } }\n"
"static void __sdc_put(int c) { if (__sdc_out_n == 255) __sdc_flush(); __sdc_out[__sdc_out_n++] = c; }\n";
static const char prelude_printf64[] =
"static void __sdc_num(unsigned long v, int base, int width, int zero, int upper) {\n"
"  char buf[24]; int n = 0;\n"
"  do { int d = v % base; buf[n++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10; v = v / base; } while (v);\n"
"  while (n < width && n < 24) buf[n++] = zero ? '0' : ' ';\n"
"  while (n) __sdc_put(buf[--n]); }\n"
"int printf(char* f, ...) {\n"
"  int arg = 1;\n"
"  while (*f) {\n"
"    if (*f != '%') { __sdc_put(*f++); continue; }\n"
"    f++;\n"
"    int zero = 0; int width = 0; int left = 0; int is_long = 0;\n"
"    if (*f == '-') { left = 1; f++; }\n"
"    if (*f == '0') { zero = 1; f++; }\n"
"    while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';\n"
"    while (*f == 'l' || *f == 'z' || *f == 'h') { if (*f != 'h') is_long = 1; f++; }\n"
"    if (*f == '%') { __sdc_put('%'); f++; continue; }\n"
"    if (!*f) break;\n"
"    long v = __va(arg); arg++;\n"
"    if (*f == 'd' || *f == 'i') { if (!is_long) v = (int)v; if (v < 0) { __sdc_put('-'); v = -v; if (width) width--; } __sdc_num(v, 10, width, zero, 0); }\n"
"    else if (*f == 'u') { if (!is_long) v = (unsigned)v; __sdc_num(v, 10, width, zero, 0); }\n"
"    else if (*f == 'x' || *f == 'X') { if (!is_long) v = (unsigned)v; __sdc_num(v, 16, width, zero, *f == 'X'); }\n"
"    else if (*f == 'p') { __sdc_put('0'); __sdc_put('x'); __sdc_num(v, 16, width, zero, 0); }\n"
"    else if (*f == 'c') __sdc_put(v);\n"
"    else if (*f == 's') { char* s = v; if (!s) s = \"(null)\"; int n = strlen(s);\n"
"      if (!left) while (n < width) { __sdc_put(' '); n++; }\n"
"      while (*s) __sdc_put(*s++);\n"
"      while (n < width) { __sdc_put(' '); n++; } }\n"
"    f++;\n"
"  }\n"
"  __sdc_flush();\n"
"  return 0;\n"
"}\n";
static const char prelude_printf32[] =
"static void __sdc_num(unsigned long long v, int base, int width, int zero, int upper, int minus) {\n"
"  char buf[24]; int n = 0; unsigned low;\n"
"  while (v >> 32) { int d = v % base; buf[n++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10; v = v / base; }\n"
"  low = v;\n"
"  if (minus && zero) { __sdc_put('-'); if (width) width--; }\n"
"  if (low || !n) do { int d = low % base; buf[n++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10; low = low / base; } while (low);\n"
"  if (minus && !zero) buf[n++] = '-';\n"
"  while (n < width && n < 24) buf[n++] = zero ? '0' : ' ';\n"
"  while (n) __sdc_put(buf[--n]); }\n"
"int printf(char* f, ...) {\n"
"  void* ap; __builtin_va_start(ap, f);\n"
"  while (*f) {\n"
"    if (*f != '%') { __sdc_put(*f++); continue; }\n"
"    f++;\n"
"    int zero = 0; int width = 0; int left = 0; int longs = 0;\n"
"    if (*f == '-') { left = 1; f++; }\n"
"    if (*f == '0') { zero = 1; f++; }\n"
"    while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';\n"
"    while (*f == 'l' || *f == 'z' || *f == 'h') { if (*f == 'l') longs++; f++; }\n"
"    if (*f == '%') { __sdc_put('%'); f++; continue; }\n"
"    if (!*f) break;\n"
"    if (*f == 'd' || *f == 'i') {\n"
"      long long v = longs > 1 ? __builtin_va_arg(ap, long long) : __builtin_va_arg(ap, int);\n"
"      __sdc_num(v < 0 ? -v : v, 10, width, zero, 0, v < 0); }\n"
"    else if (*f == 'u' || *f == 'x' || *f == 'X') {\n"
"      unsigned long long v = longs > 1 ? __builtin_va_arg(ap, unsigned long long) : __builtin_va_arg(ap, unsigned);\n"
"      __sdc_num(v, *f == 'u' ? 10 : 16, width, zero, *f == 'X', 0); }\n"
"    else {\n"
"      unsigned v = __builtin_va_arg(ap, unsigned);\n"
"      if (*f == 'p') { __sdc_put('0'); __sdc_put('x'); __sdc_num(v, 16, width, zero, 0, 0); }\n"
"      else if (*f == 'c') __sdc_put(v);\n"
"      else if (*f == 's') { char* s = (char*)v; if (!s) s = \"(null)\"; int n = strlen(s);\n"
"        if (!left) while (n < width) { __sdc_put(' '); n++; }\n"
"        while (*s) __sdc_put(*s++);\n"
"        while (n < width) { __sdc_put(' '); n++; } }\n"
"    }\n"
"    f++;\n"
"  }\n"
"  __sdc_flush();\n"
"  return 0;\n"
"}\n";
static const char prelude_start[] =
"static char* __sdc_argv[33]; static char __sdc_args[1024];\n"
"void __sdc_start(void) {\n"
"  char* s = api->get_command_line(); int n = 0; int argc = 1;\n"
"  if (s) while (*s && n < 1023) __sdc_args[n++] = *s++;\n"
"  __sdc_args[n] = 0; __sdc_argv[0] = \"app\";\n"
"  char* p = __sdc_args;\n"
"  while (*p && argc < 32) {\n"
"    while (*p == ' ') p++;\n"
"    if (!*p) break;\n"
"    if (*p == '\"') { p++; __sdc_argv[argc++] = p; while (*p && *p != '\"') p++; }\n"
"    else { __sdc_argv[argc++] = p; while (*p && *p != ' ') p++; }\n"
"    if (*p) *p++ = 0;\n"
"  }\n"
"  __sdc_argv[argc] = 0;\n"
"  __sdc_exit_code = main(argc, __sdc_argv);\n"
"}\n";

/* ---- data structures --------------------------------------------------- */
#define MAX_ARGS 16
enum { TY_VOID, TY_CHAR, TY_SHORT, TY_INT, TY_LONG, TY_PTR, TY_ARRAY, TY_STRUCT, TY_FUNC };
struct Member;
struct Type {
    int kind, size, align, is_unsigned;
    struct Type* base;            /* pointer/array element, function result */
    int length;                   /* array length, -1 if not given */
    struct Member* members; int is_union, complete;
    struct Type* params[MAX_ARGS]; int nparams, variadic;
    int is_bool;                  /* _Bool on the 32-bit targets */
    struct Type* origin;          /* 32-bit targets: the type this is a differently aligned copy of */
};
struct Member { const char* name; struct Type* type; int offset; struct Member* next; };

enum { TK_EOF, TK_IDENT, TK_NUM, TK_STR, TK_PUNCT };
struct Token {
    int kind, len, line, is_unsigned, is_long, is_llong, str_len;
    const char* text; const char* file;
    sdc_i64 value; char* str;
};

struct Var {
    const char* name; struct Type* type;
    int is_local, offset;         /* locals: address is rbp - offset */
    const char* label;            /* globals, static locals, functions */
    int is_enum, is_typedef, defined, used, scope, is_static, is_extern, is_weak;
    const char* asm_reg;          /* register T v asm("r0"): the register, for asm operands */
    char* fn_text; sdc_size fn_len;   /* object mode: a static function's code, emitted if referenced */
    sdc_i64 enum_value;
    struct Var* next;
};
struct Tag { const char* name; struct Type* type; int scope; struct Tag* next; };
struct Macro { const char* name; int len; const char* body; int body_len; struct Macro* next; };
struct Case { sdc_i64 value; int label; struct Case* next; };
struct Switch { struct Case* cases; int default_label; };

enum {
    N_NUM, N_STR, N_VAR, N_FRAME, N_MEMBER, N_DEREF, N_ADDR, N_ASSIGN, N_OPASSIGN, N_CAST,
    N_NEG, N_NOT, N_BITNOT, N_LAND, N_LOR, N_COND, N_COMMA, N_CALL, N_APICALL, N_VA,
    N_INC, N_POSTINC, N_CALLPTR, N_BUILTIN,
    N_ADD, N_SUB, N_MUL, N_DIV, N_MOD, N_AND, N_OR, N_XOR, N_SHL, N_SHR,
    N_EQ, N_NE, N_LT, N_LE, N_GT, N_GE
};
struct Node {
    int op, binop;                /* binop: N_ADD.. for N_OPASSIGN */
    struct Type* type;
    struct Node *l, *r, *c3, *args, *next;
    sdc_i64 value;                /* N_NUM, N_FRAME offset, N_INC delta, string index */
    struct Var* var; struct Member* member;
    int api, argc;
    struct Token* tok;
    struct Type* ftype;           /* N_CALLPTR: the called function's type */
};

struct Chunk { struct Chunk* next; sdc_size used, cap; };

struct Cc {
    struct SdcBuf* errors; int error_count;
    void* jump[5];
    struct Chunk* chunks;
    struct Token* toks; int ntoks, captoks, pos;
    struct Macro* macros;
    struct Var* vars; struct Tag* tags; int scope;
    struct Type *t_void, *t_char, *t_uchar, *t_short, *t_ushort, *t_int, *t_uint, *t_long, *t_ulong;
    struct Type *t_schar, *t_bool, *t_llong, *t_ullong;   /* on x86_64 the same as t_char, t_uchar, t_long, t_ulong */
    int target, ptr, arm, arm_arch;   /* SDC_*, pointer size, target is arm32 */
    int pool;                     /* arm32: instructions since the last literal pool */
    struct SdcBuf text, data, bss, rodata;
    struct SdcBuf* code;          /* the function being compiled */
    int labels, strings, statics;
    /* current function */
    struct Var* func; int frame, depth, ret_label, va_offset;
    int va_first;                 /* 32-bit targets: the first variable argument, from the frame pointer */
    int ret_ptr;                  /* frame slot of the hidden struct-return pointer */
    int break_label, continue_label;
    struct Switch* sw;
    int object;                   /* -c: plain ELF object, C names as symbols */
};
/* Assembly label for a file-scope name: SDOS apps prefix every name (so C
   names never collide with the runtime); objects use the C name itself for
   external linkage and a prefixed local label for static. */
static const char* sym_label(struct Cc* c, const char* name, int is_static);

/* ---- errors and memory ------------------------------------------------- */
static void fail_at(struct Cc* c, struct Token* t, const char* message, const char* detail, int detail_len) {
    c->error_count++;
    if (t) sdc_buf_fmt(c->errors, "%s:%d: error: %s", t->file, t->line, message);
    else sdc_buf_fmt(c->errors, "error: %s", message);
    if (detail) { sdc_buf_str(c->errors, " '"); sdc_buf_put(c->errors, detail, detail_len < 0 ? sdc_strlen(detail) : (sdc_size)detail_len); sdc_buf_byte(c->errors, '\''); }
    sdc_buf_byte(c->errors, '\n');
    __builtin_longjmp(c->jump, 1);
}
static struct Token* tok(struct Cc* c) { return &c->toks[c->pos]; }
static void fail(struct Cc* c, const char* message) { fail_at(c, tok(c), message, 0, 0); }
static void fail_tok(struct Cc* c, const char* message) {
    struct Token* t = tok(c);
    fail_at(c, t, message, t->kind == TK_EOF ? "end of file" : t->text, t->kind == TK_EOF ? -1 : t->len);
}
static void* alloc(struct Cc* c, sdc_size n) {
    n = (n + 15) & ~(sdc_size)15;
    if (!c->chunks || c->chunks->used + n > c->chunks->cap) {
        sdc_size cap = n > 60000 ? n : 65536;
        struct Chunk* k = sdc_alloc(sizeof(struct Chunk) + 16 + cap);
        if (!k) fail_at(c, 0, "out of memory", 0, 0);
        k->next = c->chunks; k->used = 0; k->cap = cap; c->chunks = k;
    }
    char* start = (char*)(((sdc_size)(c->chunks + 1) + 15) & ~(sdc_size)15);
    void* p = start + c->chunks->used;
    c->chunks->used += n;
    sdc_fill(p, 0, n);
    return p;
}
static char* dup_text(struct Cc* c, const char* s, int n) {
    char* d = alloc(c, (sdc_size)n + 1);
    sdc_copy(d, s, (sdc_size)n); d[n] = 0;
    return d;
}
static const char* sym_label(struct Cc* c, const char* name, int is_static) {
    struct SdcBuf b = {0};
    if (!c->object) sdc_buf_fmt(&b, "C_%s", name);
    else if (is_static) sdc_buf_fmt(&b, "S_%s", name);
    else sdc_buf_str(&b, name);
    const char* r = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
    sdc_buf_free(&b);
    return r;
}

/* ---- lexer + preprocessor ---------------------------------------------- */
static int is_alpha(int ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_'; }
static int is_digit(int ch) { return ch >= '0' && ch <= '9'; }
static int is_alnum(int ch) { return is_alpha(ch) || is_digit(ch); }
static int hex_value(int ch) { return is_digit(ch) ? ch - '0' : (ch | 32) >= 'a' && (ch | 32) <= 'f' ? (ch | 32) - 'a' + 10 : -1; }

static struct Token* new_token(struct Cc* c, int kind, const char* text, int len, int line, const char* file) {
    if (sdc_grow((void**)&c->toks, &c->captoks, c->ntoks + 2, sizeof(struct Token))) fail_at(c, 0, "out of memory", 0, 0);
    struct Token* t = &c->toks[c->ntoks++];
    sdc_fill(t, 0, sizeof(*t));
    t->kind = kind; t->text = text; t->len = len; t->line = line; t->file = file;
    return t;
}
static int escape(const char** p) {
    const char* s = *p;
    int ch = *s++;
    if (ch != '\\') { *p = s; return (unsigned char)ch; }
    ch = *s++;
    int v;
    switch (ch) {
    case 'n': v = 10; break; case 't': v = 9; break; case 'r': v = 13; break; case 'a': v = 7; break;
    case 'b': v = 8; break; case 'f': v = 12; break; case 'v': v = 11; break; case 'e': v = 27; break;
    case 'x': v = 0; while (hex_value(*s) >= 0) v = v * 16 + hex_value(*s++); break;
    default:
        if (ch >= '0' && ch <= '7') { v = ch - '0'; for (int i = 0; i < 2 && *s >= '0' && *s <= '7'; i++) v = v * 8 + *s++ - '0'; }
        else v = (unsigned char)ch;
    }
    *p = s;
    return v & 255;
}
static struct Macro* find_macro(struct Cc* c, const char* name, int len) {
    for (struct Macro* m = c->macros; m; m = m->next) if (m->len == len && sdc_strneq(m->name, name, (sdc_size)len)) return m;
    return 0;
}
static const char* const puncts[] = {"<<=", ">>=", "...", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
                                     "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", 0};

static void lex(struct Cc* c, const char* p, const char* end, const char* file, int line, int depth, int directives);

/* A '#' line; returns the position after it. skip: inside a false #if. */
static const char* directive(struct Cc* c, const char* p, const char* end, const char* file, int line, int* skip_stack, int* level) {
    const char* e = p;
    while (e < end && *e != '\n') { if (*e == '\\' && e + 1 < end && e[1] == '\n') e++; e++; }
    p++;
    while (p < e && (*p == ' ' || *p == '\t')) p++;
    const char* w = p; while (p < e && is_alnum(*p)) p++;
    int wn = (int)(p - w);
    while (p < e && (*p == ' ' || *p == '\t')) p++;
    int skipping = *level > 0 && skip_stack[*level - 1];
    struct Token here = {0}; here.file = file; here.line = line;
#define IS(word) (wn == (int)sizeof(word) - 1 && sdc_strneq(w, word, sizeof(word) - 1))
    if (IS("ifdef") || IS("ifndef") || IS("if")) {
        if (*level >= 32) fail_at(c, &here, "#if nested too deeply", 0, 0);
        int value;
        if (IS("if")) {
            if (!is_digit(*p)) { if (!skipping) fail_at(c, &here, "#if supports only a number (use #ifdef)", 0, 0); value = 0; }
            else value = *p != '0';
        } else {
            const char* n = p; while (p < e && is_alnum(*p)) p++;
            value = find_macro(c, n, (int)(p - n)) != 0;
            if (w[2] == 'n') value = !value;
        }
        skip_stack[(*level)++] = skipping || !value;
        return e;
    }
    if (IS("else")) {
        if (!*level) fail_at(c, &here, "#else without #if", 0, 0);
        int outer = *level > 1 && skip_stack[*level - 2];
        skip_stack[*level - 1] = outer || !skip_stack[*level - 1];
        return e;
    }
    if (IS("endif")) {
        if (!*level) fail_at(c, &here, "#endif without #if", 0, 0);
        (*level)--;
        return e;
    }
    if (skipping) return e;
    if (IS("define")) {
        const char* n = p; while (p < e && is_alnum(*p)) p++;
        if (p == n) fail_at(c, &here, "#define needs a name", 0, 0);
        if (p < e && *p == '(') fail_at(c, &here, "macros with parameters are not supported", n, (int)(p - n));
        struct Macro* m = alloc(c, sizeof(*m));
        m->name = n; m->len = (int)(p - n);
        while (p < e && (*p == ' ' || *p == '\t')) p++;
        m->body = p; m->body_len = (int)(e - p);
        m->next = c->macros; c->macros = m;
        return e;
    }
    if (IS("undef")) {
        const char* n = p; while (p < e && is_alnum(*p)) p++;
        struct Macro* m = find_macro(c, n, (int)(p - n));
        if (m) m->len = 0;
        return e;
    }
    if (IS("include") || IS("pragma") || IS("error") || !wn) {
        if (IS("error")) fail_at(c, &here, "#error", p, (int)(e - p));
        return e;
    }
#undef IS
    fail_at(c, &here, "unsupported preprocessor directive", w, wn);
    return e;
}

static void lex(struct Cc* c, const char* p, const char* end, const char* file, int line, int depth, int directives) {
    int skip_stack[32]; int level = 0;
    int line_start = 1;
    while (p < end) {
        char ch = *p;
        if (ch == '\n') { line++; line_start = 1; p++; continue; }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\f' || ch == '\v') { p++; continue; }
        if (ch == '\\' && p + 1 < end && p[1] == '\n') { p += 2; line++; continue; }
        if (ch == '/' && p + 1 < end && p[1] == '/') { while (p < end && *p != '\n') p++; continue; }
        if (ch == '/' && p + 1 < end && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') line++; p++; }
            p += 2;
            continue;
        }
        if (ch == '#' && line_start && directives == 2) {
            /* preprocessed input: only line markers, # LINE "FILE" */
            const char* q = p + 1; while (q < end && (*q == ' ' || *q == '\t')) q++;
            if (q < end && is_digit(*q)) {
                int n = 0; while (q < end && is_digit(*q)) n = n * 10 + *q++ - '0';
                while (q < end && (*q == ' ' || *q == '\t')) q++;
                if (q < end && *q == '"') {
                    const char* s = ++q; while (q < end && *q != '"' && *q != '\n') q++;
                    file = dup_text(c, s, (int)(q - s));
                }
                line = n - 1;
            }
            while (p < end && *p != '\n') p++;
            continue;
        }
        if (ch == '#' && line_start && directives) {
            const char* e = directive(c, p, end, file, line, skip_stack, &level);
            for (const char* q = p; q < e; q++) if (*q == '\n') line++;
            p = e;
            continue;
        }
        line_start = 0;
        if (level && skip_stack[level - 1]) { while (p < end && *p != '\n') p++; continue; }
        const char* start = p;
        if (is_alpha(ch)) {
            while (p < end && is_alnum(*p)) p++;
            struct Macro* m = find_macro(c, start, (int)(p - start));
            if (m && depth < 32) { lex(c, m->body, m->body + m->body_len, file, line, depth + 1, 0); continue; }
            if (m) { struct Token here = {0}; here.file = file; here.line = line; fail_at(c, &here, "macro expands into itself", start, (int)(p - start)); }
            new_token(c, TK_IDENT, start, (int)(p - start), line, file);
            continue;
        }
        if (is_digit(ch) || (ch == '.' && p + 1 < end && is_digit(p[1]))) {
            sdc_u64 v = 0; int base = 10;
            if (ch == '0' && p + 1 < end && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
            else if (ch == '0' && p + 1 < end && (p[1] == 'b' || p[1] == 'B')) { base = 2; p += 2; }
            else if (ch == '0') base = 8;
            for (; p < end; p++) {
                int d = hex_value(*p);
                if (d < 0 || d >= base) break;
                v = v * (sdc_u64)base + (sdc_u64)d;
            }
            struct Token* t = new_token(c, TK_NUM, start, 0, line, file);
            int longs = 0;
            if (p < end && (*p == '.' || ((*p == 'e' || *p == 'E') && base == 10))) {
                t->len = (int)(p - start + 1); c->pos = c->ntoks - 1;
                fail_tok(c, "floating point is not supported");
            }
            while (p < end && (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L')) {
                if (*p == 'u' || *p == 'U') t->is_unsigned = 1; else { t->is_long = 1; longs++; }
                p++;
            }
            if (p < end && is_alnum(*p)) { t->len = (int)(p - start + 1); c->pos = c->ntoks - 1; fail_tok(c, "bad number"); }
            t->len = (int)(p - start); t->value = (sdc_i64)v;
            if (c->ptr == 4) {   /* the first of int, unsigned (not for decimal), long long that holds it */
                if (v > 0x7fffffffULL && v <= 0xffffffffULL && base != 10 && longs < 2) t->is_unsigned = 1;
                if (v > 0x7fffffffffffffffULL) t->is_unsigned = 1;
                if (longs > 1 || v > (t->is_unsigned ? 0xffffffffULL : 0x7fffffffULL)) t->is_llong = 1;
                continue;
            }
            if (v > 0x7fffffffULL && !(t->is_unsigned && v <= 0xffffffffULL)) t->is_long = 1;
            continue;
        }
        if (ch == '\'') {
            p++;
            const char* q = p;
            int v = escape(&q);
            if (q >= end || *q != '\'') { struct Token here = {0}; here.file = file; here.line = line; fail_at(c, &here, "bad character constant", 0, 0); }
            p = q + 1;
            struct Token* t = new_token(c, TK_NUM, start, (int)(p - start), line, file);
            t->value = c->arm ? v : (signed char)v;
            continue;
        }
        if (ch == '"') {
            /* adjacent literals are joined by the parser */
            p++;
            const char* q = p; int n = 0;
            while (q < end && *q != '"' && *q != '\n') { escape(&q); n++; }
            if (q >= end || *q != '"') { struct Token here = {0}; here.file = file; here.line = line; fail_at(c, &here, "unterminated string", 0, 0); }
            char* s = alloc(c, (sdc_size)n + 1);
            q = p; n = 0;
            while (*q != '"') s[n++] = (char)escape(&q);
            p = q + 1;
            struct Token* t = new_token(c, TK_STR, start, (int)(p - start), line, file);
            t->str = s; t->str_len = n;
            continue;
        }
        int matched = 0;
        for (int i = 0; puncts[i]; i++) {
            int n = (int)sdc_strlen(puncts[i]);
            if (p + n <= end && sdc_strneq(p, puncts[i], (sdc_size)n)) { new_token(c, TK_PUNCT, p, n, line, file); p += n; matched = 1; break; }
        }
        if (matched) continue;
        const char* single = "+-*/%&|^~!<>=?:;,.()[]{}";
        for (const char* s = single; *s; s++) if (*s == ch) matched = 1;
        if (!matched) {
            struct Token here = {0}; here.file = file; here.line = line;
            fail_at(c, &here, "unexpected character", p, 1);
        }
        new_token(c, TK_PUNCT, p, 1, line, file);
        p++;
    }
    if (level && directives) { struct Token here = {0}; here.file = file; here.line = line; fail_at(c, &here, "missing #endif", 0, 0); }
}

/* ---- tokens ------------------------------------------------------------ */
static int equal(struct Token* t, const char* s) {
    return (t->kind == TK_PUNCT || t->kind == TK_IDENT) && (sdc_size)t->len == sdc_strlen(s) && sdc_strneq(t->text, s, (sdc_size)t->len);
}
static int is(struct Cc* c, const char* s) { return equal(tok(c), s); }
static int is_next(struct Cc* c, const char* s) { return c->pos + 1 < c->ntoks && equal(&c->toks[c->pos + 1], s); }
static struct Token* next(struct Cc* c) { struct Token* t = tok(c); if (t->kind != TK_EOF) c->pos++; return t; }
static int accept(struct Cc* c, const char* s) { if (is(c, s)) { c->pos++; return 1; } return 0; }
static void expect(struct Cc* c, const char* s) {
    if (accept(c, s)) return;
    char message[48] = "expected '";
    sdc_size n = sdc_strlen(message), k = sdc_strlen(s);
    sdc_copy(message + n, s, k); message[n + k] = '\''; message[n + k + 1] = 0;
    fail_tok(c, message);
}
static const char* ident(struct Cc* c) {
    struct Token* t = tok(c);
    if (t->kind != TK_IDENT) fail_tok(c, "expected a name");
    c->pos++;
    return dup_text(c, t->text, t->len);
}

/* ---- types ------------------------------------------------------------- */
static struct Type* new_type(struct Cc* c, int kind, int size, int align) {
    struct Type* t = alloc(c, sizeof(*t));
    t->kind = kind; t->size = size; t->align = align; t->complete = 1;
    return t;
}
static struct Type* pointer_to(struct Cc* c, struct Type* base) {
    struct Type* t = new_type(c, TY_PTR, c->ptr, c->ptr);
    t->base = base; t->is_unsigned = 1;
    return t;
}
static struct Type* array_of(struct Cc* c, struct Type* base, int length) {
    struct Type* t = new_type(c, TY_ARRAY, base->size * (length < 0 ? 0 : length), base->align);
    t->base = base; t->length = length;
    return t;
}
static int is_integer(struct Type* t) { return t->kind >= TY_CHAR && t->kind <= TY_LONG; }
static int is_pointer(struct Type* t) { return t->kind == TY_PTR || t->kind == TY_ARRAY; }
static int is_scalar(struct Type* t) { return is_integer(t) || t->kind == TY_PTR || t->kind == TY_ARRAY; }
static struct Type* decay(struct Cc* c, struct Type* t) { return t->kind == TY_ARRAY ? pointer_to(c, t->base) : t; }
static int elem_size(struct Type* t) { return t->base->kind == TY_VOID ? 1 : t->base->size; }

/* ---- scopes ------------------------------------------------------------ */
static struct Var* find_var(struct Cc* c, const char* name, int len) {
    for (struct Var* v = c->vars; v; v = v->next)
        if (sdc_strlen(v->name) == (sdc_size)len && sdc_strneq(v->name, name, (sdc_size)len)) return v;
    return 0;
}
static struct Var* add_var(struct Cc* c, const char* name, struct Type* type) {
    struct Var* v = alloc(c, sizeof(*v));
    v->name = name; v->type = type; v->scope = c->scope;
    v->next = c->vars; c->vars = v;
    return v;
}
static void enter_scope(struct Cc* c) { c->scope++; }
static void leave_scope(struct Cc* c) {
    c->scope--;
    while (c->vars && c->vars->scope > c->scope) c->vars = c->vars->next;
    while (c->tags && c->tags->scope > c->scope) c->tags = c->tags->next;
}
static struct Var* typedef_name(struct Cc* c, struct Token* t) {
    if (t->kind != TK_IDENT) return 0;
    struct Var* v = find_var(c, t->text, t->len);
    return v && v->is_typedef ? v : 0;
}
static int is_typename(struct Cc* c) {
    static const char* const words[] = {"void","char","short","int","long","signed","unsigned","struct","union","enum",
                                        "const","volatile","static","extern","typedef","register","inline","auto","_Bool",
                                        "restrict","__sdc_weak","__sdc_packed","__sdc_aligned", 0};
    for (int i = 0; words[i]; i++) if (is(c, words[i])) return 1;
    return typedef_name(c, tok(c)) != 0;
}

/* ---- AST helpers ------------------------------------------------------- */
static struct Node* new_node(struct Cc* c, int op, struct Type* type, struct Token* t) {
    struct Node* n = alloc(c, sizeof(*n));
    n->op = op; n->type = type; n->tok = t;
    return n;
}
static struct Node* new_num(struct Cc* c, sdc_i64 v, struct Type* type) {
    struct Node* n = new_node(c, N_NUM, type, tok(c));
    n->value = v;
    return n;
}
static struct Node* new_cast(struct Cc* c, struct Node* e, struct Type* type) {
    struct Node* n = new_node(c, N_CAST, type, e->tok);
    n->l = e;
    return n;
}
/* Usual arithmetic conversions, simplified: int and unsigned, or the signed
   and unsigned 64-bit type (long; long long on 32-bit targets). */
static struct Type* arith_type(struct Cc* c, struct Type* a, struct Type* b) {
    a = decay(c, a); b = decay(c, b);
    int size = a->size > b->size ? a->size : b->size;
    if (size < 4) size = 4;
    int u = (a->is_unsigned && a->size >= size) || (b->is_unsigned && b->size >= size);
    if (size == 8) return u ? c->t_ullong : c->t_llong;
    return u ? c->t_uint : c->t_int;
}
static struct Type* promote(struct Cc* c, struct Type* a) {
    a = decay(c, a);
    if (a->kind == TY_PTR) return a;
    return arith_type(c, a, c->t_int);
}
static void need_scalar(struct Cc* c, struct Node* n) {
    if (!is_scalar(n->type)) fail_at(c, n->tok, "a number or pointer is needed here", 0, 0);
}
static struct Node* binary(struct Cc* c, int op, struct Node* l, struct Node* r, struct Token* t) {
    need_scalar(c, l); need_scalar(c, r);
    struct Node* n = new_node(c, op, 0, t);
    n->l = l; n->r = r;
    if (op >= N_EQ) n->type = c->t_int;
    else if (op == N_SHL || op == N_SHR) n->type = promote(c, l->type);
    else n->type = arith_type(c, l->type, r->type);
    return n;
}
static struct Node* add(struct Cc* c, struct Node* l, struct Node* r, struct Token* t, int subtract) {
    need_scalar(c, l); need_scalar(c, r);
    int lp = is_pointer(l->type), rp = is_pointer(r->type);
    if (!lp && !rp) return binary(c, subtract ? N_SUB : N_ADD, l, r, t);
    if (lp && rp) {
        if (!subtract) fail_at(c, t, "two pointers cannot be added", 0, 0);
        struct Node* d = new_node(c, N_SUB, c->t_long, t);
        d->l = l; d->r = r;
        int size = elem_size(decay(c, l->type));
        if (size == 1) return d;
        struct Node* q = new_node(c, N_DIV, c->t_long, t);
        q->l = d; q->r = new_num(c, size, c->t_long);
        return q;
    }
    if (rp) { if (subtract) fail_at(c, t, "a pointer cannot be subtracted from a number", 0, 0); struct Node* x = l; l = r; r = x; }
    struct Type* p = decay(c, l->type);
    struct Node* n = new_node(c, subtract ? N_SUB : N_ADD, p, t);
    n->l = l;
    int size = elem_size(p);
    if (size == 1) n->r = new_cast(c, r, c->t_long);
    else { n->r = new_node(c, N_MUL, c->t_long, t); n->r->l = new_cast(c, r, c->t_long); n->r->r = new_num(c, size, c->t_long); }
    return n;
}
static struct Node* deref(struct Cc* c, struct Node* e, struct Token* t) {
    struct Type* p = decay(c, e->type);
    if (p->kind != TY_PTR) fail_at(c, t, "only pointers can be dereferenced", 0, 0);
    if (p->base->kind == TY_VOID) fail_at(c, t, "a void* cannot be dereferenced (cast it first)", 0, 0);
    if (p->base->kind == TY_FUNC) return e;   /* *fp is the function: calling it calls fp */
    struct Node* n = new_node(c, N_DEREF, p->base, t);
    n->l = e;
    return n;
}
/* A function name used as a value is its address. */
static struct Node* function_address(struct Cc* c, struct Var* v, struct Token* t) {
    struct Node* var = new_node(c, N_VAR, v->type, t);
    var->var = v; v->used = 1;
    struct Node* n = new_node(c, N_ADDR, pointer_to(c, v->type), t);
    n->l = var;
    return n;
}
static int is_lvalue(struct Node* n) { return n->op == N_VAR || n->op == N_DEREF || n->op == N_MEMBER || n->op == N_FRAME; }

/* ---- declarations (forward) -------------------------------------------- */
/* GNU attributes SDCC honours (gnu_tokens turns them into __sdc_* markers) */
struct Attr { int weak, packed, align; };
struct DeclSpec { int is_typedef, is_static, is_extern; struct Attr attr; };
static sdc_i64 const_expr(struct Cc* c);
static int attributes(struct Cc* c, struct Attr* a) {
    int any = 0;
    for (;;) {
        if (accept(c, "__sdc_weak")) a->weak = 1;
        else if (accept(c, "__sdc_packed")) a->packed = 1;
        else if (accept(c, "__sdc_aligned")) {
            expect(c, "(");
            sdc_i64 n = const_expr(c);
            expect(c, ")");
            if (n <= 0 || (n & (n - 1)) || n > 65536) fail(c, "aligned() needs a power of two");
            if (n > a->align) a->align = (int)n;
        } else return any;
        any = 1;
    }
}
/* t with at least the given alignment (a copy; struct types are changed in
   place by struct_decl instead) */
static struct Type* aligned_type(struct Cc* c, struct Type* t, int align);
static struct Type* declspec(struct Cc* c, struct DeclSpec* spec);
static struct Type* declarator(struct Cc* c, struct Type* base, struct Token** name, const char** param_names);
static struct Type* abstract_type(struct Cc* c);
static sdc_i64 const_expr(struct Cc* c);

static int const_value(struct Cc* c, struct Node* n, sdc_i64* v);
/* t with at most the given alignment: what a member of a packed struct
   really has. arm32 loads and stores such objects byte by byte. */
static struct Type* packed_type(struct Cc* c, struct Type* t, int align) {
    if (t->align <= align || t->kind == TY_FUNC || t->kind == TY_VOID) return t;
    struct Type* n = alloc(c, sizeof(*n));
    *n = *t; n->align = align; n->origin = t->origin ? t->origin : t;
    if (t->kind == TY_ARRAY) n->base = packed_type(c, t->base, align);
    return n;
}
static int same_struct(struct Type* a, struct Type* b) { return (a->origin ? a->origin : a) == (b->origin ? b->origin : b); }

/* ---- expressions ------------------------------------------------------- */
static struct Node* expr(struct Cc* c);
static struct Node* assign(struct Cc* c);
static struct Node* cast_expr(struct Cc* c);
static struct Node* unary(struct Cc* c);
static struct Node* conditional(struct Cc* c);

static struct Node* string_literal(struct Cc* c) {
    struct Token* t = tok(c);
    struct SdcBuf joined = {0};
    while (tok(c)->kind == TK_STR) { sdc_buf_put(&joined, tok(c)->str, (sdc_size)tok(c)->str_len); next(c); }
    int n = (int)joined.len;
    char* s = alloc(c, (sdc_size)n + 1);
    sdc_copy(s, joined.data, (sdc_size)n);
    sdc_buf_free(&joined);
    int index = c->strings++;
    sdc_buf_fmt(&c->rodata, "__S%d:", index);
    const char* first = c->arm ? "\n    .byte %d" : "\n    db %d";
    for (int i = 0; i <= n; i++) sdc_buf_fmt(&c->rodata, i % 24 ? ",%d" : first, (int)(unsigned char)s[i]);
    sdc_buf_byte(&c->rodata, '\n');
    struct Node* node = new_node(c, N_STR, array_of(c, c->t_char, n + 1), t);
    node->value = index;
    node->r = (struct Node*)s;   /* the bytes, for char array initialisers */
    node->argc = n;
    return node;
}
static struct Node* call_args(struct Cc* c, struct Node* call) {
    struct Node head = {0}; struct Node* last = &head;
    while (!accept(c, ")")) {
        if (call->argc) expect(c, ",");
        struct Node* a = assign(c);
        if (a->type->kind == TY_VOID) fail_at(c, a->tok, "void value used as an argument", 0, 0);
        last = last->next = a;
        if (++call->argc > MAX_ARGS) fail_at(c, a->tok, "too many arguments (16 at most)", 0, 0);
    }
    call->args = head.next;
    return call;
}
/* 32-bit targets: va_list is a pointer to the next argument (all arguments
   are in memory, one after the other), so the macros become plain C. */
static struct Node* va_builtin(struct Cc* c, struct Token* t) {
    int start = equal(t, "__builtin_va_start"), copy = equal(t, "__builtin_va_copy"), arg = equal(t, "__builtin_va_arg");
    struct Node* ap = assign(c); struct Node* value = 0; struct Type* p = pointer_to(c, c->t_char);
    if (ap->type->kind != TY_PTR || !is_lvalue(ap)) fail_at(c, t, "the first argument must be a va_list", 0, 0);
    struct Type* type = 0;
    if (start) {
        if (!c->func || !c->func->type->variadic) fail_at(c, t, "va_start is only available in a function with ...", 0, 0);
        if (accept(c, ",")) assign(c);
        struct Node* at = new_node(c, N_FRAME, c->t_char, t); at->value = c->va_first;
        value = new_node(c, N_ADDR, p, t); value->l = at;
    } else if (copy) { expect(c, ","); value = assign(c); }
    else if (arg) {
        expect(c, ","); type = abstract_type(c);
        if (!type->complete || type->kind == TY_VOID || type->kind == TY_ARRAY || type->kind == TY_FUNC) fail_at(c, t, "bad type in va_arg", 0, 0);
        if (is_integer(type) && type->size < 4) type = c->t_int;
        value = new_cast(c, ap, p);
        if (c->arm && type->align >= 8) {   /* 64-bit arguments start at even words */
            value = binary(c, N_AND, new_cast(c, add(c, value, new_num(c, 7, c->t_int), t, 0), c->t_uint), new_num(c, -8, c->t_uint), t);
            value = new_cast(c, value, p);
        }
        value = add(c, value, new_num(c, (type->size + 3) / 4 * 4, c->t_int), t, 0);
    }
    expect(c, ")");
    if (!value) return new_cast(c, new_num(c, 0, c->t_int), c->t_void);   /* va_end */
    struct Node* n = new_node(c, N_ASSIGN, ap->type, t); n->l = ap; n->r = value;
    if (!arg) return new_cast(c, n, c->t_void);
    return deref(c, new_cast(c, add(c, new_cast(c, n, p), new_num(c, (type->size + 3) / 4 * 4, c->t_int), t, 1), pointer_to(c, type)), t);
}
static struct Node* primary(struct Cc* c) {
    struct Token* t = tok(c);
    if (accept(c, "(")) { struct Node* n = expr(c); expect(c, ")"); return n; }
    if (t->kind == TK_NUM) {
        next(c);
        struct Type* type = t->is_llong ? (t->is_unsigned ? c->t_ullong : c->t_llong) : t->is_long ? (t->is_unsigned ? c->t_ulong : c->t_long) : (t->is_unsigned ? c->t_uint : c->t_int);
        struct Node* n = new_num(c, t->value, type); n->tok = t;
        return n;
    }
    if (t->kind == TK_STR) return string_literal(c);
    if (equal(t, "__builtin_offsetof")) {
        /* __builtin_offsetof(type, member.member[index]...) */
        next(c); expect(c, "(");
        struct Type* type = abstract_type(c);
        expect(c, ",");
        sdc_i64 offset = 0;
        for (int first = 1; ; first = 0) {
            if (!first && accept(c, "[")) {
                if (type->kind != TY_ARRAY) fail(c, "offsetof index into a non-array");
                offset += const_expr(c) * type->base->size; type = type->base;
                expect(c, "]");
                continue;
            }
            if (!first && !accept(c, ".")) break;
            struct Token* name = tok(c);
            if (name->kind != TK_IDENT) fail_tok(c, "expected a member name");
            next(c);
            if (type->kind != TY_STRUCT) fail_at(c, name, "offsetof member of a non-struct", 0, 0);
            struct Member* m = type->members;
            while (m && !(sdc_strlen(m->name) == (sdc_size)name->len && sdc_strneq(m->name, name->text, (sdc_size)name->len))) m = m->next;
            if (!m) fail_at(c, name, "no such member", name->text, name->len);
            offset += m->offset; type = m->type;
        }
        expect(c, ")");
        struct Node* n = new_num(c, offset, c->t_ulong); n->tok = t;
        return n;
    }
    if (equal(t, "sizeof")) {
        next(c);
        struct Type* type = 0;
        if (is(c, "(")) {
            int save = c->pos;
            next(c);
            if (is_typename(c)) { type = abstract_type(c); expect(c, ")"); }
            else c->pos = save;
        }
        if (!type) type = unary(c)->type;
        if (type->kind == TY_VOID || !type->complete) fail_at(c, t, "sizeof an incomplete type", 0, 0);
        struct Node* n = new_num(c, type->size, c->t_ulong); n->tok = t;
        return n;
    }
    if (equal(t, "__va")) {
        next(c); expect(c, "(");
        if (!c->func || !c->func->type->variadic) fail_at(c, t, "__va is only available in a function with ...", 0, 0);
        if (c->ptr == 4) {   /* argument words from the first one */
            struct Node* at = new_node(c, N_FRAME, array_of(c, c->t_long, 1), t); at->value = 8;
            struct Node* index = assign(c);
            expect(c, ")");
            return deref(c, add(c, at, index, t, 0), t);
        }
        struct Node* n = new_node(c, N_VA, c->t_long, t);
        n->l = assign(c);
        expect(c, ")");
        return n;
    }
    if (t->kind != TK_IDENT) fail_tok(c, "expected an expression");
    next(c);
    struct Var* v = find_var(c, t->text, t->len);
    if (!v && is(c, "(") && t->len > 9 && (sdc_strneq(t->text, "__sync_", 7) || sdc_strneq(t->text, "__builtin_", 10))) {
        /* GCC builtins: atomics, byte swaps, trap (B_* ids in gen_builtin) */
        static const char* const names[] = {"__sync_lock_test_and_set", "__sync_lock_release", "__sync_bool_compare_and_swap",
            "__sync_val_compare_and_swap", "__sync_fetch_and_add", "__sync_fetch_and_sub", "__sync_synchronize",
            "__builtin_trap", "__builtin_bswap16", "__builtin_bswap32", "__builtin_bswap64", "__builtin_expect",
            "__builtin_unreachable", 0};
        int id = -1;
        if (c->ptr == 4 && sdc_strneq(t->text, "__builtin_va_", 13) &&
            (equal(t, "__builtin_va_start") || equal(t, "__builtin_va_arg") || equal(t, "__builtin_va_end") || equal(t, "__builtin_va_copy"))) {
            next(c);
            return va_builtin(c, t);
        }
        for (int i = 0; names[i]; i++) if ((int)sdc_strlen(names[i]) == t->len && sdc_strneq(names[i], t->text, (sdc_size)t->len)) id = i;
        if (id < 0) fail_at(c, t, "unsupported builtin", t->text, t->len);
        next(c);
        struct Node* n = new_node(c, N_BUILTIN, c->t_void, t);
        n->api = id;
        call_args(c, n);
        static const int arity[] = {2, 1, 3, 3, 2, 2, 0, 0, 1, 1, 1, 2, 0};
        if (n->argc != arity[id]) fail_at(c, t, "wrong number of arguments to builtin", t->text, t->len);
        struct Type* target = id <= 5 ? n->args->type : 0;
        if (target) {
            if (!is_pointer(target) || !is_scalar(target->base) || target->base->size > 8) fail_at(c, t, "builtin needs a pointer to an integer", 0, 0);
            target = target->base;
        }
        switch (id) {
        case 0: case 3: case 4: case 5: n->type = target->size < 4 ? c->t_int : target; break;
        case 2: n->type = c->t_int; break;
        case 8: n->type = c->t_ushort; break;
        case 9: n->type = c->t_uint; break;
        case 10: n->type = c->t_ullong; break;
        case 11: n->type = n->args->type; break;
        }
        return n;
    }
    if (!v && !c->object && (equal(t, "api") || equal(t, "sdos_api"))) {   /* sdos_api: TCC's name (<sdos.h>) */
        expect(c, "->");
        struct Token* f = tok(c);
        if (f->kind != TK_IDENT) fail_tok(c, "expected a KernelApi function name");
        next(c);
        int index = -1;
        for (int i = 0; i < SDC_API_COUNT; i++)
            if (sdc_strlen(sdc_api_table[i].name) == (sdc_size)f->len && sdc_strneq(sdc_api_table[i].name, f->text, (sdc_size)f->len)) index = i;
        if (index < 0) fail_at(c, f, "KernelApi has no function", f->text, f->len);
        if (!is(c, "(")) fail_at(c, f, "KernelApi functions can only be called: api->name(...)", 0, 0);
        next(c);
        int kind = sdc_api_table[index].ret;
        struct Type* type = kind == 0 ? c->t_void : kind == 1 ? c->t_char : kind == 2 ? c->t_uchar : kind == 3 ? c->t_ushort :
                            kind == 4 ? c->t_int : kind == 5 ? c->t_uint : kind == 6 ? c->t_ulong : kind == 9 ? pointer_to(c, c->t_void) :
                            kind == 10 ? pointer_to(c, c->t_char) : c->t_long;
        struct Node* n = new_node(c, N_APICALL, type, f);
        n->api = index;
        return call_args(c, n);
    }
    if (is(c, "(") && (!v || v->type->kind == TY_FUNC)) {
        next(c);
        if (!v) {   /* implicit declaration: int name() */
            struct Type* f = new_type(c, TY_FUNC, 1, 1);
            f->base = c->t_int; f->variadic = 1;
            /* functions live in the outermost scope (scope 0) */
            struct Var** at = &c->vars; while (*at && (*at)->scope > 0) at = &(*at)->next;
            v = alloc(c, sizeof(*v)); v->name = dup_text(c, t->text, t->len); v->type = f;
            v->next = *at; *at = v;
            v->label = sym_label(c, v->name, 0);
        }
        v->used = 1;
        struct Node* n = new_node(c, N_CALL, v->type->base, t);
        n->var = v;
        call_args(c, n);
        if (!v->type->variadic && n->argc != v->type->nparams)
            fail_at(c, t, "wrong number of arguments for", t->text, t->len);
        return n;
    }
    if (!v) fail_at(c, t, "undeclared name", t->text, t->len);
    if (v->is_typedef) fail_at(c, t, "a type name is not a value", t->text, t->len);
    if (v->is_enum) { struct Node* n = new_num(c, v->enum_value, c->t_int); n->tok = t; return n; }
    if (v->type->kind == TY_FUNC) return function_address(c, v, t);
    struct Node* n = new_node(c, N_VAR, v->type, t);
    n->var = v;
    return n;
}
static struct Node* member(struct Cc* c, struct Node* base, struct Token* t) {
    if (base->type->kind != TY_STRUCT) fail_at(c, t, "member access on something that is not a struct", 0, 0);
    if (!base->type->complete) fail_at(c, t, "struct is incomplete here", 0, 0);
    struct Token* name = tok(c);
    if (name->kind != TK_IDENT) fail_tok(c, "expected a member name");
    next(c);
    for (struct Member* m = base->type->members; m; m = m->next) {
        if (sdc_strlen(m->name) == (sdc_size)name->len && sdc_strneq(m->name, name->text, (sdc_size)name->len)) {
            struct Node* n = new_node(c, N_MEMBER, m->type, name);
            if (c->arm) {
                int align = base->type->align;
                if (m->offset & -m->offset) align = align < (m->offset & -m->offset) ? align : m->offset & -m->offset;
                n->type = packed_type(c, m->type, align);
            }
            n->l = base; n->member = m;
            return n;
        }
    }
    fail_at(c, name, "no such member", name->text, name->len);
    return 0;
}
static struct Node* incdec(struct Cc* c, struct Node* e, int delta, int post, struct Token* t) {
    if (!is_lvalue(e) || !is_scalar(e->type) || e->type->kind == TY_ARRAY) fail_at(c, t, "++/-- need a variable", 0, 0);
    struct Node* n = new_node(c, post ? N_POSTINC : N_INC, e->type, t);
    n->l = e;
    n->value = e->type->kind == TY_PTR ? (sdc_i64)delta * elem_size(e->type) : delta;
    return n;
}
static struct Node* postfix(struct Cc* c) {
    struct Node* n = primary(c);
    for (;;) {
        struct Token* t = tok(c);
        if (accept(c, "[")) {
            struct Node* index = expr(c);
            expect(c, "]");
            n = deref(c, add(c, n, index, t, 0), t);
        } else if (is(c, "(") && n->type->kind == TY_PTR && n->type->base->kind == TY_FUNC) {
            next(c);   /* call through a function pointer */
            struct Type* f = n->type->base;
            struct Node* call = new_node(c, N_CALLPTR, f->base, t);
            call->l = n; call->ftype = f;
            call_args(c, call);
            if (!f->variadic && call->argc != f->nparams) fail_at(c, t, "wrong number of arguments in a call through a pointer", 0, 0);
            n = call;
        } else if (accept(c, ".")) n = member(c, n, t);
        else if (accept(c, "->")) n = member(c, deref(c, n, t), t);
        else if (accept(c, "++")) n = incdec(c, n, 1, 1, t);
        else if (accept(c, "--")) n = incdec(c, n, -1, 1, t);
        else return n;
    }
}
static struct Node* unary(struct Cc* c) {
    struct Token* t = tok(c);
    if (accept(c, "+")) { struct Node* e = cast_expr(c); need_scalar(c, e); return new_cast(c, e, promote(c, e->type)); }
    if (accept(c, "-")) { struct Node* e = cast_expr(c); need_scalar(c, e); struct Node* n = new_node(c, N_NEG, promote(c, e->type), t); n->l = e; return n; }
    if (accept(c, "!")) { struct Node* e = cast_expr(c); need_scalar(c, e); struct Node* n = new_node(c, N_NOT, c->t_int, t); n->l = e; return n; }
    if (accept(c, "~")) { struct Node* e = cast_expr(c); need_scalar(c, e); struct Node* n = new_node(c, N_BITNOT, promote(c, e->type), t); n->l = e; return n; }
    if (accept(c, "*")) return deref(c, cast_expr(c), t);
    if (accept(c, "&")) {
        struct Node* e = cast_expr(c);
        if (e->op == N_ADDR && e->l->op == N_VAR && e->l->type->kind == TY_FUNC) return e;   /* &function */
        if (!is_lvalue(e)) fail_at(c, t, "& needs a variable", 0, 0);
        struct Node* n = new_node(c, N_ADDR, pointer_to(c, e->type->kind == TY_ARRAY ? e->type : e->type), t);
        n->l = e;
        return n;
    }
    if (accept(c, "++")) return incdec(c, unary(c), 1, 0, t);
    if (accept(c, "--")) return incdec(c, unary(c), -1, 0, t);
    return postfix(c);
}
static struct Node* compound_literal(struct Cc* c, struct Type* type, struct Token* t);
static struct Node* cast_expr(struct Cc* c) {
    if (is(c, "(")) {
        int save = c->pos;
        next(c);
        if (is_typename(c)) {
            struct Token* t = tok(c);
            struct Type* type = abstract_type(c);
            expect(c, ")");
            if (is(c, "{")) return compound_literal(c, type, t);
            struct Node* e = cast_expr(c);
            if (type->kind != TY_VOID) {
                need_scalar(c, e);
                if (!is_scalar(type)) fail_at(c, t, "cast to a non-scalar type", 0, 0);
            }
            return new_cast(c, e, type);
        }
        c->pos = save;
    }
    return unary(c);
}
static int precedence(struct Token* t, int* op) {
    static const struct { const char* s; int prec, op; } table[] = {
        {"*",10,N_MUL},{"/",10,N_DIV},{"%",10,N_MOD},{"+",9,N_ADD},{"-",9,N_SUB},{"<<",8,N_SHL},{">>",8,N_SHR},
        {"<",7,N_LT},{"<=",7,N_LE},{">",7,N_GT},{">=",7,N_GE},{"==",6,N_EQ},{"!=",6,N_NE},{"&",5,N_AND},{"^",4,N_XOR},
        {"|",3,N_OR},{"&&",2,N_LAND},{"||",1,N_LOR}};
    if (t->kind != TK_PUNCT) return 0;
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++) if (equal(t, table[i].s)) { *op = table[i].op; return table[i].prec; }
    return 0;
}
static struct Node* binary_expr(struct Cc* c, int min) {
    struct Node* l = cast_expr(c);
    for (;;) {
        int op; struct Token* t = tok(c);
        int prec = precedence(t, &op);
        if (!prec || prec < min) return l;
        next(c);
        struct Node* r = binary_expr(c, prec + 1);
        if (op == N_ADD || op == N_SUB) l = add(c, l, r, t, op == N_SUB);
        else if (op == N_LAND || op == N_LOR) {
            need_scalar(c, l); need_scalar(c, r);
            struct Node* n = new_node(c, op, c->t_int, t); n->l = l; n->r = r; l = n;
        } else l = binary(c, op, l, r, t);
    }
}
static struct Node* conditional(struct Cc* c) {
    struct Node* cond = binary_expr(c, 1);
    struct Token* t = tok(c);
    if (!accept(c, "?")) return cond;
    need_scalar(c, cond);
    struct Node* a = expr(c);
    expect(c, ":");
    struct Node* b = conditional(c);
    struct Node* n = new_node(c, N_COND, 0, t);
    n->l = cond; n->r = a; n->c3 = b;
    if (a->type->kind == TY_VOID || b->type->kind == TY_VOID) n->type = c->t_void;
    else if (is_pointer(a->type)) n->type = decay(c, a->type);
    else if (is_pointer(b->type)) n->type = decay(c, b->type);
    else if (a->type->kind == TY_STRUCT) n->type = a->type;
    else n->type = arith_type(c, a->type, b->type);
    return n;
}
static struct Node* assign(struct Cc* c) {
    struct Node* l = conditional(c);
    struct Token* t = tok(c);
    static const struct { const char* s; int op; } ops[] = {
        {"+=",N_ADD},{"-=",N_SUB},{"*=",N_MUL},{"/=",N_DIV},{"%=",N_MOD},{"&=",N_AND},{"|=",N_OR},{"^=",N_XOR},{"<<=",N_SHL},{">>=",N_SHR}};
    if (accept(c, "=")) {
        struct Node* r = assign(c);
        if (!is_lvalue(l) || l->type->kind == TY_ARRAY) fail_at(c, t, "the left side of = must be a variable", 0, 0);
        if (l->type->kind == TY_STRUCT) {
            if (!same_struct(r->type, l->type)) fail_at(c, t, "struct types do not match", 0, 0);
        } else need_scalar(c, r);
        struct Node* n = new_node(c, N_ASSIGN, l->type, t);
        n->l = l; n->r = r;
        return n;
    }
    for (unsigned i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        if (!accept(c, ops[i].s)) continue;
        struct Node* r = assign(c);
        if (!is_lvalue(l) || !is_scalar(l->type) || l->type->kind == TY_ARRAY) fail_at(c, t, "the left side must be a variable", 0, 0);
        need_scalar(c, r);
        struct Node* n = new_node(c, N_OPASSIGN, l->type, t);
        n->binop = ops[i].op; n->l = l; n->r = r;
        if (l->type->kind == TY_PTR) {
            if (ops[i].op != N_ADD && ops[i].op != N_SUB) fail_at(c, t, "only += and -= work on pointers", 0, 0);
            n->value = elem_size(l->type);
        }
        return n;
    }
    return l;
}
static struct Node* expr(struct Cc* c) {
    struct Node* n = assign(c);
    while (is(c, ",")) {
        struct Token* t = next(c);
        struct Node* r = assign(c);
        struct Node* m = new_node(c, N_COMMA, r->type, t);
        m->l = n; m->r = r; n = m;
    }
    return n;
}

/* ---- constant expressions ---------------------------------------------- */
struct Const { sdc_i64 value; const char* label; };
static struct Const eval(struct Cc* c, struct Node* n, int need_number);
static sdc_i64 eval_number(struct Cc* c, struct Node* n) { return eval(c, n, 1).value; }
static sdc_i64 truncate(sdc_i64 v, struct Type* t) {
    if (t->size == 8) return v;
    if (t->is_bool) return v != 0;
    if (t->size == 4) return t->is_unsigned ? (sdc_i64)(unsigned int)v : (sdc_i64)(int)v;
    if (t->size == 2) return t->is_unsigned ? (sdc_i64)(unsigned short)v : (sdc_i64)(short)v;
    if (t->size == 1) return t->is_unsigned ? (sdc_i64)(unsigned char)v : (sdc_i64)(signed char)v;
    return v;
}
/* 32-bit targets: both operands converted to their common type first.
   Returns whether that is unsigned. */
static int common_operands(struct Cc* c, struct Node* n, sdc_i64* a, sdc_i64* b) {
    struct Type* t = arith_type(c, n->l->type, n->r->type);
    *a = truncate(*a, t); *b = truncate(*b, t);
    return t->is_unsigned;
}
/* 32-bit targets: the address of a variable, array element or member. */
static int eval_address(struct Cc* c, struct Node* n, struct Const* r) {
    sdc_i64 disp = 0;
    while (n->op == N_MEMBER) { disp += n->member->offset; n = n->l; }
    if (n->op == N_VAR && !n->var->is_local && n->var->label) { r->label = n->var->label; r->value = disp; return 1; }
    if (n->op != N_DEREF) return 0;
    *r = eval(c, n->l, 0); r->value += disp;
    return 1;
}
static struct Const eval(struct Cc* c, struct Node* n, int need_number) {
    struct Const r = {0, 0};
    if (c->ptr == 4 && !need_number && (n->op == N_ADDR || ((n->op == N_MEMBER || n->op == N_DEREF) && n->type->kind == TY_ARRAY)) &&
        eval_address(c, n->op == N_ADDR ? n->l : n, &r)) return r;
    switch (n->op) {
    case N_NUM: r.value = n->value; return r;
    case N_CAST: r = eval(c, n->l, need_number); if (!r.label) r.value = truncate(r.value, n->type); return r;
    case N_STR: {
        if (need_number) break;
        struct SdcBuf b = {0}; sdc_buf_fmt(&b, "__S%D", n->value);
        r.label = dup_text(c, sdc_buf_cstr(&b), (int)b.len); sdc_buf_free(&b);
        return r;
    }
    case N_ADDR:
        if (need_number || n->l->op != N_VAR || n->l->var->is_local) break;
        r.label = n->l->var->label; return r;
    case N_VAR:
        if (need_number || n->var->is_local || n->type->kind != TY_ARRAY) break;
        r.label = n->var->label; return r;
    case N_ADD: case N_SUB: {
        struct Const a = eval(c, n->l, need_number), b = eval(c, n->r, 1);
        r.label = a.label; r.value = n->op == N_ADD ? a.value + b.value : a.value - b.value;
        if (!r.label) r.value = truncate(r.value, n->type);
        return r;
    }
    case N_NEG: r.value = truncate(-eval_number(c, n->l), n->type); return r;
    case N_NOT: r.value = !eval_number(c, n->l); return r;
    case N_BITNOT: r.value = truncate(~eval_number(c, n->l), n->type); return r;
    case N_LAND: r.value = eval_number(c, n->l) && eval_number(c, n->r); return r;
    case N_LOR: r.value = eval_number(c, n->l) || eval_number(c, n->r); return r;
    case N_COND: return eval_number(c, n->l) ? eval(c, n->r, need_number) : eval(c, n->c3, need_number);
    case N_MUL: case N_DIV: case N_MOD: case N_AND: case N_OR: case N_XOR: case N_SHL: case N_SHR:
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE: {
        sdc_i64 a = eval_number(c, n->l), b = eval_number(c, n->r);
        int u = n->l->type->is_unsigned || n->r->type->is_unsigned;
        if (c->ptr == 4 && n->op != N_SHL && n->op != N_SHR) u = common_operands(c, n, &a, &b);
        sdc_u64 ua = (sdc_u64)a, ub = (sdc_u64)b;
        switch (n->op) {
        case N_MUL: r.value = a * b; break;
        case N_DIV: if (!b) fail_at(c, n->tok, "division by zero", 0, 0); r.value = u ? (sdc_i64)(ua / ub) : a / b; break;
        case N_MOD: if (!b) fail_at(c, n->tok, "division by zero", 0, 0); r.value = u ? (sdc_i64)(ua % ub) : a % b; break;
        case N_AND: r.value = a & b; break;
        case N_OR: r.value = a | b; break;
        case N_XOR: r.value = a ^ b; break;
        case N_SHL: r.value = (sdc_i64)(ua << (b & 63)); break;
        case N_SHR: r.value = n->type->is_unsigned ? (sdc_i64)(ua >> (b & 63)) : a >> (b & 63); break;
        case N_EQ: r.value = a == b; break;
        case N_NE: r.value = a != b; break;
        case N_LT: r.value = u ? ua < ub : a < b; break;
        case N_LE: r.value = u ? ua <= ub : a <= b; break;
        case N_GT: r.value = u ? ua > ub : a > b; break;
        case N_GE: r.value = u ? ua >= ub : a >= b; break;
        }
        if (n->op < N_EQ) r.value = truncate(r.value, n->type);
        return r;
    }
    default: break;
    }
    fail_at(c, n->tok, need_number ? "a constant number is needed here" : "a constant is needed here", 0, 0);
    return r;
}
static sdc_i64 const_expr(struct Cc* c) { return eval_number(c, conditional(c)); }

/* ---- code generation --------------------------------------------------- */
/* 32-bit targets (sdc_cc32.h) */
static void expr32(struct Cc* c, struct Node* n);
static void addr32(struct Cc* c, struct Node* n);
static void cond32(struct Cc* c, struct Node* n, int target, int when);
static void discard32(struct Cc* c, struct Node* n);
static void zero32(struct Cc* c, int at, int size);
static void string32(struct Cc* c, sdc_i64 at, struct Node* s, int length);
static void switch32(struct Cc* c, struct Switch* sw, struct Type* t, int slot);
static void return32(struct Cc* c, struct Node* e, struct Type* ret);
static void function32(struct Cc* c, struct Var* f, const char** names, struct Token* t);
static int mentions(const struct SdcBuf* b, const char* label);

static void emit(struct Cc* c, const char* format, ...) {
    va_list args;
    if (c->arm && ++c->pool > 480) {   /* literals must stay within 4 KiB of their ldr */
        int over = c->labels++;
        sdc_buf_fmt(c->code, "    b __L%d\n    .ltorg\n__L%d:\n", over, over);
        c->pool = 0;
    }
    va_start(args, format);
    sdc_buf_str(c->code, "    ");
    sdc_buf_vfmt(c->code, format, args);
    sdc_buf_byte(c->code, '\n');
    va_end(args);
}
static void label(struct Cc* c, int n) { sdc_buf_fmt(c->code, "__L%d:\n", n); }
static void jump(struct Cc* c, int n) { emit(c, c->arm ? "b __L%d" : "jmp __L%d", n); }
static void push(struct Cc* c) { emit(c, "push rax"); c->depth++; }
static void pop(struct Cc* c, const char* reg) { emit(c, "pop %s", reg); c->depth--; }
static const char* const arg_regs[4][6] = {
    {"dil","sil","dl","cl","r8b","r9b"}, {"di","si","dx","cx","r8w","r9w"},
    {"edi","esi","edx","ecx","r8d","r9d"}, {"rdi","rsi","rdx","rcx","r8","r9"}};
static const char* sized(int size, int index) { return arg_regs[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3][index]; }

/* Sign- or zero-extends rax from the size of t. */
static void normalize(struct Cc* c, struct Type* t) {
    if (t->kind == TY_VOID || t->kind == TY_PTR || t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->size == 8) return;
    if (t->size == 1) emit(c, t->is_unsigned ? "movzx eax, al" : "movsx rax, al");
    else if (t->size == 2) emit(c, t->is_unsigned ? "movzx eax, ax" : "movsx rax, ax");
    else emit(c, t->is_unsigned ? "mov eax, eax" : "movsxd rax, eax");
}
static void load(struct Cc* c, struct Type* t) {
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->kind == TY_FUNC) return;
    if (t->size == 1) emit(c, t->is_unsigned ? "movzx eax, byte [rax]" : "movsx rax, byte [rax]");
    else if (t->size == 2) emit(c, t->is_unsigned ? "movzx eax, word [rax]" : "movsx rax, word [rax]");
    else if (t->size == 4) emit(c, t->is_unsigned ? "mov eax, dword [rax]" : "movsxd rax, dword [rax]");
    else emit(c, "mov rax, [rax]");
}
/* Stores rax at [rdi]. Structs: rax is the source address. */
static void store(struct Cc* c, struct Type* t) {
    if (t->kind == TY_STRUCT) {
        emit(c, "mov rsi, rax"); emit(c, "mov rax, rdi"); emit(c, "mov ecx, %d", t->size); emit(c, "rep movsb");
        return;
    }
    emit(c, "mov [rdi], %s", t->size == 1 ? "al" : t->size == 2 ? "ax" : t->size == 4 ? "eax" : "rax");
}
static void gen_expr(struct Cc* c, struct Node* n);
static void gen_addr(struct Cc* c, struct Node* n) {
    if (c->ptr == 4) { addr32(c, n); return; }
    switch (n->op) {
    case N_VAR:
        if (n->var->is_local && n->var->offset < 0) emit(c, "lea rax, [rbp+%d]", -n->var->offset);
        else if (n->var->is_local) emit(c, "lea rax, [rbp-%d]", n->var->offset);
        else emit(c, "lea rax, [rel %s]", n->var->label);
        return;
    case N_FRAME: emit(c, "lea rax, [rbp-%D]", -n->value); return;
    case N_DEREF: gen_expr(c, n->l); return;
    case N_MEMBER:
        gen_addr(c, n->l);
        if (n->member->offset) emit(c, "add rax, %d", n->member->offset);
        return;
    case N_COMMA: gen_expr(c, n->l); gen_addr(c, n->r); return;
    case N_CALL: case N_APICALL: case N_CALLPTR: case N_ASSIGN: case N_COND:
        /* a struct value is its address */
        if (n->type->kind == TY_STRUCT) { gen_expr(c, n); return; }
        break;
    default: break;
    }
    fail_at(c, n->tok, "not a variable", 0, 0);
}
/* rax = rax <op> rdi with result type t. */
static void arith(struct Cc* c, int op, struct Type* t, int unsigned_compare) {
    static const char* const set[] = {"sete", "setne", "setl", "setle", "setg", "setge"};
    static const char* const uset[] = {"sete", "setne", "setb", "setbe", "seta", "setae"};
    switch (op) {
    case N_ADD: emit(c, "add rax, rdi"); break;
    case N_SUB: emit(c, "sub rax, rdi"); break;
    case N_MUL: emit(c, "imul rax, rdi"); break;
    case N_DIV: case N_MOD:
        if (t->is_unsigned) { emit(c, "xor edx, edx"); emit(c, "div rdi"); }
        else { emit(c, "cqo"); emit(c, "idiv rdi"); }
        if (op == N_MOD) emit(c, "mov rax, rdx");
        break;
    case N_AND: emit(c, "and rax, rdi"); break;
    case N_OR: emit(c, "or rax, rdi"); break;
    case N_XOR: emit(c, "xor rax, rdi"); break;
    case N_SHL: emit(c, "mov rcx, rdi"); emit(c, "shl rax, cl"); break;
    case N_SHR: emit(c, "mov rcx, rdi"); emit(c, t->is_unsigned ? "shr rax, cl" : "sar rax, cl"); break;
    default:
        emit(c, "cmp rax, rdi");
        emit(c, "%s al", (unsigned_compare ? uset : set)[op - N_EQ]);
        emit(c, "movzx eax, al");
        return;
    }
    normalize(c, t);
}
static int alloc_local(struct Cc* c, struct Type* t);
/* System V classes for structs (SDCC has no floating point, so every
   struct is INTEGER class): 1 or 2 registers up to 16 bytes, else memory. */
static int struct_regs(struct Type* t) { return t->size <= 0 || t->size > 16 ? 0 : t->size <= 8 ? 1 : 2; }
static void copy_bytes(struct Cc* c, const char* dest_lea, int size) {
    /* rax = source address */
    emit(c, "mov rsi, rax"); emit(c, "lea rdi, %s", dest_lea); emit(c, "mov ecx, %d", size); emit(c, "rep movsb");
}
/* Calls with struct arguments or a struct result: an argument area is
   reserved first (stack arguments at [rsp], register values above them),
   each argument is evaluated and stored in place, then the registers are
   loaded. A large struct result goes to a frame temporary whose address
   is passed in rdi; a small one comes back in rax:rdx and is stored to a
   frame temporary. The value of the call is that temporary's address. */
static void gen_call_struct(struct Cc* c, struct Node* n, struct Node** args, int count) {
    struct Type* ret = n->type;
    int hidden = ret->kind == TY_STRUCT && !struct_regs(ret);
    int gpr = hidden ? 1 : 0, stack = 0;
    int where[MAX_ARGS], at[MAX_ARGS];   /* where: 0 register, 1 stack */
    for (int i = 0; i < count; i++) {
        struct Type* t = args[i]->type;
        int regs = t->kind == TY_STRUCT ? struct_regs(t) : 1;
        if (regs && gpr + regs <= 6) { where[i] = 0; at[i] = gpr; gpr += regs; }
        else { where[i] = 1; at[i] = stack; stack += t->kind == TY_STRUCT ? (t->size + 7) / 8 * 8 : 8; }
    }
    int total = stack + 48;
    if ((c->depth + total / 8) & 1) total += 8;
    emit(c, "sub rsp, %d", total); c->depth += total / 8;
    struct SdcBuf dest = {0};
    for (int i = 0; i < count; i++) {
        struct Type* t = args[i]->type;
        gen_expr(c, args[i]);
        int offset = where[i] ? at[i] : stack + 8 * at[i];
        if (t->kind == TY_STRUCT) {
            dest.len = 0; sdc_buf_fmt(&dest, "[rsp+%d]", offset);
            copy_bytes(c, sdc_buf_cstr(&dest), t->size);
        } else emit(c, "mov [rsp+%d], rax", offset);
    }
    sdc_buf_free(&dest);
    int temp = ret->kind == TY_STRUCT ? alloc_local(c, hidden ? ret : array_of(c, c->t_long, 2)) : 0;
    if (n->op == N_CALLPTR) { gen_expr(c, n->l); emit(c, "mov r11, rax"); }
    for (int k = hidden ? 1 : 0; k < gpr; k++) emit(c, "mov %s, [rsp+%d]", arg_regs[3][k], stack + 8 * k);
    if (hidden) emit(c, "lea rdi, [rbp-%d]", temp);
    if (n->op == N_CALLPTR) {
        if (n->ftype->variadic) emit(c, "xor eax, eax");
        emit(c, "call r11");
    } else if (n->op == N_APICALL) {
        emit(c, "mov rax, [rel __sdc_api]");
        emit(c, "call [rax+%d]", sdc_api_table[n->api].offset);
    } else {
        if (n->var->type->variadic) emit(c, "xor eax, eax");
        emit(c, "call %s", n->var->label);
    }
    emit(c, "add rsp, %d", total); c->depth -= total / 8;
    if (ret->kind == TY_STRUCT) {
        if (!hidden) { emit(c, "mov [rbp-%d], rax", temp); emit(c, "mov [rbp-%d], rdx", temp - 8); }
        emit(c, "lea rax, [rbp-%d]", temp);
    } else normalize(c, ret);
}
static const char* operand_addr(struct Cc* c, struct Node* n);
/* An argument that needs no evaluation in rax: a constant, a string, a
   variable (or member of one) or its address. */
static int simple_arg(struct Cc* c, struct Node* a) {
    sdc_i64 v;
    if (is_integer(a->type) && const_value(c, a, &v)) return 1;
    if (a->op == N_STR) return 1;
    if (a->op == N_ADDR) return operand_addr(c, a->l) != 0;
    if (a->op == N_VAR || a->op == N_FRAME || a->op == N_MEMBER)
        return a->type->kind != TY_STRUCT && operand_addr(c, a) != 0;
    return 0;
}
static void load_arg(struct Cc* c, struct Node* a, int i) {
    const char* r64 = arg_regs[3][i]; const char* r32 = arg_regs[2][i];
    sdc_i64 v;
    if (is_integer(a->type) && const_value(c, a, &v)) {
        if (v == 0) emit(c, "xor %s, %s", r32, r32);
        else if (v > 0 && v <= 0xffffffffLL) emit(c, "mov %s, %D", r32, v);
        else emit(c, "mov %s, %D", r64, v);
        return;
    }
    if (a->op == N_STR) { emit(c, "lea %s, [rel __S%D]", r64, a->value); return; }
    if (a->op == N_ADDR) { emit(c, "lea %s, %s", r64, operand_addr(c, a->l)); return; }
    const char* addr = operand_addr(c, a);
    struct Type* t = a->type;
    if (t->kind == TY_ARRAY || t->kind == TY_FUNC) emit(c, "lea %s, %s", r64, addr);
    else if (t->size == 1) emit(c, t->is_unsigned ? "movzx %s, byte %s" : "movsx %s, byte %s", t->is_unsigned ? r32 : r64, addr);
    else if (t->size == 2) emit(c, t->is_unsigned ? "movzx %s, word %s" : "movsx %s, word %s", t->is_unsigned ? r32 : r64, addr);
    else if (t->size == 4) emit(c, t->is_unsigned ? "mov %s, dword %s" : "movsxd %s, dword %s", t->is_unsigned ? r32 : r64, addr);
    else emit(c, "mov %s, qword %s", r64, addr);
}
static void call_insn(struct Cc* c, struct Node* n) {
    if (n->op == N_CALLPTR) {
        if (n->ftype->variadic) emit(c, "xor eax, eax");
        emit(c, "call r11");
    } else if (n->op == N_APICALL) {
        emit(c, "mov rax, [rel __sdc_api]");
        emit(c, "call [rax+%d]", sdc_api_table[n->api].offset);
    } else {
        if (n->var->type->variadic) emit(c, "xor eax, eax");
        emit(c, "call %s", n->var->label);
    }
}
/* System V: the first 6 arguments in registers, the rest on the stack
   (argument 6 at [rsp] at the call). Arguments are evaluated right to left;
   rsp is 16-byte aligned at the call. */
static void gen_call(struct Cc* c, struct Node* n) {
    struct Node* args[MAX_ARGS];
    int count = 0, structs = n->type->kind == TY_STRUCT;
    for (struct Node* a = n->args; a; a = a->next) { if (a->type->kind == TY_STRUCT) structs = 1; args[count++] = a; }
    if (structs) { gen_call_struct(c, n, args, count); return; }
    /* constants, variables and addresses of variables are loaded straight
       into their argument registers after the other arguments are popped */
    int simple[MAX_ARGS];
    for (int i = 0; i < count; i++) simple[i] = i < 6 && simple_arg(c, args[i]);
    int stack_args = count > 6 ? count - 6 : 0;
    int pad = (c->depth + stack_args) & 1;
    if (pad) { emit(c, "sub rsp, 8"); c->depth++; }
    for (int i = count - 1; i >= 0; i--) if (!simple[i]) { gen_expr(c, args[i]); push(c); }
    if (n->op == N_CALLPTR) { gen_expr(c, n->l); emit(c, "mov r11, rax"); }
    for (int i = 0; i < count && i < 6; i++) if (!simple[i]) pop(c, arg_regs[3][i]);
    for (int i = 0; i < count && i < 6; i++) if (simple[i]) load_arg(c, args[i], i);
    call_insn(c, n);
    if (stack_args + pad) { emit(c, "add rsp, %d", 8 * (stack_args + pad)); c->depth -= stack_args + pad; }
    normalize(c, n->type);
}
/* ---- addressing and conditions (code size) ------------------------------ */
static int fits_imm32(sdc_i64 v) { return v >= -2147483647LL - 1 && v <= 2147483647LL; }
/* A memory operand for a variable, frame object or member of one, so a
   load or store needs no address in rax. Returns 0 for anything else. */
static const char* operand_addr(struct Cc* c, struct Node* n) {
    sdc_i64 disp = 0;
    while (n->op == N_MEMBER) { disp += n->member->offset; n = n->l; }
    struct SdcBuf b = {0};
    sdc_i64 at;
    /* locals live at rbp - offset (stack parameters have a negative offset) */
    if (n->op == N_FRAME) at = n->value + disp;
    else if (n->op == N_VAR && n->var->is_local) at = -(sdc_i64)n->var->offset + disp;
    else if (n->op == N_VAR && n->var->label) {
        if (disp) sdc_buf_fmt(&b, "[rel %s%s%D]", n->var->label, disp < 0 ? "" : "+", disp); else sdc_buf_fmt(&b, "[rel %s]", n->var->label);
        const char* r = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
        sdc_buf_free(&b);
        return r;
    } else return 0;
    sdc_buf_fmt(&b, "[rbp%s%D]", at < 0 ? "" : "+", at);
    const char* r = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
    sdc_buf_free(&b);
    return r;
}
/* rax = the value of type t at the memory operand addr */
static void load_at(struct Cc* c, struct Type* t, const char* addr) {
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->kind == TY_FUNC) { emit(c, "lea rax, %s", addr); return; }
    if (t->size == 1) emit(c, t->is_unsigned ? "movzx eax, byte %s" : "movsx rax, byte %s", addr);
    else if (t->size == 2) emit(c, t->is_unsigned ? "movzx eax, word %s" : "movsx rax, word %s", addr);
    else if (t->size == 4) emit(c, t->is_unsigned ? "mov eax, dword %s" : "movsxd rax, dword %s", addr);
    else emit(c, "mov rax, qword %s", addr);
}
static void store_at(struct Cc* c, struct Type* t, const char* addr) {
    emit(c, "mov %s %s, %s", t->size == 1 ? "byte" : t->size == 2 ? "word" : t->size == 4 ? "dword" : "qword", addr,
         t->size == 1 ? "al" : t->size == 2 ? "ax" : t->size == 4 ? "eax" : "rax");
}
static int compare_unsigned(struct Cc* c, struct Node* n) {
    struct Type* t = arith_type(c, n->l->type, n->r->type);
    return t->is_unsigned || is_pointer(n->l->type) || is_pointer(n->r->type);
}
/* Emits cmp for a comparison node (flags as for l - r). */
static void gen_compare(struct Cc* c, struct Node* n) {
    sdc_i64 v;
    if (const_value(c, n->r, &v) && fits_imm32(v)) {
        gen_expr(c, n->l);
        if (v == 0) emit(c, "test rax, rax"); else emit(c, "cmp rax, %D", v);
        return;
    }
    gen_expr(c, n->l); push(c);
    gen_expr(c, n->r);
    emit(c, "mov rdi, rax");
    pop(c, "rax");
    emit(c, "cmp rax, rdi");
}
/* Jumps to target when the condition's truth equals when. */
static void gen_cond(struct Cc* c, struct Node* n, int target, int when) {
    if (c->ptr == 4) { cond32(c, n, target, when); return; }
    static const char* const jcc[2][6] = {{"je", "jne", "jl", "jle", "jg", "jge"}, {"je", "jne", "jb", "jbe", "ja", "jae"}};
    static const int inverse[6] = {1, 0, 5, 4, 3, 2};
    sdc_i64 v;
    switch (n->op) {
    case N_NOT: gen_cond(c, n->l, target, !when); return;
    case N_LAND: case N_LOR:
        if ((n->op == N_LAND) == !when) { gen_cond(c, n->l, target, when); gen_cond(c, n->r, target, when); }
        else {
            int skip = c->labels++;
            gen_cond(c, n->l, skip, !when);
            gen_cond(c, n->r, target, when);
            label(c, skip);
        }
        return;
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE: {
        gen_compare(c, n);
        int k = n->op - N_EQ;
        if (!when) k = inverse[k];
        emit(c, "%s __L%d", jcc[compare_unsigned(c, n)][k], target);
        return;
    }
    default:
        if (const_value(c, n, &v)) { if ((v != 0) == when) jump(c, target); return; }
        gen_expr(c, n);
        emit(c, "test rax, rax");
        emit(c, when ? "jne __L%d" : "je __L%d", target);
    }
}
static void gen_builtin(struct Cc* c, struct Node* n);
/* GCC builtins (ids from primary's table). Atomics address *p with the
   size of the pointed-to integer; locked x86 instructions are full barriers. */
static void gen_builtin(struct Cc* c, struct Node* n) {
    static const char* const acc[4][4] = {{"al", "ax", "eax", "rax"}, {"cl", "cx", "ecx", "rcx"},
                                          {"byte", "word", "dword", "qword"}, {"dil", "di", "edi", "rdi"}};
    struct Node* a0 = n->args; struct Node* a1 = a0 ? a0->next : 0; struct Node* a2 = a1 ? a1->next : 0;
    int s = 3;
    if (n->api <= 5) { int size = a0->type->base->size; s = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3; }
    switch (n->api) {
    case 0:   /* __sync_lock_test_and_set(p, v): old = *p, *p = v */
        gen_expr(c, a0); push(c); gen_expr(c, a1); pop(c, "rdi");
        emit(c, "xchg [rdi], %s", acc[0][s]);
        normalize(c, a0->type->base);
        return;
    case 1:   /* __sync_lock_release(p): *p = 0 */
        gen_expr(c, a0);
        emit(c, "mov %s [rax], 0", acc[2][s]);
        return;
    case 2: case 3:   /* __sync_bool/val_compare_and_swap(p, old, new) */
        gen_expr(c, a0); push(c); gen_expr(c, a1); push(c); gen_expr(c, a2);
        emit(c, "mov rcx, rax"); pop(c, "rax"); pop(c, "rdi");
        emit(c, "lock cmpxchg [rdi], %s", acc[1][s]);
        if (n->api == 2) { emit(c, "sete al"); emit(c, "movzx eax, al"); }
        else normalize(c, a0->type->base);
        return;
    case 4: case 5:   /* __sync_fetch_and_add/sub(p, v) */
        gen_expr(c, a0); push(c); gen_expr(c, a1); pop(c, "rdi");
        if (n->api == 5) emit(c, "neg rax");
        emit(c, "lock xadd [rdi], %s", acc[0][s]);
        normalize(c, a0->type->base);
        return;
    case 6: emit(c, "mfence"); return;
    case 7: emit(c, "ud2"); return;
    case 8: gen_expr(c, a0); emit(c, "rol ax, 8"); emit(c, "movzx eax, ax"); return;
    case 9: gen_expr(c, a0); emit(c, "bswap eax"); return;
    case 10: gen_expr(c, a0); emit(c, "bswap rax"); return;
    case 11: gen_expr(c, a0); return;   /* __builtin_expect(x, hint) = x */
    case 12: return;                    /* __builtin_unreachable() */
    }
    (void)acc;
}
static void gen_expr(struct Cc* c, struct Node* n) {
    if (c->ptr == 4) { expr32(c, n); return; }
    sdc_i64 folded;
    if (n->op != N_NUM && n->type && is_integer(n->type) && const_value(c, n, &folded)) {
        struct Node k = *n; k.op = N_NUM; k.value = folded;
        gen_expr(c, &k);
        return;
    }
    switch (n->op) {
    case N_NUM:
        if (n->value == 0) emit(c, "xor eax, eax");
        else if (n->value > 0 && n->value <= 0xffffffffLL) emit(c, "mov eax, %D", n->value);   /* zero-extends */
        else emit(c, "mov rax, %D", n->value);
        return;
    case N_STR: emit(c, "lea rax, [rel __S%D]", n->value); return;
    case N_VAR: case N_FRAME: case N_MEMBER: {
        const char* addr = operand_addr(c, n);
        if (addr) { load_at(c, n->type, addr); return; }
        if (n->op == N_MEMBER && n->type->kind != TY_ARRAY && n->type->kind != TY_STRUCT) {
            gen_addr(c, n->l);
            struct SdcBuf b = {0}; sdc_buf_fmt(&b, "[rax+%d]", n->member->offset);
            load_at(c, n->type, sdc_buf_cstr(&b));
            sdc_buf_free(&b);
            return;
        }
        gen_addr(c, n); load(c, n->type);
        return;
    }
    case N_DEREF: {
        /* p[k] with a constant k: the offset goes into the load */
        sdc_i64 k;
        if (n->l->op == N_ADD && n->type->kind != TY_ARRAY && n->type->kind != TY_STRUCT && n->type->kind != TY_FUNC &&
            const_value(c, n->l->r, &k) && fits_imm32(k) && is_pointer(n->l->type)) {
            gen_expr(c, n->l->l);
            struct SdcBuf b = {0}; sdc_buf_fmt(&b, k < 0 ? "[rax%D]" : "[rax+%D]", k);
            load_at(c, n->type, sdc_buf_cstr(&b));
            sdc_buf_free(&b);
            return;
        }
        gen_expr(c, n->l); load(c, n->type);
        return;
    }
    case N_ADDR: gen_addr(c, n->l); return;
    case N_ASSIGN:
        if (n->type->kind != TY_STRUCT) {
            const char* addr = operand_addr(c, n->l);
            if (addr) { gen_expr(c, n->r); store_at(c, n->type, addr); normalize(c, n->type); return; }
            if (n->l->op == N_MEMBER) {
                gen_addr(c, n->l->l); push(c);
                gen_expr(c, n->r);
                pop(c, "rdi");
                struct SdcBuf b = {0}; sdc_buf_fmt(&b, "[rdi+%d]", n->l->member->offset);
                store_at(c, n->type, sdc_buf_cstr(&b));
                sdc_buf_free(&b);
                normalize(c, n->type);
                return;
            }
        }
        gen_addr(c, n->l); push(c);
        gen_expr(c, n->r);
        pop(c, "rdi");
        store(c, n->type);
        normalize(c, n->type);
        return;
    case N_OPASSIGN:
        gen_addr(c, n->l); push(c);
        gen_expr(c, n->r);
        if (n->value > 1) emit(c, "imul rax, rax, %D", n->value);
        emit(c, "mov rsi, rax");
        emit(c, "mov rax, [rsp]");
        load(c, n->l->type);
        emit(c, "mov rdi, rsi");
        {
            struct Type* t = n->l->type->kind == TY_PTR ? n->l->type : arith_type(c, n->l->type, n->r->type);
            arith(c, n->binop, t, 0);
        }
        pop(c, "rdi");
        store(c, n->type);
        normalize(c, n->type);
        return;
    case N_INC: case N_POSTINC:
        gen_addr(c, n->l);
        emit(c, "mov rdi, rax");
        load(c, n->type);
        emit(c, "mov rsi, rax");
        emit(c, "add rax, %D", n->value);
        store(c, n->type);
        normalize(c, n->type);
        if (n->op == N_POSTINC) emit(c, "mov rax, rsi");
        return;
    case N_CAST: gen_expr(c, n->l); normalize(c, n->type); return;
    case N_NEG: gen_expr(c, n->l); emit(c, "neg rax"); normalize(c, n->type); return;
    case N_BITNOT: gen_expr(c, n->l); emit(c, "not rax"); normalize(c, n->type); return;
    case N_NOT: gen_expr(c, n->l); emit(c, "test rax, rax"); emit(c, "sete al"); emit(c, "movzx eax, al"); return;
    case N_LAND: case N_LOR: {
        int no = c->labels++, out = c->labels++;
        gen_cond(c, n, no, 0);
        emit(c, "mov eax, 1");
        jump(c, out);
        label(c, no);
        emit(c, "xor eax, eax");
        label(c, out);
        return;
    }
    case N_COND: {
        int other = c->labels++, out = c->labels++;
        gen_cond(c, n->l, other, 0);
        gen_expr(c, n->r);
        jump(c, out);
        label(c, other);
        gen_expr(c, n->c3);
        label(c, out);
        return;
    }
    case N_COMMA: gen_expr(c, n->l); gen_expr(c, n->r); return;
    case N_CALL: case N_APICALL: case N_CALLPTR: gen_call(c, n); return;
    case N_BUILTIN: gen_builtin(c, n); return;
    case N_VA: {
        /* arguments 0-5: the register save area; 6+: the caller's stack
           (argument k at rbp+16+8*(k-6) = rbp-32+8*k) */
        int stack = c->labels++, done = c->labels++;
        gen_expr(c, n->l);
        emit(c, "cmp rax, 6");
        emit(c, "jge __L%d", stack);
        emit(c, "lea rdi, [rbp-%d]", c->va_offset);
        jump(c, done);
        label(c, stack);
        emit(c, "lea rdi, [rbp-32]");
        label(c, done);
        emit(c, "mov rax, [rdi+rax*8]");
        return;
    }
    default: break;
    }
    /* binary operators; a constant right operand becomes an immediate */
    sdc_i64 v;
    if (n->op != N_DIV && n->op != N_MOD && const_value(c, n->r, &v) && fits_imm32(v)) {
        if (n->op >= N_EQ) {
            static const char* const set[2][6] = {{"sete", "setne", "setl", "setle", "setg", "setge"}, {"sete", "setne", "setb", "setbe", "seta", "setae"}};
            gen_compare(c, n);
            emit(c, "%s al", set[compare_unsigned(c, n)][n->op - N_EQ]);
            emit(c, "movzx eax, al");
            return;
        }
        gen_expr(c, n->l);
        struct Type* t = n->type;
        switch (n->op) {
        case N_ADD: if (v) emit(c, "add rax, %D", v); break;
        case N_SUB: if (v) emit(c, "sub rax, %D", v); break;
        case N_MUL: emit(c, "imul rax, rax, %D", v); break;
        case N_AND: emit(c, "and rax, %D", v); break;
        case N_OR: if (v) emit(c, "or rax, %D", v); break;
        case N_XOR: if (v) emit(c, "xor rax, %D", v); break;
        case N_SHL: if (v & 63) emit(c, "shl rax, %d", (int)(v & 63)); break;
        case N_SHR: if (v & 63) emit(c, t->is_unsigned ? "shr rax, %d" : "sar rax, %d", (int)(v & 63)); break;
        }
        normalize(c, t);
        return;
    }
    gen_expr(c, n->l); push(c);
    gen_expr(c, n->r);
    emit(c, "mov rdi, rax");
    pop(c, "rax");
    int u = 0;
    if (n->op >= N_EQ) u = compare_unsigned(c, n);
    arith(c, n->op, n->op == N_DIV || n->op == N_MOD ? arith_type(c, n->l->type, n->r->type) : n->type, u);
}

/* ---- statements -------------------------------------------------------- */
static void peephole(struct SdcBuf* code, int arm);
/* An expression whose value is not used: i++, x += k and assignments to
   variables become single memory instructions. */
static void gen_discard(struct Cc* c, struct Node* n) {
    if (c->ptr == 4) { discard32(c, n); return; }
    static const char* const width[] = {0, "byte", "word", 0, "dword", 0, 0, 0, "qword"};
    if (n->op == N_COMMA) { gen_discard(c, n->l); gen_discard(c, n->r); return; }
    if ((n->op == N_INC || n->op == N_POSTINC || n->op == N_OPASSIGN) && is_scalar(n->type) && n->type->size <= 8 && width[n->type->size]) {
        sdc_i64 v = n->value;
        const char* insn = "add";
        if (n->op == N_OPASSIGN) {
            static const char* const ops[] = {"add", "sub", "and", "or", "xor"};
            int k = n->binop == N_ADD ? 0 : n->binop == N_SUB ? 1 : n->binop == N_AND ? 2 : n->binop == N_OR ? 3 : n->binop == N_XOR ? 4 : -1;
            sdc_i64 r;
            if (k < 0 || !const_value(c, n->r, &r)) { gen_expr(c, n); return; }
            if (k <= 1) r *= n->value > 1 ? n->value : 1;   /* pointer += k scales by the element size */
            else if (n->l->type->kind == TY_PTR) { gen_expr(c, n); return; }
            v = r; insn = ops[k];
        }
        /* the same bits modulo the operand size, as a signed immediate */
        int size = n->type->size;
        if (size == 1) v = (signed char)v; else if (size == 2) v = (short)v; else if (size == 4) v = (int)v;
        if (!fits_imm32(v)) { gen_expr(c, n); return; }
        const char* addr = operand_addr(c, n->l);
        if (addr) { emit(c, "%s %s %s, %D", insn, width[n->type->size], addr, v); return; }
        if (n->l->op == N_DEREF || n->l->op == N_MEMBER) {
            gen_addr(c, n->l);
            emit(c, "%s %s [rax], %D", insn, width[n->type->size], v);
            return;
        }
    }
    gen_expr(c, n);
}
static void statement(struct Cc* c);
static int alloc_local(struct Cc* c, struct Type* t) {
    int align = t->align < 1 ? 1 : t->align;
    /* i686: ebp is 8 above a multiple of 16; copies of packed types keep words together */
    int bias = c->target == SDC_I686 && align >= 16 ? 8 : 0;
    if (c->ptr == 4 && align < 4 && t->size >= 4) align = 4;
    c->frame = (c->frame + t->size + bias + align - 1) / align * align - bias;
    if (c->frame > 1024 * 1024) fail(c, "local variables are too large");
    return c->frame;
}

/* ---- GNU inline assembly ------------------------------------------------ */
/* asm [volatile|inline|goto] ("template" : outputs : inputs : clobbers : labels);
   The template is AT&T syntax, as with gcc. Operands are evaluated into
   frame slots, loaded into the registers their constraints ask for, the
   substituted template is emitted between .att_syntax and .intel_syntax,
   and register outputs are stored back. Callee-saved registers the asm
   uses or clobbers are saved around it. */
static const char* const gpr_names[16][5] = {
    {"al", "ax", "eax", "rax", "ah"}, {"cl", "cx", "ecx", "rcx", "ch"}, {"dl", "dx", "edx", "rdx", "dh"},
    {"bl", "bx", "ebx", "rbx", "bh"}, {"spl", "sp", "esp", "rsp", 0}, {"bpl", "bp", "ebp", "rbp", 0},
    {"sil", "si", "esi", "rsi", 0}, {"dil", "di", "edi", "rdi", 0}, {"r8b", "r8w", "r8d", "r8", 0},
    {"r9b", "r9w", "r9d", "r9", 0}, {"r10b", "r10w", "r10d", "r10", 0}, {"r11b", "r11w", "r11d", "r11", 0},
    {"r12b", "r12w", "r12d", "r12", 0}, {"r13b", "r13w", "r13d", "r13", 0}, {"r14b", "r14w", "r14d", "r14", 0},
    {"r15b", "r15w", "r15d", "r15", 0}};
static int size_index(int size) { return size <= 1 ? 0 : size == 2 ? 1 : size <= 4 ? 2 : 3; }
static int callee_saved(int r) { return r == 3 || r >= 12; }
/* The value of a constant integer expression as the generated code would
   compute it (each node truncated to its type). */
static int const_value_op(struct Cc* c, struct Node* n, sdc_i64* v) {
    sdc_i64 a, b;
    switch (n->op) {
    case N_NUM: *v = n->value; return 1;
    case N_CAST: return const_value(c, n->l, v);
    case N_NEG: if (!const_value(c, n->l, &a)) return 0; *v = (sdc_i64)(0 - (sdc_u64)a); return 1;
    case N_BITNOT: if (!const_value(c, n->l, &a)) return 0; *v = ~a; return 1;
    case N_NOT: if (!const_value(c, n->l, &a)) return 0; *v = !a; return 1;
    case N_COND: if (!const_value(c, n->l, &a)) return 0; return const_value(c, a ? n->r : n->c3, v);
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE: case N_LAND: case N_LOR: {
        if (!const_value(c, n->l, &a) || !const_value(c, n->r, &b)) return 0;
        int u = n->l->type->is_unsigned || n->r->type->is_unsigned || is_pointer(n->l->type) || is_pointer(n->r->type);
        if (c->ptr == 4 && n->op != N_LAND && n->op != N_LOR) u = common_operands(c, n, &a, &b);
        sdc_u64 ua = (sdc_u64)a, ub = (sdc_u64)b;
        switch (n->op) {
        case N_EQ: *v = a == b; break; case N_NE: *v = a != b; break;
        case N_LT: *v = u ? ua < ub : a < b; break; case N_LE: *v = u ? ua <= ub : a <= b; break;
        case N_GT: *v = u ? ua > ub : a > b; break; case N_GE: *v = u ? ua >= ub : a >= b; break;
        case N_LAND: *v = a && b; break; default: *v = a || b;
        }
        return 1;
    }
    case N_ADD: case N_SUB: case N_MUL: case N_AND: case N_OR: case N_XOR: case N_SHL: case N_SHR: case N_DIV: case N_MOD: {
        if (!const_value(c, n->l, &a) || !const_value(c, n->r, &b)) return 0;
        int u = n->type->is_unsigned || is_pointer(n->type);
        if (c->ptr == 4 && n->op != N_SHL && n->op != N_SHR) { a = truncate(a, n->type); b = truncate(b, n->type); }
        sdc_u64 ua = (sdc_u64)a, ub = (sdc_u64)b;
        switch (n->op) {
        case N_ADD: *v = (sdc_i64)(ua + ub); break; case N_SUB: *v = (sdc_i64)(ua - ub); break;
        case N_MUL: *v = (sdc_i64)(ua * ub); break;
        case N_AND: *v = a & b; break; case N_OR: *v = a | b; break; case N_XOR: *v = a ^ b; break;
        case N_SHL: *v = (sdc_i64)(ua << (b & 63)); break;
        case N_SHR: *v = u ? (sdc_i64)(ua >> (b & 63)) : a >> (b & 63); break;
        default:
            if (!b || (!u && b == -1)) return 0;
            if (u) *v = (sdc_i64)(n->op == N_DIV ? ua / ub : ua % ub);
            else *v = n->op == N_DIV ? a / b : a % b;
        }
        return 1;
    }
    default: return 0;
    }
}
static int const_value(struct Cc* c, struct Node* n, sdc_i64* v) {
    if (!const_value_op(c, n, v)) return 0;
    if (n->type && is_scalar(n->type) && n->type->kind != TY_ARRAY) *v = truncate(*v, n->type);
    return 1;
}
enum { AK_REG, AK_MEM, AK_IMM };
struct AsmOp {
    char name[48];
    const char* constraint;
    struct Node* e;
    int out, rw, kind, reg, tie, size, slot, aslot;
    int byte; const char* direct;   /* 32-bit targets: needs al..dl; memory operand without a register */
    sdc_i64 imm;
};
static const char* asm_string(struct Cc* c, int* length) {
    /* adjacent literals joined */
    struct SdcBuf b = {0};
    if (tok(c)->kind != TK_STR) fail_tok(c, "expected a string");
    while (tok(c)->kind == TK_STR) { struct Token* s = next(c); sdc_buf_put(&b, s->str, (sdc_size)s->str_len); }
    const char* r = dup_text(c, b.data ? b.data : "", (int)b.len);
    if (length) *length = (int)b.len;
    sdc_buf_free(&b);
    return r;
}
static int asm_operands(struct Cc* c, struct AsmOp* ops, int n, int out) {
    if (is(c, ":") || is(c, ")")) return n;
    for (;;) {
        if (n >= 30) fail(c, "too many asm operands");
        struct AsmOp* o = &ops[n]; sdc_fill(o, 0, sizeof(*o));
        o->tie = -1; o->reg = -1; o->out = out;
        if (accept(c, "[")) {
            struct Token* nm = tok(c);
            if (nm->kind != TK_IDENT) fail_tok(c, "expected an operand name");
            next(c);
            int l = nm->len < 47 ? nm->len : 47; sdc_copy(o->name, nm->text, (sdc_size)l); o->name[l] = 0;
            expect(c, "]");
        }
        o->constraint = asm_string(c, 0);
        expect(c, "(");
        o->e = expr(c);
        expect(c, ")");
        n++;
        if (!accept(c, ",")) return n;
    }
}
static void asm_text32(struct Cc* c, struct SdcBuf* b, struct AsmOp* o, char modifier);
static void asm_operand_text(struct Cc* c, struct SdcBuf* b, struct AsmOp* o, char modifier) {
    if (c->ptr == 4) { asm_text32(c, b, o, modifier); return; }
    if (o->kind == AK_IMM) {
        if (modifier != 'c' && modifier != 'P' && modifier != 'n') sdc_buf_byte(b, '$');
        sdc_buf_num(b, modifier == 'n' ? -o->imm : o->imm);
        return;
    }
    if (o->kind == AK_MEM) { sdc_buf_str(b, "(%"); sdc_buf_str(b, gpr_names[o->reg][3]); sdc_buf_byte(b, ')'); return; }
    int index = size_index(o->size);
    if (modifier == 'b') index = 0; else if (modifier == 'w') index = 1; else if (modifier == 'k') index = 2; else if (modifier == 'q') index = 3;
    const char* name = modifier == 'h' ? gpr_names[o->reg][4] : gpr_names[o->reg][index];
    if (!name) fail(c, "asm operand has no such register form");
    if (modifier != 'c' && modifier != 'P') sdc_buf_byte(b, '%');
    sdc_buf_str(b, name);
}
/* The template with its operands, labels and escapes filled in. */
static void asm_template(struct Cc* c, struct Token* t, const char* templ, int tlen, struct AsmOp* ops, int nops,
                         const char** labels, int nlabels, struct SdcBuf* b) {
    int unique = c->labels++;
    for (int i = 0; i < tlen; i++) {
        char ch = templ[i];
        if (ch != '%') { sdc_buf_byte(b, ch); continue; }
        char nx = i + 1 < tlen ? templ[i + 1] : 0;
        if (nx == '%') { sdc_buf_byte(b, '%'); i++; continue; }
        if (nx == '=') { sdc_buf_num(b, unique); i++; continue; }
        if (nx == '{' || nx == '|' || nx == '}') { i++; continue; }   /* dialect alternatives: keep the first */
        int j = i + 1; char modifier = 0;
        if (j < tlen && ((templ[j] >= 'a' && templ[j] <= 'z') || (templ[j] >= 'A' && templ[j] <= 'Z')) &&
            j + 1 < tlen && ((templ[j + 1] >= '0' && templ[j + 1] <= '9') || templ[j + 1] == '[')) modifier = templ[j++];
        int index = -1;
        if (j < tlen && templ[j] == '[') {
            int e = j + 1; while (e < tlen && templ[e] != ']') e++;
            for (int k = 0; k < nops; k++) if ((int)sdc_strlen(ops[k].name) == e - j - 1 && sdc_strneq(ops[k].name, templ + j + 1, (sdc_size)(e - j - 1))) index = k;
            for (int k = 0; k < nlabels && index < 0; k++) if ((int)sdc_strlen(labels[k]) == e - j - 1 && sdc_strneq(labels[k], templ + j + 1, (sdc_size)(e - j - 1))) index = nops + k;
            if (index < 0) fail_at(c, t, "unknown asm operand name", templ + j + 1, e - j - 1);
            j = e + 1;
        } else if (j < tlen && templ[j] >= '0' && templ[j] <= '9') {
            index = 0; while (j < tlen && templ[j] >= '0' && templ[j] <= '9') index = index * 10 + templ[j++] - '0';
        } else { sdc_buf_byte(b, '%'); continue; }   /* a register like %eax */
        if (index >= nops + nlabels) fail_at(c, t, "asm operand number out of range", 0, 0);
        if (index >= nops) sdc_buf_fmt(b, "__G%d_%s", c->ret_label, labels[index - nops]);
        else asm_operand_text(c, b, &ops[index], modifier);
        i = j - 1;
    }
}
#include "sdc_cc32.h"
static void gnu_asm(struct Cc* c, struct Token* t) {
    for (;;) {
        if (accept(c, "volatile") || accept(c, "inline")) continue;
        if (accept(c, "goto")) continue;
        break;
    }
    expect(c, "(");
    int tlen = 0;
    const char* templ = asm_string(c, &tlen);
    if (accept(c, ")")) {   /* basic asm: no operands; AT&T in x86 objects, NASM-style in x86 SDOS apps */
        expect(c, ";");
        c->pool += 4;
        if (c->object && !c->arm) sdc_buf_str(c->code, "    .att_syntax\n");
        sdc_buf_str(c->code, "    "); sdc_buf_put(c->code, templ, (sdc_size)tlen); sdc_buf_byte(c->code, '\n');
        if (c->object && !c->arm) sdc_buf_str(c->code, "    .intel_syntax noprefix\n");
        return;
    }
    struct AsmOp ops[32];
    int nops = 0, nout = 0;
    int clobbered[16] = {0};
    const char* labels[16]; int nlabels = 0;
    const char* clobbers[32]; int nclobbers = 0;
    expect(c, ":");
    nops = nout = asm_operands(c, ops, 0, 1);
    if (accept(c, ":")) {
        nops = asm_operands(c, ops, nops, 0);
        if (accept(c, ":")) {
            while (tok(c)->kind == TK_STR) {
                const char* cl = asm_string(c, 0);
                if (nclobbers < 32) clobbers[nclobbers++] = cl;
                if (*cl == '%') cl++;
                for (int r = 0; r < 16; r++) for (int s = 0; s < 4; s++) if (sdc_streq(cl, gpr_names[r][s])) clobbered[r] = 1;
                if (!accept(c, ",")) break;
            }
            if (accept(c, ":")) {
                while (tok(c)->kind == TK_IDENT && nlabels < 16) {
                    struct Token* l = next(c);
                    labels[nlabels++] = dup_text(c, l->text, l->len);
                    if (!accept(c, ",")) break;
                }
            }
        }
    }
    expect(c, ")"); expect(c, ";");
    if (c->ptr == 4) { asm32(c, t, templ, tlen, ops, nops, nout, clobbers, nclobbers, labels, nlabels); return; }
    /* classify operands */
    int used[16] = {0};
    used[4] = used[5] = 1;   /* rsp, rbp */
    for (int r = 0; r < 16; r++) if (clobbered[r]) used[r] = 1;
    int want[32];
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        int allow_reg = 0, allow_mem = 0, allow_imm = 0; want[i] = -1;
        for (const char* p = o->constraint; *p; p++) {
            switch (*p) {
            case '=': break;
            case '+': o->rw = 1; break;
            case '&': case '%': case '?': case '!': case '*': case ',': case ' ': break;
            case 'a': want[i] = 0; break; case 'b': want[i] = 3; break; case 'c': want[i] = 1; break;
            case 'd': want[i] = 2; break; case 'S': want[i] = 6; break; case 'D': want[i] = 7; break;
            case 'r': case 'q': case 'R': case 'Q': case 'l': allow_reg = 1; break;
            case 'g': allow_reg = allow_mem = allow_imm = 1; break;
            case 'X': allow_reg = allow_mem = allow_imm = 1; break;
            case 'm': case 'o': case 'V': case '<': case '>': allow_mem = 1; break;
            case 'i': case 'n': case 'I': case 'J': case 'K': case 'L': case 'M': case 'N': case 'e': case 'Z': case 's': case 'E': case 'F': case 'O':
                allow_imm = 1; break;
            default:
                if (*p >= '0' && *p <= '9') { o->tie = *p - '0'; break; }
                fail_at(c, t, "unsupported asm constraint", o->constraint, -1);
            }
        }
        struct Type* ty = o->e->type;
        o->size = ty->kind == TY_ARRAY || ty->kind == TY_FUNC ? 8 : ty->size > 8 ? 8 : ty->size < 1 ? 8 : ty->size;
        if (ty->kind == TY_STRUCT && !allow_mem) fail_at(c, t, "struct values cannot be asm register operands", 0, 0);
        if (o->tie >= 0) {
            if (o->out || o->tie >= nout) fail_at(c, t, "bad matching asm constraint", o->constraint, -1);
            o->kind = AK_REG;
            continue;
        }
        sdc_i64 v;
        if (want[i] >= 0) { o->kind = AK_REG; o->reg = want[i]; used[want[i]] = 1; }
        else if (!o->out && allow_imm && const_value(c, o->e, &v)) { o->kind = AK_IMM; o->imm = v; }
        else if (allow_reg) o->kind = AK_REG;
        else if (allow_mem) o->kind = AK_MEM;
        else fail_at(c, t, "asm operand needs a constant", o->constraint, -1);
        if ((o->out || o->kind == AK_MEM) && !is_lvalue(o->e)) fail_at(c, t, "asm output or memory operand needs a variable", o->constraint, -1);
    }
    /* registers for the rest, callee-saved ones last */
    static const int pool[] = {10, 11, 9, 8, 6, 7, 2, 1, 0, 3, 12, 13, 14, 15};
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        if (o->tie >= 0) continue;
        if ((o->kind == AK_REG || o->kind == AK_MEM) && o->reg < 0) {
            for (unsigned k = 0; k < sizeof(pool) / sizeof(pool[0]); k++) if (!used[pool[k]]) { o->reg = pool[k]; used[pool[k]] = 1; break; }
            if (o->reg < 0) fail_at(c, t, "asm needs more registers than are free", 0, 0);
        }
    }
    for (int i = 0; i < nops; i++) if (ops[i].tie >= 0) {
        struct AsmOp* target = &ops[ops[i].tie];
        if (target->kind != AK_REG) fail_at(c, t, "a matching asm constraint needs a register output", 0, 0);
        ops[i].reg = target->reg;
    }
    /* evaluate operands into frame slots (the temporary stack stays balanced) */
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind == AK_IMM) continue;
        if (o->kind == AK_MEM || o->out) {
            o->aslot = alloc_local(c, c->t_long);
            gen_addr(c, o->e);
            emit(c, "mov [rbp-%d], rax", o->aslot);
        }
        if (o->kind == AK_REG && (!o->out || o->rw)) {
            o->slot = alloc_local(c, c->t_long);
            gen_expr(c, o->e);
            emit(c, "mov [rbp-%d], rax", o->slot);
        }
    }
    int saved[16] = {0};
    for (int r = 0; r < 16; r++) if (used[r] && callee_saved(r)) { saved[r] = 1; emit(c, "push %s", gpr_names[r][3]); }
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind == AK_MEM) emit(c, "mov %s, [rbp-%d]", gpr_names[o->reg][3], o->aslot);
        else if (o->kind == AK_REG && o->slot) emit(c, "mov %s, [rbp-%d]", gpr_names[o->reg][3], o->slot);
    }
    /* the template */
    struct SdcBuf b = {0};
    asm_template(c, t, templ, tlen, ops, nops, labels, nlabels, &b);
    sdc_buf_str(c->code, "    .att_syntax\n    ");
    for (sdc_size k = 0; k < b.len; k++) { sdc_buf_byte(c->code, b.data[k]); if (b.data[k] == '\n') sdc_buf_str(c->code, "    "); }
    sdc_buf_str(c->code, "\n    .intel_syntax noprefix\n");
    sdc_buf_free(&b);
    /* store register outputs */
    int scratch = -1;
    static const int scratch_pool[] = {11, 10, 9, 8, 6, 7, 2, 1, 0};
    for (unsigned k = 0; k < sizeof(scratch_pool) / sizeof(scratch_pool[0]) && scratch < 0; k++) {
        int r = scratch_pool[k], taken = 0;
        for (int i = 0; i < nout; i++) if (ops[i].kind == AK_REG && ops[i].reg == r) taken = 1;
        if (!taken) scratch = r;
    }
    for (int i = 0; i < nout; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind != AK_REG) continue;
        emit(c, "mov %s, [rbp-%d]", gpr_names[scratch][3], o->aslot);
        emit(c, "mov [%s], %s", gpr_names[scratch][3], gpr_names[o->reg][size_index(o->size)]);
    }
    for (int r = 15; r >= 0; r--) if (saved[r]) emit(c, "pop %s", gpr_names[r][3]);
}
/* asm("...") at file scope: copied into the text section */
static void toplevel_asm(struct Cc* c) {
    expect(c, "(");
    int n = 0;
    const char* text = asm_string(c, &n);
    expect(c, ")"); accept(c, ";");
    if (c->object) sdc_buf_str(&c->text, c->arm ? "\n    .text\n" : "\n    section .text\n    .att_syntax\n");
    sdc_buf_str(&c->text, "    "); sdc_buf_put(&c->text, text, (sdc_size)n);
    if (c->object) sdc_buf_str(&c->text, c->arm ? "\n    .text\n" : "\n    .intel_syntax noprefix\n    section .text\n"); else sdc_buf_byte(&c->text, '\n');
}
static struct Node* frame_node(struct Cc* c, sdc_i64 at, struct Type* t) {
    struct Node* n = new_node(c, N_FRAME, t, tok(c));
    n->value = at;
    return n;
}
/* Designators in a braced initialiser: ".name =" picks a struct member,
   "[N] =" an array element; following initialisers continue from there.
   Returns 1 when one was read. */
static int designator(struct Cc* c, struct Type* t, int* index, struct Member** member) {
    if (t->kind == TY_STRUCT && is(c, ".") && c->toks[c->pos + 1].kind == TK_IDENT) {
        next(c);
        struct Token* name = next(c);
        struct Member* m = t->members;
        while (m && !(sdc_strlen(m->name) == (sdc_size)name->len && sdc_strneq(m->name, name->text, (sdc_size)name->len))) m = m->next;
        if (!m) fail_at(c, name, "no such member", name->text, name->len);
        *member = m;
        if (!accept(c, "=")) fail(c, "nested designators are not supported (write .a = { .b = ... })");
        return 1;
    }
    if (t->kind == TY_ARRAY && accept(c, "[")) {
        struct Node* e = conditional(c);
        struct Const v = eval(c, e, 1);
        expect(c, "]");
        if (v.value < 0 || (t->length >= 0 && v.value >= t->length)) fail_at(c, e->tok, "array designator out of range", 0, 0);
        *index = (int)v.value;
        if (!accept(c, "=")) fail(c, "nested designators are not supported");
        return 1;
    }
    return 0;
}
/* Initialises the object at rbp+at (at < 0) of type t. */
static void local_init(struct Cc* c, sdc_i64 at, struct Type* t) {
    if (t->kind == TY_ARRAY && t->base->size == 1 && tok(c)->kind == TK_STR) {
        struct Node* s = string_literal(c);
        const char* bytes = (const char*)s->r;
        if (c->ptr == 4) { string32(c, at, s, t->length); return; }
        /* the array was zeroed; copy the characters */
        for (int i = 0; i < t->length && i < s->argc; i++)
            emit(c, "mov byte [rbp-%D], %d", -(at + i), (int)(unsigned char)bytes[i]);
        return;
    }
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT) {
        if (!is(c, "{")) {
            if (t->kind == TY_STRUCT) {
                int save = c->pos;
                struct Node* e = assign(c);
                if (e->type->kind == TY_STRUCT && same_struct(e->type, t)) {
                    struct Node* n = new_node(c, N_ASSIGN, t, e->tok); n->l = frame_node(c, at, t); n->r = e;
                    gen_expr(c, n);
                    return;
                }
                c->pos = save;
            }
            /* brace elision: the aggregate takes the next initialisers */
            int count = t->kind == TY_ARRAY ? t->length : 0;
            struct Member* m = t->kind == TY_STRUCT ? t->members : 0;
            for (int i = 0; t->kind == TY_ARRAY ? i < count : m != 0; i++) {
                if (i) {
                    if (!is(c, ",")) break;
                    struct Token* after = &c->toks[c->pos + 1];
                    if (equal(after, "}") || equal(after, ".") || equal(after, "[")) break;
                    next(c);
                }
                if (t->kind == TY_ARRAY) local_init(c, at + (sdc_i64)i * t->base->size, t->base);
                else { local_init(c, at + m->offset, m->type); m = t->is_union ? 0 : m->next; }
            }
            return;
        }
        next(c);
        if (t->kind == TY_ARRAY) {
            for (int i = 0, first = 1; !is(c, "}"); i++, first = 0) {
                if (!first && !accept(c, ",")) break;
                if (is(c, "}")) break;
                designator(c, t, &i, 0);
                if (i >= t->length) fail(c, "too many initialisers");
                local_init(c, at + (sdc_i64)i * t->base->size, t->base);
            }
        } else {
            struct Member* m = t->members;
            for (int i = 0; !is(c, "}"); i++) {
                if (i && !accept(c, ",")) break;
                if (is(c, "}")) break;
                designator(c, t, 0, &m);
                if (!m) fail(c, "too many initialisers");
                local_init(c, at + m->offset, m->type);
                m = t->is_union ? 0 : m->next;
            }
        }
        expect(c, "}");
        return;
    }
    if (accept(c, "{")) { local_init(c, at, t); accept(c, ","); expect(c, "}"); return; }
    struct Node* e = assign(c);
    need_scalar(c, e);
    struct Node* n = new_node(c, N_ASSIGN, t, e->tok);
    n->l = frame_node(c, at, t); n->r = e;
    gen_expr(c, n);
}
/* Counts the elements of an array initialiser without consuming it. */
static int count_initialisers(struct Cc* c, struct Type* base) {
    if (tok(c)->kind == TK_STR && base->size == 1) {
        int n = 0;
        for (int i = c->pos; c->toks[i].kind == TK_STR; i++) n += c->toks[i].str_len;
        return n + 1;
    }
    if (!is(c, "{")) fail(c, "an array without a size needs an initialiser");
    int depth = 0, count = 0, i = c->pos;
    for (;; i++) {
        struct Token* t = &c->toks[i];
        if (t->kind == TK_EOF) fail(c, "unterminated initialiser");
        if (equal(t, "{") || equal(t, "(") || equal(t, "[")) { if (depth++ == 0) continue; }
        else if (equal(t, "}") || equal(t, ")") || equal(t, "]")) { if (--depth == 0) { if (!equal(&c->toks[i - 1], ",") && !equal(&c->toks[i - 1], "{")) count++; break; } }
        else if (depth == 1 && equal(t, ",")) count++;
    }
    return count;
}
static void global_init(struct Cc* c, struct Type* t, sdc_u8* bytes, int offset, struct SdcBuf* relocs);
static struct Var* declare_static(struct Cc* c, struct Var* v, int has_init);

/* (type){ ... }: inside a function a zeroed, initialised frame object (its
   stores are emitted where the literal is parsed); at file scope an
   anonymous static object. */
static struct Node* compound_literal(struct Cc* c, struct Type* type, struct Token* t) {
    if (type->kind == TY_ARRAY && type->length < 0) type = array_of(c, type->base, count_initialisers(c, type->base));
    if (!type->complete && type->kind != TY_ARRAY) fail_at(c, t, "compound literal of an incomplete type", 0, 0);
    if (!c->func) {
        struct SdcBuf b = {0}; sdc_buf_fmt(&b, "__cl%d", c->statics++);
        struct Var* v = add_var(c, dup_text(c, sdc_buf_cstr(&b), (int)b.len), type);
        sdc_buf_free(&b);
        v->is_local = 0; v->is_static = 1;
        declare_static(c, v, 2);
        struct Node* n = new_node(c, N_VAR, type, t);
        n->var = v;
        return n;
    }
    int at = alloc_local(c, type);
    if (c->ptr == 4 && (type->kind == TY_ARRAY || type->kind == TY_STRUCT)) zero32(c, at, type->size);
    else if (type->kind == TY_ARRAY || type->kind == TY_STRUCT) {
        emit(c, "lea rdi, [rbp-%d]", at); emit(c, "mov ecx, %d", type->size);
        emit(c, "xor eax, eax"); emit(c, "rep stosb");
    }
    local_init(c, -(sdc_i64)at, type);
    return frame_node(c, -(sdc_i64)at, type);
}

static void declaration(struct Cc* c) {
    struct DeclSpec spec = {0};
    struct Type* base = declspec(c, &spec);
    if (accept(c, ";")) return;
    for (int first = 1; ; first = 0) {
        if (!first) expect(c, ",");
        struct Token* name = 0;
        struct Type* t = declarator(c, base, &name, 0);
        if (!name) fail(c, "a declaration needs a name");
        struct Attr attr = spec.attr;
        attributes(c, &attr);
        const char* asm_reg = 0;
        if (c->ptr == 4 && t->kind != TY_FUNC && accept(c, "asm")) { expect(c, "("); asm_reg = asm_string(c, 0); expect(c, ")"); attributes(c, &attr); }
        if (attr.align && t->kind != TY_FUNC) {
            if (c->arm && attr.align > 8 && !spec.is_static && !spec.is_typedef) fail_at(c, name, "aligned() over 8 on a local variable is not supported", 0, 0);
            /* rbp is 16-byte aligned, so frame objects can be aligned up to 16 */
            if (attr.align > 16 && !spec.is_static && !spec.is_typedef) fail_at(c, name, "aligned() over 16 on a local variable is not supported", 0, 0);
            t = aligned_type(c, t, attr.align);
        }
        const char* n = dup_text(c, name->text, name->len);
        if (spec.is_typedef) { struct Var* v = add_var(c, n, t); v->is_typedef = 1; }
        else if (t->kind == TY_FUNC) {
            /* a block-scope function declaration names the file-scope function */
            struct Var* f = find_var(c, name->text, name->len);
            if (!f || f->type->kind != TY_FUNC) {
                struct Var** at = &c->vars; while (*at && (*at)->scope > 0) at = &(*at)->next;
                f = alloc(c, sizeof(*f)); f->name = n; f->type = t;
                f->next = *at; *at = f;
                f->label = sym_label(c, n, 0);
            }
        }
        else if (t->kind == TY_VOID) fail_at(c, name, "a variable cannot be void", n, -1);
        else if (spec.is_extern && c->ptr == 4) {   /* names a file-scope variable */
            struct Var* v = find_var(c, name->text, name->len);
            if (v && v->scope > 0) fail_at(c, name, "extern of a name that a local variable hides is not supported", n, -1);
            if (!v) {
                struct Var** at = &c->vars; while (*at && (*at)->scope > 0) at = &(*at)->next;
                v = alloc(c, sizeof(*v)); v->name = n; v->type = t; v->is_extern = 1; v->is_weak = attr.weak;
                v->next = *at; *at = v;
                v->label = sym_label(c, n, 0);
            }
        }
        else {
            if (t->kind == TY_ARRAY && t->length < 0) {
                if (!is(c, "=")) fail_at(c, name, "an array without a size needs an initialiser", 0, 0);
                c->pos++;
                int length = count_initialisers(c, t->base);
                c->pos--;
                t = array_of(c, t->base, length);
            }
            if (!t->complete || (t->kind == TY_STRUCT && !t->size && !t->members)) fail_at(c, name, "incomplete type", n, -1);
            if (spec.is_extern) fail_at(c, name, "extern inside a function is not supported (declare it outside)", 0, 0);
            struct Var* v = add_var(c, n, t);
            if (spec.is_static) {
                v->is_local = 0;
                declare_static(c, v, is(c, "="));
            } else {
                v->is_local = 1;
                v->offset = alloc_local(c, t);
                v->asm_reg = asm_reg;
                if (accept(c, "=")) {
                    if (c->ptr == 4 && (t->kind == TY_ARRAY || t->kind == TY_STRUCT)) zero32(c, v->offset, t->size);
                    else if (t->kind == TY_ARRAY || t->kind == TY_STRUCT) {
                        emit(c, "lea rdi, [rbp-%d]", v->offset); emit(c, "mov ecx, %d", t->size);
                        emit(c, "xor eax, eax"); emit(c, "rep stosb");
                    }
                    local_init(c, -(sdc_i64)v->offset, t);
                }
            }
        }
        if (accept(c, ";")) return;
    }
}
static void statement(struct Cc* c) {
    struct Token* t = tok(c);
    if (accept(c, "{")) {
        enter_scope(c);
        while (!accept(c, "}")) {
            if (tok(c)->kind == TK_EOF) fail_tok(c, "expected '}'");
            if (is_typename(c) && !is_next(c, ":")) declaration(c);
            else statement(c);
        }
        leave_scope(c);
        return;
    }
    if (accept(c, ";")) return;
    if (accept(c, "if")) {
        int other = c->labels++, out = c->labels++;
        expect(c, "("); struct Node* cond = expr(c); expect(c, ")");
        need_scalar(c, cond);
        gen_cond(c, cond, other, 0);
        statement(c);
        if (accept(c, "else")) {
            jump(c, out);
            label(c, other);
            statement(c);
            label(c, out);
        } else label(c, other);
        return;
    }
    if (accept(c, "while")) {
        int top = c->labels++, out = c->labels++;
        int saved_break = c->break_label, saved_continue = c->continue_label;
        c->break_label = out; c->continue_label = top;
        expect(c, "("); struct Node* cond = expr(c); expect(c, ")");
        need_scalar(c, cond);
        label(c, top);
        gen_cond(c, cond, out, 0);
        statement(c);
        jump(c, top);
        label(c, out);
        c->break_label = saved_break; c->continue_label = saved_continue;
        return;
    }
    if (accept(c, "do")) {
        int top = c->labels++, cont = c->labels++, out = c->labels++;
        int saved_break = c->break_label, saved_continue = c->continue_label;
        c->break_label = out; c->continue_label = cont;
        label(c, top);
        statement(c);
        expect(c, "while"); expect(c, "("); struct Node* cond = expr(c); expect(c, ")"); expect(c, ";");
        need_scalar(c, cond);
        label(c, cont);
        gen_cond(c, cond, top, 1);
        label(c, out);
        c->break_label = saved_break; c->continue_label = saved_continue;
        return;
    }
    if (accept(c, "for")) {
        int top = c->labels++, cont = c->labels++, out = c->labels++;
        int saved_break = c->break_label, saved_continue = c->continue_label;
        enter_scope(c);
        expect(c, "(");
        if (is_typename(c)) declaration(c);
        else { if (!is(c, ";")) gen_discard(c, expr(c)); expect(c, ";"); }
        struct Node* cond = is(c, ";") ? 0 : expr(c);
        expect(c, ";");
        struct Node* step = is(c, ")") ? 0 : expr(c);
        expect(c, ")");
        c->break_label = out; c->continue_label = cont;
        label(c, top);
        if (cond) { need_scalar(c, cond); gen_cond(c, cond, out, 0); }
        statement(c);
        label(c, cont);
        if (step) gen_discard(c, step);
        jump(c, top);
        label(c, out);
        leave_scope(c);
        c->break_label = saved_break; c->continue_label = saved_continue;
        return;
    }
    if (accept(c, "switch")) {
        expect(c, "("); struct Node* value = expr(c); expect(c, ")");
        if (!is_integer(value->type)) fail_at(c, t, "switch needs a whole number", 0, 0);
        int slot = alloc_local(c, c->t_llong);
        struct Type* vt = promote(c, value->type);
        if (c->ptr == 4) { struct Mem m = {MB_FRAME, -(sdc_i64)slot, 0}; as32(c, value, vt); store32(c, m, vt); }
        else { gen_expr(c, value); emit(c, "mov [rbp-%d], rax", slot); }
        int dispatch = c->labels++, out = c->labels++;
        jump(c, dispatch);
        struct Switch sw = {0, -1}; struct Switch* saved = c->sw;
        int saved_break = c->break_label;
        c->sw = &sw; c->break_label = out;
        statement(c);
        jump(c, out);
        label(c, dispatch);
        if (c->ptr == 4) switch32(c, &sw, vt, slot);
        else for (struct Case* k = sw.cases; k; k = k->next) {
            emit(c, "mov rax, [rbp-%d]", slot);
            emit(c, "mov rdi, %D", k->value);
            emit(c, "cmp rax, rdi");
            emit(c, "je __L%d", k->label);
        }
        jump(c, sw.default_label >= 0 ? sw.default_label : out);
        label(c, out);
        c->sw = saved; c->break_label = saved_break;
        return;
    }
    if (accept(c, "case")) {
        if (!c->sw) fail_at(c, t, "case outside a switch", 0, 0);
        struct Case* k = alloc(c, sizeof(*k));
        k->value = const_expr(c); k->label = c->labels++;
        for (struct Case* o = c->sw->cases; o; o = o->next) if (o->value == k->value) fail_at(c, t, "duplicate case value", 0, 0);
        k->next = c->sw->cases; c->sw->cases = k;
        expect(c, ":");
        label(c, k->label);
        if (!is(c, "}")) statement(c);
        return;
    }
    if (accept(c, "default")) {
        if (!c->sw) fail_at(c, t, "default outside a switch", 0, 0);
        expect(c, ":");
        c->sw->default_label = c->labels++;
        label(c, c->sw->default_label);
        if (!is(c, "}")) statement(c);
        return;
    }
    if (accept(c, "break")) {
        if (!c->break_label) fail_at(c, t, "break outside a loop or switch", 0, 0);
        expect(c, ";"); jump(c, c->break_label); return;
    }
    if (accept(c, "continue")) {
        if (!c->continue_label) fail_at(c, t, "continue outside a loop", 0, 0);
        expect(c, ";"); jump(c, c->continue_label); return;
    }
    if (accept(c, "return")) {
        struct Type* ret = c->func->type->base;
        if (!accept(c, ";")) {
            struct Node* e = expr(c);
            expect(c, ";");
            if (ret->kind == TY_VOID) { if (e->type->kind != TY_VOID) fail_at(c, t, "a void function cannot return a value", 0, 0); gen_expr(c, e); }
            else if (ret->kind == TY_STRUCT) {
                if (e->type->kind != TY_STRUCT || e->type->size != ret->size) fail_at(c, t, "struct types do not match", 0, 0);
                if (c->ptr == 4) { return32(c, e, ret); jump(c, c->ret_label); return; }
                gen_expr(c, e);   /* rax = address of the value */
                if (!struct_regs(ret)) {
                    emit(c, "mov rsi, rax"); emit(c, "mov rdi, [rbp-%d]", c->ret_ptr);
                    emit(c, "mov ecx, %d", ret->size); emit(c, "rep movsb");
                    emit(c, "mov rax, [rbp-%d]", c->ret_ptr);
                } else {
                    int temp = alloc_local(c, array_of(c, c->t_long, 2));
                    struct SdcBuf b = {0}; sdc_buf_fmt(&b, "[rbp-%d]", temp);
                    copy_bytes(c, sdc_buf_cstr(&b), ret->size); sdc_buf_free(&b);
                    emit(c, "mov rax, [rbp-%d]", temp);
                    if (ret->size > 8) emit(c, "mov rdx, [rbp-%d]", temp - 8);
                }
            }
            else if (c->ptr == 4) { need_scalar(c, e); return32(c, e, ret); }
            else { need_scalar(c, e); gen_expr(c, e); normalize(c, ret); }
        }
        jump(c, c->ret_label);
        return;
    }
    if (is(c, "asm") || is(c, "__asm__")) {
        next(c);
        gnu_asm(c, t);
        return;
    }
    if (accept(c, "goto")) {
        /* statement boundaries have an empty temporary stack, so a plain jmp is safe */
        if (is(c, "*")) fail(c, "computed goto is not supported");
        struct Token* l = tok(c);
        if (l->kind != TK_IDENT) fail_tok(c, "expected a label name");
        next(c); expect(c, ";");
        emit(c, c->arm ? "b __G%d_%s" : "jmp __G%d_%s", c->ret_label, dup_text(c, l->text, l->len));
        return;
    }
    if (t->kind == TK_IDENT && is_next(c, ":") && !typedef_name(c, t)) {   /* label: */
        c->pos += 2;
        sdc_buf_fmt(c->code, "__G%d_%s:\n", c->ret_label, dup_text(c, t->text, t->len));
        if (is(c, "}")) return;   /* label at the end of a block */
        statement(c);
        return;
    }
    gen_discard(c, expr(c));
    expect(c, ";");
}

/* ---- declarations ------------------------------------------------------ */
static struct Tag* find_tag(struct Cc* c, const char* name, int current_scope_only) {
    for (struct Tag* t = c->tags; t; t = t->next) {
        if (current_scope_only && t->scope != c->scope) continue;
        if (sdc_streq(t->name, name)) return t;
    }
    return 0;
}
static struct Type* aligned_type(struct Cc* c, struct Type* t, int align) {
    if (align <= t->align) return t;
    struct Type* n = alloc(c, sizeof(*n));
    *n = *t;
    /* Like GCC, aligned(N) on a variable or typedef moves only the start:
       sizeof is unchanged (a 31-byte USB CBW aligned(64) is still 31 bytes).
       Struct types get their padded size from struct_decl instead. */
    n->align = align;
    if (c->ptr == 4 && !n->origin) n->origin = t;   /* still the same struct */
    return n;
}
static struct Type* struct_decl(struct Cc* c, int is_union) {
    const char* name = 0;
    struct Attr sa = {0};
    attributes(c, &sa);
    if (tok(c)->kind == TK_IDENT) name = ident(c);
    attributes(c, &sa);
    struct Type* t = 0;
    if (name) {
        struct Tag* tag = find_tag(c, name, is(c, "{"));
        if (tag) t = tag->type;
    }
    if (!t) {
        t = new_type(c, TY_STRUCT, 0, 1);
        t->is_union = is_union; t->complete = 0;
        if (name) { struct Tag* tag = alloc(c, sizeof(*tag)); tag->name = name; tag->type = t; tag->scope = c->scope; tag->next = c->tags; c->tags = tag; }
    }
    if (!accept(c, "{")) return t;
    if (t->complete) fail(c, "struct defined twice");
    struct Member head = {0}; struct Member* last = &head;
    int member_align[1024]; int nmembers = 0;
    while (!accept(c, "}")) {
        struct DeclSpec spec = {0};
        struct Type* base = declspec(c, &spec);
        for (int first = 1; ; first = 0) {
            if (!first) expect(c, ",");
            struct Token* mname = 0;
            struct Type* mt = declarator(c, base, &mname, 0);
            if (!mname) fail(c, "a member needs a name");
            struct Attr ma = spec.attr;
            attributes(c, &ma);
            /* flexible array member: "u8 data[];" last in a struct, size 0 */
            if (mt->kind == TY_ARRAY && mt->length < 0 && mt->base->complete && is(c, ";") && is_next(c, "}"))
                mt = array_of(c, mt->base, 0);
            if (!mt->complete || mt->kind == TY_VOID || mt->kind == TY_FUNC || (mt->kind == TY_ARRAY && mt->length < 0))
                fail_at(c, mname, "member has an incomplete type", mname->text, mname->len);
            if (is(c, ":")) fail(c, "bit fields are not supported");
            if (nmembers == 1024) fail(c, "too many struct members");
            struct Member* m = alloc(c, sizeof(*m));
            m->name = dup_text(c, mname->text, mname->len); m->type = mt;
            member_align[nmembers++] = ma.align ? -ma.align : ma.packed ? 1 : 0;   /* <0: explicit aligned() */
            last = last->next = m;
            attributes(c, &ma);
            if (accept(c, ";")) break;
        }
    }
    attributes(c, &sa);
    /* layout: natural alignment, 1 when packed, raised by aligned(N) */
    int offset = 0, align = 1, size = 0, k = 0;
    for (struct Member* m = head.next; m; m = m->next, k++) {
        int a = sa.packed ? 1 : m->type->align;
        if (member_align[k] == 1) a = 1;
        if (member_align[k] < 0 && -member_align[k] > a) a = -member_align[k];
        if (a < 1) a = 1;
        if (is_union) m->offset = 0;
        else { offset = (offset + a - 1) / a * a; m->offset = offset; offset += m->type->size; }
        if (m->type->size > size) size = m->type->size;
        if (a > align) align = a;
    }
    if (sa.align > align) align = sa.align;
    if (!is_union) size = offset;
    t->members = head.next; t->align = align;
    t->size = (size + align - 1) / align * align;
    t->complete = 1;
    return t;
}
static struct Type* enum_decl(struct Cc* c) {
    if (tok(c)->kind == TK_IDENT) ident(c);
    if (!accept(c, "{")) return c->t_int;
    sdc_i64 value = 0;
    while (!accept(c, "}")) {
        const char* name = ident(c);
        if (accept(c, "=")) value = const_expr(c);
        struct Var* v = add_var(c, name, c->t_int);
        v->is_enum = 1; v->enum_value = value++;
        if (!accept(c, ",")) { expect(c, "}"); break; }
    }
    return c->t_int;
}
static struct Type* declspec(struct Cc* c, struct DeclSpec* spec) {
    int is_signed = 0, is_unsigned = 0, shorts = 0, longs = 0, chars = 0, ints = 0, voids = 0;
    struct Type* other = 0;
    for (;;) {
        struct Token* t = tok(c);
        if (accept(c, "typedef")) { if (!spec) fail_at(c, t, "typedef is not allowed here", 0, 0); spec->is_typedef = 1; }
        else if (accept(c, "static")) { if (spec) spec->is_static = 1; }
        else if (accept(c, "extern")) { if (spec) spec->is_extern = 1; }
        else if (accept(c, "const") || accept(c, "volatile") || accept(c, "register") || accept(c, "inline") || accept(c, "auto") || accept(c, "restrict")) {}
        else if (spec ? attributes(c, &spec->attr) : attributes(c, &(struct Attr){0})) {}
        else if (accept(c, "signed")) is_signed = 1;
        else if (accept(c, "unsigned")) is_unsigned = 1;
        else if (accept(c, "short")) shorts++;
        else if (accept(c, "long")) longs++;
        else if (accept(c, "char")) chars++;
        else if (accept(c, "int")) ints++;
        else if (accept(c, "_Bool")) other = c->t_bool;
        else if (accept(c, "void")) voids++;
        else if (accept(c, "struct")) other = struct_decl(c, 0);
        else if (accept(c, "union")) other = struct_decl(c, 1);
        else if (accept(c, "enum")) other = enum_decl(c);
        else if (!other && !is_signed && !is_unsigned && !shorts && !longs && !chars && !ints && !voids && typedef_name(c, t)) {
            other = typedef_name(c, t)->type; next(c);
        } else break;
    }
    if (other) return other;
    if (voids) return c->t_void;
    if (chars) return is_unsigned ? c->t_uchar : is_signed ? c->t_schar : c->t_char;
    if (shorts) return is_unsigned ? c->t_ushort : c->t_short;
    if (longs > 1) return is_unsigned ? c->t_ullong : c->t_llong;
    if (longs) return is_unsigned ? c->t_ulong : c->t_long;
    if (ints || is_signed || is_unsigned) return is_unsigned ? c->t_uint : c->t_int;
    fail_tok(c, is(c, "double") || is(c, "float") ? "floating point is not supported" : "expected a type");
    return 0;
}
static struct Type* type_suffix(struct Cc* c, struct Type* base, const char** param_names) {
    if (accept(c, "(")) {
        struct Type* f = new_type(c, TY_FUNC, 1, 1);
        f->base = base;
        if (base->kind == TY_ARRAY || base->kind == TY_FUNC) fail(c, "a function cannot return an array or function");
        if (accept(c, ")")) { f->variadic = 1; return f; }   /* () : unspecified parameters */
        if (is(c, "void") && is_next(c, ")")) { c->pos += 2; return f; }
        for (;;) {
            if (accept(c, "...")) { f->variadic = 1; expect(c, ")"); break; }
            struct Type* pb = declspec(c, 0);
            struct Token* pname = 0;
            struct Type* pt = declarator(c, pb, &pname, 0);
            if (pt->kind == TY_ARRAY) pt = pointer_to(c, pt->base);
            if (pt->kind == TY_FUNC) pt = pointer_to(c, pt);
            if (pt->kind == TY_VOID) fail(c, "a parameter cannot be void");
            if (f->nparams == MAX_ARGS) fail(c, "too many parameters (16 at most)");
            if (param_names) param_names[f->nparams] = pname ? dup_text(c, pname->text, pname->len) : 0;
            f->params[f->nparams++] = pt;
            if (accept(c, ")")) break;
            expect(c, ",");
        }
        return f;
    }
    if (accept(c, "[")) {
        int length = -1;
        if (!is(c, "]")) {
            sdc_i64 v = const_expr(c);
            if (v < 0 || v > 0x10000000) fail(c, "bad array size");
            length = (int)v;
        }
        expect(c, "]");
        struct Type* inner = type_suffix(c, base, 0);
        if (!inner->complete || inner->kind == TY_VOID || (inner->kind == TY_ARRAY && inner->length < 0)) fail(c, "array of an incomplete type");
        return array_of(c, inner, length);
    }
    return base;
}
static struct Type* declarator(struct Cc* c, struct Type* base, struct Token** name, const char** param_names) {
    while (accept(c, "*")) {
        base = pointer_to(c, base);
        while (accept(c, "const") || accept(c, "volatile") || accept(c, "restrict")) {}
    }
    if (is(c, "(") && (is_next(c, "*") || is_next(c, "^"))) {
        /* grouped declarator, e.g. int (*fp)(int): the suffix after the
           group applies first, then the group's own declarator */
        int start = c->pos, depth = 0;
        do {
            if (tok(c)->kind == TK_EOF) fail(c, "unbalanced parentheses in a declarator");
            if (is(c, "(")) depth++; else if (is(c, ")")) depth--;
            next(c);
        } while (depth);
        struct Type* outer = type_suffix(c, base, 0);
        int end = c->pos;
        c->pos = start + 1;
        struct Type* t = declarator(c, outer, name, param_names);
        expect(c, ")");
        c->pos = end;
        return t;
    }
    /* after the specifiers a typedef name is the declared name again
       (a repeated "typedef unsigned char u8;" or a shadowing variable) */
    if (tok(c)->kind == TK_IDENT && (!is_typename(c) || typedef_name(c, tok(c)))) *name = next(c);
    return type_suffix(c, base, param_names);
}
static struct Type* abstract_type(struct Cc* c) {
    struct Type* base = declspec(c, 0);
    struct Token* name = 0;
    struct Type* t = declarator(c, base, &name, 0);
    if (name) fail_at(c, name, "unexpected name in a type", name->text, name->len);
    return t;
}

/* ---- globals ----------------------------------------------------------- */
struct Slot { int offset; const char* label; sdc_i64 addend; };
static void put_value(sdc_u8* bytes, int offset, sdc_i64 v, int size) {
    for (int i = 0; i < size; i++) bytes[offset + i] = (sdc_u8)((sdc_u64)v >> (8 * i));
}
static void global_init(struct Cc* c, struct Type* t, sdc_u8* bytes, int offset, struct SdcBuf* relocs) {
    if (t->kind == TY_ARRAY && t->base->size == 1 && tok(c)->kind == TK_STR) {
        struct SdcBuf joined = {0};
        while (tok(c)->kind == TK_STR) { sdc_buf_put(&joined, tok(c)->str, (sdc_size)tok(c)->str_len); next(c); }
        for (int i = 0; i < t->length && i < (int)joined.len; i++) bytes[offset + i] = (sdc_u8)joined.data[i];
        sdc_buf_free(&joined);
        return;
    }
    if ((t->kind == TY_ARRAY || t->kind == TY_STRUCT) && !is(c, "{")) {
        /* brace elision */
        struct Member* m = t->kind == TY_STRUCT ? t->members : 0;
        for (int i = 0; t->kind == TY_ARRAY ? i < t->length : m != 0; i++) {
            if (i) {
                if (!is(c, ",")) break;
                struct Token* after = &c->toks[c->pos + 1];
                if (equal(after, "}") || equal(after, ".") || equal(after, "[")) break;
                next(c);
            }
            if (t->kind == TY_ARRAY) global_init(c, t->base, bytes, offset + i * t->base->size, relocs);
            else { global_init(c, m->type, bytes, offset + m->offset, relocs); m = t->is_union ? 0 : m->next; }
        }
        return;
    }
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT) {
        expect(c, "{");
        struct Member* m = t->kind == TY_STRUCT ? t->members : 0;
        for (int i = 0, first = 1; !is(c, "}"); i++, first = 0) {
            if (!first && !accept(c, ",")) break;
            if (is(c, "}")) break;
            designator(c, t, &i, &m);
            if (t->kind == TY_ARRAY) {
                if (i >= t->length) fail(c, "too many initialisers");
                global_init(c, t->base, bytes, offset + i * t->base->size, relocs);
            } else {
                if (!m) fail(c, "too many initialisers");
                global_init(c, m->type, bytes, offset + m->offset, relocs);
                m = t->is_union ? 0 : m->next;
            }
        }
        expect(c, "}");
        return;
    }
    if (accept(c, "{")) { global_init(c, t, bytes, offset, relocs); accept(c, ","); expect(c, "}"); return; }
    struct Node* e = assign(c);
    struct Const v = eval(c, e, 0);
    if (v.label) {
        if (t->size != c->ptr) fail_at(c, e->tok, "an address needs a pointer or long variable", 0, 0);
        struct Slot s = {offset, v.label, v.value};
        sdc_buf_put(relocs, &s, sizeof(s));
    } else put_value(bytes, offset, truncate(v.value, t), t->size);
}
static void bss_object(struct Cc* c, struct Var* v) {
    sdc_buf_fmt(&c->bss, c->arm ? "    .balign %d\n%s:\n    .space %d\n" : "alignb %d\n%s: resb %d\n",
                v->type->align < 1 ? 1 : v->type->align, v->label, v->type->size ? v->type->size : 1);
}
/* Globals and static locals: storage in .data (initialised) or .bss. */
static struct Var* declare_static(struct Cc* c, struct Var* v, int has_init) {
    if (!v->label) {
        if (c->func) {
            struct SdcBuf b = {0};
            sdc_buf_fmt(&b, "__V%d_%s", c->statics++, v->name);
            v->label = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
            sdc_buf_free(&b);
        } else v->label = sym_label(c, v->name, v->is_static);
    }
    if (!has_init) {
        /* static locals get their storage now (they leave scope before
           finish_globals); globals may still get an initialiser later */
        if (c->func) {
            v->defined = 1;
            bss_object(c, v);
        }
        return v;
    }
    if (v->defined) fail(c, "variable defined twice");
    v->defined = 1;
    if (has_init != 2) expect(c, "=");
    sdc_u8* bytes = alloc(c, (sdc_size)v->type->size + 1);
    struct SdcBuf relocs = {0};
    global_init(c, v->type, bytes, 0, &relocs);
    struct Slot* slots = (struct Slot*)relocs.data;
    int nslots = (int)(relocs.len / sizeof(struct Slot));
    sdc_buf_fmt(&c->data, c->arm ? "    .balign %d\n%s:\n" : "align %d\n%s:\n", v->type->align < 1 ? 1 : v->type->align, v->label);
    int column = 0;
    for (int i = 0; i < v->type->size; ) {
        int slot = -1;
        for (int k = 0; k < nslots; k++) if (slots[k].offset == i) slot = k;
        if (slot >= 0) {
            if (column) { sdc_buf_byte(&c->data, '\n'); column = 0; }
            sdc_buf_fmt(&c->data, c->arm ? "    .word %s+%D\n" : c->ptr == 4 ? "    dd %s+%D\n" : "    dq %s+%D\n", slots[slot].label, slots[slot].addend);
            i += c->ptr;
            continue;
        }
        sdc_buf_fmt(&c->data, column ? ",%d" : c->arm ? "    .byte %d" : "    db %d", (int)bytes[i]);
        if (++column == 24) { sdc_buf_byte(&c->data, '\n'); column = 0; }
        i++;
    }
    if (column) sdc_buf_byte(&c->data, '\n');
    sdc_buf_free(&relocs);
    return v;
}
static void finish_globals(struct Cc* c) {
    for (struct Var* v = c->vars; v; v = v->next) {
        if (v->is_typedef || v->is_enum || v->type->kind == TY_FUNC || v->defined || !v->label || v->is_extern) continue;
        v->defined = 1;
        bss_object(c, v);
    }
}

/* x86_64: System V parameters, frame and epilogue around the generated code. */
static void function64(struct Cc* c, struct Var* f, const char** names, struct Token* t, struct SdcBuf* body) {
    struct Type* ft = f->type;
    int offsets[MAX_ARGS], regs[MAX_ARGS], first[MAX_ARGS];
    /* System V: a struct result over 16 bytes is written through a hidden
       pointer passed in rdi */
    int hidden = ft->base->kind == TY_STRUCT && !struct_regs(ft->base);
    int gpr = hidden ? 1 : 0, stack = 16;
    c->ret_ptr = hidden ? alloc_local(c, c->t_long) : 0;
    for (int i = 0; i < ft->nparams; i++) {
        if (!names[i]) fail_at(c, t, "parameter without a name", 0, 0);
        struct Type* pt = ft->params[i];
        struct Var* p = add_var(c, names[i], pt);
        p->is_local = 1;
        /* register parameters are copied into the frame; the rest stay
           where the caller put them (negative offset = above rbp) */
        int n = pt->kind == TY_STRUCT ? struct_regs(pt) : 1;
        if (n && gpr + n <= 6) {
            regs[i] = n; first[i] = gpr; gpr += n;
            p->offset = offsets[i] = alloc_local(c, n == 2 ? array_of(c, c->t_long, 2) : pt->kind == TY_STRUCT ? c->t_long : pt);
        } else {
            regs[i] = 0;
            p->offset = offsets[i] = -stack;
            stack += pt->kind == TY_STRUCT ? (pt->size + 7) / 8 * 8 : 8;
        }
    }
    if (ft->variadic) { c->frame = (c->frame + 7) / 8 * 8 + 48; c->va_offset = c->frame; }
    expect(c, "{");
    c->pos--;
    statement(c);
    leave_scope(c);
    int frame = (c->frame + 15) / 16 * 16;
    /* object mode: one section per function (like gcc -ffunction-sections),
       so ld --gc-sections can drop the functions nothing calls */
    if (c->object) sdc_buf_fmt(&c->text, "\nsection .text.%s progbits alloc exec nowrite align=16", f->label);
    sdc_buf_fmt(&c->text, "\n%s:\n    push rbp\n    mov rbp, rsp\n", f->label);
    if (frame) sdc_buf_fmt(&c->text, "    sub rsp, %d\n", frame);
    if (hidden) sdc_buf_fmt(&c->text, "    mov [rbp-%d], rdi\n", c->ret_ptr);
    for (int i = 0; i < ft->nparams; i++) {
        if (!regs[i]) continue;
        if (ft->params[i]->kind == TY_STRUCT) {
            for (int k = 0; k < regs[i]; k++) sdc_buf_fmt(&c->text, "    mov [rbp-%d], %s\n", offsets[i] - 8 * k, arg_regs[3][first[i] + k]);
        } else sdc_buf_fmt(&c->text, "    mov [rbp-%d], %s\n", offsets[i], sized(ft->params[i]->size, first[i]));
    }
    if (ft->variadic)
        for (int i = 0; i < 6; i++) sdc_buf_fmt(&c->text, "    mov [rbp-%d], %s\n", c->va_offset - 8 * i, arg_regs[3][i]);
    sdc_buf_fmt(body, "    xor eax, eax\n__L%d:\n", c->ret_label);
    peephole(body, 0);
    sdc_buf_put(&c->text, body->data, body->len);
    sdc_buf_str(&c->text, "    leave\n    ret\n");
}
static void function(struct Cc* c, struct Var* f, const char** names, struct Token* t) {
    if (f->defined) fail_at(c, t, "function defined twice", f->name, -1);
    f->defined = 1;
    struct SdcBuf body = {0};
    c->code = &body;
    c->func = f; c->frame = 0; c->depth = 0; c->ret_label = c->labels++;
    c->break_label = c->continue_label = 0; c->sw = 0;
    enter_scope(c);
    sdc_size text_start = c->text.len;
    if (c->ptr == 4) { c->pool = 0; function32(c, f, names, t); }
    else function64(c, f, names, t, &body);
    if (body.failed) c->text.failed = 1;
    sdc_buf_free(&body);
    if (c->object && f->is_static && !c->text.failed) {
        /* static functions are kept aside; compile_object emits the ones
           something refers to (unused static inline helpers from headers
           may call functions that are never defined, as with gcc) */
        f->fn_len = c->text.len - text_start;
        f->fn_text = alloc(c, f->fn_len + 1);
        sdc_copy(f->fn_text, c->text.data + text_start, f->fn_len);
        c->text.len = text_start;
    }
    c->code = 0; c->func = 0;
}
static void top_level(struct Cc* c) {
    if (is(c, "asm")) { next(c); toplevel_asm(c); return; }
    struct DeclSpec spec = {0};
    struct Type* base = declspec(c, &spec);
    if (accept(c, ";")) return;
    for (int first = 1; ; first = 0) {
        if (!first) expect(c, ",");
        struct Token* name = 0;
        const char* names[MAX_ARGS] = {0};
        struct Type* t = declarator(c, base, &name, names);
        if (!name) fail(c, "a declaration needs a name");
        struct Attr attr = spec.attr;
        attributes(c, &attr);
        const char* symbol = 0;   /* int f(int) asm("other_name"); */
        if (c->ptr == 4 && c->object && t->kind == TY_FUNC && accept(c, "asm")) { expect(c, "("); symbol = asm_string(c, 0); expect(c, ")"); attributes(c, &attr); }
        if (attr.align && t->kind != TY_FUNC) t = aligned_type(c, t, attr.align);
        const char* n = dup_text(c, name->text, name->len);
        if (spec.is_typedef) { struct Var* v = add_var(c, n, t); v->is_typedef = 1; if (accept(c, ";")) return; continue; }
        struct Var* v = find_var(c, name->text, name->len);
        if (v && attr.weak) v->is_weak = 1;
        if (t->kind == TY_FUNC) {
            if (!c->object && (sdc_streq(n, "api") || sdc_streq(n, "sdos_api"))) fail_at(c, name, "this name is the built-in KernelApi pointer; pick another name", n, -1);
            if (v && v->type->kind != TY_FUNC) fail_at(c, name, "name already used", n, -1);
            if (!v) {
                v = add_var(c, n, t);
                v->is_static = spec.is_static;
                v->is_weak = attr.weak;
                v->label = sym_label(c, n, spec.is_static);
            } else if (!v->defined) v->type = t;
            if (symbol) v->label = symbol;
            if (is(c, "{")) {
                if (!first) fail(c, "unexpected function body");
                v->type = t;
                function(c, v, names, name);
                return;
            }
        } else {
            if (!c->object && (sdc_streq(n, "api") || sdc_streq(n, "sdos_api"))) {
                /* "extern const struct KernelApi* sdos_api;" (TCC's <sdos.h>): built in */
                if (!spec.is_extern) fail_at(c, name, "this name is the built-in KernelApi pointer; pick another name", n, -1);
                if (accept(c, ";")) return;
                continue;
            }
            if (t->kind == TY_VOID) fail_at(c, name, "a variable cannot be void", n, -1);
            if (t->kind == TY_ARRAY && t->length < 0 && is(c, "=")) {
                c->pos++;
                int length = count_initialisers(c, t->base);
                c->pos--;
                t = array_of(c, t->base, length);
            }
            if (v && v->type->kind == TY_FUNC) fail_at(c, name, "name already used by a function", n, -1);
            if (!v) { v = add_var(c, n, t); v->is_static = spec.is_static; v->is_extern = spec.is_extern; v->is_weak = attr.weak; }
            else if (attr.align > v->type->align) v->type = aligned_type(c, v->type, attr.align);
            else if (v->type->kind == TY_ARRAY && v->type->length < 0) v->type = t;
            if (!spec.is_extern || is(c, "=")) v->is_extern = 0;
            if (!is(c, "=") && (!t->complete || (t->kind == TY_ARRAY && t->length < 0)) && !spec.is_extern)
                fail_at(c, name, "incomplete type", n, -1);
            declare_static(c, v, is(c, "="));
        }
        if (accept(c, ";")) return;
    }
}

/* ---- driver ------------------------------------------------------------ */
static void init_types(struct Cc* c) {
    c->t_void = new_type(c, TY_VOID, 1, 1);
    c->t_char = new_type(c, TY_CHAR, 1, 1);
    c->t_uchar = new_type(c, TY_CHAR, 1, 1); c->t_uchar->is_unsigned = 1;
    c->t_short = new_type(c, TY_SHORT, 2, 2);
    c->t_ushort = new_type(c, TY_SHORT, 2, 2); c->t_ushort->is_unsigned = 1;
    c->t_int = new_type(c, TY_INT, 4, 4);
    c->t_uint = new_type(c, TY_INT, 4, 4); c->t_uint->is_unsigned = 1;
    c->t_long = new_type(c, TY_LONG, c->ptr, c->ptr);
    c->t_ulong = new_type(c, TY_LONG, c->ptr, c->ptr); c->t_ulong->is_unsigned = 1;
    c->t_schar = c->t_char; c->t_bool = c->t_uchar; c->t_llong = c->t_long; c->t_ullong = c->t_ulong;
    if (c->ptr == 8) return;
    int align = c->arm ? 8 : 4;   /* the i386 ABI aligns 64-bit members to 4 */
    c->t_llong = new_type(c, TY_LONG, 8, align);
    c->t_ullong = new_type(c, TY_LONG, 8, align); c->t_ullong->is_unsigned = 1;
    c->t_bool = new_type(c, TY_CHAR, 1, 1); c->t_bool->is_unsigned = c->t_bool->is_bool = 1;
    if (c->arm) { c->t_schar = new_type(c, TY_CHAR, 1, 1); c->t_char->is_unsigned = 1; }   /* plain char is unsigned */
}
static void predefine(struct Cc* c, const char* name, const char* body) {
    struct Macro* m = alloc(c, sizeof(*m));
    m->name = name; m->len = (int)sdc_strlen(name); m->body = body; m->body_len = (int)sdc_strlen(body);
    m->next = c->macros; c->macros = m;
}
/* GNU spellings and attributes: keywords are mapped to their plain forms;
   __attribute__((...)), __extension__, _Noreturn and _Static_assert(...);
   are dropped before parsing. */
static void gnu_tokens(struct Cc* c) {
    static const char* const map[][2] = {
        {"__inline__", "inline"}, {"__inline", "inline"}, {"__restrict__", "restrict"}, {"__restrict", "restrict"},
        {"__volatile__", "volatile"}, {"__volatile", "volatile"}, {"__const__", "const"}, {"__const", "const"},
        {"__signed__", "signed"}, {"__signed", "signed"}, {"__asm__", "asm"}, {"__asm", "asm"}, {"_Thread_local", "static"}};
    int out = 0;
    for (int i = 0; i < c->ntoks; i++) {
        struct Token* t = &c->toks[i];
        if (t->kind == TK_IDENT) {
            if (equal(t, "__attribute__") || equal(t, "__attribute") || equal(t, "__declspec")) {
                int depth = 0, j = i + 1;
                for (; j < c->ntoks; j++) {
                    if (equal(&c->toks[j], "(")) depth++;
                    else if (equal(&c->toks[j], ")") && --depth == 0) break;
                    else if (!depth) { j--; break; }
                }
                /* weak, packed and aligned become markers the parser reads;
                   attributes that change code generation in ways SDCC does
                   not implement stop the compile (the build then uses gcc) */
                struct Token marks[64]; int nm = 0;
                for (int k = i + 1; k < j; k++) {
                    struct Token* a = &c->toks[k];
                    if (a->kind != TK_IDENT) continue;
                    const char* s = a->text; int l = a->len;
                    if (l > 4 && s[0] == '_' && s[1] == '_' && s[l - 1] == '_' && s[l - 2] == '_') { s += 2; l -= 4; }
#define ATTR_IS(w) (l == (int)sizeof(w) - 1 && sdc_strneq(s, w, sizeof(w) - 1))
                    if (ATTR_IS("naked") || ATTR_IS("cleanup") || ATTR_IS("section") || ATTR_IS("alias") || ATTR_IS("ifunc") ||
                        ATTR_IS("vector_size") || ATTR_IS("mode") || ATTR_IS("transparent_union") || ATTR_IS("interrupt"))
                        fail_at(c, a, "unsupported attribute", a->text, a->len);
                    if (nm > 56) continue;
                    if (ATTR_IS("weak")) { marks[nm] = *a; marks[nm].text = "__sdc_weak"; marks[nm++].len = 10; }
                    else if (ATTR_IS("packed")) { marks[nm] = *a; marks[nm].text = "__sdc_packed"; marks[nm++].len = 12; }
                    else if (ATTR_IS("aligned")) {
                        marks[nm] = *a; marks[nm].text = "__sdc_aligned"; marks[nm++].len = 13;
                        if (k + 1 < j && equal(&c->toks[k + 1], "(")) {
                            int d = 0;
                            for (k++; k < j && nm < 62; k++) {
                                marks[nm++] = c->toks[k];
                                if (equal(&c->toks[k], "(")) d++;
                                else if (equal(&c->toks[k], ")") && --d == 0) break;
                            }
                        } else {   /* aligned alone: the largest useful alignment */
                            marks[nm] = c->toks[i + 1]; marks[nm].text = "("; marks[nm++].len = 1;
                            marks[nm] = *a; marks[nm].kind = TK_NUM; marks[nm].text = "16"; marks[nm].len = 2; marks[nm].value = 16;
                            marks[nm].is_unsigned = marks[nm].is_long = 0; nm++;
                            marks[nm] = c->toks[i + 1]; marks[nm].text = ")"; marks[nm++].len = 1;
                        }
                    }
#undef ATTR_IS
                }
                for (int k = 0; k < nm; k++) c->toks[out++] = marks[k];
                i = j; continue;
            }
            if (equal(t, "_Static_assert") || equal(t, "static_assert")) {
                int depth = 0, j = i + 1;
                for (; j < c->ntoks; j++) {
                    if (equal(&c->toks[j], "(")) depth++;
                    else if (equal(&c->toks[j], ")") && --depth == 0) break;
                }
                if (j + 1 < c->ntoks && equal(&c->toks[j + 1], ";")) j++;
                i = j; continue;
            }
            if (equal(t, "__extension__") || equal(t, "_Noreturn") || equal(t, "__thread")) continue;
            for (unsigned k = 0; k < sizeof(map) / sizeof(map[0]); k++)
                if (equal(t, map[k][0])) { t->text = map[k][1]; t->len = (int)sdc_strlen(map[k][1]); break; }
        }
        c->toks[out++] = *t;
    }
    c->ntoks = out;
}
/* Whether assembly text refers to a label (whole word). */
static int asm_ident_char(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
           ch == '_' || ch == '.' || ch == '$' || ch == '@' || ch == '?' || ch == '#' || ch == '~';
}
static int mentions(const struct SdcBuf* b, const char* label) {
    sdc_size l = sdc_strlen(label);
    const char* t = b->data;
    for (sdc_size i = 0; t && i + l <= b->len; i++) {
        if (t[i] != label[0] || !sdc_strneq(t + i, label, l)) continue;
        if ((i && asm_ident_char(t[i - 1])) || (i + l < b->len && asm_ident_char(t[i + l]))) continue;
        return 1;
    }
    return 0;
}
/* Peephole pass over one function's code (lines "    insn" and "label:").
   Removes sign/zero extensions the previous instruction already did (x86),
   jumps to the next line and code after an unconditional jump. */
static int starts(const char* s, sdc_size n, const char* p) {
    sdc_size l = sdc_strlen(p);
    return n >= l && sdc_strneq(s, p, l);
}
static int small_imm_load(const char* s, sdc_size n) {   /* "mov eax, N" with 0 <= N < 2^31 */
    if (!starts(s, n, "mov eax, ")) return 0;
    sdc_i64 v = 0; sdc_size i = 9;
    if (i >= n) return 0;
    for (; i < n; i++) { if (s[i] < '0' || s[i] > '9') return 0; v = v * 10 + (s[i] - '0'); if (v > 2147483647) return 0; }
    return 1;
}
static int is_extension(const char* s, sdc_size n) {
    return starts(s, n, "movsxd rax, eax") || starts(s, n, "mov eax, eax") || starts(s, n, "movzx eax, al") ||
           starts(s, n, "movsx rax, al") || starts(s, n, "movzx eax, ax") || starts(s, n, "movsx rax, ax");
}
static int extension_redundant(const char* p, sdc_size pn, const char* l, sdc_size ln) {
    /* only an extension repeated is a no-op: "add rax, 64" twice is not */
    if (pn == ln && sdc_strneq(p, l, ln) && is_extension(l, ln)) return 1;
    if (!is_extension(l, ln)) return 0;
    int zero = starts(p, pn, "xor eax, eax") || small_imm_load(p, pn);
    if (starts(l, ln, "movsxd rax, eax"))
        return zero || starts(p, pn, "movsxd rax, ") || starts(p, pn, "movsx rax, ") || starts(p, pn, "movzx eax, ");
    if (starts(l, ln, "mov eax, eax")) return zero || starts(p, pn, "mov eax, dword ") || starts(p, pn, "movzx eax, ");
    /* "mov eax, N" can exceed a byte or word: only xor counts here */
    if (starts(l, ln, "movzx eax, al")) return starts(p, pn, "xor eax, eax") || starts(p, pn, "movzx eax, byte ");
    if (starts(l, ln, "movsx rax, al")) return starts(p, pn, "movsx rax, byte ");
    if (starts(l, ln, "movzx eax, ax")) return starts(p, pn, "xor eax, eax") || starts(p, pn, "movzx eax, word ") || starts(p, pn, "movzx eax, byte ");
    if (starts(l, ln, "movsx rax, ax")) return starts(p, pn, "movsx rax, word ") || starts(p, pn, "movsx rax, byte ");
    return 0;
}
static void peephole(struct SdcBuf* code, int arm) {
    const char* jump_insn = arm ? "b " : "jmp "; const char* jump_local = arm ? "b __" : "jmp __"; sdc_size jump_len = arm ? 2 : 4;
    if (!code->data || code->failed) return;
    struct SdcBuf out = {0};
    const char* prev = 0; sdc_size prev_n = 0;   /* previous instruction (without indent) */
    int dead = 0;                                 /* after jmp/ret, until a label */
    const char* pending_jmp = 0; sdc_size pending_n = 0;
    int att = 0;
    for (sdc_size i = 0; i < code->len; ) {
        sdc_size e = i; while (e < code->len && code->data[e] != '\n') e++;
        const char* line = code->data + i; sdc_size n = e - i;
        i = e + 1;
        int indented = n > 4 && line[0] == ' ';
        const char* insn = indented ? line + 4 : line; sdc_size in = indented ? n - 4 : n;
        int is_label = n && line[n - 1] == ':';   /* also labels inside inline asm */
        int directive = in && insn[0] == '.';
        if (directive && starts(insn, in, ".att_syntax")) att = 1;
        if (directive && starts(insn, in, ".intel_syntax")) att = 0;
        if (is_label) {
            dead = 0;
            if (pending_jmp && !indented && pending_n == n - 1 && sdc_strneq(pending_jmp, line, n - 1)) pending_jmp = 0;   /* jmp to the next line */
        }
        if (pending_jmp) { sdc_buf_str(&out, "    "); sdc_buf_str(&out, jump_insn); sdc_buf_put(&out, pending_jmp, pending_n); sdc_buf_byte(&out, '\n'); pending_jmp = 0; }
        if (!is_label && !directive && !att && dead) continue;
        if (!is_label && !directive && !att && indented) {
            if (prev && extension_redundant(prev, prev_n, insn, in)) continue;
            if (starts(insn, in, jump_local)) { pending_jmp = insn + jump_len; pending_n = in - jump_len; dead = 1; prev = 0; continue; }
            if (starts(insn, in, "ret")) dead = 1;
        }
        sdc_buf_put(&out, line, n); sdc_buf_byte(&out, '\n');
        if (is_label || directive || att) prev = 0; else { prev = insn; prev_n = in; }
        if (is_label) prev = 0;
    }
    if (pending_jmp) { sdc_buf_str(&out, "    "); sdc_buf_str(&out, jump_insn); sdc_buf_put(&out, pending_jmp, pending_n); sdc_buf_byte(&out, '\n'); }
    if (out.failed) { sdc_buf_free(&out); return; }
    sdc_buf_free(code);
    *code = out;
}
/* Whether text ends a word somewhere in b ("=label" in arm32 code). */
static int contains(const struct SdcBuf* b, const char* text) {
    sdc_size l = sdc_strlen(text);
    for (sdc_size i = 0; b->data && i + l <= b->len; i++)
        if (b->data[i] == text[0] && sdc_strneq(b->data + i, text, l) && (i + l == b->len || !asm_ident_char(b->data[i + l]))) return 1;
    return 0;
}
/* Emits the static functions reachable from the other code and data. */
static void emit_used_statics(struct Cc* c) {
    for (int changed = 1; changed; ) {
        changed = 0;
        for (struct Var* v = c->vars; v; v = v->next) {
            if (!v->fn_text) continue;
            if (!mentions(&c->text, v->label) && !mentions(&c->data, v->label) && !mentions(&c->rodata, v->label)) continue;
            sdc_buf_put(&c->text, v->fn_text, v->fn_len);
            v->fn_text = 0;
            changed = 1;
        }
    }
}
static int compile_object(struct Cc* c, const char* source, sdc_size size, const char* name,
                          const struct SdcCcOptions* options, struct SdcBuf* assembly) {
    init_types(c);
    struct SdcBuf pre = {0};
    int count = sdc_preprocess(source, size, name, &options->cpp, &pre, c->errors);
    if (count) { c->error_count += count; sdc_buf_free(&pre); return 1; }
    /* the preprocessed text must outlive the tokens: copy it into the arena */
    char* text = alloc(c, pre.len + 1);
    sdc_copy(text, pre.data ? pre.data : "", pre.len);
    sdc_size n = pre.len;
    sdc_buf_free(&pre);
    static const char builtins[] = "typedef void* __builtin_va_list;\n";
    lex(c, builtins, builtins + sizeof(builtins) - 1, "<built-in>", 1, 0, 0);
    lex(c, text, text + n, name, 1, 0, 2);
    struct Token* eof = new_token(c, TK_EOF, "", 0, 0, name);
    eof->line = c->ntoks > 1 ? c->toks[c->ntoks - 2].line : 1;
    gnu_tokens(c);
    while (tok(c)->kind != TK_EOF) top_level(c);
    finish_globals(c);
    emit_used_statics(c);
    if (c->ptr == 4) helpers32(c);
    if (c->arm) sdc_buf_fmt(assembly, "@ generated by SDC_C_COMPILER " SDC_VERSION " from %s\n    .syntax unified\n    .arm\n", name);
    else sdc_buf_fmt(assembly, "; generated by SDC_C_COMPILER " SDC_VERSION " from %s\nbits %d\n%s", name, c->ptr * 8, c->ptr == 8 ? "default rel\n" : "");
    for (struct Var* v = c->vars; v; v = v->next) {
        if (v->is_typedef || v->is_enum || !v->label || v->scope > 0 || v->is_static) continue;
        if (c->arm) {
            if (!v->defined && v->is_weak) {
                /* a PC-relative address of a symbol that may stay 0 is not 0
                   (arm_label avoids it when it knows that the symbol is weak) */
                struct SdcBuf b = {0}; sdc_buf_fmt(&b, "=%s-", v->label);
                int taken = contains(&c->text, sdc_buf_cstr(&b));
                sdc_buf_free(&b);
                if (taken) fail_at(c, 0, "a weak symbol must be declared weak before its address is used on arm32", v->name, -1);
            }
            if (v->defined || v->is_weak) sdc_buf_fmt(assembly, v->is_weak ? "    .weak %s\n" : "    .global %s\n", v->label);
            continue;
        }
        if (v->defined) sdc_buf_fmt(assembly, v->is_weak ? "weak %s\n" : "global %s\n", v->label);
        else if (v->is_weak) sdc_buf_fmt(assembly, "extern %s\nweak %s\n", v->label, v->label);   /* may stay 0 at link */
        else sdc_buf_fmt(assembly, "extern %s\n", v->label);
    }
    sdc_buf_str(assembly, c->arm ? "    .text\n" : "section .text\n");
    sdc_buf_put(assembly, c->text.data, c->text.len);
    sdc_buf_str(assembly, c->arm ? "\n    .section .rodata\n" : "\nsection .rodata\n");
    sdc_buf_put(assembly, c->rodata.data, c->rodata.len);
    sdc_buf_str(assembly, c->arm ? "\n    .data\n" : "\nsection .data\n");
    sdc_buf_put(assembly, c->data.data, c->data.len);
    sdc_buf_str(assembly, c->arm ? "\n    .bss\n" : "\nsection .bss\n");
    sdc_buf_put(assembly, c->bss.data, c->bss.len);
    if (c->text.failed || c->rodata.failed || c->data.failed || c->bss.failed || assembly->failed) fail_at(c, 0, "out of memory", 0, 0);
    return 0;
}
static int compile(struct Cc* c, const char* source, sdc_size size, const char* name, struct SdcBuf* assembly) {
    init_types(c);
    predefine(c, "__SDOS__", "1"); predefine(c, "__SDC__", "1");
    predefine(c, c->arm ? "__arm__" : c->ptr == 4 ? "__i386__" : "__x86_64__", "1");
    predefine(c, "NULL", "((void*)0)"); predefine(c, "EOF", "(-1)"); predefine(c, "true", "1"); predefine(c, "false", "0");
    const char* const runtime[] = {c->ptr == 4 ? prelude_types32 : prelude_types64, prelude_exit, prelude_exits[c->target], prelude_common,
                                   c->ptr == 4 ? prelude_printf32 : prelude_printf64, prelude_start, 0};
    for (int i = 0; runtime[i]; i++) lex(c, runtime[i], runtime[i] + sdc_strlen(runtime[i]), "<runtime>", 1, 0, 1);
    lex(c, source, source + size, name, 1, 0, 1);
    struct Token* eof = new_token(c, TK_EOF, "", 0, 0, name);
    eof->line = c->ntoks > 1 ? c->toks[c->ntoks - 2].line : 1;
    while (tok(c)->kind != TK_EOF) top_level(c);
    struct Var* main_function = 0;
    for (struct Var* v = c->vars; v; v = v->next) {
        if (v->type->kind != TY_FUNC || v->is_typedef) continue;
        if (sdc_streq(v->name, "main")) main_function = v;
        if (v->used && !v->defined) {
            struct Token where = {0}; where.file = name; where.line = 0;
            for (int i = 0; i < c->ntoks; i++) if (c->toks[i].kind == TK_IDENT && sdc_strlen(v->name) == (sdc_size)c->toks[i].len &&
                                                    sdc_strneq(c->toks[i].text, v->name, (sdc_size)c->toks[i].len) && c->toks[i].file == name) { where = c->toks[i]; break; }
            fail_at(c, &where, "function is used but never defined", v->name, -1);
        }
    }
    if (!main_function || !main_function->defined) fail_at(c, 0, "no main function", 0, 0);
    finish_globals(c);
    if (c->ptr == 4) helpers32(c);
    if (c->target == SDC_I686) sdc_buf_fmt(assembly,
                "; generated by SDC_C_COMPILER " SDC_VERSION " from %s\n"
                "bits 32\nsection .text\nglobal _start\n"
                "_start:\n    jmp short .begin\n    db 'SDR3'\n"   /* the kernel runs apps with this tag at ring 3 */
                ".begin:\n    push ebp\n    mov ebp, esp\n    mov eax, [ebp+8]\n    mov [__sdc_api], eax\n    mov [__sdc_exit_sp], esp\n"
                "    and esp, -16\n    call C___sdc_start\n    mov esp, [__sdc_exit_sp]\n    pop ebp\n    ret\n", name);
    else if (c->arm) sdc_buf_fmt(assembly,
                "@ generated by SDC_C_COMPILER " SDC_VERSION " from %s\n"
                "    .syntax unified\n    .arm\n    .text\n    .global _start\n"
                "_start:\n    push {r11, lr}\n    ldr r1, =__sdc_api\n    str r0, [r1]\n    ldr r1, =__sdc_exit_sp\n    str sp, [r1]\n"
                "    bl C___sdc_start\n    ldr r1, =__sdc_exit_sp\n    ldr sp, [r1]\n    pop {r11, pc}\n    .ltorg\n", name);
    else sdc_buf_fmt(assembly,
                "; generated by SDC_C_COMPILER " SDC_VERSION " from %s\n"
                "bits 64\ndefault rel\nsection .text\nglobal _start\n"
                "_start:\n    push rbp\n    mov rbp, rsp\n    mov [rel __sdc_api], rdi\n    mov [rel __sdc_exit_sp], rsp\n"
                "    call C___sdc_start\n    mov rsp, [rel __sdc_exit_sp]\n    pop rbp\n    ret\n", name);
    sdc_buf_put(assembly, c->text.data, c->text.len);
    sdc_buf_str(assembly, c->arm ? "\n    .section .rodata\n" : "\nsection .rodata\n");
    sdc_buf_put(assembly, c->rodata.data, c->rodata.len);
    sdc_buf_str(assembly, c->arm ? "\n    .data\n" : "\nsection .data\n");
    sdc_buf_put(assembly, c->data.data, c->data.len);
    sdc_buf_str(assembly, c->arm ? "\n    .bss\n    .balign 8\n__sdc_api:\n    .space 4\n__sdc_exit_sp:\n    .space 4\n" :
                          c->ptr == 4 ? "\nsection .bss\nalignb 8\n__sdc_api: resd 1\n__sdc_exit_sp: resd 1\n" :
                                        "\nsection .bss\nalignb 8\n__sdc_api: resq 1\n__sdc_exit_sp: resq 1\n");
    sdc_buf_put(assembly, c->bss.data, c->bss.len);
    if (c->text.failed || c->rodata.failed || c->data.failed || c->bss.failed || assembly->failed) fail_at(c, 0, "out of memory", 0, 0);
    return 0;
}

int sdc_compile_c(const char* source, sdc_size size, const char* name, struct SdcBuf* assembly, struct SdcBuf* errors) {
    return sdc_compile_c_ex(source, size, name, 0, assembly, errors);
}
int sdc_compile_c_ex(const char* source, sdc_size size, const char* name, const struct SdcCcOptions* options,
                     struct SdcBuf* assembly, struct SdcBuf* errors) {
    struct Cc* c = sdc_zalloc(sizeof(struct Cc));
    if (!c) { sdc_buf_str(errors, "error: out of memory\n"); return 1; }
    c->errors = errors;
    c->object = options && options->object;
    c->target = options ? options->cpp.target : SDC_X86_64;
    c->ptr = c->target == SDC_X86_64 ? 8 : 4; c->arm = c->target == SDC_ARM32;
    c->arm_arch = options ? options->cpp.arm_arch : 0;
    if (!__builtin_setjmp(c->jump)) {
        if (c->object) compile_object(c, source, size, name, options, assembly);
        else compile(c, source, size, name, assembly);
    }
    int errors_found = c->error_count;
    sdc_buf_free(&c->text); sdc_buf_free(&c->data); sdc_buf_free(&c->bss); sdc_buf_free(&c->rodata);
    if (c->toks) sdc_free(c->toks);
    while (c->chunks) { struct Chunk* k = c->chunks; c->chunks = k->next; sdc_free(k); }
    sdc_free(c);
    return errors_found;
}
