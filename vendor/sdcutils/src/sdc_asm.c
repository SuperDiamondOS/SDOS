/* SDC_ASM_COMPILER: an x86 assembler for 16-, 32- and 64-bit code. For
   arm32 (SdcAsmOptions.target) it reads GNU-style A32 code: see sdc_arm.h.

   Syntax: NASM-style Intel by default; AT&T (GNU as) with -masm=att or an
   ".att_syntax" line (".intel_syntax" switches back). The common GNU as
   directives (.text, .globl, .byte, .long, .quad, .asciz, .p2align, .set,
   .rept, ...) work in both syntaxes.

   Output formats (struct SdcAsmOptions.format):
     sdos   SDOS app object (default for SDCASM on SDOS): one PROGBITS
            section with all code and data, then .bss; only R_X86_64_64
            relocations, and a global _start is required. i686 and arm32:
            an ELF32 image at address 0 with one relocation per address
     elf64  ELF64 relocatable object (x86_64, for ld)
     elf32  ELF32 relocatable object (i686 for ld, arm32 for ld.lld)
     bin    flat binary; [org] sets the load address

   Preprocessor (NASM subset): %define/%xdefine/%idefine/%undef (also with
   parameters), %assign, %if/%elif/%ifdef/%ifndef/%elifdef/%elifndef/%ifidn/
   %ifidni/%ifmacro/%else/%endif, %macro/%endmacro (%1.., %0, %{n}, %%local,
   ranges and greedy parameters), %rep/%endrep/%exitrep, %include, %error,
   %str(), %+ token pasting and -D/-I from the command line.

   Branches are relaxed like NASM: jmp/jcc use the 2-byte form when the
   target is in range and near (rel16 in 16-bit code, rel32 otherwise)
   when not; "short" and "near" force a form. Labels are resolved by
   repeating passes until no address changes. */
#include "sdc.h"
#include "sdc_api_table.h"

#define NAME_MAX_LEN 128
#define LINE_CAP 4096
#define MAX_COND 64
#define MAX_ARGS 32

enum { OP_NONE, OP_REG, OP_IMM, OP_MEM, OP_SREG, OP_CREG, OP_DREG, OP_FAR };
enum { B_NONE, B_SEC, B_EXT };

/* A value: v plus an optional base (a section group or an extern symbol)
   minus an optional section group (for "label - $" across sections). */
struct Val { sdc_i64 v; int bk, bi, minus, unknown, forward; };
struct Rel { sdc_u64 offset; int type, bk, bi; sdc_i64 addend; };
struct Section {
    char name[64]; struct SdcBuf data; sdc_size size, base, align;
    int nobits, alloc, exec, write;
    struct Rel* rels; int nrels, caprels;
    int shndx, symndx;
    int map;                                /* arm32: 1 + the last mapping symbol's kind */
};
struct ArmLit { struct Val val; int section, done, line; sdc_i64 at; };   /* a literal pool entry */
struct ArmMap { int section, code; sdc_size offset; };
struct Sym {
    char name[NAME_MAX_LEN];
    int defined, section, is_const, global, ext, seen_pass, symndx, used, referenced, weak, func;
    sdc_i64 value; struct Val cval;
};
struct Define { char name[NAME_MAX_LEN]; int nparams, nocase; char params[8][32]; char* value; };
struct Macro { char name[NAME_MAX_LEN]; int min, max, greedy, nocase; char* body; };
struct Include { char* name; char* text; sdc_size size; };
struct Cond { char active, taken, parent; };

struct Asm {
    const char* name; struct SdcAsmOptions opt;
    struct SdcBuf* errors; int error_count;
    struct Sym* syms; int nsyms, capsyms; int* hash; int hashcap;
    struct Section* secs; int nsecs, capsecs;
    struct Define* defs; int ndefs, capdefs;
    struct Macro* macros; int nmacros, capmacros;
    struct Include* incs; int nincs, capincs;
    struct Cond conds[MAX_COND]; int nconds;
    char* jlong; int capj, jcount;          /* branch relaxation; kept across passes */
    int cur, pass, changed, final, default_rel, depth, bits, att, unique, exitrep, att_ctx;
    sdc_i64 org;
    char last_label[NAME_MAX_LEN];
    const char* file; int line;
    int numlabel[100];
    /* arm32 */
    int arm, arm_code;                      /* target is arm32; emit_bytes writes an instruction */
    struct ArmLit* lits; int nlits, caplits, litseen;   /* their places are kept across passes */
    struct ArmMap* maps; int nmaps, capmaps;
};

struct Op {
    int kind, size, reg, rex8, high8;
    int base, index, scale, riprel, asize, seg;
    int strict, is_short, is_near, is_far;
    struct Val disp, imm, sel;
};

static void statement(struct Asm* a, char* s);
static void arm_map(struct Asm* a, int code);
static void pp_text(struct Asm* a, const char* text, sdc_size size, const char* file, int line0, int fixed_line);

/* ---- diagnostics ------------------------------------------------------- */
static void error(struct Asm* a, const char* message, const char* detail) {
    if (!a->final) return;
    a->error_count++;
    if (a->error_count > 50) return;
    sdc_buf_fmt(a->errors, "%s:%d: error: %s", a->file ? a->file : a->name, a->line, message);
    if (detail) sdc_buf_fmt(a->errors, " '%s'", detail);
    sdc_buf_byte(a->errors, '\n');
}

/* ---- text helpers ------------------------------------------------------ */
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int is_ident_start(int c) { return is_alpha(c) || c == '_' || c == '.' || c == '@' || c == '?'; }
static int is_ident(int c) { return is_ident_start(c) || is_digit(c) || c == '$' || c == '#' || c == '~'; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static void trim(char** s) {
    while (is_space(**s)) (*s)++;
    char* e = *s + sdc_strlen(*s);
    while (e > *s && is_space(e[-1])) *--e = 0;
}
static void copy_name(char* dst, const char* src, sdc_size n, sdc_size max) {
    if (n >= max) n = max - 1;
    sdc_copy(dst, src, n); dst[n] = 0;
}
static int word_is(const char* s, sdc_size n, const char* word) {
    sdc_size k = sdc_strlen(word);
    if (n != k) return 0;
    for (sdc_size i = 0; i < n; i++) if (lower(s[i]) != word[i]) return 0;
    return 1;
}
static char* dup_text(const char* s, sdc_size n) {
    char* d = sdc_alloc(n + 1);
    if (d) { sdc_copy(d, s, n); d[n] = 0; }
    return d;
}

/* ---- symbols ----------------------------------------------------------- */
static sdc_u64 hash_name(const char* s) {
    sdc_u64 h = 1469598103934665603ULL;
    while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211ULL; }
    return h;
}
static void rehash(struct Asm* a) {
    int cap = 256;
    while (cap < a->nsyms * 2 + 2) cap *= 2;
    int* table = sdc_zalloc((sdc_size)cap * sizeof(int));
    if (!table) return;
    if (a->hash) sdc_free(a->hash);
    a->hash = table; a->hashcap = cap;
    for (int i = 0; i < a->nsyms; i++) {
        sdc_u64 h = hash_name(a->syms[i].name) & (sdc_u64)(cap - 1);
        while (table[h]) h = (h + 1) & (sdc_u64)(cap - 1);
        table[h] = i + 1;
    }
}
static struct Sym* find_sym(struct Asm* a, const char* name) {
    if (!a->hashcap) return 0;
    sdc_u64 h = hash_name(name) & (sdc_u64)(a->hashcap - 1);
    while (a->hash[h]) {
        struct Sym* s = &a->syms[a->hash[h] - 1];
        if (sdc_streq(s->name, name)) return s;
        h = (h + 1) & (sdc_u64)(a->hashcap - 1);
    }
    return 0;
}
static struct Sym* add_sym(struct Asm* a, const char* name) {
    struct Sym* s = find_sym(a, name);
    if (s) return s;
    if (sdc_grow((void**)&a->syms, &a->capsyms, a->nsyms + 1, sizeof(struct Sym))) return 0;
    s = &a->syms[a->nsyms++];
    sdc_fill(s, 0, sizeof(*s));
    copy_name(s->name, name, sdc_strlen(name), NAME_MAX_LEN);
    s->section = -1;
    if (a->nsyms * 2 + 2 > a->hashcap) rehash(a);
    else {
        sdc_u64 h = hash_name(s->name) & (sdc_u64)(a->hashcap - 1);
        while (a->hash[h]) h = (h + 1) & (sdc_u64)(a->hashcap - 1);
        a->hash[h] = a->nsyms;
    }
    return find_sym(a, name);
}
/* NASM: .local -> lastlabel.local ("..@" and GNU-style files are global). */
static void full_name(struct Asm* a, const char* name, sdc_size n, char* out) {
    if (!a->att && !a->att_ctx && n > 1 && name[0] == '.' && name[1] != '.') {
        sdc_size m = sdc_strlen(a->last_label);
        if (m + n >= NAME_MAX_LEN) m = NAME_MAX_LEN - n - 1;
        sdc_copy(out, a->last_label, m); copy_name(out + m, name, n, NAME_MAX_LEN - m);
    } else copy_name(out, name, n, NAME_MAX_LEN);
}

/* ---- sections ---------------------------------------------------------- */
static int name_family(const char* name, const char* family) {
    sdc_size n = sdc_strlen(family);
    return sdc_streq(name, family) || (sdc_strneq(name, family, n) && name[n] == '.');
}
static int find_section(struct Asm* a, const char* name) {
    for (int i = 0; i < a->nsecs; i++) if (sdc_streq(a->secs[i].name, name)) return i;
    return -1;
}
static int get_section(struct Asm* a, const char* name) {
    int i = find_section(a, name);
    if (i >= 0) return i;
    if (sdc_grow((void**)&a->secs, &a->capsecs, a->nsecs + 1, sizeof(struct Section))) return -1;
    struct Section* s = &a->secs[a->nsecs];
    sdc_fill(s, 0, sizeof(*s));
    copy_name(s->name, name, sdc_strlen(name), sizeof(s->name));
    s->alloc = 1; s->align = 1;
    /* GNU as gives ".text.foo" the .text flags; NASM only knows the exact names */
    int gnu = a->att || a->att_ctx;
#define SDC_SECTION_IS(base) (gnu ? name_family(name, base) : sdc_streq(name, base))
    if (SDC_SECTION_IS(".text") || sdc_streq(name, ".init") || sdc_streq(name, ".fini")) { s->exec = 1; s->align = 16; }
    else if (SDC_SECTION_IS(".data") || SDC_SECTION_IS(".tdata")) { s->write = 1; s->align = 4; }
    else if (SDC_SECTION_IS(".rodata")) s->align = 4;
    else if (SDC_SECTION_IS(".bss") || SDC_SECTION_IS(".tbss")) { s->write = 1; s->nobits = 1; s->align = 4; }
#undef SDC_SECTION_IS
    return a->nsecs++;
}

/* ---- values ------------------------------------------------------------ */
static struct Val num(sdc_i64 v) { struct Val r; r.v = v; r.bk = B_NONE; r.bi = 0; r.minus = -1; r.unknown = 0; r.forward = 0; return r; }
static int plain(const struct Val* v) { return v->bk == B_NONE && v->minus < 0; }
static int group_of(struct Asm* a, int s) { return a->opt.format == SDC_FMT_SDOS ? 0 : s; }
static sdc_i64 origin(struct Asm* a, int s) {
    sdc_i64 o = 0;
    if (a->opt.format == SDC_FMT_BIN) o += a->org;
    if (a->opt.format == SDC_FMT_BIN || a->opt.format == SDC_FMT_SDOS) o += (sdc_i64)a->secs[s].base;
    return o;
}
static struct Val sec_val(struct Asm* a, int s, sdc_i64 off) {
    struct Val r = num(origin(a, s) + off);
    if (a->opt.format != SDC_FMT_BIN) { r.bk = B_SEC; r.bi = group_of(a, s); }
    else r.forward = 1;   /* a label in a flat binary: NASM never uses short forms for it */
    return r;
}
static void define_label(struct Asm* a, const char* name, sdc_size n) {
    char full[NAME_MAX_LEN];
    full_name(a, name, n, full);
    if (!a->att && !a->att_ctx && !(n && name[0] == '.')) copy_name(a->last_label, name, n, NAME_MAX_LEN);
    struct Sym* s = add_sym(a, full);
    if (!s) return;
    if (s->seen_pass == a->pass) { error(a, "label defined twice", full); return; }
    sdc_i64 value = (sdc_i64)a->secs[a->cur].size;
    if (!s->defined || s->value != value || s->section != a->cur || s->is_const) a->changed = 1;
    s->defined = 1; s->section = a->cur; s->value = value; s->is_const = 0; s->seen_pass = a->pass;
}
static void define_const(struct Asm* a, const char* full, struct Val v) {
    struct Sym* s = add_sym(a, full);
    if (!s) return;
    if (s->seen_pass == a->pass && !s->is_const) { error(a, "symbol defined twice", full); return; }
    if (!s->defined || !s->is_const || s->cval.v != v.v || s->cval.bk != v.bk || s->cval.bi != v.bi) a->changed = 1;
    s->defined = 1; s->is_const = 1; s->cval = v; s->value = v.v; s->seen_pass = a->pass;
}

/* ---- expressions ------------------------------------------------------- */
struct Expr { struct Asm* a; const char* p; int bad; };
static struct Val e_top(struct Expr* e);
static void skip(struct Expr* e) { while (is_space(*e->p)) e->p++; }
static int api_offset(struct Asm* a, const char* name, sdc_size n, sdc_i64* out) {
    for (int i = 0; i < SDC_API_COUNT; i++) {
        const char* f = sdc_api_table[i].name;
        if (sdc_strlen(f) == n && sdc_strneq(f, name, n)) { *out = sdc_api_table[i].offset / (a->opt.target == SDC_X86_64 ? 1 : 2); return 1; }
    }
    return 0;
}
static struct Val symbol_value(struct Expr* e, const char* name, sdc_size n) {
    struct Asm* a = e->a;
    struct Val v = num(0);
    if (n == 1 && name[0] == '$') return sec_val(a, a->cur, (sdc_i64)a->secs[a->cur].size);
    if (n == 2 && name[0] == '$' && name[1] == '$') return sec_val(a, a->cur, 0);
    char full[NAME_MAX_LEN];
    full_name(a, name, n, full);
    struct Sym* s = find_sym(a, full);
    if (s && s->defined) {
        /* A weak definition may be overridden at link time: reference it by
           symbol, never section+offset, or the linker keeps the weak copy. */
        if (s->weak && !s->is_const && a->opt.format != SDC_FMT_BIN) {
            v.bk = B_EXT; v.bi = (int)(s - a->syms);
            return v;
        }
        return s->is_const ? s->cval : sec_val(a, s->section, s->value);
    }
    if (s && s->ext) {
        v.bk = B_EXT; v.bi = (int)(s - a->syms);
        if (a->final) s->used = 1;
        return v;
    }
    if (n > 4 && sdc_strneq(name, "API_", 4) && api_offset(a, name + 4, n - 4, &v.v)) return v;
    /* Forward reference: retry next pass; an error only if still missing. */
    v.unknown = 1; v.forward = 1;
    if (!a->final) a->changed = 1;
    if (!s) s = add_sym(a, full);
    if (s) s->referenced = 1;
    error(a, "undefined symbol", full);
    return v;
}
static struct Val e_unary(struct Expr* e);
static struct Val e_primary(struct Expr* e) {
    struct Val v = num(0);
    skip(e);
    const char* p = e->p;
    if (*p == '(') {
        e->p++; v = e_top(e); skip(e);
        if (*e->p == ')') e->p++; else e->bad = 1;
        return v;
    }
    if (*p == '\'' || *p == '"' || *p == '`') {           /* character constant, little-endian */
        char q = *p++; int shift = 0;
        while (*p && *p != q) {
            int c = (unsigned char)*p++;
            if (q == '`' && c == '\\' && *p) { c = *p++; c = c == 'n' ? 10 : c == 't' ? 9 : c == 'r' ? 13 : c == '0' ? 0 : c; }
            if (shift < 64) v.v |= (sdc_i64)c << shift;
            shift += 8;
        }
        if (*p == q) p++; else e->bad = 1;
        e->p = p;
        return v;
    }
    if (is_digit(*p)) {
        sdc_u64 n = 0; int base = 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B') && (p[2] == '0' || p[2] == '1')) { base = 2; p += 2; }
        else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O' || p[1] == 'q' || p[1] == 'Q')) { base = 8; p += 2; }
        else if (p[0] == '0' && (p[1] == 'd' || p[1] == 'D')) { base = 10; p += 2; }
        else {
            const char* q = p; while (is_ident(*q)) q++;
            int last = lower(q[-1]);
            if (last == 'h') base = 16; else if (last == 'o' || last == 'q') base = 8;
            else if (last == 'b' || last == 'y') {
                base = 2; for (const char* r = p; r < q - 1; r++) if (*r != '0' && *r != '1' && *r != '_') base = 10;
                if (last == 'b' && base == 10) base = 16;     /* e.g. 0ABh-style hex ending in b */
            } else if (last == 'd' || last == 't') base = 10;
            else if (e->a->att && p[0] == '0' && q - p > 1) base = 8;   /* GNU as: leading 0 is octal */
        }
        for (;; p++) {
            int c = lower(*p), d;
            if (c == '_') continue;
            if (is_digit(c)) d = c - '0'; else if (c >= 'a' && c <= 'f') d = c - 'a' + 10; else break;
            if (d >= base) {
                if ((base == 2 && (c == 'b')) || (base == 10 && c == 'd')) break;
                e->bad = 1; break;
            }
            n = n * (sdc_u64)base + (sdc_u64)d;
        }
        int c = lower(*p);
        if (c == 'h' || c == 'o' || c == 'q' || c == 'y' || c == 't' || ((base == 2 || base == 16) && c == 'b') || (base == 10 && c == 'd')) p++;
        if (is_ident(*p)) e->bad = 1;
        e->p = p; v.v = (sdc_i64)n;
        return v;
    }
    if (is_ident_start(*p) || *p == '$') {
        const char* s = p;
        if (*p == '$' && p[1] == '$') p += 2;
        else if (*p == '$' && !is_ident_start(p[1])) p++;
        else { if (*p == '$') { s++; p++; } while (is_ident(*p)) p++; }
        e->p = p;
        return symbol_value(e, s, (sdc_size)(p - s));
    }
    e->bad = 1;
    return v;
}
static struct Val e_unary(struct Expr* e) {
    skip(e);
    char c = *e->p;
    if (c == '-' || c == '+' || c == '~' || c == '!') {
        e->p++;
        struct Val v = e_unary(e);
        if (c == '+') return v;
        if (!plain(&v) && !v.unknown) e->bad = 1;
        v.bk = B_NONE; v.minus = -1;
        v.v = c == '-' ? -v.v : c == '~' ? ~v.v : !v.v;
        return v;
    }
    return e_primary(e);
}
static void make_plain(struct Expr* e, struct Val* l, struct Val* r) {
    if ((!plain(l) || !plain(r)) && !l->unknown && !r->unknown) e->bad = 1;
    l->unknown |= r->unknown; l->forward |= r->forward; l->bk = B_NONE; l->minus = -1;
}
static struct Val e_mul(struct Expr* e) {
    struct Val l = e_unary(e);
    for (;;) {
        skip(e); char c = *e->p;
        if (c != '*' && c != '/' && c != '%') return l;
        if (c == '%' && e->p[1] != '%' && !is_space(e->p[1]) && e->p[1] != '(' && !is_digit(e->p[1]) && !is_ident_start(e->p[1])) return l;
        e->p++;
        int sign = 0;
        if ((c == '/' && *e->p == '/') || (c == '%' && *e->p == '%')) { e->p++; sign = 1; }
        struct Val r = e_unary(e);
        make_plain(e, &l, &r);
        if (c == '*') l.v *= r.v;
        else if (!r.v) { if (!r.unknown && !l.unknown) e->bad = 1; l.v = 0; }
        else if (sign) l.v = c == '/' ? l.v / r.v : l.v % r.v;
        else l.v = (sdc_i64)(c == '/' ? (sdc_u64)l.v / (sdc_u64)r.v : (sdc_u64)l.v % (sdc_u64)r.v);
    }
}
static void combine(struct Expr* e, struct Val* l, struct Val r, int sub) {
    int unknown = l->unknown || r.unknown;
    l->unknown = unknown;
    if (sub) l->forward ^= r.forward; else l->forward |= r.forward;   /* label - label is absolute */
    if (sub) {
        l->v -= r.v;
        if (r.minus >= 0) { if (!unknown) e->bad = 1; return; }
        if (r.bk == B_NONE) return;
        if (r.bk == B_SEC && l->bk == B_SEC && l->bi == r.bi && l->minus < 0) { l->bk = B_NONE; return; }
        if (r.bk == B_SEC && l->minus < 0) {
            l->minus = r.bi;
            if (l->bk == B_SEC && l->bi == l->minus) { l->bk = B_NONE; l->minus = -1; }
            return;
        }
        if (!unknown) e->bad = 1;
    } else {
        l->v += r.v;
        if (r.bk != B_NONE) {
            if (l->bk != B_NONE) { if (!unknown) e->bad = 1; return; }
            l->bk = r.bk; l->bi = r.bi;
        }
        if (r.minus >= 0) {
            if (l->minus >= 0) { if (!unknown) e->bad = 1; return; }
            l->minus = r.minus;
        }
        if (l->bk == B_SEC && l->minus >= 0 && l->bi == l->minus) { l->bk = B_NONE; l->minus = -1; }
    }
}
static struct Val e_add(struct Expr* e) {
    struct Val l = e_mul(e);
    for (;;) {
        skip(e); char c = *e->p;
        if (c != '+' && c != '-') return l;
        e->p++;
        struct Val r = e_mul(e);
        combine(e, &l, r, c == '-');
    }
}
static struct Val e_shift(struct Expr* e) {
    struct Val l = e_add(e);
    for (;;) {
        skip(e);
        if (!((e->p[0] == '<' && e->p[1] == '<') || (e->p[0] == '>' && e->p[1] == '>'))) return l;
        int left = e->p[0] == '<'; e->p += 2;
        int logical = 0; if (!left && *e->p == '>') { e->p++; logical = 1; }
        struct Val r = e_add(e);
        make_plain(e, &l, &r);
        l.v = left ? (sdc_i64)((sdc_u64)l.v << (r.v & 63)) : logical ? (sdc_i64)((sdc_u64)l.v >> (r.v & 63)) : l.v >> (r.v & 63);
    }
}
static struct Val e_and(struct Expr* e) {
    struct Val l = e_shift(e);
    for (;;) {
        skip(e); if (e->p[0] != '&' || e->p[1] == '&') return l;
        e->p++; struct Val r = e_shift(e); make_plain(e, &l, &r); l.v &= r.v;
    }
}
static struct Val e_xor(struct Expr* e) {
    struct Val l = e_and(e);
    for (;;) {
        skip(e); if (e->p[0] != '^' || e->p[1] == '^') return l;
        e->p++; struct Val r = e_and(e); make_plain(e, &l, &r); l.v ^= r.v;
    }
}
static struct Val e_or(struct Expr* e) {
    struct Val l = e_xor(e);
    for (;;) {
        skip(e); if (e->p[0] != '|' || e->p[1] == '|') return l;
        e->p++; struct Val r = e_xor(e); make_plain(e, &l, &r); l.v |= r.v;
    }
}
static struct Val e_cmp(struct Expr* e) {
    struct Val l = e_or(e);
    for (;;) {
        skip(e);
        const char* p = e->p; int op = 0, len = 1;
        if (p[0] == '=' && p[1] == '=') { op = 1; len = 2; }
        else if (p[0] == '=') op = 1;
        else if (p[0] == '!' && p[1] == '=') { op = 2; len = 2; }
        else if (p[0] == '<' && p[1] == '>') { op = 2; len = 2; }
        else if (p[0] == '<' && p[1] == '=') { op = 3; len = 2; }
        else if (p[0] == '>' && p[1] == '=') { op = 4; len = 2; }
        else if (p[0] == '<' && p[1] != '<') op = 5;
        else if (p[0] == '>' && p[1] != '>') op = 6;
        if (!op) return l;
        e->p += len;
        struct Val r = e_or(e);
        int same = l.bk == r.bk && l.bi == r.bi && l.minus == r.minus;
        if (!same && !l.unknown && !r.unknown) e->bad = 1;
        sdc_i64 x = l.v, y = r.v; int fwd = l.forward | r.forward;
        l = num(op == 1 ? x == y : op == 2 ? x != y : op == 3 ? x <= y : op == 4 ? x >= y : op == 5 ? x < y : x > y);
        l.forward = fwd;
    }
}
static struct Val e_land(struct Expr* e) {
    struct Val l = e_cmp(e);
    for (;;) {
        skip(e); if (!(e->p[0] == '&' && e->p[1] == '&')) return l;
        e->p += 2; struct Val r = e_cmp(e); make_plain(e, &l, &r); l.v = l.v && r.v;
    }
}
static struct Val e_lxor(struct Expr* e) {
    struct Val l = e_land(e);
    for (;;) {
        skip(e); if (!(e->p[0] == '^' && e->p[1] == '^')) return l;
        e->p += 2; struct Val r = e_land(e); make_plain(e, &l, &r); l.v = (!l.v) != (!r.v);
    }
}
static struct Val e_top(struct Expr* e) {
    struct Val l = e_lxor(e);
    for (;;) {
        skip(e); if (!(e->p[0] == '|' && e->p[1] == '|')) return l;
        e->p += 2; struct Val r = e_lxor(e); make_plain(e, &l, &r); l.v = l.v || r.v;
    }
}
static struct Val eval(struct Asm* a, const char* text, int* ok) {
    struct Expr e = {a, text, 0};
    struct Val v = e_top(&e);
    skip(&e);
    if (*e.p) e.bad = 1;
    if (e.bad) { error(a, "bad expression", text); *ok = 0; v = num(0); }
    else *ok = 1;
    return v;
}

/* ---- operands ---------------------------------------------------------- */
static const char* const reg64[16] = {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
static const char* const reg32[16] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi","r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"};
static const char* const reg16[16] = {"ax","cx","dx","bx","sp","bp","si","di","r8w","r9w","r10w","r11w","r12w","r13w","r14w","r15w"};
static const char* const reg8[16] = {"al","cl","dl","bl","spl","bpl","sil","dil","r8b","r9b","r10b","r11b","r12b","r13b","r14b","r15b"};
static const char* const reg8h[4] = {"ah","ch","dh","bh"};
static const char* const sregs[6] = {"es","cs","ss","ds","fs","gs"};
static const sdc_u8 seg_prefix[6] = {0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65};
/* Returns the operand kind if text (n chars) names a register, else 0. */
static int parse_reg(const char* s, sdc_size n, struct Op* o) {
    char name[8];
    if (!n || n >= sizeof(name)) return 0;
    for (sdc_size i = 0; i < n; i++) name[i] = (char)lower(s[i]);
    name[n] = 0;
    o->rex8 = o->high8 = 0;
    for (int i = 0; i < 16; i++) {
        if (sdc_streq(name, reg64[i])) { o->reg = i; o->size = 8; return OP_REG; }
        if (sdc_streq(name, reg32[i])) { o->reg = i; o->size = 4; return OP_REG; }
        if (sdc_streq(name, reg16[i])) { o->reg = i; o->size = 2; return OP_REG; }
        if (sdc_streq(name, reg8[i])) { o->reg = i; o->size = 1; o->rex8 = i >= 4 && i < 8; return OP_REG; }
    }
    if (n == 4 && name[0] == 'r' && name[3] == 'l' && name[1] == '1' && name[2] >= '0' && name[2] <= '5') { o->reg = 10 + name[2] - '0'; o->size = 1; return OP_REG; }
    if (n == 3 && name[0] == 'r' && name[2] == 'l' && (name[1] == '8' || name[1] == '9')) { o->reg = name[1] - '0'; o->size = 1; return OP_REG; }
    for (int i = 0; i < 4; i++) if (sdc_streq(name, reg8h[i])) { o->reg = 4 + i; o->size = 1; o->high8 = 1; return OP_REG; }
    for (int i = 0; i < 6; i++) if (sdc_streq(name, sregs[i])) { o->reg = i; o->size = 2; return OP_SREG; }
    if ((name[0] == 'c' || name[0] == 'd') && name[1] == 'r' && is_digit(name[2]) && (n == 3 || (n == 4 && is_digit(name[3])))) {
        int k = name[2] - '0'; if (n == 4) k = k * 10 + name[3] - '0';
        if (k > 15) return 0;
        o->reg = k; o->size = 0;
        return name[0] == 'c' ? OP_CREG : OP_DREG;
    }
    return 0;
}
static int size_keyword(const char** p) {
    static const struct { const char* name; int size; } words[] = {
        {"byte",1},{"word",2},{"dword",4},{"qword",8},{"tword",10},{"oword",16},{"fword",6}};
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        sdc_size n = sdc_strlen(words[i].name);
        const char* s = *p;
        sdc_size k = 0; while (k < n && lower(s[k]) == words[i].name[k]) k++;
        if (k == n && !is_ident(s[n])) {
            s += n; while (is_space(*s)) s++;
            if (lower(s[0]) == 'p' && lower(s[1]) == 't' && lower(s[2]) == 'r' && !is_ident(s[3])) { s += 3; while (is_space(*s)) s++; }
            *p = s; return words[i].size;
        }
    }
    return 0;
}
static int skip_word(const char** p, const char* word) {
    sdc_size n = sdc_strlen(word), k = 0;
    while (k < n && lower((*p)[k]) == word[k]) k++;
    if (k != n || is_ident((*p)[n])) return 0;
    *p += n; while (is_space(**p)) (*p)++;
    return 1;
}
static int default_asize(struct Asm* a) { return a->bits == 64 ? 8 : a->bits == 32 ? 4 : 2; }
static int seg_of(const char* t, sdc_size n) {
    if (n != 2) return -1;
    for (int i = 0; i < 6; i++) if (lower(t[0]) == sregs[i][0] && lower(t[1]) == sregs[i][1]) return i;
    return -1;
}
static int parse_operand(struct Asm* a, char* text, struct Op* o) {
    sdc_fill(o, 0, sizeof(*o));
    o->base = o->index = -1; o->scale = 1; o->seg = -1;
    o->disp = num(0); o->imm = num(0); o->sel = num(0);
    const char* p = text;
    while (is_space(*p)) p++;
    int size = 0;
    for (;;) {
        if (skip_word(&p, "strict")) { o->strict = 1; continue; }
        if (skip_word(&p, "short")) { o->is_short = 1; continue; }
        if (skip_word(&p, "near")) { o->is_near = 1; continue; }
        if (skip_word(&p, "far")) { o->is_far = 1; continue; }
        if (skip_word(&p, "offset")) continue;
        int s = size_keyword(&p);
        if (s) { size = s; continue; }
        break;
    }
    /* seg:[...] */
    if (is_alpha(p[0]) && is_alpha(p[1]) && p[2] == ':' && p[3] == '[') { o->seg = seg_of(p, 2); p += 3; }
    if (*p == '[') {
        o->kind = OP_MEM; o->size = size;
        const char* end = p + sdc_strlen(p);
        while (end > p && is_space(end[-1])) end--;
        if (end[-1] != ']') { error(a, "missing ]", text); return 0; }
        char inner[512]; sdc_size n = (sdc_size)(end - p - 2);
        if (n >= sizeof(inner)) { error(a, "operand too long", text); return 0; }
        sdc_copy(inner, p + 1, n); inner[n] = 0;
        char* q = inner; while (is_space(*q)) q++;
        int rel = a->default_rel, forced = 0;
        for (;;) {
            if (skip_word((const char**)&q, "rel")) { rel = 1; forced = 1; continue; }
            if (skip_word((const char**)&q, "abs")) { rel = 0; forced = 1; continue; }
            int s2 = size_keyword((const char**)&q);
            if (s2) { if (!o->size) o->size = s2; continue; }
            if (is_alpha(q[0]) && is_alpha(q[1]) && q[2] == ':' && seg_of(q, 2) >= 0) {
                o->seg = seg_of(q, 2); q += 3; while (is_space(*q)) q++; continue;
            }
            break;
        }
        /* Split into +/- terms at depth 0; registers become base/index. */
        char disp[512]; sdc_size dn = 0; disp[0] = 0;
        int depth = 0; char sign = '+'; char* term = q;
        for (char* r = q;; r++) {
            if (*r == '(') depth++;
            if (*r == ')') depth--;
            int split = !*r || (depth == 0 && (*r == '+' || *r == '-') && r > term && r[-1] != '*');
            if (!split) continue;
            char saved = *r; *r = 0;
            char* t = term; trim(&t);
            struct Op reg; sdc_fill(&reg, 0, sizeof(reg));
            char* star = 0; for (char* x = t; *x; x++) if (*x == '*') star = x;
            int handled = 0;
            if (parse_reg(t, sdc_strlen(t), &reg) == OP_REG) {
                if (reg.size < 2) { error(a, "byte registers cannot address memory", t); return 0; }
                if (sign == '-') { error(a, "a register cannot be subtracted", t); return 0; }
                if (o->asize && o->asize != reg.size) { error(a, "mixed address register sizes", text); return 0; }
                o->asize = reg.size;
                if (o->base < 0) o->base = reg.reg; else if (o->index < 0) o->index = reg.reg;
                else { error(a, "too many registers in address", text); return 0; }
                handled = 1;
            } else if (star) {
                char lb[160], rb[160];
                copy_name(lb, t, (sdc_size)(star - t), sizeof(lb)); copy_name(rb, star + 1, sdc_strlen(star + 1), sizeof(rb));
                char* l = lb; char* rr = rb; trim(&l); trim(&rr);
                struct Op r2; sdc_fill(&r2, 0, sizeof(r2)); char* numtext = 0;
                if (parse_reg(l, sdc_strlen(l), &r2) == OP_REG) numtext = rr;
                else if (parse_reg(rr, sdc_strlen(rr), &r2) == OP_REG) numtext = l;
                if (numtext) {
                    int ok; struct Val sv = eval(a, numtext, &ok);
                    if (!ok) return 0;
                    if (r2.size < 2 || (sv.v != 1 && sv.v != 2 && sv.v != 4 && sv.v != 8) || o->index >= 0 || sign == '-') {
                        error(a, "bad index register or scale", text); return 0;
                    }
                    if (o->asize && o->asize != r2.size) { error(a, "mixed address register sizes", text); return 0; }
                    o->asize = r2.size;
                    o->index = r2.reg; o->scale = (int)sv.v; handled = 1;
                }
            }
            if (!handled) {
                sdc_size tl = sdc_strlen(t);
                if (dn + tl + 4 >= sizeof(disp)) { error(a, "address too long", text); return 0; }
                disp[dn++] = sign; disp[dn++] = '('; sdc_copy(disp + dn, t, tl); dn += tl; disp[dn++] = ')'; disp[dn] = 0;
            }
            *r = saved;
            if (!*r) break;
            sign = *r; term = r + 1;
        }
        if (dn) { int ok; o->disp = eval(a, disp, &ok); if (!ok) return 0; }
        if (!o->asize) o->asize = default_asize(a);
        if (o->asize == 2) {
            if (a->bits == 64) { error(a, "16-bit addresses are not available in 64-bit code", text); return 0; }
            /* base must be bx/bp, index si/di */
            if (o->base >= 0 && o->index < 0 && (o->base == 6 || o->base == 7)) { o->index = o->base; o->base = -1; }
            if (o->base == 6 || o->base == 7) { int t = o->base; o->base = o->index; o->index = t; }
            if ((o->base >= 0 && o->base != 3 && o->base != 5) || (o->index >= 0 && o->index != 6 && o->index != 7) || o->scale != 1) {
                error(a, "invalid 16-bit address (use bx/bp + si/di)", text); return 0;
            }
        } else if (o->index == 4) {
            if (o->scale == 1 && o->base != 4) { int t = o->base; o->base = o->index; o->index = t; }
            else { error(a, "esp/rsp cannot be an index register", text); return 0; }
        }
        int relocatable = !plain(&o->disp) || o->disp.unknown;
        if (a->bits == 64 && o->base < 0 && o->index < 0 && o->asize == 8 && (relocatable || o->disp.forward) && rel && o->seg < 4) {
            if (o->disp.minus >= 0) { error(a, "bad label arithmetic in address", text); return 0; }
            o->riprel = 1;
        } else if (a->opt.format == SDC_FMT_SDOS && a->opt.target == SDC_X86_64 && relocatable && !o->disp.unknown) {
            if (o->base >= 0 || o->index >= 0) { error(a, "a label cannot be combined with registers here (use lea first)", text); return 0; }
            if (!forced || rel) error(a, "absolute addresses are not supported in SDOS apps; use [rel label] or default rel", text);
            else error(a, "absolute addresses are not supported in SDOS apps", text);
            return 0;
        }
        return 1;
    }
    sdc_size n = sdc_strlen(p);
    while (n && is_space(p[n - 1])) n--;
    int kind = parse_reg(p, n, o);
    if (kind) {
        o->kind = kind;
        if (size && kind == OP_REG && size != o->size) { error(a, "size does not match register", text); return 0; }
        return 1;
    }
    /* sel:offset (far pointer) */
    {
        int depth = 0; char quote = 0; const char* colon = 0;
        for (const char* r = p; *r; r++) {
            if (quote) { if (*r == quote) quote = 0; continue; }
            if (*r == '\'' || *r == '"' || *r == '`') quote = *r;
            else if (*r == '(' ) depth++;
            else if (*r == ')') depth--;
            else if (*r == ':' && depth == 0) { colon = r; break; }
        }
        if (colon) {
            char left[256]; sdc_size ln = (sdc_size)(colon - p);
            if (ln >= sizeof(left)) { error(a, "operand too long", text); return 0; }
            sdc_copy(left, p, ln); left[ln] = 0;
            int ok; o->sel = eval(a, left, &ok); if (!ok) return 0;
            o->imm = eval(a, colon + 1, &ok); if (!ok) return 0;
            o->kind = OP_FAR; o->size = size;
            return 1;
        }
    }
    o->kind = OP_IMM; o->size = size;
    int ok; o->imm = eval(a, p, &ok);
    return ok;
}

/* ---- encoding ---------------------------------------------------------- */
struct Fix { int at, size, pc, sign; struct Val val; };
struct Enc { sdc_u8 b[40]; int n; struct Fix fix[4]; int nfix; };
static void put(struct Enc* e, int byte) { if (e->n < 40) e->b[e->n++] = (sdc_u8)byte; }
static void putv(struct Enc* e, struct Val v, int size, int pc, int sign) {
    if (e->nfix < 4) {
        struct Fix* f = &e->fix[e->nfix++];
        f->at = e->n; f->size = size; f->pc = pc; f->sign = sign; f->val = v;
    }
    for (int i = 0; i < size; i++) put(e, 0);
}
static void putn(struct Enc* e, sdc_i64 v, int size) { for (int i = 0; i < size; i++) put(e, (int)((v >> (8 * i)) & 255)); }
static int fits8(sdc_i64 v) { return v >= -128 && v <= 127; }
static int fits32(sdc_i64 v) { return v >= -2147483648LL && v <= 2147483647LL; }
static sdc_i64 sext(sdc_i64 v, int size) {
    if (size == 1) return (signed char)v;
    if (size == 2) return (short)v;
    if (size == 4) return (int)v;
    return v;
}
static int is_const(const struct Val* v) { return plain(v) && !v->unknown; }
/* short forms only for absolute values (NASM rule: labels stay full size) */
static int short_ok(const struct Val* v) { return is_const(v) && !v->forward; }
static int imm8_ok(const struct Op* o, int size) { return !o->strict && short_ok(&o->imm) && fits8(sext(o->imm.v, size)); }
static int need66(struct Asm* a, int size) { return (a->bits == 16 && size == 4) || (a->bits != 16 && size == 2); }
static int fits_field(sdc_i64 v, int size) {
    if (size >= 8) return 1;
    sdc_i64 lo = -((sdc_i64)1 << (8 * size - 1)), hi = ((sdc_i64)1 << (8 * size)) - 1;
    return v >= lo && v <= hi;
}

static sdc_i64 reloc(struct Asm* a, sdc_u64 offset, int size, int pc, struct Val x, sdc_i64 addend, int sign) {
    int f = a->opt.format, type = 0;
    if (f == SDC_FMT_BIN) { error(a, "a flat binary cannot hold relocations (extern or section-relative value)", 0); return 0; }
    if (f == SDC_FMT_SDOS) {
        if (x.bk == B_EXT) { error(a, "extern symbols need an ELF object (-f elf64)", a->syms[x.bi].name); return 0; }
        if (a->opt.target != SDC_X86_64) {
            if (pc || size != 4) { error(a, "a label address needs a 32-bit field here", 0); return 0; }
        } else if (pc || size != 8) { error(a, "a label address needs a 64-bit field here (dq, or mov r64, label)", 0); return 0; }
        type = a->arm ? 2 : 1;
    } else if (a->arm) {   /* pc: 1 a difference to this place, 2 bl, 3 b */
        type = size != 4 ? 0 : pc == 0 ? 2 : pc == 1 ? 3 : pc == 2 ? 28 : 29;
    } else if (f == SDC_FMT_ELF64) {
        if (pc) type = size == 4 ? 2 : size == 2 ? 13 : size == 1 ? 15 : size == 8 ? 24 : 0;
        else type = size == 8 ? 1 : size == 4 ? (sign && a->bits == 64 ? 11 : 10) : size == 2 ? 12 : size == 1 ? 14 : 0;
    } else {
        if (pc) type = size == 4 ? 2 : size == 2 ? 21 : size == 1 ? 23 : 0;
        else type = size == 4 || size == 8 ? 1 : size == 2 ? 20 : size == 1 ? 22 : 0;   /* dq: low dword, like NASM */
    }
    if (!type) { error(a, "unsupported relocation size", 0); return 0; }
    if (a->final) {
        struct Section* s = &a->secs[a->cur];
        if (!sdc_grow((void**)&s->rels, &s->caprels, s->nrels + 1, sizeof(struct Rel))) {
            struct Rel* r = &s->rels[s->nrels++];
            r->offset = offset; r->type = type; r->bk = x.bk; r->bi = x.bi; r->addend = addend;
        }
        if (x.bk == B_EXT) a->syms[x.bi].used = 1;
    }
    return f == SDC_FMT_ELF32 || a->opt.target != SDC_X86_64 ? addend : 0;
}
static int resolvable(struct Asm* a, const struct Val* x) {
    if (x->minus >= 0) return 0;
    if (a->opt.format == SDC_FMT_BIN) return x->bk == B_NONE;
    return x->bk == B_SEC && x->bi == group_of(a, a->cur);
}
/* Resolves one field; start is the section offset of the instruction. */
static void resolve_fix(struct Asm* a, struct Enc* e, struct Fix* f, sdc_size start) {
    struct Val x = f->val;
    sdc_u64 field = (sdc_u64)start + (sdc_u64)f->at;
    sdc_i64 value = 0;
    if (x.unknown) value = 0;
    else if (f->pc) {
        sdc_i64 end = origin(a, a->cur) + (sdc_i64)start + e->n;
        if (resolvable(a, &x)) {
            value = x.v - end;
            if (f->size == 1 && !fits8(value)) error(a, "short jump out of range (-128..127)", 0);
            else if (f->size == 2 && !fits_field(value, 2)) error(a, "jump out of range", 0);
            else if (f->size == 4 && !fits32(value)) error(a, "jump or address out of range", 0);
        } else if (x.bk == B_NONE && x.minus < 0) {
            error(a, "an absolute jump target needs a flat binary (-f bin)", 0);
        } else value = reloc(a, field, f->size, 1, x, x.v - (sdc_i64)(e->n - f->at), 1);
    } else {
        if (plain(&x)) {
            value = x.v;
            if (!fits_field(value, f->size)) error(a, f->size == 1 ? "byte value out of range" : f->size == 2 ? "word value out of range" : "value does not fit in 32 bits", 0);
        } else if (x.minus < 0) value = reloc(a, field, f->size, 0, x, x.v, f->sign);
        else if (x.minus == group_of(a, a->cur) && x.bk != B_NONE) value = reloc(a, field, f->size, 1, x, x.v + (sdc_i64)field, 1);
        else error(a, "expression is not relocatable", 0);
    }
    for (int i = 0; i < f->size; i++) e->b[f->at + i] = (sdc_u8)((sdc_u64)value >> (8 * i));
}
static void emit_bytes(struct Asm* a, const void* data, sdc_size n) {
    struct Section* s = &a->secs[a->cur];
    if (a->arm && !a->arm_code) arm_map(a, 0);
    if (s->nobits) {
        const sdc_u8* p = data;
        for (sdc_size i = 0; i < n; i++) if (p[i]) { error(a, "data in a .bss section (use resb)", 0); break; }
    } else if (a->final) sdc_buf_put(&s->data, data, n);
    s->size += n;
}
static void finish(struct Asm* a, struct Enc* e) {
    sdc_size start = a->secs[a->cur].size;
    for (int i = 0; i < e->nfix; i++) resolve_fix(a, e, &e->fix[i], start);
    if (a->secs[a->cur].nobits && e->n) { error(a, "code or data in a .bss section", 0); a->secs[a->cur].size += (sdc_size)e->n; return; }
    emit_bytes(a, e->b, (sdc_size)e->n);
}
static void enc_init(struct Enc* e) { sdc_fill(e, 0, sizeof(*e)); }

/* [seg] [67] [66] [REX] opcode ModRM [SIB] [disp] for a reg field and an
   r/m operand. osz: operand size for 66 and REX.W (0: neither). */
static int encode(struct Asm* a, struct Enc* e, int osz, const sdc_u8* op, int oplen, int regfield, const struct Op* regop, const struct Op* rm) {
    if (rm && rm->kind == OP_MEM && rm->seg >= 0) put(e, seg_prefix[rm->seg]);
    if (rm && rm->kind == OP_MEM && rm->asize != default_asize(a)) {
        if (a->bits == 64 && rm->asize != 4) { error(a, "bad address size", 0); return 0; }
        put(e, 0x67);
    }
    if (osz && need66(a, osz)) put(e, 0x66);
    int rex = 0, force = 0, high = 0;
    if (osz == 8) rex |= 8;
    if (regfield & 8) rex |= 4;
    if (regop) { force |= regop->rex8; high |= regop->high8; }
    if (rm && rm->kind == OP_REG) { if (rm->reg & 8) rex |= 1; force |= rm->rex8; high |= rm->high8; }
    if (rm && rm->kind == OP_MEM) { if (rm->base >= 0 && (rm->base & 8)) rex |= 1; if (rm->index >= 0 && (rm->index & 8)) rex |= 2; }
    if ((rex || force) && high) { error(a, "ah/bh/ch/dh cannot be used with a REX prefix", 0); return 0; }
    if ((rex || force) && a->bits != 64) { error(a, "this register or operand size needs 64-bit code (bits 64)", 0); return 0; }
    if (rex || force) put(e, 0x40 | rex);
    for (int i = 0; i < oplen; i++) put(e, op[i]);
    if (!rm) return 1;
    int rf = regfield & 7;
    if (rm->kind != OP_MEM) { put(e, 0xc0 | (rf << 3) | (rm->reg & 7)); return 1; }
    int relocatable = !short_ok(&rm->disp);
    int sign = a->bits == 64;
    sdc_i64 d = rm->disp.v;
    if (rm->riprel) { put(e, 0x05 | (rf << 3)); putv(e, rm->disp, 4, 1, 1); return 1; }
    if (rm->asize == 2) {
        int b = rm->base, i = rm->index, code;
        if (b < 0 && i < 0) { put(e, (rf << 3) | 6); putv(e, rm->disp, 2, 0, 0); return 1; }
        if (b == 3) code = i == 6 ? 0 : i == 7 ? 1 : 7;
        else if (b == 5) code = i == 6 ? 2 : i == 7 ? 3 : 6;
        else code = i == 6 ? 4 : 5;
        int mod = (!relocatable && d == 0 && code != 6) ? 0 : (!relocatable && fits8(d)) ? 1 : 2;
        put(e, (mod << 6) | (rf << 3) | code);
        if (mod == 1) putv(e, num(d), 1, 0, 1); else if (mod == 2) putv(e, rm->disp, 2, 0, 0);
        return 1;
    }
    int scale = rm->scale == 8 ? 3 : rm->scale == 4 ? 2 : rm->scale == 2 ? 1 : 0;
    if (rm->base < 0 && rm->index < 0) {
        if (a->bits == 64) { put(e, 0x04 | (rf << 3)); put(e, 0x25); } else put(e, 0x05 | (rf << 3));
        putv(e, rm->disp, 4, 0, sign); return 1;
    }
    if (rm->base < 0) { put(e, 0x04 | (rf << 3)); put(e, (scale << 6) | ((rm->index & 7) << 3) | 5); putv(e, rm->disp, 4, 0, sign); return 1; }
    int mod = (!relocatable && d == 0 && (rm->base & 7) != 5) ? 0 : (!relocatable && fits8(d)) ? 1 : 2;
    if (rm->index >= 0 || (rm->base & 7) == 4) {
        put(e, (mod << 6) | (rf << 3) | 4);
        put(e, (scale << 6) | (((rm->index >= 0 ? rm->index : 4) & 7) << 3) | (rm->base & 7));
    } else put(e, (mod << 6) | (rf << 3) | (rm->base & 7));
    if (mod == 1) putv(e, num(d), 1, 0, 1); else if (mod == 2) putv(e, rm->disp, 4, 0, sign);
    return 1;
}

static int cond_code(const char* c) {
    static const struct { const char* name; int code; } codes[] = {
        {"o",0},{"no",1},{"b",2},{"c",2},{"nae",2},{"ae",3},{"nb",3},{"nc",3},{"e",4},{"z",4},{"ne",5},{"nz",5},
        {"be",6},{"na",6},{"a",7},{"nbe",7},{"s",8},{"ns",9},{"p",10},{"pe",10},{"np",11},{"po",11},
        {"l",12},{"nge",12},{"ge",13},{"nl",13},{"le",14},{"ng",14},{"g",15},{"nle",15}};
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) if (sdc_streq(c, codes[i].name)) return codes[i].code;
    return -1;
}
static int op_size(struct Asm* a, struct Op* x, struct Op* y) {
    int s = x->size ? x->size : (y && y->kind != OP_IMM) ? y->size : 0;
    if (y && y->kind != OP_IMM && x->size && y->size && x->size != y->size) { error(a, "operand sizes do not match", 0); return 0; }
    if (!s) error(a, "operation size not specified (add byte/word/dword/qword)", 0);
    return s;
}
static int stack_size(struct Asm* a) { return a->bits == 64 ? 8 : a->bits == 32 ? 4 : 2; }
static int dflt_size(struct Asm* a) { return a->bits == 16 ? 2 : 4; }

/* Relative branch to target t. kind: 0 jmp, 1 jcc (cc), 2 call. */
static void branch(struct Asm* a, struct Enc* e, int kind, int cc, struct Op* t) {
    int id = a->jcount++;
    if (sdc_grow((void**)&a->jlong, &a->capj, id + 1, 1)) return;
    int wide = a->bits == 16 ? 2 : 4;
    int is_short;
    if (kind == 2) is_short = 0;
    else if (!resolvable(a, &t->imm) && !t->imm.unknown) is_short = 0;
    else if (t->is_short) is_short = 1;
    else if (t->is_near || a->jlong[id]) is_short = 0;
    else {
        sdc_i64 end = origin(a, a->cur) + (sdc_i64)a->secs[a->cur].size + e->n + 2;
        sdc_i64 d = t->imm.v - end;
        if (!t->imm.unknown && !fits8(d)) { a->jlong[id] = 1; if (!a->final) a->changed = 1; is_short = 0; }
        else is_short = 1;
    }
    if (is_short) { put(e, kind == 0 ? 0xeb : 0x70 + cc); putv(e, t->imm, 1, 1, 1); }
    else {
        if (kind == 1) { put(e, 0x0f); put(e, 0x80 + cc); }
        else put(e, kind == 2 ? 0xe8 : 0xe9);
        putv(e, t->imm, wide, 1, 1);
    }
}

struct Simple { const char* name; sdc_u8 bytes[4]; int n; int size; };
static const struct Simple simple_ops[] = {
    {"ret",{0xc3},1,0},{"retn",{0xc3},1,0},{"retf",{0xcb},1,0},{"nop",{0x90},1,0},{"hlt",{0xf4},1,0},{"int3",{0xcc},1,0},
    {"int1",{0xf1},1,0},{"icebp",{0xf1},1,0},{"into",{0xce},1,0},{"leave",{0xc9},1,0},{"syscall",{0x0f,0x05},2,0},
    {"sysret",{0x0f,0x07},2,0},{"sysretq",{0x48,0x0f,0x07},3,0},{"sysenter",{0x0f,0x34},2,0},{"sysexit",{0x0f,0x35},2,0},
    {"ud2",{0x0f,0x0b},2,0},{"cld",{0xfc},1,0},{"std",{0xfd},1,0},{"clc",{0xf8},1,0},{"stc",{0xf9},1,0},{"cmc",{0xf5},1,0},
    {"cli",{0xfa},1,0},{"sti",{0xfb},1,0},{"pause",{0xf3,0x90},2,0},{"cpuid",{0x0f,0xa2},2,0},{"rdtsc",{0x0f,0x31},2,0},
    {"rdtscp",{0x0f,0x01,0xf9},3,0},{"rdmsr",{0x0f,0x32},2,0},{"wrmsr",{0x0f,0x30},2,0},{"rdpmc",{0x0f,0x33},2,0},
    {"clts",{0x0f,0x06},2,0},{"invd",{0x0f,0x08},2,0},{"wbinvd",{0x0f,0x09},2,0},{"swapgs",{0x0f,0x01,0xf8},3,0},
    {"lahf",{0x9f},1,0},{"sahf",{0x9e},1,0},{"fninit",{0xdb,0xe3},2,0},{"finit",{0x9b,0xdb,0xe3},3,0},
    {"fnclex",{0xdb,0xe2},2,0},{"fclex",{0x9b,0xdb,0xe2},3,0},{"fwait",{0x9b},1,0},{"wait",{0x9b},1,0},
    {"vmrun",{0x0f,0x01,0xd8},3,0},{"vmmcall",{0x0f,0x01,0xd9},3,0},{"vmload",{0x0f,0x01,0xda},3,0},{"vmsave",{0x0f,0x01,0xdb},3,0},
    {"stgi",{0x0f,0x01,0xdc},3,0},{"clgi",{0x0f,0x01,0xdd},3,0},{"skinit",{0x0f,0x01,0xde},3,0},{"invlpga",{0x0f,0x01,0xdf},3,0},
    {"vmcall",{0x0f,0x01,0xc1},3,0},{"vmlaunch",{0x0f,0x01,0xc2},3,0},{"vmresume",{0x0f,0x01,0xc3},3,0},{"vmxoff",{0x0f,0x01,0xc4},3,0},
    {"lfence",{0x0f,0xae,0xe8},3,0},{"mfence",{0x0f,0xae,0xf0},3,0},{"sfence",{0x0f,0xae,0xf8},3,0},
    {"monitor",{0x0f,0x01,0xc8},3,0},{"mwait",{0x0f,0x01,0xc9},3,0},{"xgetbv",{0x0f,0x01,0xd0},3,0},{"xsetbv",{0x0f,0x01,0xd1},3,0},
    {"xlatb",{0xd7},1,0},{"xlat",{0xd7},1,0},{"pushfq",{0x9c},1,0},{"popfq",{0x9d},1,0},
    {"iretq",{0xcf},1,8},{"iretd",{0xcf},1,4},{"iretw",{0xcf},1,2},{"iret",{0xcf},1,-1},
    {"pushf",{0x9c},1,-1},{"popf",{0x9d},1,-1},{"pushfd",{0x9c},1,4},{"popfd",{0x9d},1,4},{"pushfw",{0x9c},1,2},{"popfw",{0x9d},1,2},
    {"pusha",{0x60},1,-1},{"popa",{0x61},1,-1},{"pushad",{0x60},1,4},{"popad",{0x61},1,4},{"pushaw",{0x60},1,2},{"popaw",{0x61},1,2},
    {"movsb",{0xa4},1,1},{"movsw",{0xa5},1,2},{"movsd",{0xa5},1,4},{"movsq",{0xa5},1,8},
    {"stosb",{0xaa},1,1},{"stosw",{0xab},1,2},{"stosd",{0xab},1,4},{"stosq",{0xab},1,8},
    {"lodsb",{0xac},1,1},{"lodsw",{0xad},1,2},{"lodsd",{0xad},1,4},{"lodsq",{0xad},1,8},
    {"scasb",{0xae},1,1},{"scasw",{0xaf},1,2},{"scasd",{0xaf},1,4},{"scasq",{0xaf},1,8},
    {"cmpsb",{0xa6},1,1},{"cmpsw",{0xa7},1,2},{"cmpsd",{0xa7},1,4},{"cmpsq",{0xa7},1,8},
    {"insb",{0x6c},1,1},{"insw",{0x6d},1,2},{"insd",{0x6d},1,4},{"outsb",{0x6e},1,1},{"outsw",{0x6f},1,2},{"outsd",{0x6f},1,4},
    {"cbw",{0x98},1,2},{"cwde",{0x98},1,4},{"cdqe",{0x98},1,8},{"cwd",{0x99},1,2},{"cdq",{0x99},1,4},{"cqo",{0x99},1,8}};

/* Returns 0 if the mnemonic is unknown. */
static int instruction(struct Asm* a, const char* m, struct Op* ops, int count, const sdc_u8* pre, int npre) {
    struct Enc e; enc_init(&e);
    for (int i = 0; i < npre; i++) put(&e, pre[i]);
    struct Op* x = count > 0 ? &ops[0] : 0;
    struct Op* y = count > 1 ? &ops[1] : 0;
    sdc_u8 op[4];
    for (unsigned i = 0; i < sizeof(simple_ops) / sizeof(simple_ops[0]); i++) if (sdc_streq(m, simple_ops[i].name) && !(count == 1 && sdc_streq(m, "nop"))) {
        const struct Simple* s = &simple_ops[i];
        int vm = s->bytes[0] == 0x0f && s->bytes[1] == 0x01 && s->n == 3;
        if ((sdc_streq(m, "ret") || sdc_streq(m, "retn") || sdc_streq(m, "retf")) && count == 1) {
            put(&e, m[3] == 'f' ? 0xca : 0xc2); putv(&e, x->imm, 2, 0, 0); finish(a, &e); return 1;
        }
        if (count && !(vm && count == 1 && x->kind == OP_REG)) {
            if (s->size == 4 && (m[0] == 'm' || m[0] == 'c')) { error(a, "SSE instructions are not supported", m); return 1; }
            error(a, "unexpected operand", m); return 1;
        }
        int size = s->size;
        if (size == -1) size = (a->bits == 64 && s->bytes[0] != 0xcf) ? 0 : dflt_size(a);
        if (size > 1 && size != 8 && need66(a, size)) put(&e, 0x66);
        if (size == 8) { if (a->bits != 64) { error(a, "needs 64-bit code", m); return 1; } put(&e, 0x48); }
        for (int k = 0; k < s->n; k++) put(&e, s->bytes[k]);
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "int")) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "int needs an immediate", 0); return 1; }
        put(&e, 0xcd); putv(&e, x->imm, 1, 0, 0); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "enter")) {
        if (count != 2) { error(a, "enter size, level", 0); return 1; }
        put(&e, 0xc8); putv(&e, x->imm, 2, 0, 0); putv(&e, y->imm, 1, 0, 0); finish(a, &e); return 1;
    }
    /* -- ALU -- */
    static const char* const alu[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
    for (int n = 0; n < 8; n++) if (sdc_streq(m, alu[n])) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        if (y->kind == OP_IMM) {
            if (x->kind != OP_REG && x->kind != OP_MEM) { error(a, "invalid operands", m); return 1; }
            int s = op_size(a, x, 0); if (!s) return 1;
            int acc = x->kind == OP_REG && x->reg == 0 && !x->rex8;
            if (s == 1) {
                if (acc && !x->high8) { put(&e, n * 8 + 4); putv(&e, y->imm, 1, 0, 0); }
                else { op[0] = 0x80; encode(a, &e, s, op, 1, n, 0, x); putv(&e, y->imm, 1, 0, 0); }
            } else if (imm8_ok(y, s)) { op[0] = 0x83; encode(a, &e, s, op, 1, n, 0, x); putv(&e, num(sext(y->imm.v, s)), 1, 0, 1); }
            else if (acc) { encode(a, &e, s, 0, 0, 0, 0, 0); put(&e, n * 8 + 5); putv(&e, y->imm, s == 2 ? 2 : 4, 0, s == 8); }
            else { op[0] = 0x81; encode(a, &e, s, op, 1, n, 0, x); putv(&e, y->imm, s == 2 ? 2 : 4, 0, s == 8); }
        } else if (y->kind == OP_REG && (x->kind == OP_REG || x->kind == OP_MEM)) {
            int s = op_size(a, x, y); if (!s) return 1;
            op[0] = (sdc_u8)(n * 8 + (s == 1 ? 0 : 1)); encode(a, &e, s, op, 1, y->reg, y, x);
        } else if (x->kind == OP_REG && y->kind == OP_MEM) {
            int s = op_size(a, x, y); if (!s) return 1;
            op[0] = (sdc_u8)(n * 8 + (s == 1 ? 2 : 3)); encode(a, &e, s, op, 1, x->reg, x, y);
        } else { error(a, "invalid operands", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "mov")) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        if (x->kind == OP_SREG || y->kind == OP_SREG) {
            if (x->kind == OP_SREG && (y->kind == OP_REG || y->kind == OP_MEM)) { op[0] = 0x8e; encode(a, &e, 0, op, 1, x->reg, 0, y); }
            else if (y->kind == OP_SREG && (x->kind == OP_REG || x->kind == OP_MEM)) { op[0] = 0x8c; encode(a, &e, x->kind == OP_REG ? x->size : 0, op, 1, y->reg, 0, x); }
            else { error(a, "invalid segment register move", 0); return 1; }
            finish(a, &e); return 1;
        }
        if (x->kind == OP_CREG || y->kind == OP_CREG || x->kind == OP_DREG || y->kind == OP_DREG) {
            int to = x->kind == OP_CREG || x->kind == OP_DREG;
            struct Op* sp = to ? x : y; struct Op* g = to ? y : x;
            if (g->kind != OP_REG || g->size != (a->bits == 64 ? 8 : 4)) { error(a, "control/debug registers move to/from a full-size register", 0); return 1; }
            op[0] = 0x0f; op[1] = (sdc_u8)((sp->kind == OP_CREG ? 0x20 : 0x21) + (to ? 2 : 0));
            encode(a, &e, 0, op, 2, sp->reg, 0, g); finish(a, &e); return 1;
        }
        if (y->kind == OP_IMM && x->kind == OP_REG) {
            int s = x->size;
            int rexb = (x->reg & 8) ? 1 : 0;
            if (s == 8) {
                if (!short_ok(&y->imm) || (y->strict)) {
                    put(&e, 0x48 | rexb); put(&e, 0xb8 + (x->reg & 7)); putv(&e, y->imm, 8, 0, 0);
                } else if (y->imm.v >= 0 && y->imm.v <= 0xffffffffLL) {
                    if (rexb) put(&e, 0x41);
                    put(&e, 0xb8 + (x->reg & 7)); putn(&e, y->imm.v, 4);
                } else if (fits32(y->imm.v)) { op[0] = 0xc7; encode(a, &e, 8, op, 1, 0, 0, x); putn(&e, y->imm.v, 4); }
                else { put(&e, 0x48 | rexb); put(&e, 0xb8 + (x->reg & 7)); putn(&e, y->imm.v, 8); }
            } else {
                if (need66(a, s)) put(&e, 0x66);
                if (rexb || x->rex8) { if (a->bits != 64) { error(a, "needs 64-bit code", 0); return 1; } put(&e, 0x40 | rexb); }
                put(&e, (s == 1 ? 0xb0 : 0xb8) + (x->reg & 7));
                putv(&e, y->imm, s, 0, 0);
            }
        } else if (y->kind == OP_IMM && x->kind == OP_MEM) {
            int s = op_size(a, x, 0); if (!s) return 1;
            op[0] = s == 1 ? 0xc6 : 0xc7; encode(a, &e, s, op, 1, 0, 0, x); putv(&e, y->imm, s == 1 ? 1 : s == 2 ? 2 : 4, 0, s == 8);
        } else if (x->kind == OP_REG && x->reg == 0 && y->kind == OP_MEM && a->bits != 64 && y->base < 0 && y->index < 0 && !x->high8 && !y->riprel) {
            int s = x->size;
            if (y->seg >= 0) put(&e, seg_prefix[y->seg]);
            if (y->asize != default_asize(a)) put(&e, 0x67);
            if (need66(a, s)) put(&e, 0x66);
            put(&e, s == 1 ? 0xa0 : 0xa1); putv(&e, y->disp, y->asize, 0, 0);
        } else if (y->kind == OP_REG && y->reg == 0 && x->kind == OP_MEM && a->bits != 64 && x->base < 0 && x->index < 0 && !y->high8 && !x->riprel) {
            int s = y->size;
            if (x->seg >= 0) put(&e, seg_prefix[x->seg]);
            if (x->asize != default_asize(a)) put(&e, 0x67);
            if (need66(a, s)) put(&e, 0x66);
            put(&e, s == 1 ? 0xa2 : 0xa3); putv(&e, x->disp, x->asize, 0, 0);
        } else if (y->kind == OP_REG && (x->kind == OP_REG || x->kind == OP_MEM)) {
            int s = op_size(a, x, y); if (!s) return 1;
            op[0] = s == 1 ? 0x88 : 0x89; encode(a, &e, s, op, 1, y->reg, y, x);
        } else if (x->kind == OP_REG && y->kind == OP_MEM) {
            int s = op_size(a, x, y); if (!s) return 1;
            op[0] = s == 1 ? 0x8a : 0x8b; encode(a, &e, s, op, 1, x->reg, x, y);
        } else { error(a, "invalid operands", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "lea")) {
        if (count != 2 || x->kind != OP_REG || y->kind != OP_MEM || x->size == 1) { error(a, "lea reg, [address]", 0); return 1; }
        op[0] = 0x8d; encode(a, &e, x->size, op, 1, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "movzx") || sdc_streq(m, "movsx")) {
        if (count != 2 || x->kind != OP_REG || (y->kind != OP_REG && y->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int from = y->size;
        if (from != 1 && from != 2) { error(a, "source must be byte or word", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)((m[3] == 'z' ? 0xb6 : 0xbe) + (from == 2));
        encode(a, &e, x->size, op, 2, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "movsxd")) {
        if (count != 2 || x->kind != OP_REG || x->size != 8 || (y->kind != OP_REG && y->kind != OP_MEM) || (y->size && y->size != 4)) { error(a, "movsxd r64, r/m32", 0); return 1; }
        op[0] = 0x63; encode(a, &e, 8, op, 1, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "test")) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        if (y->kind == OP_IMM) {
            int s = op_size(a, x, 0); if (!s) return 1;
            if (x->kind == OP_REG && x->reg == 0 && !x->rex8 && !x->high8) { encode(a, &e, s, 0, 0, 0, 0, 0); put(&e, s == 1 ? 0xa8 : 0xa9); }
            else { op[0] = s == 1 ? 0xf6 : 0xf7; encode(a, &e, s, op, 1, 0, 0, x); }
            putv(&e, y->imm, s == 1 ? 1 : s == 2 ? 2 : 4, 0, s == 8);
        } else {
            struct Op* r = y->kind == OP_REG ? y : x; struct Op* rm = r == y ? x : y;
            if (r->kind != OP_REG) { error(a, "invalid operands", m); return 1; }
            int s = op_size(a, rm, r); if (!s) return 1;
            op[0] = s == 1 ? 0x84 : 0x85; encode(a, &e, s, op, 1, r->reg, r, rm);
        }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "xchg")) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        struct Op* r = y->kind == OP_REG ? y : x; struct Op* rm = r == y ? x : y;
        if (r->kind != OP_REG || (rm->kind != OP_REG && rm->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, rm, r); if (!s) return 1;
        if (s > 1 && rm->kind == OP_REG && (r->reg == 0 || rm->reg == 0) && !(a->bits == 64 && s == 4 && r->reg == 0 && rm->reg == 0)) {
            int other = r->reg == 0 ? rm->reg : r->reg;
            encode(a, &e, s, 0, 0, 0, 0, 0);
            if (other & 8) { if (e.n && (e.b[e.n - 1] & 0xf0) == 0x40) e.b[e.n - 1] |= 1; else put(&e, 0x41); }
            put(&e, 0x90 + (other & 7));
        } else { op[0] = s == 1 ? 0x86 : 0x87; encode(a, &e, s, op, 1, r->reg, r, rm); }
        finish(a, &e); return 1;
    }
    static const char* const unary[8] = {"inc","dec","not","neg","mul","imul","div","idiv"};
    for (int n = 0; n < 8; n++) if (sdc_streq(m, unary[n]) && count == 1) {
        if (x->kind != OP_REG && x->kind != OP_MEM) { error(a, "invalid operand", m); return 1; }
        int s = op_size(a, x, 0); if (!s) return 1;
        if (n < 2 && a->bits != 64 && x->kind == OP_REG && s > 1) {        /* 40+r / 48+r */
            if (need66(a, s)) put(&e, 0x66);
            put(&e, (n ? 0x48 : 0x40) + (x->reg & 7)); finish(a, &e); return 1;
        }
        int ext[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        op[0] = n < 2 ? (s == 1 ? 0xfe : 0xff) : (s == 1 ? 0xf6 : 0xf7);
        encode(a, &e, s, op, 1, ext[n], 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "imul") && (count == 2 || count == 3)) {
        struct Op* src = y; struct Op* imm = count == 3 ? &ops[2] : 0;
        if (count == 2 && y->kind == OP_IMM) { imm = y; src = x; }
        if (x->kind != OP_REG || x->size == 1 || (src->kind != OP_REG && src->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        if (!imm) { op[0] = 0x0f; op[1] = 0xaf; encode(a, &e, x->size, op, 2, x->reg, x, src); }
        else if (imm8_ok(imm, x->size)) { op[0] = 0x6b; encode(a, &e, x->size, op, 1, x->reg, x, src); putv(&e, num(sext(imm->imm.v, x->size)), 1, 0, 1); }
        else { op[0] = 0x69; encode(a, &e, x->size, op, 1, x->reg, x, src); putv(&e, imm->imm, x->size == 2 ? 2 : 4, 0, 1); }
        finish(a, &e); return 1;
    }
    static const struct { const char* name; int ext; } shifts[] = {{"rol",0},{"ror",1},{"rcl",2},{"rcr",3},{"shl",4},{"sal",4},{"shr",5},{"sar",7}};
    for (unsigned n = 0; n < sizeof(shifts) / sizeof(shifts[0]); n++) if (sdc_streq(m, shifts[n].name)) {
        struct Op one;
        if (count == 1) { sdc_fill(&one, 0, sizeof(one)); one.kind = OP_IMM; one.imm = num(1); y = &one; count = 2; }
        if (count != 2 || (x->kind != OP_REG && x->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, x, 0); if (!s) return 1;
        if (y->kind == OP_REG && y->reg == 1 && y->size == 1) { op[0] = s == 1 ? 0xd2 : 0xd3; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); }
        else if (y->kind == OP_IMM && short_ok(&y->imm) && y->imm.v == 1 && !y->strict) { op[0] = s == 1 ? 0xd0 : 0xd1; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); }
        else if (y->kind == OP_IMM) { op[0] = s == 1 ? 0xc0 : 0xc1; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); putv(&e, y->imm, 1, 0, 0); }
        else { error(a, "shift count must be an immediate or cl", m); return 1; }
        finish(a, &e); return 1;
    }
    if ((sdc_streq(m, "shld") || sdc_streq(m, "shrd")) && count == 3) {
        struct Op* z = &ops[2];
        if (y->kind != OP_REG || (x->kind != OP_REG && x->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, x, y); if (!s) return 1;
        int base = m[2] == 'l' ? 0xa4 : 0xac;
        if (z->kind == OP_REG && z->reg == 1 && z->size == 1) { op[0] = 0x0f; op[1] = (sdc_u8)(base + 1); encode(a, &e, s, op, 2, y->reg, y, x); }
        else if (z->kind == OP_IMM) { op[0] = 0x0f; op[1] = (sdc_u8)base; encode(a, &e, s, op, 2, y->reg, y, x); putv(&e, z->imm, 1, 0, 0); }
        else { error(a, "invalid operands", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "push") || sdc_streq(m, "pop")) {
        int push = m[1] == 'u';
        if (count != 1) { error(a, "one operand expected", m); return 1; }
        int ss = stack_size(a);
        if (x->kind == OP_REG) {
            int s = x->size;
            if (!(s == ss || s == 2 || (a->bits == 16 && s == 4))) { error(a, "push/pop: wrong register size for this mode", m); return 1; }
            if (need66(a, s) && !(a->bits == 64 && s == 8)) put(&e, 0x66);
            if (x->reg & 8) put(&e, 0x41);
            put(&e, (push ? 0x50 : 0x58) + (x->reg & 7));
        } else if (x->kind == OP_SREG) {
            static const sdc_u8 pushs[6][2] = {{0x06,0},{0x0e,0},{0x16,0},{0x1e,0},{0x0f,0xa0},{0x0f,0xa8}};
            int r = x->reg;
            if (!push && r == 1) { error(a, "pop cs is not valid", 0); return 1; }
            if (a->bits == 64 && r < 4) { error(a, "only fs/gs can be pushed in 64-bit code", 0); return 1; }
            if (pushs[r][0] == 0x0f) { put(&e, 0x0f); put(&e, pushs[r][1] + (push ? 0 : 1)); }
            else put(&e, pushs[r][0] + (push ? 0 : 1));
        } else if (x->kind == OP_IMM && push) {
            int s = x->size ? x->size : ss;
            if (a->bits == 64 && s == 4) s = 8;
            int field = s == 2 ? 2 : 4;
            if (need66(a, s) && s != 8) put(&e, 0x66);
            if (imm8_ok(x, field)) { put(&e, 0x6a); putv(&e, num(sext(x->imm.v, field)), 1, 0, 1); }
            else { put(&e, 0x68); putv(&e, x->imm, field, 0, s == 8); }
        } else if (x->kind == OP_MEM) {
            int s = x->size ? x->size : ss;
            op[0] = push ? 0xff : 0x8f;
            encode(a, &e, (a->bits == 64 && s == 8) ? 0 : s, op, 1, push ? 6 : 0, 0, x);
        } else { error(a, "invalid operand", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "call") || sdc_streq(m, "jmp")) {
        int call = m[0] == 'c';
        if (count != 1) { error(a, "one operand expected", m); return 1; }
        if (x->kind == OP_FAR) {
            if (a->bits == 64) { error(a, "direct far jumps/calls are not valid in 64-bit code", 0); return 1; }
            int s = x->size ? x->size : dflt_size(a);
            if (need66(a, s)) put(&e, 0x66);
            put(&e, call ? 0x9a : 0xea); putv(&e, x->imm, s == 2 ? 2 : 4, 0, 0); putv(&e, x->sel, 2, 0, 0);
        } else if (x->kind == OP_IMM) {
            branch(a, &e, call ? 2 : 0, 0, x);
        } else if (x->kind == OP_REG || x->kind == OP_MEM) {
            int ext = call ? (x->is_far ? 3 : 2) : (x->is_far ? 5 : 4);
            int s = x->kind == OP_REG ? x->size : x->size;
            if (x->kind == OP_REG && s != stack_size(a) && !(a->bits != 64 && (s == 2 || s == 4))) { error(a, "call/jmp register has the wrong size", m); return 1; }
            int osz = 0;
            if (!x->is_far && s && s != 8 && s != stack_size(a)) osz = s;
            op[0] = 0xff; encode(a, &e, osz, op, 1, ext, 0, x);
        } else { error(a, "invalid operand", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "loop") || sdc_streq(m, "loope") || sdc_streq(m, "loopz") || sdc_streq(m, "loopne") ||
        sdc_streq(m, "loopnz") || sdc_streq(m, "jrcxz") || sdc_streq(m, "jecxz") || sdc_streq(m, "jcxz")) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "label expected", m); return 1; }
        int code = m[0] == 'j' ? 0xe3 : m[4] == 'n' ? 0xe0 : m[4] ? 0xe1 : 0xe2;
        if (sdc_streq(m, "jecxz") && a->bits != 32) put(&e, 0x67);
        if (sdc_streq(m, "jcxz") && a->bits == 32) put(&e, 0x67);
        put(&e, code); putv(&e, x->imm, 1, 1, 1);
        finish(a, &e); return 1;
    }
    if (m[0] == 'j' && cond_code(m + 1) >= 0) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "label expected", m); return 1; }
        branch(a, &e, 1, cond_code(m + 1), x);
        finish(a, &e); return 1;
    }
    if (sdc_strneq(m, "set", 3) && cond_code(m + 3) >= 0) {
        if (count != 1 || (x->kind != OP_REG && x->kind != OP_MEM) || (x->size && x->size != 1)) { error(a, "setcc needs a byte operand", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)(0x90 + cond_code(m + 3)); encode(a, &e, 0, op, 2, 0, x->kind == OP_REG ? x : 0, x); finish(a, &e); return 1;
    }
    if (sdc_strneq(m, "cmov", 4) && cond_code(m + 4) >= 0) {
        if (count != 2 || x->kind != OP_REG || x->size == 1 || (y->kind != OP_REG && y->kind != OP_MEM)) { error(a, "cmovcc reg, r/m", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)(0x40 + cond_code(m + 4)); encode(a, &e, x->size, op, 2, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "in") || sdc_streq(m, "out")) {
        int in = m[0] == 'i';
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        struct Op* r = in ? x : y; struct Op* port = in ? y : x;
        if (r->kind != OP_REG || r->reg != 0 || r->size == 8 || r->high8) { error(a, "in/out use al, ax or eax", m); return 1; }
        if (r->size > 1 && need66(a, r->size)) put(&e, 0x66);
        if (port->kind == OP_REG && port->reg == 2 && port->size == 2) put(&e, (in ? 0xec : 0xee) + (r->size > 1));
        else if (port->kind == OP_IMM) { put(&e, (in ? 0xe4 : 0xe6) + (r->size > 1)); putv(&e, port->imm, 1, 0, 0); }
        else { error(a, "port must be dx or an immediate", m); return 1; }
        finish(a, &e); return 1;
    }
    static const struct { const char* name; sdc_u8 b0, b1; int ext; int mem_only; } sys[] = {
        {"sgdt",0x0f,0x01,0,1},{"sidt",0x0f,0x01,1,1},{"lgdt",0x0f,0x01,2,1},{"lidt",0x0f,0x01,3,1},
        {"smsw",0x0f,0x01,4,0},{"lmsw",0x0f,0x01,6,0},{"invlpg",0x0f,0x01,7,1},
        {"sldt",0x0f,0x00,0,0},{"str",0x0f,0x00,1,0},{"lldt",0x0f,0x00,2,0},{"ltr",0x0f,0x00,3,0},{"verr",0x0f,0x00,4,0},{"verw",0x0f,0x00,5,0},
        {"fxsave",0x0f,0xae,0,1},{"fxrstor",0x0f,0xae,1,1},{"ldmxcsr",0x0f,0xae,2,1},{"stmxcsr",0x0f,0xae,3,1},
        {"xsave",0x0f,0xae,4,1},{"xrstor",0x0f,0xae,5,1},{"xsaveopt",0x0f,0xae,6,1},{"clflush",0x0f,0xae,7,1},
        {"vmptrld",0x0f,0xc7,6,1},{"vmptrst",0x0f,0xc7,7,1},{"cmpxchg8b",0x0f,0xc7,1,1},
        {"rdrand",0x0f,0xc7,6,2},{"rdseed",0x0f,0xc7,7,2}};
    for (unsigned i = 0; i < sizeof(sys) / sizeof(sys[0]); i++) if (sdc_streq(m, sys[i].name)) {
        if (count != 1 || (x->kind != OP_MEM && x->kind != OP_REG) || (sys[i].mem_only == 1 && x->kind != OP_MEM) || (sys[i].mem_only == 2 && x->kind != OP_REG)) {
            error(a, "invalid operand", m); return 1;
        }
        op[0] = sys[i].b0; op[1] = sys[i].b1;
        encode(a, &e, sys[i].mem_only == 2 ? x->size : 0, op, 2, sys[i].ext, 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "fxsave64") || sdc_streq(m, "fxrstor64") || sdc_streq(m, "cmpxchg16b") || sdc_streq(m, "xsave64") || sdc_streq(m, "xrstor64")) {
        if (count != 1 || x->kind != OP_MEM) { error(a, "memory operand expected", m); return 1; }
        int ext = m[1] == 'x' ? (m[2] == 's' ? 0 : 1) : m[0] == 'c' ? 1 : (m[1] == 's' ? 4 : 5);
        op[0] = 0x0f; op[1] = m[0] == 'c' ? 0xc7 : 0xae; encode(a, &e, 8, op, 2, ext, 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "vmclear") || sdc_streq(m, "vmxon")) {
        if (count != 1 || x->kind != OP_MEM) { error(a, "memory operand expected", m); return 1; }
        put(&e, m[2] == 'c' ? 0x66 : 0xf3); op[0] = 0x0f; op[1] = 0xc7; encode(a, &e, 0, op, 2, 6, 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "vmwrite") || sdc_streq(m, "vmread")) {
        int wr = m[2] == 'w';
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        struct Op* r = wr ? x : y; struct Op* rm = wr ? y : x;
        if (r->kind != OP_REG || (rm->kind != OP_REG && rm->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        op[0] = 0x0f; op[1] = wr ? 0x79 : 0x78; encode(a, &e, 0, op, 2, r->reg, r, rm); finish(a, &e); return 1;
    }
    static const struct { const char* name; int reg_op, imm_ext; } bits_ops[] = {{"bt",0xa3,4},{"bts",0xab,5},{"btr",0xb3,6},{"btc",0xbb,7}};
    for (unsigned i = 0; i < sizeof(bits_ops) / sizeof(bits_ops[0]); i++) if (sdc_streq(m, bits_ops[i].name)) {
        if (count != 2 || (x->kind != OP_REG && x->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        if (y->kind == OP_REG) { int s = op_size(a, x, y); if (!s) return 1; op[0] = 0x0f; op[1] = (sdc_u8)bits_ops[i].reg_op; encode(a, &e, s, op, 2, y->reg, y, x); }
        else if (y->kind == OP_IMM) { int s = op_size(a, x, 0); if (!s) return 1; op[0] = 0x0f; op[1] = 0xba; encode(a, &e, s, op, 2, bits_ops[i].imm_ext, 0, x); putv(&e, y->imm, 1, 0, 0); }
        else { error(a, "invalid operands", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "bsf") || sdc_streq(m, "bsr") || sdc_streq(m, "popcnt") || sdc_streq(m, "lzcnt") || sdc_streq(m, "tzcnt")) {
        if (count != 2 || x->kind != OP_REG || x->size == 1 || (y->kind != OP_REG && y->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int code = sdc_streq(m, "bsf") ? 0xbc : sdc_streq(m, "bsr") ? 0xbd : m[0] == 'p' ? 0xb8 : m[0] == 'l' ? 0xbd : 0xbc;
        if (m[0] == 'p' || m[0] == 'l' || m[0] == 't') put(&e, 0xf3);
        op[0] = 0x0f; op[1] = (sdc_u8)code; encode(a, &e, x->size, op, 2, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "bswap")) {
        if (count != 1 || x->kind != OP_REG || x->size < 4) { error(a, "bswap r32/r64", 0); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)(0xc8 + (x->reg & 7));
        encode(a, &e, x->size, 0, 0, 0, 0, 0);
        if (x->reg & 8) { if (e.n && (e.b[e.n - 1] & 0xf0) == 0x40) e.b[e.n - 1] |= 1; else put(&e, 0x41); }
        put(&e, op[0]); put(&e, op[1]); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "xadd") || sdc_streq(m, "cmpxchg")) {
        if (count != 2 || y->kind != OP_REG || (x->kind != OP_REG && x->kind != OP_MEM)) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, x, y); if (!s) return 1;
        op[0] = 0x0f; op[1] = (sdc_u8)((m[0] == 'x' ? 0xc0 : 0xb0) + (s > 1)); encode(a, &e, s, op, 2, y->reg, y, x); finish(a, &e); return 1;
    }
    static const struct { const char* name; sdc_u8 b0; int ext; } fpu_mem[] = {{"fldcw",0xd9,5},{"fnstcw",0xd9,7},{"fnstenv",0xd9,6},{"fldenv",0xd9,4},{"fnsave",0xdd,6},{"frstor",0xdd,4}};
    for (unsigned i = 0; i < sizeof(fpu_mem) / sizeof(fpu_mem[0]); i++) if (sdc_streq(m, fpu_mem[i].name)) {
        if (count != 1 || x->kind != OP_MEM) { error(a, "memory operand expected", m); return 1; }
        op[0] = fpu_mem[i].b0; encode(a, &e, 0, op, 1, fpu_mem[i].ext, 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "fstcw")) {
        if (count != 1 || x->kind != OP_MEM) { error(a, "memory operand expected", m); return 1; }
        put(&e, 0x9b); op[0] = 0xd9; encode(a, &e, 0, op, 1, 7, 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "fnstsw") || sdc_streq(m, "fstsw")) {
        if (m[1] == 's') put(&e, 0x9b);
        if (count == 1 && x->kind == OP_REG && x->reg == 0 && x->size == 2) { put(&e, 0xdf); put(&e, 0xe0); }
        else if (count == 1 && x->kind == OP_MEM) { op[0] = 0xdd; encode(a, &e, 0, op, 1, 7, 0, x); }
        else { error(a, "fnstsw ax or memory", 0); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "nop") && count == 1) {
        if (x->kind != OP_REG && x->kind != OP_MEM) { error(a, "invalid operand", m); return 1; }
        op[0] = 0x0f; op[1] = 0x1f; encode(a, &e, x->size ? x->size : dflt_size(a), op, 2, 0, 0, x); finish(a, &e); return 1;
    }
    return 0;
}

/* ---- data -------------------------------------------------------------- */
/* Splits at top-level commas (outside quotes, brackets, parentheses). */
static int split_operands(char* s, char** out, int max) {
    int n = 0, depth = 0; char quote = 0;
    char* start = s;
    for (char* p = s;; p++) {
        if (quote) {
            if (*p == '\\' && quote != '\'' && p[1]) { p++; continue; }
            if (*p == quote) quote = 0; else if (!*p) { *p = 0; char* t = start; trim(&t); if (n < max) out[n++] = t; break; }
            continue;
        }
        if (*p == '\'' || *p == '"' || *p == '`') { quote = *p; continue; }
        if (*p == '[' || *p == '(' || *p == '{') depth++;
        if (*p == ']' || *p == ')' || *p == '}') depth--;
        if (!*p || (*p == ',' && depth == 0)) {
            int end = !*p; *p = 0;
            char* t = start; trim(&t);
            if (*t || n || !end) { if (n < max) out[n++] = t; }
            if (end) break;
            start = p + 1;
        }
    }
    return n;
}
static void emit_value(struct Asm* a, struct Val v, int unit) {
    struct Enc e; enc_init(&e);
    putv(&e, v, unit, 0, 0);
    finish(a, &e);
}
/* String bytes: NASM ('..', "..", `..` with escapes) or GNU as ("..." with escapes). */
static int string_bytes(const char* t, sdc_size len, int gnu, struct SdcBuf* out) {
    char q = t[0];
    if (len < 2 || t[len - 1] != q) return -1;
    int escapes = q == '`' || (gnu && q == '"');
    for (sdc_size i = 1; i < len - 1; i++) {
        int c = (unsigned char)t[i];
        if (escapes && c == '\\' && i + 1 < len - 1) {
            c = (unsigned char)t[++i];
            if (c >= '0' && c <= '7') {
                int v = c - '0', k = 0;
                while (k < 2 && i + 1 < len - 1 && t[i + 1] >= '0' && t[i + 1] <= '7') { v = v * 8 + t[++i] - '0'; k++; }
                c = v & 255;
            } else if (c == 'x') {
                int v = 0, k = 0;
                while (k < 2 && i + 1 < len - 1) {
                    int h = lower(t[i + 1]);
                    if (is_digit(h)) v = v * 16 + h - '0'; else if (h >= 'a' && h <= 'f') v = v * 16 + h - 'a' + 10; else break;
                    i++; k++;
                }
                c = v;
            } else c = c == 'n' ? 10 : c == 't' ? 9 : c == 'r' ? 13 : c == 'e' ? 27 : c == 'a' ? 7 : c == 'b' ? 8 : c == 'f' ? 12 : c == 'v' ? 11 : c;
        }
        sdc_buf_byte(out, c);
    }
    return 0;
}
static void data(struct Asm* a, int unit, char* rest, int gnu) {
    char* items[256];
    int n = split_operands(rest, items, 256);
    if (!n) { error(a, "data expected", 0); return; }
    for (int i = 0; i < n; i++) {
        char* t = items[i];
        sdc_size len = sdc_strlen(t);
        if ((*t == '\'' || *t == '"' || *t == '`') && t[len - 1] == *t && len >= 2) {
            struct SdcBuf bytes = {0};
            if (string_bytes(t, len, gnu, &bytes)) { error(a, "unterminated string", t); return; }
            if (bytes.len > 1 || unit == 1 || (bytes.len == 0)) {
                emit_bytes(a, bytes.data, bytes.len);
                sdc_size count = bytes.len;
                while (count % (sdc_size)unit) { sdc_u8 z = 0; emit_bytes(a, &z, 1); count++; }
                sdc_buf_free(&bytes);
                continue;
            }
            sdc_buf_free(&bytes);
        }
        if (sdc_streq(t, "?")) { sdc_u8 z[8] = {0}; emit_bytes(a, z, (sdc_size)unit); continue; }
        int ok; struct Val v = eval(a, t, &ok);
        if (!ok) return;
        emit_value(a, v, unit);
    }
}
static void reserve(struct Asm* a, sdc_size bytes) {
    struct Section* s = &a->secs[a->cur];
    if (a->arm && bytes) arm_map(a, 0);
    if (!s->nobits && a->final) sdc_buf_zero(&s->data, bytes);
    s->size += bytes;
}
static void align_to(struct Asm* a, sdc_size n, int fill, int use_nop) {
    if (!n || (n & (n - 1)) || n > 65536) { error(a, "alignment must be a power of two", 0); return; }
    struct Section* s = &a->secs[a->cur];
    if (n > s->align) s->align = n;
    if (a->arm && use_nop && !s->nobits) {
        static const sdc_u8 nop[4] = {0, 0xf0, 0x20, 0xe3};
        while (s->size % n && s->size % 4) { sdc_u8 z = 0; emit_bytes(a, &z, 1); }
        while (s->size % n) { arm_map(a, 1); a->arm_code = 1; emit_bytes(a, nop, 4); a->arm_code = 0; }
    }
    while (s->size % n) {
        sdc_u8 b = (sdc_u8)(use_nop ? 0x90 : fill);
        if (s->nobits) s->size++; else emit_bytes(a, &b, 1);
    }
}

/* ---- includes ---------------------------------------------------------- */
static int try_read(const char* dir, sdc_size dn, const char* path, char** data, sdc_size* size, char* used, sdc_size cap) {
    sdc_size pl = sdc_strlen(path);
    if (dn + pl + 2 >= cap) return -1;
    sdc_copy(used, dir, dn);
    if (dn && used[dn - 1] != '/' && used[dn - 1] != '\\') used[dn++] = '/';
    sdc_copy(used + dn, path, pl + 1);
    return sdc_read_file(used, data, size);
}
/* NASM order: as given (current folder), each -I prefix, then the folder of
   the including file. */
static int open_include(struct Asm* a, const char* path, char** data, sdc_size* size, char* used, sdc_size cap) {
    if (!try_read("", 0, path, data, size, used, cap)) return 0;
    for (int i = 0; i < a->opt.nincludes; i++) {
        const char* d = a->opt.includes[i];
        if (!try_read(d, sdc_strlen(d), path, data, size, used, cap)) return 0;
    }
    const char* f = a->file ? a->file : a->name;
    sdc_size slash = 0;
    for (sdc_size n = 0; f[n]; n++) if (f[n] == '/' || f[n] == '\\') slash = n + 1;
    if (slash && !try_read(f, slash, path, data, size, used, cap)) return 0;
    return -1;
}
static struct Include* load_include(struct Asm* a, const char* path) {
    for (int i = 0; i < a->nincs; i++) if (sdc_streq(a->incs[i].name, path)) return a->incs[i].text ? &a->incs[i] : 0;
    char* data = 0; sdc_size size = 0; char used[512];
    int rc = open_include(a, path, &data, &size, used, sizeof(used));
    if (sdc_grow((void**)&a->incs, &a->capincs, a->nincs + 1, sizeof(struct Include))) return 0;
    struct Include* inc = &a->incs[a->nincs++];
    inc->name = dup_text(path, sdc_strlen(path));
    inc->text = rc ? 0 : data; inc->size = size;
    return rc ? 0 : inc;
}
static const char* builtin_include(const char* name) {
    sdc_size n = sdc_strlen(name);
    const char* base = name;
    for (sdc_size i = 0; i < n; i++) if (name[i] == '/' || name[i] == '\\') base = name + i + 1;
    return sdc_strieq(base, "SDOSAPI.INC") ? base : 0;
}
static void include_file(struct Asm* a, const char* path) {
    if (builtin_include(path)) return;                       /* API_<name> are built in */
    if (a->depth >= 32) { error(a, "includes nested too deeply", path); return; }
    struct Include* inc = load_include(a, path);
    if (!inc) { error(a, "cannot open include file", path); return; }
    const char* file = a->file; int line = a->line;
    a->depth++;
    pp_text(a, inc->text, inc->size, inc->name, 0, 0);
    a->depth--;
    a->file = file; a->line = line;
}
static void incbin(struct Asm* a, char* rest) {
    char* items[3]; int n = split_operands(rest, items, 3);
    if (!n) { error(a, "incbin needs a file name", 0); return; }
    char* name = items[0]; sdc_size len = sdc_strlen(name);
    if (len >= 2 && (name[0] == '"' || name[0] == '\'')) { name[len - 1] = 0; name++; }
    struct Include* inc = load_include(a, name);
    if (!inc) { error(a, "cannot open incbin file", name); return; }
    sdc_i64 skipn = 0, count = (sdc_i64)inc->size;
    int ok;
    if (n > 1) { skipn = eval(a, items[1], &ok).v; if (!ok) return; }
    if (n > 2) { count = eval(a, items[2], &ok).v; if (!ok) return; }
    if (skipn < 0 || skipn > (sdc_i64)inc->size) skipn = (sdc_i64)inc->size;
    if (count < 0 || skipn + count > (sdc_i64)inc->size) count = (sdc_i64)inc->size - skipn;
    struct Section* s = &a->secs[a->cur];
    if (s->nobits) { error(a, "incbin in a .bss section", 0); return; }
    if (a->final) sdc_buf_put(&s->data, inc->text + skipn, (sdc_size)count);
    s->size += (sdc_size)count;
}

/* ---- directives -------------------------------------------------------- */
static void section_directive(struct Asm* a, char* rest, int gnu) {
    char* items[8]; char name[64];
    char* p = rest; while (is_space(*p)) p++;
    sdc_size n = 0;
    if (gnu) {
        int cnt = split_operands(rest, items, 8);
        if (!cnt) { error(a, "section name expected", 0); return; }
        char* nm = items[0]; sdc_size l = sdc_strlen(nm);
        if (l >= 2 && nm[0] == '"') { nm[l - 1] = 0; nm++; }
        copy_name(name, nm, sdc_strlen(nm), sizeof(name));
        int idx = get_section(a, name); if (idx < 0) return;
        a->cur = idx;
        if (cnt > 1) {
            char* fl = items[1]; sdc_size fn = sdc_strlen(fl);
            if (fn >= 2 && fl[0] == '"') { fl[fn - 1] = 0; fl++; }
            struct Section* s = &a->secs[idx];
            s->alloc = s->write = s->exec = 0;
            for (char* f = fl; *f; f++) { if (*f == 'a') s->alloc = 1; if (*f == 'w') s->write = 1; if (*f == 'x') s->exec = 1; }
            if (cnt > 2) { if (sdc_streq(items[2], "@nobits") || sdc_streq(items[2], "%nobits")) s->nobits = 1; else s->nobits = 0; }
        }
        return;
    }
    while (p[n] && !is_space(p[n])) n++;
    if (!n) { error(a, "section name expected", 0); return; }
    copy_name(name, p, n, sizeof(name));
    int idx = get_section(a, name); if (idx < 0) return;
    a->cur = idx;
    struct Section* s = &a->secs[idx];
    p += n;
    for (;;) {
        while (is_space(*p)) p++;
        if (!*p) break;
        char* w = p; while (*p && !is_space(*p)) p++;
        sdc_size wl = (sdc_size)(p - w);
        if (word_is(w, wl, "progbits")) s->nobits = 0;
        else if (word_is(w, wl, "nobits")) s->nobits = 1;
        else if (word_is(w, wl, "alloc")) s->alloc = 1;
        else if (word_is(w, wl, "noalloc")) s->alloc = 0;
        else if (word_is(w, wl, "exec")) s->exec = 1;
        else if (word_is(w, wl, "noexec")) s->exec = 0;
        else if (word_is(w, wl, "write")) s->write = 1;
        else if (word_is(w, wl, "nowrite")) s->write = 0;
        else if (wl > 6 && sdc_strneq(w, "align=", 6)) {
            char saved = *p; *p = 0; int ok; struct Val v = eval(a, w + 6, &ok); *p = saved;
            if (ok && v.v > 0 && !(v.v & (v.v - 1)) && (sdc_size)v.v > s->align) s->align = (sdc_size)v.v;
        }
    }
}
static void symbols_directive(struct Asm* a, char* rest, int global) {
    char* names[64]; int n = split_operands(rest, names, 64);
    for (int i = 0; i < n; i++) {
        char* t = names[i]; if (*t == '$') t++;                              /* $name escapes a keyword */
        char* c = t; while (is_ident(*c)) c++;
        int weak = global == 2;                                              /* "global name:function weak" */
        for (char* w = c; *w && !weak; w++) if (sdc_strneq(w, "weak", 4)) weak = 1;
        *c = 0;                                                              /* drop ":function" etc. */
        if (!*t) continue;
        char full[NAME_MAX_LEN]; full_name(a, t, sdc_strlen(t), full);
        struct Sym* sym = add_sym(a, full); if (!sym) continue;
        if (global) sym->global = 1; else sym->ext = 1;
        if (weak) sym->weak = 1;
    }
}
/* GNU as directives (both syntaxes). Returns 1 if handled. */
static int gas_directive(struct Asm* a, const char* w, char* rest) {
    if (sdc_streq(w, ".text")) { a->cur = get_section(a, ".text"); return 1; }
    if (sdc_streq(w, ".data")) { a->cur = get_section(a, ".data"); return 1; }
    if (sdc_streq(w, ".bss")) { a->cur = get_section(a, ".bss"); return 1; }
    if (sdc_streq(w, ".section")) { section_directive(a, rest, 1); return 1; }
    if (sdc_streq(w, ".globl") || sdc_streq(w, ".global")) { symbols_directive(a, rest, 1); return 1; }
    if (sdc_streq(w, ".weak")) { symbols_directive(a, rest, 2); return 1; }
    if (sdc_streq(w, ".extern")) { symbols_directive(a, rest, 0); return 1; }
    if (sdc_streq(w, ".intel_syntax")) { a->att = 0; return 1; }
    if (sdc_streq(w, ".att_syntax")) { a->att = 1; return 1; }
    if (sdc_streq(w, ".code16") || sdc_streq(w, ".code16gcc")) { a->bits = 16; return 1; }
    if (sdc_streq(w, ".code32")) { a->bits = 32; return 1; }
    if (sdc_streq(w, ".code64")) { a->bits = 64; return 1; }
    static const char* const ignored[] = {".type",".size",".file",".ident",".loc",".local",".hidden",".protected",".internal",
        ".arch",".cfi_startproc",".cfi_endproc",".cfi_def_cfa_offset",".cfi_offset",".cfi_def_cfa",".cfi_def_cfa_register",
        ".cfi_sections",".cfi_restore",".cfi_remember_state",".cfi_restore_state",".addrsig",".addrsig_sym",".previous",".popsection",".end"};
    for (unsigned i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) if (sdc_streq(w, ignored[i])) return 1;
    static const struct { const char* name; int unit; } units[] = {
        {".byte",1},{".word",2},{".short",2},{".hword",2},{".value",2},{".2byte",2},{".long",4},{".int",4},{".4byte",4},{".quad",8},{".8byte",8}};
    for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]); i++) if (sdc_streq(w, units[i].name)) { data(a, units[i].unit, rest, 1); return 1; }
    if (sdc_streq(w, ".ascii") || sdc_streq(w, ".asciz") || sdc_streq(w, ".string")) {
        char* items[64]; int n = split_operands(rest, items, 64);
        for (int i = 0; i < n; i++) {
            struct SdcBuf bytes = {0};
            if (string_bytes(items[i], sdc_strlen(items[i]), 1, &bytes)) { error(a, "string expected", items[i]); return 1; }
            if (sdc_streq(w, ".asciz") || sdc_streq(w, ".string")) sdc_buf_byte(&bytes, 0);
            emit_bytes(a, bytes.data, bytes.len); sdc_buf_free(&bytes);
        }
        return 1;
    }
    if (sdc_streq(w, ".zero") || sdc_streq(w, ".skip") || sdc_streq(w, ".space")) {
        char* items[2]; int n = split_operands(rest, items, 2); int ok;
        if (!n) { error(a, "size expected", w); return 1; }
        struct Val v = eval(a, items[0], &ok); if (!ok) return 1;
        sdc_i64 fill = 0; if (n > 1) { fill = eval(a, items[1], &ok).v; if (!ok) return 1; }
        if (v.v < 0) { error(a, "negative size", items[0]); return 1; }
        if (fill) for (sdc_i64 k = 0; k < v.v; k++) { sdc_u8 b = (sdc_u8)fill; emit_bytes(a, &b, 1); }
        else reserve(a, (sdc_size)v.v);
        return 1;
    }
    if (sdc_streq(w, ".fill")) {
        char* items[3]; int n = split_operands(rest, items, 3); int ok;
        sdc_i64 rep = n > 0 ? eval(a, items[0], &ok).v : 0, sz = n > 1 ? eval(a, items[1], &ok).v : 1, val = n > 2 ? eval(a, items[2], &ok).v : 0;
        if (sz > 8) sz = 8;
        for (sdc_i64 k = 0; k < rep; k++) emit_value(a, num(val), (int)sz);
        return 1;
    }
    if (sdc_streq(w, ".align") || sdc_streq(w, ".balign") || sdc_streq(w, ".p2align")) {
        char* items[3]; int n = split_operands(rest, items, 3); int ok;
        if (!n) { error(a, "alignment expected", w); return 1; }
        sdc_i64 v = eval(a, items[0], &ok).v; if (!ok) return 1;
        if (w[1] == 'p') v = (sdc_i64)1 << (v & 31);
        int has_fill = n > 1 && *items[1];
        sdc_i64 fill = has_fill ? eval(a, items[1], &ok).v : 0;
        align_to(a, (sdc_size)v, (int)fill, !has_fill && a->secs[a->cur].exec);
        return 1;
    }
    if (sdc_streq(w, ".set") || sdc_streq(w, ".equ") || sdc_streq(w, ".equiv")) {
        char* items[2]; int n = split_operands(rest, items, 2); int ok;
        if (n != 2) { error(a, "symbol, value expected", w); return 1; }
        struct Val v = eval(a, items[1], &ok); if (!ok) return 1;
        char full[NAME_MAX_LEN]; full_name(a, items[0], sdc_strlen(items[0]), full);
        define_const(a, full, v);
        return 1;
    }
    if (sdc_streq(w, ".comm") || sdc_streq(w, ".lcomm")) {
        char* items[3]; int n = split_operands(rest, items, 3); int ok;
        if (n < 2) { error(a, "symbol, size expected", w); return 1; }
        sdc_i64 size = eval(a, items[1], &ok).v;
        sdc_i64 al = n > 2 ? eval(a, items[2], &ok).v : 8;
        int saved = a->cur; a->cur = get_section(a, ".bss");
        align_to(a, (sdc_size)(al > 0 ? al : 1), 0, 0);
        define_label(a, items[0], sdc_strlen(items[0]));
        reserve(a, (sdc_size)size);
        if (w[1] == 'c') symbols_directive(a, items[0], 1);
        a->cur = saved;
        return 1;
    }
    if (sdc_streq(w, ".incbin")) { incbin(a, rest); return 1; }
    if (sdc_streq(w, ".org")) {
        int ok; struct Val v = eval(a, rest, &ok); if (!ok) return 1;
        sdc_i64 target = v.v - origin(a, a->cur);
        if (!plain(&v)) target = v.v - origin(a, a->cur);
        if (target < (sdc_i64)a->secs[a->cur].size) { error(a, ".org moves backwards", rest); return 1; }
        reserve(a, (sdc_size)(target - (sdc_i64)a->secs[a->cur].size));
        return 1;
    }
    return 0;
}

/* ---- AT&T syntax -------------------------------------------------------- */
/* Translates one AT&T operand to Intel text. branch: a direct jmp/call
   target (a bare symbol is a label, not memory). */
static int att_operand(struct Asm* a, const char* in, char* out, sdc_size cap, int size, int branch, int* is_mem) {
    (void)a;
    const char* p = in; while (is_space(*p)) p++;
    struct SdcBuf b = {0};
    int indirect = 0; char seg[3] = {0, 0, 0};
    *is_mem = 0;
    if (*p == '*') { indirect = 1; p++; while (is_space(*p)) p++; }
    if (p[0] == '%' && is_alpha(p[1]) && is_alpha(p[2]) && p[3] == ':') { seg[0] = p[1]; seg[1] = p[2]; p += 4; while (is_space(*p)) p++; }
    const char* end = p + sdc_strlen(p);
    while (end > p && is_space(end[-1])) end--;
    if (!seg[0] && *p == '%') sdc_buf_put(&b, p + 1, (sdc_size)(end - p - 1));          /* register */
    else if (!seg[0] && *p == '$') sdc_buf_put(&b, p + 1, (sdc_size)(end - p - 1));     /* immediate */
    else {
        /* the address part is a trailing (...) group that holds registers */
        const char* open = 0;
        if (end > p && end[-1] == ')') {
            int depth = 0;
            for (const char* q = end - 1; q >= p; q--) {
                if (*q == ')') depth++;
                else if (*q == '(' && --depth == 0) { open = q; break; }
            }
            if (open) { const char* q = open + 1; while (is_space(*q)) q++; if (*q != '%' && *q != ',') open = 0; }
        }
        if (!open && branch && !indirect && !seg[0]) sdc_buf_put(&b, p, (sdc_size)(end - p));
        else {
            *is_mem = 1;
            static const char* const kw[9] = {0, "byte ", "word ", 0, "dword ", 0, 0, 0, "qword "};
            if (size > 0 && size <= 8 && kw[size]) sdc_buf_str(&b, kw[size]);
            sdc_buf_byte(&b, '[');
            if (seg[0]) { sdc_buf_str(&b, seg); sdc_buf_byte(&b, ':'); }
            char disp[256]; sdc_size dn = (sdc_size)((open ? open : end) - p);
            if (dn >= sizeof(disp)) { sdc_buf_free(&b); return -1; }
            sdc_copy(disp, p, dn); disp[dn] = 0;
            char* dt = disp; trim(&dt);
            char* parts[3] = {0, 0, 0}; int np = 0;
            char inner[128];
            if (open) {
                sdc_size in_n = (sdc_size)(end - open - 2);
                if (in_n >= sizeof(inner)) { sdc_buf_free(&b); return -1; }
                sdc_copy(inner, open + 1, in_n); inner[in_n] = 0;
                char* s = inner;
                for (char* c = inner;; c++) {
                    if (*c == ',' || !*c) { int e = !*c; *c = 0; if (np < 3) parts[np++] = s; s = c + 1; if (e) break; }
                }
                for (int k = 0; k < np; k++) { char* t = parts[k]; trim(&t); if (*t == '%') t++; parts[k] = t; }
            }
            int rip = np > 0 && (sdc_strieq(parts[0], "rip") || sdc_strieq(parts[0], "eip"));
            int has_base = np > 0 && *parts[0] && !rip, has_index = np > 1 && *parts[1];
            if (rip) sdc_buf_str(&b, "rel ");
            else if (!has_base && !has_index) sdc_buf_str(&b, "abs ");
            int first = 1;
            if (has_base) { sdc_buf_str(&b, parts[0]); first = 0; }
            if (has_index) {
                if (!first) sdc_buf_byte(&b, '+');
                sdc_buf_str(&b, parts[1]);
                if (np > 2 && *parts[2]) { sdc_buf_byte(&b, '*'); sdc_buf_str(&b, parts[2]); }
                first = 0;
            }
            if (*dt) { if (!first) sdc_buf_byte(&b, '+'); sdc_buf_byte(&b, '('); sdc_buf_str(&b, dt); sdc_buf_byte(&b, ')'); first = 0; }
            if (first) sdc_buf_byte(&b, '0');
            sdc_buf_byte(&b, ']');
        }
    }
    const char* r = sdc_buf_cstr(&b);
    sdc_size n = sdc_strlen(r);
    if (n + 1 > cap || b.failed) { sdc_buf_free(&b); return -1; }
    sdc_copy(out, r, n + 1);
    sdc_buf_free(&b);
    return 0;
}
static int in_list(const char* w, const char* const* list) { for (; *list; list++) if (sdc_streq(w, *list)) return 1; return 0; }
/* Translates an AT&T instruction to Intel text in out. Returns 0 on success. */
static int att_instruction(struct Asm* a, char* s, char* out, sdc_size cap) {
    char* p = s; while (is_ident(*p)) p++;
    char m[32]; sdc_size mn = (sdc_size)(p - s);
    if (!mn || mn >= sizeof(m)) return -1;
    for (sdc_size i = 0; i < mn; i++) m[i] = (char)lower(s[i]);
    m[mn] = 0;
    char* rest = p; trim(&rest);
    static const struct { const char* att; const char* intel; int dst, src; } special[] = {
        {"movzbw","movzx",2,1},{"movzbl","movzx",4,1},{"movzbq","movzx",8,1},{"movzwl","movzx",4,2},{"movzwq","movzx",8,2},
        {"movsbw","movsx",2,1},{"movsbl","movsx",4,1},{"movsbq","movsx",8,1},{"movswl","movsx",4,2},{"movswq","movsx",8,2},
        {"movslq","movsxd",8,4},{"movabsq","mov",8,0},{"movabs","mov",0,0},{"cltq","cdqe",0,0},{"cqto","cqo",0,0},
        {"cltd","cdq",0,0},{"cwtl","cwde",0,0},{"cbtw","cbw",0,0},{"cwtd","cwd",0,0},{"lret","retf",0,0},{"lretq","o64 retf",0,0},
        {"retq","ret",0,0},{"retl","ret",0,0},{"retw","ret",0,0},{"leaveq","leave",0,0},{"leavel","leave",0,0},
        {"iretl","iretd",0,0},{"pushfl","pushfd",0,0},{"popfl","popfd",0,0},{"pushal","pushad",0,0},{"popal","popad",0,0},
        {"pushfw","pushfw",0,0},{"popfw","popfw",0,0},{"sysretq","sysretq",0,0},{"sysretl","sysret",0,0}};
    const char* intel = 0; int size = 0, src_size = 0, far = 0;
    char base[32];
    for (unsigned i = 0; i < sizeof(special) / sizeof(special[0]); i++) if (sdc_streq(m, special[i].att)) { intel = special[i].intel; size = special[i].dst; src_size = special[i].src; }
    if (!intel && (sdc_streq(m, "lcall") || sdc_streq(m, "ljmp") || sdc_streq(m, "lcalll") || sdc_streq(m, "ljmpl") || sdc_streq(m, "ljmpw"))) { intel = m[1] == 'c' ? "call" : "jmp"; far = 1; }
    if (!intel) {
        static const char* const suffixable[] = {"mov","add","sub","and","or","xor","cmp","test","adc","sbb","inc","dec","neg","not",
            "mul","imul","div","idiv","shl","shr","sal","sar","rol","ror","rcl","rcr","push","pop","lea","xchg","cmpxchg","xadd",
            "bt","bts","btr","btc","bsf","bsr","in","out","call","jmp","nop","bswap","sgdt","sidt","lgdt","lidt","shld","shrd",
            "movs","stos","lods","scas","cmps","ins","outs","popcnt","lzcnt","tzcnt","cmpxchg8b",0};
        char last = m[mn - 1];
        int sz = last == 'b' ? 1 : last == 'w' ? 2 : last == 'l' ? 4 : last == 'q' ? 8 : 0;
        copy_name(base, m, mn - 1, sizeof(base));
        if (sz && mn > 1 && in_list(base, suffixable) && !in_list(m, suffixable)) {
            size = sz;
            if (in_list(base, (const char* const[]){"movs","stos","lods","scas","cmps","ins","outs",0})) {
                static const char suf[9] = {0,'b','w',0,'d',0,0,0,'q'};
                sdc_size bl = sdc_strlen(base); base[bl] = suf[sz]; base[bl + 1] = 0;
                size = 0;
            }
            intel = base;
        } else intel = m;
    }
    /* operands */
    char* items[4]; int n = split_operands(rest, items, 4);
    char conv[4][512]; int mems[4];
    int is_branch = sdc_streq(intel, "call") || sdc_streq(intel, "jmp") || (intel[0] == 'j') || sdc_strneq(intel, "loop", 4);
    for (int i = 0; i < n; i++) {
        int sz = size;
        if (src_size && i == 0) sz = src_size;
        else if (src_size) sz = 0;
        if (att_operand(a, items[i], conv[i], sizeof(conv[i]), sz, is_branch && !far, &mems[i])) return -1;
    }
    struct SdcBuf b = {0};
    sdc_buf_str(&b, intel);
    if (far && n == 2) {
        sdc_buf_byte(&b, ' '); sdc_buf_str(&b, conv[0]); sdc_buf_byte(&b, ':'); sdc_buf_str(&b, conv[1]);
    } else {
        if (far) sdc_buf_str(&b, " far");
        static const char* const kw[9] = {0, "byte ", "word ", 0, "dword ", 0, 0, 0, "qword "};
        for (int i = n - 1; i >= 0; i--) {
            sdc_buf_str(&b, i == n - 1 ? " " : ", ");
            /* push/pop immediates take the suffix size */
            if (items[i][0] == '$' && size && n == 1 && kw[size] && !is_branch) sdc_buf_str(&b, kw[size]);
            sdc_buf_str(&b, conv[i]);
        }
    }
    const char* r = sdc_buf_cstr(&b);
    sdc_size len = sdc_strlen(r);
    if (len + 1 > cap || b.failed) { sdc_buf_free(&b); return -1; }
    sdc_copy(out, r, len + 1);
    sdc_buf_free(&b);
    return 0;
}
/* GNU numeric labels: "1:" defines, "1b"/"1f" refer back/forward. */
static void att_numeric_refs(struct Asm* a, char* s, char* out, sdc_size cap) {
    sdc_size o = 0; char quote = 0;
    for (char* p = s; *p && o + 24 < cap;) {
        if (quote) { if (*p == quote) quote = 0; out[o++] = *p++; continue; }
        if (*p == '"' || *p == '\'') { quote = *p; out[o++] = *p++; continue; }
        int immediate = p > s && p[-1] == '$' && (p - 1 == s || !is_ident(p[-2])) && a->opt.target != SDC_X86_64;   /* $1f */
        if (is_digit(*p) && (p == s || !is_ident(p[-1]) || immediate)) {
            char* q = p; int v = 0; while (is_digit(*q) && v < 1000) v = v * 10 + *q++ - '0';
            if ((*q == 'b' || *q == 'f') && !is_ident(q[1]) && v < 100) {
                int k = a->numlabel[v] + (*q == 'f');
                char name[32]; struct SdcBuf t = {0}; sdc_buf_fmt(&t, ".Lsdc%d_%d", v, k);
                const char* tn = sdc_buf_cstr(&t); sdc_size tl = sdc_strlen(tn);
                copy_name(name, tn, tl, sizeof(name)); sdc_buf_free(&t);
                for (sdc_size i = 0; name[i]; i++) out[o++] = name[i];
                p = q + 1; continue;
            }
            while (p < q) out[o++] = *p++;
            while (is_ident(*p) && o + 1 < cap) out[o++] = *p++;
            continue;
        }
        if (is_ident_start(*p)) {
            if (*p == '.' && !is_ident(p[1]) && (p == s || !is_ident(p[-1]))) { out[o++] = '$'; p++; continue; }   /* "." is $ */
            while (is_ident(*p) && o + 1 < cap) out[o++] = *p++;
            continue;
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}

/* ---- statements -------------------------------------------------------- */
static int is_directive_word(const char* w) {
    static const char* const words[] = {"db","dw","dd","dq","dt","do","resb","resw","resd","resq","rest","reso","equ","times"};
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (sdc_strieq(w, words[i])) return 1;
    return 0;
}
static void att_statement(struct Asm* a, char* s) {
    char* p = s; trim(&p);
    if (!*p) return;
    /* labels (also numeric) */
    for (;;) {
        char* q = p;
        if (is_digit(*q)) {
            int v = 0; while (is_digit(*q)) v = v * 10 + *q++ - '0';
            if (*q == ':' && v < 100) {
                a->numlabel[v]++;
                struct SdcBuf t = {0}; sdc_buf_fmt(&t, ".Lsdc%d_%d", v, a->numlabel[v]);
                const char* nm = sdc_buf_cstr(&t); define_label(a, nm, sdc_strlen(nm)); sdc_buf_free(&t);
                p = q + 1; while (is_space(*p)) p++; continue;
            }
            break;
        }
        while (is_ident(*q)) q++;
        if (q > p && *q == ':') { define_label(a, p, (sdc_size)(q - p)); p = q + 1; while (is_space(*p)) p++; continue; }
        break;
    }
    if (!*p) return;
    char conv[LINE_CAP];
    att_numeric_refs(a, p, conv, sizeof(conv));
    p = conv;
    if (*p == '.') {
        char* q = p; while (is_ident(*q)) q++;
        char w[32]; sdc_size wn = (sdc_size)(q - p);
        copy_name(w, p, wn, sizeof(w));
        for (char* c = w; *c; c++) *c = (char)lower(*c);
        char* rest = q; trim(&rest);
        if (!gas_directive(a, w, rest)) error(a, "unknown directive", w);
        return;
    }
    /* "sym = expr" */
    {
        char* q = p; while (is_ident(*q)) q++;
        char* r = q; while (is_space(*r)) r++;
        if (q > p && *r == '=' && r[1] != '=') {
            int ok; struct Val v = eval(a, r + 1, &ok);
            if (ok) { char full[NAME_MAX_LEN]; full_name(a, p, (sdc_size)(q - p), full); define_const(a, full, v); }
            return;
        }
    }
    /* prefixes */
    char* q = p; while (is_ident(*q)) q++;
    sdc_size wn = (sdc_size)(q - p);
    if (word_is(p, wn, "rep") || word_is(p, wn, "repe") || word_is(p, wn, "repz") || word_is(p, wn, "repne") ||
        word_is(p, wn, "repnz") || word_is(p, wn, "lock") || word_is(p, wn, "data16") || word_is(p, wn, "addr32")) {
        char* rest = q; while (is_space(*rest)) rest++;
        char tr[LINE_CAP];
        char full[LINE_CAP]; struct SdcBuf t = {0};
        if (word_is(p, wn, "data16")) sdc_buf_str(&t, "o16 "); else if (word_is(p, wn, "addr32")) sdc_buf_str(&t, "a32 ");
        else { sdc_buf_put(&t, p, wn); sdc_buf_byte(&t, ' '); }
        if (*rest) {
            if (att_instruction(a, rest, tr, sizeof(tr))) { error(a, "cannot parse AT&T instruction", rest); sdc_buf_free(&t); return; }
            sdc_buf_str(&t, tr);
        }
        const char* ts = sdc_buf_cstr(&t); copy_name(full, ts, sdc_strlen(ts), sizeof(full)); sdc_buf_free(&t);
        a->att = 0; a->att_ctx = 1; statement(a, full); a->att = 1; a->att_ctx = 0;
        return;
    }
    char tr[LINE_CAP];
    if (att_instruction(a, p, tr, sizeof(tr))) { error(a, "cannot parse AT&T instruction", p); return; }
    a->att = 0; a->att_ctx = 1; statement(a, tr); a->att = 1; a->att_ctx = 0;
}

static void arm_statement(struct Asm* a, char* s);
static void statement(struct Asm* a, char* s) {
    if (a->arm) { arm_statement(a, s); return; }
    if (a->att) { att_statement(a, s); return; }
    char* p = s; trim(&p); s = p;
    if (!*s) return;
    /* label: */
    while (is_ident(*p)) p++;
    if (p > s && *p == ':' && p[1] != ':' && !(p - s == 2 && seg_of(s, 2) >= 0 && p[1] == '[')) {
        define_label(a, s, (sdc_size)(p - s));
        s = p + 1; trim(&s);
        if (!*s) return;
        p = s; while (is_ident(*p)) p++;
    }
    char word[32]; sdc_size wn = (sdc_size)(p - s);
    if (!wn) { error(a, "syntax error", s); return; }
    /* "name db ..." / "name equ ..." without a colon */
    char* after = p; while (is_space(*after)) after++;
    char second[16]; sdc_size sn = 0;
    while (is_ident(after[sn]) && sn < sizeof(second) - 1) { second[sn] = (char)lower(after[sn]); sn++; }
    second[sn] = 0;
    copy_name(word, s, wn, sizeof(word));
    for (char* w = word; *w; w++) *w = (char)lower(*w);
    if (sn && !is_ident(after[sn]) && is_directive_word(second) && !is_directive_word(word)) {
        char* rest = after + sn; while (is_space(*rest)) rest++;
        if (sdc_streq(second, "equ")) {
            char name[NAME_MAX_LEN]; full_name(a, s, wn, name);
            int ok; struct Val v = eval(a, rest, &ok);
            if (!ok) return;
            define_const(a, name, v);
            return;
        }
        define_label(a, s, wn);
        s = after; p = after + sn;
        copy_name(word, s, sn, sizeof(word));
        for (char* w = word; *w; w++) *w = (char)lower(*w);
    }
    char* rest = p; trim(&rest);
    if (word[0] == '.' && gas_directive(a, word, rest)) return;
    if (sdc_streq(word, "bits")) {
        int ok; struct Val v = eval(a, rest, &ok);
        if (ok && (v.v == 16 || v.v == 32 || v.v == 64)) a->bits = (int)v.v; else error(a, "bits 16, 32 or 64", rest);
        return;
    }
    if (sdc_streq(word, "use16")) { a->bits = 16; return; }
    if (sdc_streq(word, "use32")) { a->bits = 32; return; }
    if (sdc_streq(word, "use64")) { a->bits = 64; return; }
    if (sdc_streq(word, "default")) { a->default_rel = sdc_strieq(rest, "rel"); return; }
    if (sdc_streq(word, "cpu") || sdc_streq(word, "warning") || sdc_streq(word, "map")) return;
    if (sdc_streq(word, "org")) {
        if (a->opt.format != SDC_FMT_BIN) { error(a, "org is only valid in flat binaries (-f bin)", 0); return; }
        int ok; struct Val v = eval(a, rest, &ok);
        if (ok) { if (v.v != a->org) a->changed = 1; a->org = v.v; }
        return;
    }
    if (sdc_streq(word, "section") || sdc_streq(word, "segment")) { section_directive(a, rest, 0); return; }
    if (sdc_streq(word, "global") || sdc_streq(word, "export")) { symbols_directive(a, rest, 1); return; }
    if (sdc_streq(word, "weak")) { symbols_directive(a, rest, 2); return; }
    if (sdc_streq(word, "extern")) {
        if (a->opt.format == SDC_FMT_SDOS) { error(a, "extern symbols need an ELF object (-f elf64); SDOS apps call the KernelApi", rest); return; }
        symbols_directive(a, rest, 0); return;
    }
    if (sdc_streq(word, "align") || sdc_streq(word, "alignb")) {
        char* items[2]; int n = split_operands(rest, items, 2);
        if (!n) { error(a, "alignment expected", 0); return; }
        int ok; struct Val v = eval(a, items[0], &ok);
        if (!ok) return;
        if (n > 1 && word[5] != 'b') {          /* align n, <statement> */
            struct Section* sec = &a->secs[a->cur];
            if (v.v > 0 && !(v.v & (v.v - 1)) && (sdc_size)v.v > sec->align) sec->align = (sdc_size)v.v;
            char body[256]; int guard = 0;
            while (v.v > 0 && a->secs[a->cur].size % (sdc_size)v.v && guard++ < 65536) {
                copy_name(body, items[1], sdc_strlen(items[1]), sizeof(body)); statement(a, body);
            }
            return;
        }
        align_to(a, (sdc_size)v.v, 0, word[5] != 'b' && !a->secs[a->cur].nobits);
        return;
    }
    if (sdc_streq(word, "times")) {
        /* times <count> <statement>: the count ends at the first space that is
           followed by a word and preceded by an operand (not an operator). */
        char* q = rest; int depth = 0; char* stmt = 0;
        for (; *q; q++) {
            if (*q == '(') depth++;
            else if (*q == ')') depth--;
            else if (depth == 0 && is_space(*q) && q > rest) {
                char prev = q[-1];
                char* r = q; while (is_space(*r)) r++;
                if (is_ident_start(*r) && (is_ident(prev) || prev == ')' || prev == '$')) { *q = 0; stmt = r; break; }
            }
        }
        if (!stmt) { error(a, "times needs a count and a statement", rest); return; }
        int ok; struct Val v = eval(a, rest, &ok);
        if (!ok) return;
        if (!plain(&v) && !v.unknown) { error(a, "times count must be a number", rest); return; }
        char* body = stmt; trim(&body);
        if (v.v < 0) { if (!v.unknown) error(a, "negative times count", rest); return; }
        sdc_size n = sdc_strlen(body);
        char* copy = sdc_alloc(n + 1);
        if (!copy) return;
        /* fast path: "times N db 0" */
        if (sdc_strieq(body, "db 0") || sdc_strieq(body, "db 0x00")) { reserve(a, (sdc_size)v.v); sdc_free(copy); return; }
        for (sdc_i64 i = 0; i < v.v && i < 16 * 1024 * 1024; i++) { sdc_copy(copy, body, n + 1); statement(a, copy); }
        sdc_free(copy);
        return;
    }
    if (sdc_streq(word, "db") || sdc_streq(word, "dw") || sdc_streq(word, "dd") || sdc_streq(word, "dq")) {
        data(a, word[1] == 'b' ? 1 : word[1] == 'w' ? 2 : word[1] == 'd' ? 4 : 8, rest, 0);
        return;
    }
    if (sdc_strneq(word, "res", 3) && word[4] == 0 && (word[3] == 'b' || word[3] == 'w' || word[3] == 'd' || word[3] == 'q' || word[3] == 't' || word[3] == 'o')) {
        int unit = word[3] == 'b' ? 1 : word[3] == 'w' ? 2 : word[3] == 'd' ? 4 : word[3] == 'q' ? 8 : word[3] == 't' ? 10 : 16;
        int ok; struct Val v = eval(a, rest, &ok);
        if (!ok || v.v < 0) return;
        reserve(a, (sdc_size)v.v * (sdc_size)unit);
        return;
    }
    if (sdc_streq(word, "incbin")) { incbin(a, rest); return; }
    /* prefixes */
    sdc_u8 pre[8]; int npre = 0;
    for (;;) {
        int b = -1;
        if (sdc_streq(word, "rep") || sdc_streq(word, "repe") || sdc_streq(word, "repz")) b = 0xf3;
        else if (sdc_streq(word, "repne") || sdc_streq(word, "repnz")) b = 0xf2;
        else if (sdc_streq(word, "lock")) b = 0xf0;
        else if (sdc_streq(word, "o16")) b = a->bits == 16 ? -2 : 0x66;
        else if (sdc_streq(word, "o32")) b = a->bits == 16 ? 0x66 : -2;
        else if (sdc_streq(word, "o64")) b = 0x48;
        else if (sdc_streq(word, "a16")) b = a->bits == 16 ? -2 : 0x67;
        else if (sdc_streq(word, "a32")) b = a->bits == 32 ? -2 : 0x67;
        else if (seg_of(word, sdc_strlen(word)) >= 0 && *rest) b = seg_prefix[seg_of(word, 2)];
        if (b == -1) break;
        if (b >= 0 && npre < 8) pre[npre++] = (sdc_u8)b;
        if (!*rest) { struct Enc e; enc_init(&e); for (int i = 0; i < npre; i++) put(&e, pre[i]); finish(a, &e); return; }
        p = rest; s = rest; while (is_ident(*p)) p++;
        wn = (sdc_size)(p - s);
        if (!wn || wn >= sizeof(word)) { error(a, "instruction expected after prefix", rest); return; }
        copy_name(word, s, wn, sizeof(word));
        for (char* w = word; *w; w++) *w = (char)lower(*w);
        rest = p; trim(&rest);
    }
    char* texts[4];
    int count = *rest ? split_operands(rest, texts, 4) : 0;
    struct Op ops[4];
    for (int i = 0; i < count; i++) if (!parse_operand(a, texts[i], &ops[i])) return;
    if (!instruction(a, word, ops, count, pre, npre)) error(a, "unknown instruction", word);
}

/* ---- preprocessor ------------------------------------------------------ */
struct Lines { const char* text; sdc_size size, pos; int line; };
static int read_line(struct Lines* L, char* buf, sdc_size cap) {
    if (L->pos >= L->size) return 0;
    sdc_size n = 0; int overflow = 0;
    for (;;) {
        while (L->pos < L->size && L->text[L->pos] != '\n') {
            char c = L->text[L->pos++];
            if (c == '\r') continue;
            if (n < cap - 1) buf[n++] = c; else overflow = 1;
        }
        L->pos++; L->line++;
        sdc_size m = n; while (m && is_space(buf[m - 1])) m--;
        if (m && buf[m - 1] == '\\' && L->pos < L->size) { n = m - 1; continue; }
        break;
    }
    buf[n] = 0;
    return overflow ? -1 : 1;
}
static void strip_comment(struct Asm* a, char* s) {
    char quote = 0;
    for (char* p = s; *p; p++) {
        if (quote) { if (*p == '\\' && quote == '`' && p[1]) { p++; continue; } if (*p == quote) quote = 0; continue; }
        if (*p == '\'' || *p == '"' || *p == '`') { if (!(a->att && *p == '\'')) quote = *p; }
        else if (!a->att && *p == ';') { *p = 0; return; }
        else if (a->att && (*p == '#' || (*p == '/' && p[1] == '/'))) { *p = 0; return; }
        else if (a->att && *p == '/' && p[1] == '*') {
            char* e = p + 2; while (*e && !(e[0] == '*' && e[1] == '/')) e++;
            if (*e) { e += 2; sdc_size l = sdc_strlen(e); sdc_copy(p, e, l + 1); p--; } else { *p = 0; return; }
        }
    }
}
static int skipping(struct Asm* a) { return a->nconds && !a->conds[a->nconds - 1].active; }
static struct Define* find_define(struct Asm* a, const char* name, sdc_size n) {
    for (int i = a->ndefs - 1; i >= 0; i--) {
        struct Define* d = &a->defs[i];
        if (sdc_strlen(d->name) != n) continue;
        if (d->nocase ? word_is(name, n, d->name) || (sdc_strneq(d->name, name, n)) : sdc_strneq(d->name, name, n)) return d;
    }
    return 0;
}
static void set_define(struct Asm* a, const char* name, sdc_size n, const char* value, int nparams, char params[][32], int nocase) {
    struct Define* d = find_define(a, name, n);
    if (!d) {
        if (sdc_grow((void**)&a->defs, &a->capdefs, a->ndefs + 1, sizeof(struct Define))) return;
        d = &a->defs[a->ndefs++];
        sdc_fill(d, 0, sizeof(*d));
        copy_name(d->name, name, n, sizeof(d->name));
    }
    if (d->value) sdc_free(d->value);
    d->value = dup_text(value, sdc_strlen(value));
    d->nparams = nparams; d->nocase = nocase;
    if (nocase) for (char* c = d->name; *c; c++) *c = (char)lower(*c);
    for (int i = 0; i < nparams && i < 8; i++) copy_name(d->params[i], params[i], sdc_strlen(params[i]), 32);
}
static void undefine(struct Asm* a, const char* name, sdc_size n) {
    struct Define* d = find_define(a, name, n);
    if (!d) return;
    if (d->value) sdc_free(d->value);
    *d = a->defs[--a->ndefs];
}
static struct Macro* find_macro(struct Asm* a, const char* name, sdc_size n, int nargs) {
    struct Macro* any = 0;
    for (int i = 0; i < a->nmacros; i++) {
        struct Macro* m = &a->macros[i];
        if (sdc_strlen(m->name) != n) continue;
        if (!(m->nocase ? word_is(name, n, m->name) : sdc_strneq(m->name, name, n))) continue;
        any = m;
        if (nargs < 0) return m;
        if (nargs >= m->min && (m->max < 0 || nargs <= m->max || m->greedy)) return m;
    }
    return nargs < 0 ? any : 0;
}
/* Substitutes identifiers named in params with args (function-like defines). */
static void subst_params(const char* body, int np, char params[][32], char** args, struct SdcBuf* out) {
    for (const char* p = body; *p;) {
        if (is_ident_start(*p)) {
            const char* s = p; while (is_ident(*p)) p++;
            sdc_size n = (sdc_size)(p - s); int done = 0;
            for (int i = 0; i < np; i++) if (sdc_strlen(params[i]) == n && sdc_strneq(params[i], s, n)) { sdc_buf_str(out, args[i]); done = 1; break; }
            if (!done) sdc_buf_put(out, s, n);
        } else sdc_buf_byte(out, *p++);
    }
}
/* One round of single-line macro expansion. Returns replacements made. */
static int expand_once(struct Asm* a, const char* in, struct SdcBuf* out) {
    int count = 0; char quote = 0;
    for (const char* p = in; *p;) {
        if (quote) { if (*p == '\\' && quote == '`' && p[1]) { sdc_buf_byte(out, *p++); } if (*p == quote) quote = 0; sdc_buf_byte(out, *p++); continue; }
        if ((*p == '\'' && !a->att) || *p == '"' || *p == '`') { quote = *p; sdc_buf_byte(out, *p++); continue; }
        if (p[0] == '%' && sdc_strneq(p + 1, "str(", 4)) {
            const char* s = p + 5; int depth = 1; const char* e = s;
            while (*e && depth) { if (*e == '(') depth++; else if (*e == ')') depth--; if (depth) e++; }
            char tmp[512]; sdc_size n = (sdc_size)(e - s); if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
            sdc_copy(tmp, s, n); tmp[n] = 0; char* t = tmp; trim(&t);
            sdc_size tl = sdc_strlen(t);
            if (tl >= 2 && (t[0] == '\'' || t[0] == '"') && t[tl - 1] == t[0]) sdc_buf_str(out, t);
            else { char q = '\''; for (char* c = t; *c; c++) if (*c == '\'') q = '"'; sdc_buf_byte(out, q); sdc_buf_str(out, t); sdc_buf_byte(out, q); }
            p = *e ? e + 1 : e; count++; continue;
        }
        if (is_digit(*p)) { while (is_ident(*p)) sdc_buf_byte(out, *p++); continue; }
        if (is_ident_start(*p)) {
            const char* s = p; while (is_ident(*p)) p++;
            sdc_size n = (sdc_size)(p - s);
            int after_percent = s > in && s[-1] == '%' && !(s - 1 > in && s[-2] == '%');
            struct Define* d = after_percent ? 0 : find_define(a, s, n);
            if (d && d->nparams) {
                const char* q = p; while (is_space(*q)) q++;
                if (*q != '(') { sdc_buf_put(out, s, n); continue; }
                q++;
                char argbuf[1024]; sdc_size an = 0; int depth = 1; char* args[8]; int na = 0; char aq = 0;
                args[na++] = argbuf;
                while (*q && depth) {
                    char c = *q++;
                    if (aq) { if (c == aq) aq = 0; }
                    else if (c == '\'' || c == '"') aq = c;
                    else if (c == '(') depth++;
                    else if (c == ')') { if (--depth == 0) break; }
                    else if (c == ',' && depth == 1) { if (an < sizeof(argbuf)) argbuf[an++] = 0; if (na < 8) args[na++] = argbuf + an; continue; }
                    if (an < sizeof(argbuf) - 1) argbuf[an++] = c;
                }
                argbuf[an < sizeof(argbuf) ? an : sizeof(argbuf) - 1] = 0;
                for (int i = 0; i < na; i++) trim(&args[i]);
                while (na < d->nparams) args[na++] = (char*)"";
                subst_params(d->value, d->nparams, d->params, args, out);
                p = q; count++; continue;
            }
            if (d) { sdc_buf_str(out, d->value); count++; continue; }
            sdc_buf_put(out, s, n);
            continue;
        }
        sdc_buf_byte(out, *p++);
    }
    return count;
}
static int expand_line(struct Asm* a, const char* in, char* out, sdc_size cap) {
    struct SdcBuf cur = {0}, next = {0};
    sdc_buf_str(&cur, in);
    for (int round = 0; round < 32; round++) {
        next.len = 0;
        int n = expand_once(a, sdc_buf_cstr(&cur), &next);
        struct SdcBuf t = cur; cur = next; next = t;
        if (!n) break;
    }
    /* %+ pastes the tokens around it */
    const char* s = sdc_buf_cstr(&cur);
    sdc_size o = 0; int ok = 1;
    for (sdc_size i = 0; s[i]; i++) {
        if (s[i] == '%' && s[i + 1] == '+') {
            while (o && is_space(out[o - 1])) o--;
            i += 2; while (is_space(s[i])) i++;
            i--; continue;
        }
        if (o + 1 >= cap) { ok = 0; break; }
        out[o++] = s[i];
    }
    out[o] = 0;
    sdc_buf_free(&cur); sdc_buf_free(&next);
    return ok ? 0 : -1;
}
/* Collects lines up to the matching end directive (nesting aware). */
static char* collect_body(struct Asm* a, struct Lines* L, const char* const* open, const char* const* close) {
    struct SdcBuf body = {0};
    char* buf = sdc_alloc(LINE_CAP);
    if (!buf) return 0;
    int depth = 1, rc;
    while ((rc = read_line(L, buf, LINE_CAP))) {
        char probe[64]; sdc_size k = 0; const char* p = buf;
        while (is_space(*p)) p++;
        if (*p == '%' || *p == '.') {
            while (k < sizeof(probe) - 1 && (is_ident(p[k + 1]) ) ) { probe[k] = (char)lower(p[k + 1]); k++; }
            probe[k] = 0;
            char kind = *p;
            if (kind == '%' || (kind == '.' && open[0][0] == '.')) {
                const char* word = probe;
                for (const char* const* o = open; *o; o++) if (sdc_streq(word, *o + 1) && (*o)[0] == kind) depth++;
                for (const char* const* c = close; *c; c++) if (sdc_streq(word, *c + 1) && (*c)[0] == kind) depth--;
            }
        }
        if (!depth) break;
        sdc_buf_str(&body, buf); sdc_buf_byte(&body, '\n');
    }
    sdc_free(buf);
    if (depth) error(a, "missing end of block", open[0]);
    char* r = dup_text(sdc_buf_cstr(&body), body.len);
    sdc_buf_free(&body);
    return r;
}
static int split_args(char* s, char** out, int max) {
    int n = 0, depth = 0; char quote = 0; char* start = s;
    if (!*s) return 0;
    for (char* p = s;; p++) {
        if (quote) { if (*p == quote) quote = 0; else if (!*p) break; continue; }
        if (*p == '\'' || *p == '"' || *p == '`') { quote = *p; continue; }
        if (*p == '{' || *p == '(' || *p == '[') depth++;
        if (*p == '}' || *p == ')' || *p == ']') depth--;
        if (!*p || (*p == ',' && depth == 0)) {
            int end = !*p; *p = 0;
            char* t = start; trim(&t);
            sdc_size l = sdc_strlen(t);
            if (l >= 2 && t[0] == '{' && t[l - 1] == '}') { t[l - 1] = 0; t++; trim(&t); }
            if (n < max) out[n++] = t;
            if (end) break;
            start = p + 1;
        }
    }
    return n;
}
static void expand_macro(struct Asm* a, struct Macro* m, char** args, int nargs, const char* file, int line) {
    if (a->depth >= 64) { error(a, "macros nested too deeply", m->name); return; }
    int id = ++a->unique;
    struct SdcBuf text = {0};
    char quote = 0;
    for (const char* p = m->body; *p;) {
        if (quote) { if (*p == quote) quote = 0; sdc_buf_byte(&text, *p++); continue; }
        if (*p == '%' && p[1] == '%' && is_ident_start(p[2])) { sdc_buf_fmt(&text, "..@%d.", id); p += 2; continue; }
        if (*p == '%' && is_digit(p[1])) {
            int k = 0; p++; while (is_digit(*p)) k = k * 10 + *p++ - '0';
            if (k == 0) sdc_buf_num(&text, nargs); else if (k <= nargs) sdc_buf_str(&text, args[k - 1]);
            continue;
        }
        if (*p == '%' && p[1] == '{' && is_digit(p[2])) {
            int k = 0; p += 2; while (is_digit(*p)) k = k * 10 + *p++ - '0';
            if (*p == '}') p++;
            if (k == 0) sdc_buf_num(&text, nargs); else if (k <= nargs) sdc_buf_str(&text, args[k - 1]);
            continue;
        }
        if (*p == '\'' || *p == '"' || *p == '`') quote = *p;
        sdc_buf_byte(&text, *p++);
    }
    a->depth++;
    pp_text(a, sdc_buf_cstr(&text), text.len, file, line, 1);
    a->depth--;
    sdc_buf_free(&text);
}
static int eval_cond(struct Asm* a, const char* w, char* rest) {
    int neg = 0;
    if (sdc_strneq(w, "if", 2)) w += 2; else if (sdc_strneq(w, "elif", 4)) w += 4;
    if (w[0] == 'n' && w[1] && !sdc_streq(w, "num")) { neg = 1; w++; }
    int r = 0;
    if (!*w) {
        char ex[LINE_CAP];
        if (expand_line(a, rest, ex, sizeof(ex))) { error(a, "line too long", 0); return 0; }
        int ok; struct Val v = eval(a, ex, &ok);
        r = ok && v.v != 0;
    } else if (sdc_streq(w, "def")) {
        char* p = rest; while (is_ident(*p)) p++;
        r = find_define(a, rest, (sdc_size)(p - rest)) != 0;
    } else if (sdc_streq(w, "macro")) {
        char* p = rest; while (is_ident(*p)) p++;
        r = find_macro(a, rest, (sdc_size)(p - rest), -1) != 0;
    } else if (sdc_streq(w, "idn") || sdc_streq(w, "idni")) {
        char ex[LINE_CAP];
        if (expand_line(a, rest, ex, sizeof(ex))) return 0;
        char* parts[2]; int n = split_args(ex, parts, 2);
        if (n == 2) {
            char* l = parts[0]; char* rr = parts[1]; trim(&l); trim(&rr);
            r = w[3] ? sdc_strieq(l, rr) : sdc_streq(l, rr);
        }
    } else if (sdc_streq(w, "empty")) {
        char* t = rest; trim(&t); r = !*t;
    } else if (sdc_streq(w, "num")) {
        char* t = rest; trim(&t); r = is_digit(*t);
    } else if (sdc_streq(w, "id")) {
        char* t = rest; trim(&t); r = is_ident_start(*t);
    } else if (sdc_streq(w, "str")) {
        char* t = rest; trim(&t); r = *t == '\'' || *t == '"' || *t == '`';
    } else { error(a, "unsupported %if form", w); return 0; }
    return neg ? !r : r;
}
static int is_if(const char* w) { return w[0] == 'i' && w[1] == 'f'; }
static int is_elif(const char* w) { return sdc_strneq(w, "elif", 4); }
static void directive(struct Asm* a, struct Lines* L, char* p, const char* file) {
    char w[32]; sdc_size wn = 0; p++;
    while (is_ident(p[wn]) && wn < sizeof(w) - 1) { w[wn] = (char)lower(p[wn]); wn++; }
    w[wn] = 0;
    char* rest = p + wn; trim(&rest);
    if (is_if(w)) {
        if (a->nconds >= MAX_COND) { error(a, "%if nested too deeply", 0); return; }
        int parent = !skipping(a);
        int c = parent ? eval_cond(a, w, rest) : 0;
        struct Cond* k = &a->conds[a->nconds++];
        k->parent = (char)parent; k->active = (char)(parent && c); k->taken = (char)c;
        return;
    }
    if (is_elif(w)) {
        if (!a->nconds) { error(a, "%elif without %if", 0); return; }
        struct Cond* k = &a->conds[a->nconds - 1];
        if (!k->parent || k->taken) k->active = 0;
        else { int c = eval_cond(a, w, rest); k->active = (char)c; k->taken = (char)c; }
        return;
    }
    if (sdc_streq(w, "else")) {
        if (!a->nconds) { error(a, "%else without %if", 0); return; }
        struct Cond* k = &a->conds[a->nconds - 1];
        k->active = (char)(k->parent && !k->taken); k->taken = 1;
        return;
    }
    if (sdc_streq(w, "endif")) {
        if (!a->nconds) { error(a, "%endif without %if", 0); return; }
        a->nconds--;
        return;
    }
    if (skipping(a)) {
        /* skipped blocks still have to skip whole macro/rep bodies */
        if (sdc_streq(w, "macro") || sdc_streq(w, "imacro")) {
            static const char* const open[] = {"%macro", "%imacro", 0}; static const char* const close[] = {"%endmacro", "%endm", 0};
            char* b = collect_body(a, L, open, close); if (b) sdc_free(b);
        }
        return;
    }
    if (sdc_streq(w, "define") || sdc_streq(w, "xdefine") || sdc_streq(w, "idefine") || sdc_streq(w, "xidefine")) {
        char* n = rest; char* q = n; while (is_ident(*q)) q++;
        sdc_size nn = (sdc_size)(q - n);
        if (!nn) { error(a, "%define needs a name", 0); return; }
        char params[8][32]; int np = 0;
        if (*q == '(') {
            q++;
            while (*q && *q != ')') {
                while (is_space(*q) || *q == ',') q++;
                char* ps = q; while (is_ident(*q)) q++;
                if (q > ps && np < 8) { copy_name(params[np], ps, (sdc_size)(q - ps), 32); np++; }
                while (is_space(*q)) q++;
                if (*q != ',' && *q != ')') { error(a, "bad %define parameters", n); return; }
            }
            if (*q == ')') q++;
        }
        char* v = q; trim(&v);
        char name[NAME_MAX_LEN]; copy_name(name, n, nn, sizeof(name));
        if (w[0] == 'x') {
            char ex[LINE_CAP];
            if (expand_line(a, v, ex, sizeof(ex))) { error(a, "line too long", 0); return; }
            set_define(a, name, nn, ex, np, params, w[1] == 'i');
        } else set_define(a, name, nn, v, np, params, w[0] == 'i');
        return;
    }
    if (sdc_streq(w, "undef")) { char* q = rest; while (is_ident(*q)) q++; undefine(a, rest, (sdc_size)(q - rest)); return; }
    if (sdc_streq(w, "assign") || sdc_streq(w, "iassign")) {
        char* n = rest; char* q = n; while (is_ident(*q)) q++;
        sdc_size nn = (sdc_size)(q - n);
        if (!nn) { error(a, "%assign needs a name", 0); return; }
        char ex[LINE_CAP];
        if (expand_line(a, q, ex, sizeof(ex))) { error(a, "line too long", 0); return; }
        int ok; struct Val v = eval(a, ex, &ok);
        if (!ok) return;
        if (!plain(&v) && !v.unknown) { error(a, "%assign needs a number", ex); return; }
        struct SdcBuf t = {0}; sdc_buf_num(&t, v.v);
        set_define(a, n, nn, sdc_buf_cstr(&t), 0, 0, w[0] == 'i');
        sdc_buf_free(&t);
        return;
    }
    if (sdc_streq(w, "macro") || sdc_streq(w, "imacro")) {
        static const char* const open[] = {"%macro", "%imacro", 0}; static const char* const close[] = {"%endmacro", "%endm", 0};
        char* n = rest; char* q = n; while (is_ident(*q)) q++;
        sdc_size nn = (sdc_size)(q - n);
        int min = 0, max = 0, greedy = 0;
        while (is_space(*q)) q++;
        if (is_digit(*q)) { while (is_digit(*q)) min = min * 10 + *q++ - '0'; max = min; }
        if (*q == '-') { q++; if (*q == '*') { max = -1; q++; } else { max = 0; while (is_digit(*q)) max = max * 10 + *q++ - '0'; } }
        if (*q == '+') { greedy = 1; q++; }
        char* body = collect_body(a, L, open, close);
        if (!nn) { error(a, "%macro needs a name", 0); if (body) sdc_free(body); return; }
        if (!body) return;
        if (sdc_grow((void**)&a->macros, &a->capmacros, a->nmacros + 1, sizeof(struct Macro))) { sdc_free(body); return; }
        struct Macro* m = &a->macros[a->nmacros++];
        sdc_fill(m, 0, sizeof(*m));
        copy_name(m->name, n, nn, sizeof(m->name));
        m->min = min; m->max = max; m->greedy = greedy; m->nocase = w[0] == 'i'; m->body = body;
        return;
    }
    if (sdc_streq(w, "rep")) {
        static const char* const open[] = {"%rep", 0}; static const char* const close[] = {"%endrep", 0};
        char ex[LINE_CAP];
        if (expand_line(a, rest, ex, sizeof(ex))) { error(a, "line too long", 0); return; }
        int ok; struct Val v = eval(a, ex, &ok);
        int line = L->line;
        char* body = collect_body(a, L, open, close);
        if (!body || !ok) { if (body) sdc_free(body); return; }
        sdc_size n = sdc_strlen(body);
        for (sdc_i64 i = 0; i < v.v && i < 1000000; i++) {
            a->depth++;
            pp_text(a, body, n, file, line, 0);
            a->depth--;
            if (a->exitrep) { a->exitrep = 0; break; }
        }
        sdc_free(body);
        return;
    }
    if (sdc_streq(w, "exitrep")) { a->exitrep = 1; return; }
    if (sdc_streq(w, "include")) {
        char* v = rest; sdc_size n = sdc_strlen(v);
        if (n >= 2 && (v[0] == '"' || v[0] == '<' || v[0] == '\'')) { v[n - 1] = 0; v++; }
        include_file(a, v);
        return;
    }
    if (sdc_streq(w, "error") || sdc_streq(w, "fatal")) { error(a, "%error:", rest); return; }
    if (sdc_streq(w, "warning") || sdc_streq(w, "pragma") || sdc_streq(w, "line") || sdc_streq(w, "use") || sdc_streq(w, "ident")) return;
    if (sdc_streq(w, "endmacro") || sdc_streq(w, "endm") || sdc_streq(w, "endrep")) { error(a, "unmatched", w); return; }
    error(a, "unsupported preprocessor directive", w);
}
#include "sdc_arm.h"
static void pp_line(struct Asm* a, struct Lines* L, char* s, const char* file) {
    if (a->arm) { arm_line(a, L, s, file); return; }
    strip_comment(a, s);
    char* p = s; while (is_space(*p)) p++;
    if (p[0] == '%' && is_alpha(p[1])) { directive(a, L, p, file); return; }
    if (skipping(a)) return;
    if (!*p) return;
    /* GNU .rept n ... .endr, .include */
    if (p[0] == '.') {
        char* q = p + 1; while (is_ident(*q)) q++;
        sdc_size wn = (sdc_size)(q - p);
        if (word_is(p, wn, ".rept")) {
            static const char* const open[] = {".rept", 0}; static const char* const close[] = {".endr", 0};
            int ok; struct Val v = eval(a, q, &ok);
            int line = L->line;
            char* body = collect_body(a, L, open, close);
            if (body && ok) for (sdc_i64 i = 0; i < v.v && i < 1000000; i++) pp_text(a, body, sdc_strlen(body), file, line, 0);
            if (body) sdc_free(body);
            return;
        }
        if (word_is(p, wn, ".include")) {
            char* v = q; trim(&v); sdc_size n = sdc_strlen(v);
            if (n >= 2 && v[0] == '"') { v[n - 1] = 0; v++; }
            include_file(a, v);
            return;
        }
    }
    char* ex = sdc_alloc(LINE_CAP);
    if (!ex) return;
    if (expand_line(a, p, ex, LINE_CAP)) { error(a, "line too long after macro expansion", 0); sdc_free(ex); return; }
    /* multi-line macro call (optionally after "label:") */
    {
        char* q = ex; while (is_space(*q)) q++;
        char* label = 0; sdc_size ln = 0;
        char* r = q; while (is_ident(*r)) r++;
        if (r > q && *r == ':' && r[1] != ':') { label = q; ln = (sdc_size)(r - q); q = r + 1; while (is_space(*q)) q++; r = q; while (is_ident(*r)) r++; }
        sdc_size wn = (sdc_size)(r - q);
        if (wn && a->nmacros && find_macro(a, q, wn, -1)) {
            char* argtext = r; trim(&argtext);
            char* args[MAX_ARGS]; char copy[LINE_CAP];
            copy_name(copy, argtext, sdc_strlen(argtext), sizeof(copy));
            int nargs = split_args(copy, args, MAX_ARGS);
            struct Macro* m = find_macro(a, q, wn, nargs);
            if (m) {
                if (m->greedy && m->max >= 0 && nargs > m->max) {
                    /* join the extra arguments into the last parameter */
                    char* last = args[m->max - 1];
                    sdc_size at = sdc_strlen(last);
                    for (int i = m->max; i < nargs; i++) { last[at++] = ','; sdc_size l = sdc_strlen(args[i]); sdc_copy(last + at, args[i], l + 1); at += l; }
                    nargs = m->max;
                }
                if (label) { char lab[NAME_MAX_LEN + 2]; copy_name(lab, label, ln, NAME_MAX_LEN); lab[sdc_strlen(lab) + 1] = 0; lab[sdc_strlen(lab)] = ':'; statement(a, lab); }
                expand_macro(a, m, args, nargs, file, a->line);
                sdc_free(ex);
                return;
            }
        }
    }
    if (a->att) {
        /* ';' separates statements */
        char* start = ex; char quote = 0;
        for (char* c = ex;; c++) {
            if (quote) { if (*c == quote) quote = 0; else if (!*c) { statement(a, start); break; } continue; }
            if (*c == '"') { quote = *c; continue; }
            if (*c == ';' || !*c) { int end = !*c; *c = 0; statement(a, start); if (end) break; start = c + 1; }
        }
    } else {
        char* t = ex; while (is_space(*t)) t++;
        if (*t == '[') {                                     /* [bits 64], [section .text] */
            sdc_size n = sdc_strlen(t);
            while (n && is_space(t[n - 1])) n--;
            if (n && t[n - 1] == ']') {
                char* w = t + 1; while (is_space(*w)) w++;
                char* e = w; while (is_ident(*e)) e++;
                sdc_size wl = (sdc_size)(e - w);
                if (word_is(w, wl, "bits") || word_is(w, wl, "section") || word_is(w, wl, "segment") || word_is(w, wl, "org") ||
                    word_is(w, wl, "global") || word_is(w, wl, "extern") || word_is(w, wl, "default") || word_is(w, wl, "cpu") ||
                    word_is(w, wl, "warning") || word_is(w, wl, "map") || word_is(w, wl, "absolute")) {
                    t[n - 1] = 0; t++;
                }
            }
        }
        statement(a, t);
    }
    sdc_free(ex);
}
static void pp_text(struct Asm* a, const char* text, sdc_size size, const char* file, int line0, int fixed_line) {
    struct Lines L = {text, size, 0, line0};
    char* buf = sdc_alloc(LINE_CAP);
    if (!buf) return;
    int rc;
    while ((rc = read_line(&L, buf, LINE_CAP))) {
        a->file = file; a->line = fixed_line ? line0 : L.line;
        if (rc < 0) { error(a, "line too long", 0); continue; }
        pp_line(a, &L, buf, file);
        if (a->exitrep) break;
    }
    sdc_free(buf);
}

/* ---- output ------------------------------------------------------------ */
static void w8(struct SdcBuf* b, sdc_u64 v) { sdc_buf_byte(b, (int)(v & 255)); }
static void w16(struct SdcBuf* b, sdc_u64 v) { w8(b, v); w8(b, v >> 8); }
static void w32(struct SdcBuf* b, sdc_u64 v) { w16(b, v & 0xffff); w16(b, (v >> 16) & 0xffff); }
static void w64(struct SdcBuf* b, sdc_u64 v) { w32(b, v & 0xffffffffULL); w32(b, v >> 32); }
static void pad(struct SdcBuf* b, sdc_size align) { while (b->len % align) sdc_buf_byte(b, 0); }
static int strtab_add(struct SdcBuf* t, const char* s) { int at = (int)t->len; sdc_buf_str(t, s); sdc_buf_byte(t, 0); return at; }
static void shdr(struct SdcBuf* b, int is64, sdc_u64 name, sdc_u64 type, sdc_u64 flags, sdc_u64 offset, sdc_u64 size,
                 sdc_u64 link, sdc_u64 info, sdc_u64 align, sdc_u64 entsize) {
    w32(b, name); w32(b, type);
    if (is64) { w64(b, flags); w64(b, 0); w64(b, offset); w64(b, size); w32(b, link); w32(b, info); w64(b, align); w64(b, entsize); }
    else { w32(b, flags); w32(b, 0); w32(b, offset); w32(b, size); w32(b, link); w32(b, info); w32(b, align); w32(b, entsize); }
}
static void sym_entry(struct SdcBuf* b, int is64, sdc_u64 name, int info, int shndx, sdc_u64 value) {
    if (is64) { w32(b, name); w8(b, (sdc_u64)info); w8(b, 0); w16(b, (sdc_u64)shndx); w64(b, value); w64(b, 0); }
    else { w32(b, name); w32(b, value); w32(b, 0); w8(b, (sdc_u64)info); w8(b, 0); w16(b, (sdc_u64)shndx); }
}
static int emitted_local(struct Asm* a, struct Sym* s) {
    if (a->arm && (sdc_strneq(s->name, ".L", 2) || (sdc_strneq(s->name, "__", 2) && (s->name[2] == 'L' || s->name[2] == 'P') && is_digit(s->name[3])))) return 0;
    return s->defined && !s->global && !s->is_const && !sdc_strneq(s->name, "..@", 3) && !sdc_strneq(s->name, ".Lsdc", 5);
}
/* ELF32/ELF64 relocatable object. */
static void write_object(struct Asm* a, struct SdcBuf* out, int is64) {
    struct SdcBuf strtab = {0}, symtab = {0}, shstr = {0};
    sdc_buf_byte(&strtab, 0); sdc_buf_byte(&shstr, 0);
    int ns = a->nsecs;
    for (int i = 0; i < ns; i++) a->secs[i].shndx = i + 1;
    /* symbols: null, sections, locals, globals, externs */
    sym_entry(&symtab, is64, 0, 0, 0, 0);
    int index = 1;
    for (int i = 0; i < ns; i++) { sym_entry(&symtab, is64, 0, 3, a->secs[i].shndx, 0); a->secs[i].symndx = index++; }
    for (int i = 0; i < a->nsyms; i++) {
        struct Sym* s = &a->syms[i];
        if (!emitted_local(a, s)) continue;
        sym_entry(&symtab, is64, (sdc_u64)strtab_add(&strtab, s->name), s->func ? 2 : 0, a->secs[s->section].shndx, (sdc_u64)s->value);
        s->symndx = index++;
    }
    for (int i = 0; i < a->nmaps; i++, index++)
        sym_entry(&symtab, 0, (sdc_u64)strtab_add(&strtab, a->maps[i].code ? "$a" : "$d"), 0, a->secs[a->maps[i].section].shndx, a->maps[i].offset);
    int first_global = index;
    for (int i = 0; i < a->nsyms; i++) {
        struct Sym* s = &a->syms[i];
        if (!(s->global && s->defined)) continue;
        int shndx = s->is_const ? 0xfff1 : a->secs[s->section].shndx;
        sdc_u64 value = s->is_const ? (sdc_u64)s->cval.v : (sdc_u64)s->value;
        sym_entry(&symtab, is64, (sdc_u64)strtab_add(&strtab, s->name), (s->weak ? 0x20 : 0x10) | (s->func ? 2 : 0), shndx, value);
        s->symndx = index++;
    }
    for (int i = 0; i < a->nsyms; i++) {
        struct Sym* s = &a->syms[i];
        if (s->defined || !(s->ext && s->used)) continue;
        sym_entry(&symtab, is64, (sdc_u64)strtab_add(&strtab, s->name), s->weak ? 0x20 : 0x10, 0, 0);
        s->symndx = index++;
    }
    for (int i = 0; i < a->nsyms; i++) {
        struct Sym* s = &a->syms[i];
        if (s->global && !s->defined && !s->ext && !s->weak) { a->file = a->name; a->line = 0; error(a, "global symbol is never defined", s->name); }
    }
    /* section data */
    out->len = 0;
    sdc_buf_zero(out, is64 ? 64 : 52);
    sdc_size* offs = sdc_zalloc(sizeof(sdc_size) * (sdc_size)(ns + 1));
    sdc_size* roffs = sdc_zalloc(sizeof(sdc_size) * (sdc_size)(ns + 1));
    if (!offs || !roffs) { out->failed = 1; return; }
    for (int i = 0; i < ns; i++) {
        struct Section* s = &a->secs[i];
        pad(out, 16);
        offs[i] = out->len;
        if (!s->nobits) sdc_buf_put(out, s->data.data, s->data.len);
    }
    int nrelsec = 0;
    for (int i = 0; i < ns; i++) {
        struct Section* s = &a->secs[i];
        if (!s->nrels) continue;
        pad(out, 8);
        roffs[i] = out->len; nrelsec++;
        for (int k = 0; k < s->nrels; k++) {
            struct Rel* r = &s->rels[k];
            int sym = r->bk == B_SEC ? a->secs[r->bi].symndx : a->syms[r->bi].symndx;
            if (is64) { w64(out, r->offset); w64(out, ((sdc_u64)sym << 32) | (sdc_u64)r->type); w64(out, (sdc_u64)r->addend); }
            else { w32(out, r->offset); w32(out, ((sdc_u64)sym << 8) | (sdc_u64)r->type); }
        }
    }
    pad(out, 8);
    sdc_size sym_off = out->len; sdc_buf_put(out, symtab.data, symtab.len);
    sdc_size str_off = out->len; sdc_buf_put(out, strtab.data, strtab.len);
    /* section names */
    int* names = sdc_zalloc(sizeof(int) * (sdc_size)(ns * 2 + 4));
    if (!names) { out->failed = 1; sdc_free(offs); sdc_free(roffs); return; }
    for (int i = 0; i < ns; i++) {
        names[i] = strtab_add(&shstr, a->secs[i].name);
        if (a->secs[i].nrels) {
            struct SdcBuf t = {0}; sdc_buf_str(&t, is64 ? ".rela" : ".rel"); sdc_buf_str(&t, a->secs[i].name);
            names[ns + i] = strtab_add(&shstr, sdc_buf_cstr(&t)); sdc_buf_free(&t);
        }
    }
    int n_symtab = strtab_add(&shstr, ".symtab"), n_strtab = strtab_add(&shstr, ".strtab"), n_shstr = strtab_add(&shstr, ".shstrtab");
    sdc_size shstr_off = out->len; sdc_buf_put(out, shstr.data, shstr.len);
    pad(out, 8);
    sdc_size sh_off = out->len;
    int symtab_index = ns + nrelsec + 1, strtab_index = symtab_index + 1, shstr_index = strtab_index + 1;
    int shnum = shstr_index + 1;
    shdr(out, is64, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    for (int i = 0; i < ns; i++) {
        struct Section* s = &a->secs[i];
        sdc_u64 flags = (s->write ? 1 : 0) | (s->alloc ? 2 : 0) | (s->exec ? 4 : 0);
        shdr(out, is64, (sdc_u64)names[i], s->nobits ? 8 : 1, flags, offs[i], s->size, 0, 0, s->align ? s->align : 1, 0);
    }
    for (int i = 0; i < ns; i++) {
        struct Section* s = &a->secs[i];
        if (!s->nrels) continue;
        shdr(out, is64, (sdc_u64)names[ns + i], is64 ? 4 : 9, 0x40, roffs[i], (sdc_u64)s->nrels * (is64 ? 24 : 8),
             (sdc_u64)symtab_index, (sdc_u64)s->shndx, is64 ? 8 : 4, is64 ? 24 : 8);
    }
    shdr(out, is64, (sdc_u64)n_symtab, 2, 0, sym_off, symtab.len, (sdc_u64)strtab_index, (sdc_u64)first_global, is64 ? 8 : 4, is64 ? 24 : 16);
    shdr(out, is64, (sdc_u64)n_strtab, 3, 0, str_off, strtab.len, 0, 0, 1, 0);
    shdr(out, is64, (sdc_u64)n_shstr, 3, 0, shstr_off, shstr.len, 0, 0, 1, 0);
    struct SdcBuf h = {0};
    sdc_buf_put(&h, "\x7f" "ELF", 4); w8(&h, is64 ? 2 : 1); w8(&h, 1); w8(&h, 1); sdc_buf_zero(&h, 9);
    w16(&h, 1); w16(&h, is64 ? 62 : a->arm ? 40 : 3); w32(&h, 1);
    if (is64) { w64(&h, 0); w64(&h, 0); w64(&h, sh_off); } else { w32(&h, 0); w32(&h, 0); w32(&h, sh_off); }
    w32(&h, a->arm ? 0x05000200 : 0); w16(&h, is64 ? 64 : 52); w16(&h, 0); w16(&h, 0); w16(&h, is64 ? 64 : 40); w16(&h, (sdc_u64)shnum); w16(&h, (sdc_u64)shstr_index);
    if (!out->failed && !h.failed) sdc_copy(out->data, h.data, h.len);
    if (h.failed || symtab.failed || strtab.failed || shstr.failed) out->failed = 1;
    sdc_buf_free(&h); sdc_buf_free(&symtab); sdc_buf_free(&strtab); sdc_buf_free(&shstr);
    sdc_free(offs); sdc_free(roffs); sdc_free(names);
}
/* image of all allocated PROGBITS sections at their bases (sdos and bin) */
static void build_image(struct Asm* a, struct SdcBuf* image, sdc_size* bss_start, sdc_size* bss_end) {
    *bss_start = *bss_end = 0;
    for (int i = 0; i < a->nsecs; i++) {
        struct Section* s = &a->secs[i];
        if (!s->alloc) continue;
        if (s->nobits) {
            if (!*bss_start || s->base < *bss_start) *bss_start = s->base;
            if (s->base + s->size > *bss_end) *bss_end = s->base + s->size;
            continue;
        }
        while (image->len < s->base) sdc_buf_byte(image, 0);
        sdc_buf_put(image, s->data.data, s->data.len);
    }
    if (*bss_end < *bss_start) *bss_end = *bss_start;
}
static void write_sdos(struct Asm* a, struct SdcBuf* out) {
    struct SdcBuf image = {0};
    sdc_size bss_start, bss_end;
    build_image(a, &image, &bss_start, &bss_end);
    if (!bss_start) bss_start = (image.len + 15) / 16 * 16;
    if (bss_end < bss_start) bss_end = bss_start;
    sdc_size bss = bss_end - bss_start;
    while (image.len < bss_start) sdc_buf_byte(&image, 0);
    struct SdcBuf strtab = {0}, symtab = {0}, shstr = {0}, rela = {0};
    sdc_buf_byte(&strtab, 0);
    sym_entry(&symtab, 1, 0, 0, 0, 0);
    sym_entry(&symtab, 1, 0, 3, 1, 0);
    int locals = 2;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < a->nsyms; i++) {
            struct Sym* s = &a->syms[i];
            if (!s->defined || s->is_const || s->global != pass || sdc_strneq(s->name, "..@", 3)) continue;
            struct Section* sec = &a->secs[s->section];
            int in_bss = sec->nobits;
            sdc_u64 value = (sdc_u64)((sdc_i64)sec->base + s->value) - (in_bss ? bss_start : 0);
            sym_entry(&symtab, 1, (sdc_u64)strtab_add(&strtab, s->name), pass ? 0x10 : 0, in_bss && bss ? 2 : 1, value);
            if (!pass) locals++;
        }
    }
    int nrels = 0;
    for (int i = 0; i < a->nsecs; i++) {
        struct Section* s = &a->secs[i];
        for (int k = 0; k < s->nrels; k++) {
            w64(&rela, s->base + s->rels[k].offset);
            w64(&rela, ((sdc_u64)1 << 32) | 1);
            w64(&rela, (sdc_u64)s->rels[k].addend);
            nrels++;
        }
    }
    sdc_buf_byte(&shstr, 0);
    int n_text = strtab_add(&shstr, ".text"), n_bss = strtab_add(&shstr, ".bss"), n_symtab = strtab_add(&shstr, ".symtab");
    int n_strtab = strtab_add(&shstr, ".strtab"), n_rela = strtab_add(&shstr, ".rela.text"), n_shstr = strtab_add(&shstr, ".shstrtab");
    out->len = 0;
    sdc_buf_zero(out, 64);
    sdc_size text_off = out->len; sdc_buf_put(out, image.data, image.len); pad(out, 8);
    sdc_size sym_off = out->len; sdc_buf_put(out, symtab.data, symtab.len);
    sdc_size str_off = out->len; sdc_buf_put(out, strtab.data, strtab.len); pad(out, 8);
    sdc_size rela_off = out->len; sdc_buf_put(out, rela.data, rela.len);
    sdc_size shstr_off = out->len; sdc_buf_put(out, shstr.data, shstr.len); pad(out, 8);
    sdc_size sh_off = out->len;
    int has_rela = nrels > 0;
    int shnum = 6 + has_rela;
    sdc_u64 align = 16;
    for (int i = 0; i < a->nsecs; i++) if (a->secs[i].align > align) align = a->secs[i].align;
    shdr(out, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    shdr(out, 1, (sdc_u64)n_text, 1, 7, text_off, image.len, 0, 0, align, 0);
    shdr(out, 1, (sdc_u64)n_bss, 8, 3, text_off + image.len, bss, 0, 0, align, 0);
    shdr(out, 1, (sdc_u64)n_symtab, 2, 0, sym_off, symtab.len, 4, (sdc_u64)locals, 8, 24);
    shdr(out, 1, (sdc_u64)n_strtab, 3, 0, str_off, strtab.len, 0, 0, 1, 0);
    if (has_rela) shdr(out, 1, (sdc_u64)n_rela, 4, 0x40, rela_off, rela.len, 3, 1, 8, 24);
    shdr(out, 1, (sdc_u64)n_shstr, 3, 0, shstr_off, shstr.len, 0, 0, 1, 0);
    struct SdcBuf h = {0};
    sdc_buf_put(&h, "\x7f" "ELF", 4); w8(&h, 2); w8(&h, 1); w8(&h, 1); sdc_buf_zero(&h, 9);
    w16(&h, 1); w16(&h, 62); w32(&h, 1); w64(&h, 0); w64(&h, 0); w64(&h, sh_off);
    w32(&h, 0); w16(&h, 64); w16(&h, 0); w16(&h, 0); w16(&h, 64); w16(&h, (sdc_u64)shnum); w16(&h, (sdc_u64)(shnum - 1));
    if (!out->failed && !h.failed) sdc_copy(out->data, h.data, 64);
    if (h.failed || image.failed || symtab.failed || strtab.failed || rela.failed || shstr.failed) out->failed = 1;
    sdc_buf_free(&h); sdc_buf_free(&image); sdc_buf_free(&symtab); sdc_buf_free(&strtab); sdc_buf_free(&rela); sdc_buf_free(&shstr);
}
/* i686 and arm32 apps: an executable image at address 0, one section with
   all code and data, .bss behind it, and a REL entry for every absolute
   address (the loader adds the image's place to it). */
static void write_sdos32(struct Asm* a, struct SdcBuf* out) {
    struct SdcBuf image = {0}, strtab = {0}, symtab = {0}, shstr = {0}, rel = {0}, h = {0};
    sdc_size bss_start, bss_end, align = 16;
    build_image(a, &image, &bss_start, &bss_end);
    for (int i = 0; i < a->nsecs; i++) if (a->secs[i].alloc && a->secs[i].align > align) align = a->secs[i].align;
    if (!bss_start) bss_start = bss_end = (image.len + align - 1) / align * align;
    bss_start = bss_start / align * align;   /* the padding in front of .bss may be zeroed too */
    if (bss_start < image.len) bss_start = (image.len + align - 1) / align * align;
    if (bss_end < bss_start) bss_end = bss_start;
    while (image.len < bss_start) sdc_buf_byte(&image, 0);
    sdc_buf_byte(&strtab, 0);
    sym_entry(&symtab, 0, 0, 0, 0, 0);
    sym_entry(&symtab, 0, 0, 3, 1, 0);
    int locals = 2, nrels = 0; sdc_u64 entry = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < a->nsyms; i++) {
            struct Sym* s = &a->syms[i];
            if (s->is_const || s->global != pass || !s->defined || !emitted_local(a, s) == !pass) continue;
            struct Section* sec = &a->secs[s->section];
            sdc_u64 value = (sdc_u64)((sdc_i64)sec->base + s->value);
            if (pass && sdc_streq(s->name, "_start")) entry = value;
            sym_entry(&symtab, 0, (sdc_u64)strtab_add(&strtab, s->name), (pass ? 0x10 : 0) | (s->func ? 2 : 0), sec->nobits ? 2 : 1, value);
            if (!pass) locals++;
        }
    for (int i = 0; i < a->nsecs; i++) for (int k = 0; k < a->secs[i].nrels; k++, nrels++) {
        w32(&rel, a->secs[i].base + a->secs[i].rels[k].offset); w32(&rel, 1 << 8 | (sdc_u64)a->secs[i].rels[k].type);
    }
    sdc_buf_byte(&shstr, 0);
    int n_text = strtab_add(&shstr, ".text"), n_bss = strtab_add(&shstr, ".bss"), n_symtab = strtab_add(&shstr, ".symtab");
    int n_strtab = strtab_add(&shstr, ".strtab"), n_rel = strtab_add(&shstr, ".rel.text"), n_shstr = strtab_add(&shstr, ".shstrtab");
    out->len = 0;
    sdc_buf_zero(out, 52); pad(out, 16);
    sdc_size text_off = out->len; sdc_buf_put(out, image.data, image.len); pad(out, 4);
    sdc_size sym_off = out->len; sdc_buf_put(out, symtab.data, symtab.len);
    sdc_size str_off = out->len; sdc_buf_put(out, strtab.data, strtab.len); pad(out, 4);
    sdc_size rel_off = out->len; sdc_buf_put(out, rel.data, rel.len);
    sdc_size shstr_off = out->len; sdc_buf_put(out, shstr.data, shstr.len); pad(out, 4);
    sdc_size sh_off = out->len;
    int shnum = 6 + (nrels > 0);
    shdr(out, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    shdr(out, 0, (sdc_u64)n_text, 1, 7, text_off, image.len, 0, 0, align, 0);
    sdc_size bss_at = out->len;
    shdr(out, 0, (sdc_u64)n_bss, 8, 3, text_off + image.len, bss_end - bss_start, 0, 0, align, 0);
    shdr(out, 0, (sdc_u64)n_symtab, 2, 0, sym_off, symtab.len, 4, (sdc_u64)locals, 4, 16);
    shdr(out, 0, (sdc_u64)n_strtab, 3, 0, str_off, strtab.len, 0, 0, 1, 0);
    if (nrels) shdr(out, 0, (sdc_u64)n_rel, 9, 0x40, rel_off, rel.len, 3, 1, 4, 8);
    shdr(out, 0, (sdc_u64)n_shstr, 3, 0, shstr_off, shstr.len, 0, 0, 1, 0);
    sdc_buf_put(&h, "\x7f" "ELF", 4); w8(&h, 1); w8(&h, 1); w8(&h, 1); sdc_buf_zero(&h, 9);
    w16(&h, 2); w16(&h, a->arm ? 40 : 3); w32(&h, 1); w32(&h, entry); w32(&h, 0); w32(&h, sh_off);
    w32(&h, a->arm ? 0x05000200 : 0); w16(&h, 52); w16(&h, 0); w16(&h, 0); w16(&h, 40); w16(&h, (sdc_u64)shnum); w16(&h, (sdc_u64)(shnum - 1));
    if (!out->failed && !h.failed) {
        sdc_copy(out->data, h.data, 52);
        for (int i = 0; i < 4; i++) ((sdc_u8*)out->data)[bss_at + 12 + (sdc_size)i] = (sdc_u8)(bss_start >> (8 * i));   /* sh_addr */
    }
    if (h.failed || image.failed || symtab.failed || strtab.failed || rel.failed || shstr.failed) out->failed = 1;
    sdc_buf_free(&h); sdc_buf_free(&image); sdc_buf_free(&symtab); sdc_buf_free(&strtab); sdc_buf_free(&rel); sdc_buf_free(&shstr);
}
static void write_bin(struct Asm* a, struct SdcBuf* out) {
    sdc_size bs, be;
    out->len = 0;
    build_image(a, out, &bs, &be);
}

/* ---- driver ------------------------------------------------------------ */
static void free_pp(struct Asm* a) {
    for (int i = 0; i < a->ndefs; i++) if (a->defs[i].value) sdc_free(a->defs[i].value);
    a->ndefs = 0;
    for (int i = 0; i < a->nmacros; i++) if (a->macros[i].body) sdc_free(a->macros[i].body);
    a->nmacros = 0;
}
static void reset_pass(struct Asm* a) {
    for (int i = 0; i < a->nsecs; i++) { a->secs[i].size = 0; a->secs[i].data.len = 0; a->secs[i].nrels = 0; }
    a->cur = 0; a->changed = 0; a->default_rel = 0; a->last_label[0] = 0; a->unique = 0; a->jcount = 0;
    a->bits = a->opt.bits; a->att = a->opt.att; a->nconds = 0; a->exitrep = 0; a->depth = 0;
    for (int i = 0; i < 100; i++) a->numlabel[i] = 0;
    a->nlits = 0;
    free_pp(a);
    for (int i = 0; i < a->opt.ndefines; i++) {
        const char* d = a->opt.defines[i]; sdc_size n = 0;
        while (d[n] && d[n] != '=') n++;
        set_define(a, d, n, d[n] ? d + n + 1 : "", 0, 0, 0);
    }
    set_define(a, "__SDCASM__", 10, "1", 0, 0, 0);
    set_define(a, "__BITS__", 8, a->bits == 64 ? "64" : a->bits == 32 ? "32" : "16", 0, 0, 0);
    /* NASM's name for it; sources choose code by it, and an undefined name would silently pick the other branch. */
    set_define(a, "__OUTPUT_FORMAT__", 17, a->opt.format == SDC_FMT_ELF64 ? "elf64" : a->opt.format == SDC_FMT_ELF32 ? "elf32" :
               a->opt.format == SDC_FMT_BIN ? "bin" : "sdos", 0, 0, 0);
}
static void layout(struct Asm* a) {
    if (a->opt.format != SDC_FMT_SDOS && a->opt.format != SDC_FMT_BIN) return;
    sdc_size at = 0;
    for (int kind = 0; kind < 2; kind++)
        for (int i = 0; i < a->nsecs; i++) {
            struct Section* s = &a->secs[i];
            if (!s->alloc || s->nobits != kind) continue;
            sdc_size al = s->align ? s->align : 1;
            if (a->opt.format == SDC_FMT_SDOS && al < 16) al = 16;
            if (a->opt.format == SDC_FMT_BIN && i && al < 4) al = 4;
            at = (at + al - 1) / al * al;
            if (s->base != at) { a->changed = 1; s->base = at; }
            at += s->size;
        }
}
static void end_of_pass(struct Asm* a) {
    if (a->arm) arm_flush_all(a);
    a->file = a->name; a->line = 0;
    if (a->nconds) error(a, "missing %endif", 0);
    if (a->att || a->opt.att)
        for (int i = 0; i < a->nsyms; i++) {
            struct Sym* s = &a->syms[i];
            if (s->referenced && !s->defined && !s->ext) { s->ext = 1; if (!a->final) a->changed = 1; }
        }
}

int sdc_assemble_ex(const char* source, sdc_size size, const char* name, const struct SdcAsmOptions* options,
                    struct SdcBuf* out, struct SdcBuf* errors) {
    struct Asm a;
    sdc_fill(&a, 0, sizeof(a));
    a.name = name; a.errors = errors;
    if (options) a.opt = *options;
    if (a.opt.target == SDC_ARM32) {
        a.arm = a.opt.att = 1; a.opt.bits = 32;
        if (a.opt.format == SDC_FMT_ELF64) a.opt.format = SDC_FMT_ELF32;
    }
    if (!a.opt.bits) a.opt.bits = a.opt.format == SDC_FMT_ELF32 ? 32 : a.opt.format == SDC_FMT_BIN ? 16 : 64;
    if (a.opt.format == SDC_FMT_SDOS) a.opt.bits = a.opt.target == SDC_X86_64 ? 64 : 32;
    get_section(&a, ".text");
    rehash(&a);
    int stable = 0;
    for (a.pass = 1; a.pass <= 30; a.pass++) {
        reset_pass(&a);
        pp_text(&a, source, size, name, 0, 0);
        end_of_pass(&a);
        int changed = a.changed;
        layout(&a);
        if (!changed && !a.changed && a.pass > 1) { stable = 1; break; }
    }
    a.final = 1; a.pass++;
    reset_pass(&a);
    pp_text(&a, source, size, name, 0, 0);
    end_of_pass(&a);
    layout(&a);
    a.file = name; a.line = 0;
    if (!stable && !a.error_count) error(&a, "label addresses did not settle", 0);
    if (a.arm && !a.error_count && a.opt.format == SDC_FMT_SDOS) {   /* libgcc and friends are not there */
        for (int i = 0; i < a.nsyms; i++) if (a.syms[i].ext && !a.syms[i].defined && !a.syms[i].weak) error(&a, "undefined symbol", a.syms[i].name);
    }
    if (a.opt.format == SDC_FMT_SDOS) {
        struct Sym* start = find_sym(&a, "_start");
        if (!a.error_count && (!start || !start->defined || !start->global))
            error(&a, "no global _start (SDOS apps start at _start: add 'global _start')", 0);
    }
    if (!a.error_count) {
        if (a.opt.format == SDC_FMT_SDOS && a.opt.target != SDC_X86_64) write_sdos32(&a, out);
        else if (a.opt.format == SDC_FMT_SDOS) write_sdos(&a, out);
        else if (a.opt.format == SDC_FMT_BIN) write_bin(&a, out);
        else write_object(&a, out, a.opt.format == SDC_FMT_ELF64);
    }
    for (int i = 0; i < a.nsecs; i++) {
        if (a.secs[i].data.failed) out->failed = 1;
        sdc_buf_free(&a.secs[i].data);
        if (a.secs[i].rels) sdc_free(a.secs[i].rels);
    }
    if (out->failed && !a.error_count) error(&a, "out of memory", 0);
    free_pp(&a);
    for (int i = 0; i < a.nincs; i++) { if (a.incs[i].text) sdc_free(a.incs[i].text); if (a.incs[i].name) sdc_free(a.incs[i].name); }
    if (a.incs) sdc_free(a.incs);
    if (a.syms) sdc_free(a.syms);
    if (a.hash) sdc_free(a.hash);
    if (a.secs) sdc_free(a.secs);
    if (a.defs) sdc_free(a.defs);
    if (a.macros) sdc_free(a.macros);
    if (a.jlong) sdc_free(a.jlong);
    if (a.lits) sdc_free(a.lits);
    if (a.maps) sdc_free(a.maps);
    return a.error_count;
}
int sdc_assemble(const char* source, sdc_size size, const char* name, struct SdcBuf* out, struct SdcBuf* errors) {
    struct SdcAsmOptions o;
    sdc_fill(&o, 0, sizeof(o));
    o.format = SDC_FMT_SDOS; o.bits = 64;
    return sdc_assemble_ex(source, size, name, &o, out, errors);
}
