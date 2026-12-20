/* SDC_ASM_COMPILER: an x86_64 assembler for NASM-style Intel syntax.

   Output: an ELF64 relocatable object (what the SDOS loader runs as an app):
     .text  code, then .data/.rodata (16-byte aligned), one PROGBITS section
     .bss   NOBITS, placed after it
   All labels live in that one image, so jumps, calls and [label] operands
   (RIP-relative) are resolved here. Only absolute addresses (dq label,
   mov r64, label) become R_X86_64_64 relocations against .text.

   Supported: bits/default/section/global/extern(error)/align/times/equ,
   db/dw/dd/dq (numbers, strings, labels), resb/resw/resd/resq, %define,
   %include (SDOSAPI.INC is built in: API_<name> offsets of struct
   KernelApi), local .labels, $ and $$, and the common general-purpose
   instructions (see sdc_asm_mnemonics in README.md). Jumps and calls to
   labels always use 32-bit displacements; loop/jrcxz use 8-bit ones.
   Labels are resolved by repeating passes until no address changes. */
#include "sdc.h"
#include "sdc_api_table.h"

enum { SEC_TEXT, SEC_DATA, SEC_BSS, SEC_COUNT };
enum { OP_NONE, OP_REG, OP_IMM, OP_MEM };
#define NAME_MAX_LEN 96

struct Sym { char name[NAME_MAX_LEN]; int defined, section, is_const, global, seen_pass; sdc_i64 value; };
struct Define { char name[NAME_MAX_LEN]; char value[160]; };
struct Rel { sdc_u64 offset; sdc_i64 addend; };
struct Include { char name[128]; char* text; sdc_size size; };

struct Asm {
    const char* name;
    struct SdcBuf* errors; int error_count;
    struct Sym* syms; int nsyms, capsyms;
    struct Define* defs; int ndefs, capdefs;
    struct Rel* rels; int nrels, caprels;
    struct Include* incs; int nincs, capincs;
    struct SdcBuf sec[SEC_COUNT];
    sdc_size size[SEC_COUNT];      /* this pass */
    sdc_size base[SEC_COUNT];      /* layout from the previous pass */
    sdc_size align;                /* largest alignment requested (>= 16) */
    int cur, pass, changed, final, default_rel, depth;
    char last_label[NAME_MAX_LEN];
    const char* file; int line;
};

struct Val { sdc_i64 v; int rel; int unknown; };
struct Op {
    int kind, size, reg, rex8, high8;
    int base, index, scale, riprel;
    struct Val disp, imm;
};

/* ---- diagnostics ------------------------------------------------------- */
static void error(struct Asm* a, const char* message, const char* detail) {
    if (!a->final) return;
    a->error_count++;
    if (a->error_count > 50) return;
    sdc_buf_fmt(a->errors, "%s:%d: error: %s", a->file, a->line, message);
    if (detail) sdc_buf_fmt(a->errors, " '%s'", detail);
    sdc_buf_byte(a->errors, '\n');
}

/* ---- text helpers ------------------------------------------------------ */
static int is_space(int c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_ident_start(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '@' || c == '?'; }
static int is_ident(int c) { return is_ident_start(c) || (c >= '0' && c <= '9') || c == '$' || c == '#' || c == '~'; }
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

/* ---- symbols ----------------------------------------------------------- */
static struct Sym* find_sym(struct Asm* a, const char* name) {
    for (int i = 0; i < a->nsyms; i++) if (sdc_streq(a->syms[i].name, name)) return &a->syms[i];
    return 0;
}
static struct Sym* add_sym(struct Asm* a, const char* name) {
    struct Sym* s = find_sym(a, name);
    if (s) return s;
    if (sdc_grow((void**)&a->syms, &a->capsyms, a->nsyms + 1, sizeof(struct Sym))) return 0;
    s = &a->syms[a->nsyms++];
    sdc_fill(s, 0, sizeof(*s));
    copy_name(s->name, name, sdc_strlen(name), NAME_MAX_LEN);
    return s;
}
/* .local -> lastglobal.local */
static void full_name(struct Asm* a, const char* name, sdc_size n, char* out) {
    if (n && name[0] == '.' && !(n > 1 && name[1] == '.')) {
        sdc_size m = sdc_strlen(a->last_label);
        if (m + n >= NAME_MAX_LEN) m = NAME_MAX_LEN - n - 1;
        sdc_copy(out, a->last_label, m); copy_name(out + m, name, n, NAME_MAX_LEN - m);
    } else copy_name(out, name, n, NAME_MAX_LEN);
}
static sdc_size here(struct Asm* a) { return a->base[a->cur] + a->size[a->cur]; }
static void define_label(struct Asm* a, const char* name, sdc_size n) {
    char full[NAME_MAX_LEN];
    full_name(a, name, n, full);
    if (!(n && name[0] == '.')) copy_name(a->last_label, name, n, NAME_MAX_LEN);
    struct Sym* s = add_sym(a, full);
    if (!s) return;
    if (s->seen_pass == a->pass) { error(a, "label defined twice", full); return; }
    sdc_i64 value = (sdc_i64)a->size[a->cur];
    if (!s->defined || s->value != value || s->section != a->cur || s->is_const) a->changed = 1;
    s->defined = 1; s->section = a->cur; s->value = value; s->is_const = 0; s->seen_pass = a->pass;
}

/* ---- %define ----------------------------------------------------------- */
static struct Define* find_define(struct Asm* a, const char* name, sdc_size n) {
    for (int i = 0; i < a->ndefs; i++)
        if (sdc_strlen(a->defs[i].name) == n && sdc_strneq(a->defs[i].name, name, n)) return &a->defs[i];
    return 0;
}

/* ---- expressions ------------------------------------------------------- */
struct Expr { struct Asm* a; const char* p; int bad; int depth; };
static struct Val expr_or(struct Expr* e);
static void skip(struct Expr* e) { while (is_space(*e->p)) e->p++; }
static int api_offset(const char* name, sdc_size n, sdc_i64* out) {
    for (int i = 0; i < SDC_API_COUNT; i++) {
        const char* f = sdc_api_table[i].name;
        if (sdc_strlen(f) == n && sdc_strneq(f, name, n)) { *out = sdc_api_table[i].offset; return 1; }
    }
    return 0;
}
static struct Val symbol_value(struct Expr* e, const char* name, sdc_size n) {
    struct Asm* a = e->a;
    struct Val v = {0, 0, 0};
    struct Define* d = find_define(a, name, n);
    if (d && e->depth < 16) {
        struct Expr inner = {a, d->value, 0, e->depth + 1};
        v = expr_or(&inner);
        if (inner.bad) e->bad = 1;
        return v;
    }
    if (n == 1 && name[0] == '$') { v.v = (sdc_i64)here(a); v.rel = 1; return v; }
    if (n == 2 && name[0] == '$' && name[1] == '$') { v.v = (sdc_i64)a->base[a->cur]; v.rel = 1; return v; }
    char full[NAME_MAX_LEN];
    full_name(a, name, n, full);
    struct Sym* s = find_sym(a, full);
    if (s && s->defined) {
        if (s->is_const) v.v = s->value;
        else { v.v = (sdc_i64)a->base[s->section] + s->value; v.rel = 1; }
        return v;
    }
    if (n > 4 && sdc_strneq(name, "API_", 4) && api_offset(name + 4, n - 4, &v.v)) return v;
    /* Forward reference: retry next pass; an error only if still missing. */
    v.unknown = 1; v.rel = 1;
    a->changed = 1;
    if (a->final) error(a, "undefined symbol", full);
    return v;
}
static struct Val expr_primary(struct Expr* e) {
    struct Val v = {0, 0, 0};
    skip(e);
    const char* p = e->p;
    if (*p == '(') {
        e->p++; v = expr_or(e); skip(e);
        if (*e->p == ')') e->p++; else e->bad = 1;
        return v;
    }
    if (*p == '-') { e->p++; v = expr_primary(e); v.v = -v.v; if (v.rel) v.rel = -v.rel; return v; }
    if (*p == '+') { e->p++; return expr_primary(e); }
    if (*p == '~') { e->p++; v = expr_primary(e); v.v = ~v.v; return v; }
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
    if (*p >= '0' && *p <= '9') {
        sdc_u64 n = 0; int base = 10;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B') && (p[2] == '0' || p[2] == '1')) { base = 2; p += 2; }
        else {
            /* NASM suffixes: 0FFh, 1010b, 17o/17q */
            const char* q = p; while (is_ident(*q)) q++;
            int last = lower(q[-1]);
            if (last == 'h') base = 16; else if (last == 'o' || last == 'q') base = 8;
            else if (last == 'b' && q - p > 1) { base = 2; for (const char* r = p; r < q - 1; r++) if (*r != '0' && *r != '1') base = 10; }
        }
        for (;; p++) {
            int c = lower(*p), d;
            if (c == '_') continue;
            if (c >= '0' && c <= '9') d = c - '0'; else if (c >= 'a' && c <= 'f') d = c - 'a' + 10; else break;
            if (d >= base) { if (base == 2 && c == 'b') break; e->bad = 1; break; }
            n = n * (sdc_u64)base + (sdc_u64)d;
        }
        if (lower(*p) == 'h' || lower(*p) == 'o' || lower(*p) == 'q' || (base == 2 && lower(*p) == 'b')) p++;
        e->p = p; v.v = (sdc_i64)n;
        return v;
    }
    if (is_ident_start(*p) || *p == '$') {
        const char* s = p;
        while (is_ident(*p)) p++;
        e->p = p;
        return symbol_value(e, s, (sdc_size)(p - s));
    }
    e->bad = 1;
    return v;
}
static struct Val expr_mul(struct Expr* e) {
    struct Val l = expr_primary(e);
    for (;;) {
        skip(e); char c = *e->p;
        if (c != '*' && c != '/' && c != '%') return l;
        e->p++;
        if (c == '/' && *e->p == '/') e->p++;                 /* NASM signed division */
        if (c == '%' && *e->p == '%') e->p++;
        struct Val r = expr_primary(e);
        if (l.rel || r.rel) { if (!l.unknown && !r.unknown) e->bad = 1; l.rel = l.rel || r.rel; }
        if (c == '*') l.v *= r.v;
        else if (!r.v) { if (!r.unknown) e->bad = 1; l.v = 0; }
        else l.v = c == '/' ? l.v / r.v : l.v % r.v;
        l.unknown |= r.unknown;
    }
}
static struct Val expr_add(struct Expr* e) {
    struct Val l = expr_mul(e);
    for (;;) {
        skip(e); char c = *e->p;
        if (c != '+' && c != '-') return l;
        e->p++;
        struct Val r = expr_mul(e);
        if (c == '+') { l.v += r.v; l.rel += r.rel; } else { l.v -= r.v; l.rel -= r.rel; }
        l.unknown |= r.unknown;
    }
}
static struct Val expr_shift(struct Expr* e) {
    struct Val l = expr_add(e);
    for (;;) {
        skip(e);
        if (!((e->p[0] == '<' && e->p[1] == '<') || (e->p[0] == '>' && e->p[1] == '>'))) return l;
        int left = e->p[0] == '<'; e->p += 2;
        struct Val r = expr_add(e);
        l.v = left ? (sdc_i64)((sdc_u64)l.v << (r.v & 63)) : l.v >> (r.v & 63);
        l.unknown |= r.unknown;
    }
}
static struct Val expr_and(struct Expr* e) {
    struct Val l = expr_shift(e);
    for (;;) { skip(e); if (*e->p != '&') return l; e->p++; struct Val r = expr_shift(e); l.v &= r.v; l.unknown |= r.unknown; }
}
static struct Val expr_xor(struct Expr* e) {
    struct Val l = expr_and(e);
    for (;;) { skip(e); if (*e->p != '^') return l; e->p++; struct Val r = expr_and(e); l.v ^= r.v; l.unknown |= r.unknown; }
}
static struct Val expr_or(struct Expr* e) {
    struct Val l = expr_xor(e);
    for (;;) { skip(e); if (*e->p != '|') return l; e->p++; struct Val r = expr_xor(e); l.v |= r.v; l.unknown |= r.unknown; }
}
static struct Val eval(struct Asm* a, const char* text, int* ok) {
    struct Expr e = {a, text, 0, 0};
    struct Val v = expr_or(&e);
    skip(&e);
    if (*e.p) e.bad = 1;
    if (e.bad) { error(a, "bad expression", text); *ok = 0; }
    else *ok = 1;
    return v;
}

/* ---- operands ---------------------------------------------------------- */
static const char* const reg64[16] = {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
static const char* const reg32[16] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi","r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"};
static const char* const reg16[16] = {"ax","cx","dx","bx","sp","bp","si","di","r8w","r9w","r10w","r11w","r12w","r13w","r14w","r15w"};
static const char* const reg8[16] = {"al","cl","dl","bl","spl","bpl","sil","dil","r8b","r9b","r10b","r11b","r12b","r13b","r14b","r15b"};
static const char* const reg8h[4] = {"ah","ch","dh","bh"};
/* Fills reg/size; returns 1 if text (n chars) names a register. */
static int parse_reg(const char* s, sdc_size n, struct Op* o) {
    char name[8];
    if (!n || n >= sizeof(name)) return 0;
    for (sdc_size i = 0; i < n; i++) name[i] = (char)lower(s[i]);
    name[n] = 0;
    for (int i = 0; i < 16; i++) {
        if (sdc_streq(name, reg64[i])) { o->reg = i; o->size = 8; return 1; }
        if (sdc_streq(name, reg32[i])) { o->reg = i; o->size = 4; return 1; }
        if (sdc_streq(name, reg16[i])) { o->reg = i; o->size = 2; return 1; }
        if (sdc_streq(name, reg8[i])) { o->reg = i; o->size = 1; o->rex8 = i >= 4 && i < 8; return 1; }
    }
    if (n == 4 && name[0] == 'r' && name[3] == 'l' && name[1] == '1' && name[2] >= '0' && name[2] <= '5') {   /* r10l..r15l */
        o->reg = 10 + name[2] - '0'; o->size = 1; return 1;
    }
    if (n == 3 && name[0] == 'r' && name[2] == 'l' && (name[1] == '8' || name[1] == '9')) { o->reg = name[1] - '0'; o->size = 1; return 1; }
    for (int i = 0; i < 4; i++) if (sdc_streq(name, reg8h[i])) { o->reg = 4 + i; o->size = 1; o->high8 = 1; return 1; }
    return 0;
}
static int size_keyword(const char** p) {
    static const struct { const char* name; int size; } words[] = {
        {"byte",1},{"word",2},{"dword",4},{"qword",8},{"oword",16}};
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
static int parse_operand(struct Asm* a, char* text, struct Op* o) {
    sdc_fill(o, 0, sizeof(*o));
    o->base = o->index = -1; o->scale = 1;
    const char* p = text;
    while (is_space(*p)) p++;
    for (;;) {   /* qualifiers NASM accepts and SDC ignores */
        if (skip_word(&p, "strict") || skip_word(&p, "short") || skip_word(&p, "near")) continue;
        break;
    }
    int size = size_keyword(&p);
    for (;;) { if (skip_word(&p, "strict") || skip_word(&p, "short") || skip_word(&p, "near")) continue; break; }
    if (*p == '[') {
        o->kind = OP_MEM; o->size = size;
        const char* end = p + sdc_strlen(p);
        while (end > p && is_space(end[-1])) end--;
        if (end[-1] != ']') { error(a, "missing ]", text); return 0; }
        char inner[256]; sdc_size n = (sdc_size)(end - p - 2);
        if (n >= sizeof(inner)) { error(a, "operand too long", text); return 0; }
        sdc_copy(inner, p + 1, n); inner[n] = 0;
        char* q = inner; while (is_space(*q)) q++;
        int rel = a->default_rel;
        if (skip_word((const char**)&q, "rel")) rel = 1;
        else if (skip_word((const char**)&q, "abs")) rel = 0;
        int s2 = size_keyword((const char**)&q); if (s2 && !o->size) o->size = s2;
        /* Split into +/- terms at depth 0; registers become base/index. */
        char disp[256]; sdc_size dn = 0; disp[0] = 0;
        int depth = 0; char sign = '+'; char* term = q;
        for (char* r = q;; r++) {
            if (*r == '(') depth++;
            if (*r == ')') depth--;
            int split = !*r || (depth == 0 && (*r == '+' || *r == '-') && r > term);
            if (!split) continue;
            char saved = *r; *r = 0;
            char* t = term; trim(&t);
            struct Op reg = {0};
            char* star = 0; for (char* x = t; *x; x++) if (*x == '*') star = x;
            int handled = 0;
            if (parse_reg(t, sdc_strlen(t), &reg)) {
                if (reg.size != 8) { error(a, "address registers must be 64-bit", t); return 0; }
                if (sign == '-') { error(a, "a register cannot be subtracted", t); return 0; }
                if (o->base < 0) o->base = reg.reg; else if (o->index < 0) o->index = reg.reg;
                else { error(a, "too many registers in address", text); return 0; }
                handled = 1;
            } else if (star) {
                char* l = t; *star = 0; char* rr = star + 1; trim(&l); trim(&rr);
                struct Op r2 = {0}; char* num = 0;
                if (parse_reg(l, sdc_strlen(l), &r2)) num = rr; else if (parse_reg(rr, sdc_strlen(rr), &r2)) num = l;
                if (num) {
                    int ok; struct Val sv = eval(a, num, &ok);
                    if (!ok) return 0;
                    if (r2.size != 8 || (sv.v != 1 && sv.v != 2 && sv.v != 4 && sv.v != 8) || o->index >= 0 || sign == '-') {
                        error(a, "bad index register or scale", text); return 0;
                    }
                    o->index = r2.reg; o->scale = (int)sv.v; handled = 1;
                } else *star = '*';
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
        if (o->index == 4) {
            if (o->scale == 1 && o->base != 4) { int t = o->base; o->base = o->index; o->index = t; }
            else { error(a, "rsp cannot be an index register", text); return 0; }
        }
        if (o->disp.rel) {
            if (o->base >= 0 || o->index >= 0) { error(a, "a label cannot be combined with registers (use lea first)", text); return 0; }
            if (o->disp.rel != 1) { error(a, "bad label arithmetic in address", text); return 0; }
            if (!rel) { error(a, "absolute addresses are not supported; use [rel label] or default rel", text); return 0; }
            o->riprel = 1;
        }
        return 1;
    }
    sdc_size n = sdc_strlen(p);
    while (n && is_space(p[n - 1])) n--;
    if (parse_reg(p, n, o)) {
        o->kind = OP_REG;
        if (size && size != o->size) { error(a, "size does not match register", text); return 0; }
        return 1;
    }
    o->kind = OP_IMM; o->size = size;
    int ok; o->imm = eval(a, p, &ok);
    return ok;
}

/* ---- encoding ---------------------------------------------------------- */
struct Enc { sdc_u8 b[32]; int n; int rip_at; sdc_i64 rip_target; int abs_at; sdc_i64 abs_addend; int rel8_at; sdc_i64 rel8_target; };
static void put(struct Enc* e, int byte) { if (e->n < 32) e->b[e->n++] = (sdc_u8)byte; }
static void put16(struct Enc* e, sdc_i64 v) { put(e, (int)(v & 255)); put(e, (int)((v >> 8) & 255)); }
static void put32(struct Enc* e, sdc_i64 v) { for (int i = 0; i < 4; i++) put(e, (int)((v >> (8 * i)) & 255)); }
static void put64(struct Enc* e, sdc_i64 v) { for (int i = 0; i < 8; i++) put(e, (int)((v >> (8 * i)) & 255)); }
static void put_imm(struct Enc* e, sdc_i64 v, int size) { if (size == 1) put(e, (int)(v & 255)); else if (size == 2) put16(e, v); else put32(e, v); }
static int fits8(sdc_i64 v) { return v >= -128 && v <= 127; }
static int fits32(sdc_i64 v) { return v >= -2147483648LL && v <= 2147483647LL; }

/* Prefixes, REX and opcode, then ModRM for (regfield, rm). size selects
   0x66 / REX.W; opcode bytes are given in full (caller picks byte forms). */
static int encode(struct Asm* a, struct Enc* e, int size, const sdc_u8* op, int oplen, int regfield, const struct Op* regop, const struct Op* rm) {
    if (size == 2) put(e, 0x66);
    int rex = 0, force = 0, high = 0;
    if (size == 8) rex |= 8;
    if (regfield & 8) rex |= 4;
    if (regop) { force |= regop->rex8; high |= regop->high8; }
    if (rm && rm->kind == OP_REG) { if (rm->reg & 8) rex |= 1; force |= rm->rex8; high |= rm->high8; }
    if (rm && rm->kind == OP_MEM) { if (rm->base >= 0 && (rm->base & 8)) rex |= 1; if (rm->index >= 0 && (rm->index & 8)) rex |= 2; }
    if ((rex || force) && high) { error(a, "ah/bh/ch/dh cannot be used with a REX prefix", 0); return 0; }
    if (rex || force) put(e, 0x40 | rex);
    for (int i = 0; i < oplen; i++) put(e, op[i]);
    if (!rm) return 1;
    int rf = regfield & 7;
    if (rm->kind == OP_REG) { put(e, 0xc0 | (rf << 3) | (rm->reg & 7)); return 1; }
    if (rm->riprel) { put(e, 0x05 | (rf << 3)); e->rip_at = e->n; e->rip_target = rm->disp.v; put32(e, 0); return 1; }
    sdc_i64 d = rm->disp.v;
    if (!fits32(d)) { error(a, "displacement does not fit in 32 bits", 0); return 0; }
    int scale = rm->scale == 8 ? 3 : rm->scale == 4 ? 2 : rm->scale == 2 ? 1 : 0;
    if (rm->base < 0 && rm->index < 0) { put(e, 0x04 | (rf << 3)); put(e, 0x25); put32(e, d); return 1; }
    if (rm->base < 0) { put(e, 0x04 | (rf << 3)); put(e, (scale << 6) | ((rm->index & 7) << 3) | 5); put32(e, d); return 1; }
    int mod = (d == 0 && (rm->base & 7) != 5) ? 0 : fits8(d) ? 1 : 2;
    if (rm->index >= 0 || (rm->base & 7) == 4) {
        put(e, (mod << 6) | (rf << 3) | 4);
        put(e, (scale << 6) | (((rm->index >= 0 ? rm->index : 4) & 7) << 3) | (rm->base & 7));
    } else put(e, (mod << 6) | (rf << 3) | (rm->base & 7));
    if (mod == 1) put(e, (int)(d & 255)); else if (mod == 2) put32(e, d);
    return 1;
}
static void emit_bytes(struct Asm* a, const void* data, sdc_size n) {
    if (a->cur == SEC_BSS) {
        const sdc_u8* p = data;
        for (sdc_size i = 0; i < n; i++) if (p[i]) { error(a, "data in .bss (use resb)", 0); break; }
    } else if (a->final) sdc_buf_put(&a->sec[a->cur], data, n);
    a->size[a->cur] += n;
}
static void add_reloc(struct Asm* a, sdc_size offset, sdc_i64 addend) {
    if (!a->final) return;
    if (sdc_grow((void**)&a->rels, &a->caprels, a->nrels + 1, sizeof(struct Rel))) return;
    a->rels[a->nrels].offset = offset; a->rels[a->nrels].addend = addend; a->nrels++;
}
static void finish(struct Asm* a, struct Enc* e) {
    sdc_size start = here(a);
    if (e->rip_at >= 0) {
        sdc_i64 v = e->rip_target - (sdc_i64)(start + (sdc_size)e->n);
        for (int i = 0; i < 4; i++) e->b[e->rip_at + i] = (sdc_u8)(v >> (8 * i));
    }
    if (e->rel8_at >= 0) {
        sdc_i64 v = e->rel8_target - (sdc_i64)(start + (sdc_size)e->n);
        if (!fits8(v)) error(a, "short jump out of range (-128..127)", 0);
        e->b[e->rel8_at] = (sdc_u8)v;
    }
    if (e->abs_at >= 0) add_reloc(a, start + (sdc_size)e->abs_at, e->abs_addend);
    if (a->cur == SEC_BSS) { error(a, "instructions in .bss", 0); return; }
    emit_bytes(a, e->b, (sdc_size)e->n);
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
    int s = x->size ? x->size : y ? y->size : 0;
    if (y && y->kind != OP_IMM && x->size && y->size && x->size != y->size) { error(a, "operand sizes do not match", 0); return 0; }
    if (!s) error(a, "operation size not specified (add byte/word/dword/qword)", 0);
    return s;
}
static int check_imm(struct Asm* a, struct Op* o, int size) {
    if (o->imm.rel && !o->imm.unknown) { error(a, "a label address needs a 64-bit mov (mov r64, label)", 0); return 0; }
    sdc_i64 v = o->imm.v;
    if (size == 1 && (v < -128 || v > 255)) error(a, "byte value out of range", 0);
    if (size == 2 && (v < -32768 || v > 65535)) error(a, "word value out of range", 0);
    if (size >= 4 && (v < -2147483648LL || v > (size == 4 ? 4294967295LL : 2147483647LL))) error(a, "value does not fit in 32 bits", 0);
    return 1;
}

static void enc_init(struct Enc* e) { sdc_fill(e, 0, sizeof(*e)); e->rip_at = e->abs_at = e->rel8_at = -1; }

/* Returns 0 if the mnemonic is unknown. */
static int instruction(struct Asm* a, const char* m, struct Op* ops, int count, int prefix) {
    struct Enc e; enc_init(&e);
    if (prefix) put(&e, prefix);
    struct Op* x = count > 0 ? &ops[0] : 0;
    struct Op* y = count > 1 ? &ops[1] : 0;
    sdc_u8 op[3];
    /* -- no operands -- */
    static const struct { const char* name; sdc_u8 bytes[3]; int n; } simple[] = {
        {"ret",{0xc3},1},{"nop",{0x90},1},{"hlt",{0xf4},1},{"int3",{0xcc},1},{"leave",{0xc9},1},
        {"cqo",{0x48,0x99},2},{"cdq",{0x99},1},{"cdqe",{0x48,0x98},2},{"cwde",{0x98},1},{"cbw",{0x66,0x98},2},
        {"syscall",{0x0f,0x05},2},{"ud2",{0x0f,0x0b},2},{"cld",{0xfc},1},{"std",{0xfd},1},{"clc",{0xf8},1},
        {"stc",{0xf9},1},{"cmc",{0xf5},1},{"pause",{0xf3,0x90},2},{"cpuid",{0x0f,0xa2},2},{"rdtsc",{0x0f,0x31},2},
        {"pushfq",{0x9c},1},{"popfq",{0x9d},1},{"pushf",{0x9c},1},{"popf",{0x9d},1},
        {"movsb",{0xa4},1},{"movsw",{0x66,0xa5},2},{"movsd",{0xa5},1},{"movsq",{0x48,0xa5},2},
        {"stosb",{0xaa},1},{"stosw",{0x66,0xab},2},{"stosd",{0xab},1},{"stosq",{0x48,0xab},2},
        {"lodsb",{0xac},1},{"lodsq",{0x48,0xad},2},{"scasb",{0xae},1},{"cmpsb",{0xa6},1}};
    for (unsigned i = 0; i < sizeof(simple) / sizeof(simple[0]); i++) if (sdc_streq(m, simple[i].name)) {
        if (count && !(sdc_streq(m, "ret") && count == 1)) { error(a, "unexpected operand", m); return 1; }
        if (sdc_streq(m, "ret") && count == 1) { put(&e, 0xc2); put16(&e, x->imm.v); finish(a, &e); return 1; }
        for (int k = 0; k < simple[i].n; k++) put(&e, simple[i].bytes[k]);
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "int")) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "int needs an immediate", 0); return 1; }
        put(&e, 0xcd); put(&e, (int)(x->imm.v & 255)); finish(a, &e); return 1;
    }
    /* -- ALU -- */
    static const char* const alu[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
    for (int n = 0; n < 8; n++) if (sdc_streq(m, alu[n])) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        if (y->kind == OP_IMM) {
            if (x->kind == OP_IMM) { error(a, "invalid operands", m); return 1; }
            int s = op_size(a, x, 0); if (!s || !check_imm(a, y, s)) return 1;
            if (s == 1) { op[0] = 0x80; encode(a, &e, s, op, 1, n, 0, x); put(&e, (int)y->imm.v); }
            else if (fits8(y->imm.v) && !y->imm.unknown) { op[0] = 0x83; encode(a, &e, s, op, 1, n, 0, x); put(&e, (int)y->imm.v); }
            else { op[0] = 0x81; encode(a, &e, s, op, 1, n, 0, x); put_imm(&e, y->imm.v, s == 2 ? 2 : 4); }
        } else if (y->kind == OP_REG) {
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
        if (y->kind == OP_IMM && x->kind == OP_REG) {
            int s = x->size;
            if (s == 8 && (y->imm.rel || y->imm.unknown)) {          /* absolute address: imm64 + relocation */
                if (y->imm.rel > 1 || y->imm.rel < 0) { error(a, "bad label arithmetic", 0); return 1; }
                op[0] = (sdc_u8)(0xb8 + (x->reg & 7)); encode(a, &e, 8, op, 1, 0, 0, 0);
                if (x->reg & 8) { e.b[e.n - 2] |= 1; }
                e.abs_at = e.n; e.abs_addend = y->imm.v; put64(&e, 0);
            } else if (s == 8 && !fits32(y->imm.v)) {
                op[0] = (sdc_u8)(0xb8 + (x->reg & 7)); encode(a, &e, 8, op, 1, 0, 0, 0);
                if (x->reg & 8) e.b[e.n - 2] |= 1;
                put64(&e, y->imm.v);
            } else if (s == 8) {
                if (y->imm.v >= 0) {                                  /* mov r32, imm zero-extends */
                    struct Op r32 = *x; r32.size = 4;
                    op[0] = (sdc_u8)(0xb8 + (x->reg & 7));
                    if (x->reg & 8) put(&e, 0x41);
                    put(&e, op[0]); put32(&e, y->imm.v);
                    (void)r32;
                } else { op[0] = 0xc7; encode(a, &e, 8, op, 1, 0, 0, x); put32(&e, y->imm.v); }
            } else {
                if (!check_imm(a, y, s)) return 1;
                if (s == 2) put(&e, 0x66);
                if ((x->reg & 8) || x->rex8) put(&e, 0x40 | ((x->reg & 8) ? 1 : 0));
                put(&e, (s == 1 ? 0xb0 : 0xb8) + (x->reg & 7));
                put_imm(&e, y->imm.v, s);
            }
        } else if (y->kind == OP_IMM && x->kind == OP_MEM) {
            int s = op_size(a, x, 0); if (!s || !check_imm(a, y, s)) return 1;
            op[0] = s == 1 ? 0xc6 : 0xc7; encode(a, &e, s, op, 1, 0, 0, x); put_imm(&e, y->imm.v, s == 1 ? 1 : s == 2 ? 2 : 4);
        } else if (y->kind == OP_REG) {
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
        if (count != 2 || x->kind != OP_REG || y->kind == OP_IMM) { error(a, "invalid operands", m); return 1; }
        int from = y->size ? y->size : 0;
        if (from != 1 && from != 2) { error(a, "source must be byte or word", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)((m[3] == 'z' ? 0xb6 : 0xbe) + (from == 2));   /* mov[z|s]x */
        encode(a, &e, x->size, op, 2, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "movsxd")) {
        if (count != 2 || x->kind != OP_REG || x->size != 8 || y->kind == OP_IMM || (y->size && y->size != 4)) { error(a, "movsxd r64, r/m32", 0); return 1; }
        op[0] = 0x63; encode(a, &e, 8, op, 1, x->reg, x, y); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "test")) {
        if (count != 2) { error(a, "two operands expected", m); return 1; }
        if (y->kind == OP_IMM) {
            int s = op_size(a, x, 0); if (!s || !check_imm(a, y, s)) return 1;
            op[0] = s == 1 ? 0xf6 : 0xf7; encode(a, &e, s, op, 1, 0, 0, x); put_imm(&e, y->imm.v, s == 1 ? 1 : s == 2 ? 2 : 4);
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
        if (r->kind != OP_REG || rm->kind == OP_IMM) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, rm, r); if (!s) return 1;
        op[0] = s == 1 ? 0x86 : 0x87; encode(a, &e, s, op, 1, r->reg, r, rm); finish(a, &e); return 1;
    }
    static const char* const unary[8] = {"inc","dec","not","neg","mul","imul","div","idiv"};
    static const int unary_ext[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    for (int n = 0; n < 8; n++) if (sdc_streq(m, unary[n]) && count == 1) {
        if (x->kind == OP_IMM) { error(a, "invalid operand", m); return 1; }
        int s = op_size(a, x, 0); if (!s) return 1;
        op[0] = n < 2 ? (s == 1 ? 0xfe : 0xff) : (s == 1 ? 0xf6 : 0xf7);
        encode(a, &e, s, op, 1, unary_ext[n], 0, x); finish(a, &e); return 1;
    }
    if (sdc_streq(m, "imul") && (count == 2 || count == 3)) {
        struct Op* src = y; struct Op* imm = count == 3 ? &ops[2] : 0;
        if (count == 2 && y->kind == OP_IMM) { imm = y; src = x; }
        if (x->kind != OP_REG || x->size == 1 || src->kind == OP_IMM) { error(a, "invalid operands", m); return 1; }
        if (!imm) { op[0] = 0x0f; op[1] = 0xaf; encode(a, &e, x->size, op, 2, x->reg, x, src); }
        else if (fits8(imm->imm.v)) { op[0] = 0x6b; encode(a, &e, x->size, op, 1, x->reg, x, src); put(&e, (int)imm->imm.v); }
        else { op[0] = 0x69; encode(a, &e, x->size, op, 1, x->reg, x, src); put_imm(&e, imm->imm.v, x->size == 2 ? 2 : 4); }
        finish(a, &e); return 1;
    }
    static const struct { const char* name; int ext; } shifts[] = {{"rol",0},{"ror",1},{"rcl",2},{"rcr",3},{"shl",4},{"sal",4},{"shr",5},{"sar",7}};
    for (unsigned n = 0; n < sizeof(shifts) / sizeof(shifts[0]); n++) if (sdc_streq(m, shifts[n].name)) {
        if (count == 1) { struct Op one = {0}; one.kind = OP_IMM; one.imm.v = 1; ops[1] = one; y = &ops[1]; count = 2; }
        if (count != 2 || x->kind == OP_IMM) { error(a, "invalid operands", m); return 1; }
        int s = op_size(a, x, 0); if (!s) return 1;
        if (y->kind == OP_REG && y->reg == 1 && y->size == 1) { op[0] = s == 1 ? 0xd2 : 0xd3; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); }
        else if (y->kind == OP_IMM && y->imm.v == 1) { op[0] = s == 1 ? 0xd0 : 0xd1; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); }
        else if (y->kind == OP_IMM) { op[0] = s == 1 ? 0xc0 : 0xc1; encode(a, &e, s, op, 1, shifts[n].ext, 0, x); put(&e, (int)(y->imm.v & 255)); }
        else { error(a, "shift count must be an immediate or cl", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "push") || sdc_streq(m, "pop")) {
        int push = m[1] == 'u';
        if (count != 1) { error(a, "one operand expected", m); return 1; }
        if (x->kind == OP_REG) {
            if (x->size != 8) { error(a, "push/pop need a 64-bit register", m); return 1; }
            if (x->reg & 8) put(&e, 0x41);
            put(&e, (push ? 0x50 : 0x58) + (x->reg & 7));
        } else if (x->kind == OP_IMM && push) {
            if (fits8(x->imm.v) && !x->imm.rel) { put(&e, 0x6a); put(&e, (int)x->imm.v); }
            else { if (x->imm.rel) { error(a, "push label: use lea + push", 0); return 1; } put(&e, 0x68); put32(&e, x->imm.v); }
        } else if (x->kind == OP_MEM) {
            if (x->size && x->size != 8) { error(a, "push/pop memory must be qword", m); return 1; }
            op[0] = push ? 0xff : 0x8f; encode(a, &e, 4, op, 1, push ? 6 : 0, 0, x);
        } else { error(a, "invalid operand", m); return 1; }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "call") || sdc_streq(m, "jmp")) {
        int call = m[0] == 'c';
        if (count != 1) { error(a, "one operand expected", m); return 1; }
        if (x->kind == OP_IMM) {
            put(&e, call ? 0xe8 : 0xe9); e.rip_at = e.n; e.rip_target = x->imm.v; put32(&e, 0);
        } else {
            if (x->kind == OP_REG && x->size != 8) { error(a, "call/jmp need a 64-bit register", m); return 1; }
            op[0] = 0xff; encode(a, &e, 4, op, 1, call ? 2 : 4, 0, x);
        }
        finish(a, &e); return 1;
    }
    if (sdc_streq(m, "loop") || sdc_streq(m, "loope") || sdc_streq(m, "loopz") || sdc_streq(m, "loopne") ||
        sdc_streq(m, "loopnz") || sdc_streq(m, "jrcxz")) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "label expected", m); return 1; }
        int code = m[0] == 'j' ? 0xe3 : m[4] == 'n' ? 0xe0 : m[4] ? 0xe1 : 0xe2;
        put(&e, code); e.rel8_at = e.n; e.rel8_target = x->imm.v; put(&e, 0);
        finish(a, &e); return 1;
    }
    if (m[0] == 'j' && cond_code(m + 1) >= 0) {
        if (count != 1 || x->kind != OP_IMM) { error(a, "label expected", m); return 1; }
        put(&e, 0x0f); put(&e, 0x80 + cond_code(m + 1)); e.rip_at = e.n; e.rip_target = x->imm.v; put32(&e, 0);
        finish(a, &e); return 1;
    }
    if (sdc_strneq(m, "set", 3) && cond_code(m + 3) >= 0) {
        if (count != 1 || x->kind == OP_IMM || (x->size && x->size != 1)) { error(a, "setcc needs a byte operand", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)(0x90 + cond_code(m + 3)); encode(a, &e, 1, op, 2, 0, 0, x); finish(a, &e); return 1;
    }
    if (sdc_strneq(m, "cmov", 4) && cond_code(m + 4) >= 0) {
        if (count != 2 || x->kind != OP_REG || x->size == 1 || y->kind == OP_IMM) { error(a, "cmovcc reg, r/m", m); return 1; }
        op[0] = 0x0f; op[1] = (sdc_u8)(0x40 + cond_code(m + 4)); encode(a, &e, x->size, op, 2, x->reg, x, y); finish(a, &e); return 1;
    }
    return 0;
}

/* ---- data -------------------------------------------------------------- */
/* Splits at top-level commas (outside quotes, brackets, parentheses). */
static int split_operands(char* s, char** out, int max) {
    int n = 0, depth = 0; char quote = 0;
    char* start = s;
    for (char* p = s;; p++) {
        if (quote) { if (*p == quote) quote = 0; else if (!*p) break; continue; }
        if (*p == '\'' || *p == '"' || *p == '`') { quote = *p; continue; }
        if (*p == '[' || *p == '(') depth++;
        if (*p == ']' || *p == ')') depth--;
        if (!*p || (*p == ',' && depth == 0)) {
            int end = !*p; *p = 0;
            char* t = start; trim(&t);
            if (*t || n) { if (n < max) out[n++] = t; }
            if (end) break;
            start = p + 1;
        }
    }
    return n;
}
static void data(struct Asm* a, int unit, char* rest) {
    char* items[256];
    int n = split_operands(rest, items, 256);
    if (!n) { error(a, "data expected", 0); return; }
    for (int i = 0; i < n; i++) {
        char* t = items[i];
        if (*t == '\'' || *t == '"' || *t == '`') {
            char q = *t; sdc_size len = sdc_strlen(t);
            if (len < 2 || t[len - 1] != q) { error(a, "unterminated string", t); return; }
            int count = 0;
            if (len == 3 || (q == '`' && len == 4 && t[1] == '\\')) goto number;   /* single character: a number */
            for (char* p = t + 1; p < t + len - 1; p++) {
                int c = (unsigned char)*p;
                if (q == '`' && c == '\\' && p + 1 < t + len - 1) {
                    c = *++p; c = c == 'n' ? 10 : c == 't' ? 9 : c == 'r' ? 13 : c == '0' ? 0 : c == 'e' ? 27 : c;
                }
                sdc_u8 b = (sdc_u8)c; emit_bytes(a, &b, 1); count++;
            }
            while (count % unit) { sdc_u8 z = 0; emit_bytes(a, &z, 1); count++; }
            continue;
        }
    number:;
        int ok; struct Val v = eval(a, t, &ok);
        if (!ok) return;
        if (v.rel && !v.unknown) {
            if (unit != 8 || v.rel != 1) { error(a, "a label address needs dq", t); return; }
            add_reloc(a, here(a), v.v);
            v.v = 0;
        }
        sdc_u8 bytes[8];
        for (int k = 0; k < unit; k++) bytes[k] = (sdc_u8)((sdc_u64)v.v >> (8 * k));
        emit_bytes(a, bytes, (sdc_size)unit);
    }
}

/* ---- lines ------------------------------------------------------------- */
static void assemble_text(struct Asm* a, const char* text, sdc_size size, const char* file);

static const char* builtin_include(const char* name) {
    sdc_size n = sdc_strlen(name);
    const char* base = name;
    for (sdc_size i = 0; i < n; i++) if (name[i] == '/' || name[i] == '\\') base = name + i + 1;
    return sdc_strieq(base, "SDOSAPI.INC") ? base : 0;
}
static void include_file(struct Asm* a, const char* path) {
    if (builtin_include(path)) return;                       /* API_<name> are built in */
    if (a->depth >= 8) { error(a, "includes nested too deeply", path); return; }
    struct Include* inc = 0;
    for (int i = 0; i < a->nincs; i++) if (sdc_streq(a->incs[i].name, path)) inc = &a->incs[i];
    if (!inc) {
        char* data = 0; sdc_size size = 0;
        int rc = sdc_read_file(path, &data, &size);
        if (rc) {   /* try next to the including file */
            char joined[256]; sdc_size n = 0, slash = 0;
            for (const char* f = a->file; f[n]; n++) if (f[n] == '/' || f[n] == '\\') slash = n + 1;
            sdc_size pl = sdc_strlen(path);
            if (slash && slash + pl < sizeof(joined)) {
                sdc_copy(joined, a->file, slash); sdc_copy(joined + slash, path, pl + 1);
                rc = sdc_read_file(joined, &data, &size);
            }
        }
        if (rc) { error(a, "cannot open include file", path); return; }
        if (sdc_grow((void**)&a->incs, &a->capincs, a->nincs + 1, sizeof(struct Include))) return;
        inc = &a->incs[a->nincs++];
        copy_name(inc->name, path, sdc_strlen(path), sizeof(inc->name));
        inc->text = data; inc->size = size;
    }
    const char* file = a->file; int line = a->line;
    a->depth++;
    assemble_text(a, inc->text, inc->size, inc->name);
    a->depth--;
    a->file = file; a->line = line;
}

static int is_directive_word(const char* w) {
    static const char* const words[] = {"db","dw","dd","dq","resb","resw","resd","resq","equ","times"};
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) if (sdc_strieq(w, words[i])) return 1;
    return 0;
}

static void statement(struct Asm* a, char* s, int prefix);

static void line(struct Asm* a, char* s) {
    /* strip the comment */
    char quote = 0;
    for (char* p = s; *p; p++) {
        if (quote) { if (*p == quote) quote = 0; continue; }
        if (*p == '\'' || *p == '"' || *p == '`') quote = *p;
        else if (*p == ';') { *p = 0; break; }
    }
    trim(&s);
    if (!*s) return;
    if (*s == '%') {
        char* p = s + 1; char* w = p; while (is_ident(*p)) p++;
        sdc_size wn = (sdc_size)(p - w);
        while (is_space(*p)) p++;
        if (wn == 6 && sdc_strneq(w, "define", 6)) {
            char* n = p; while (is_ident(*p)) p++;
            sdc_size nn = (sdc_size)(p - n);
            if (!nn) { error(a, "%define needs a name", 0); return; }
            struct Define* d = find_define(a, n, nn);
            if (!d) {
                if (sdc_grow((void**)&a->defs, &a->capdefs, a->ndefs + 1, sizeof(struct Define))) return;
                d = &a->defs[a->ndefs++]; copy_name(d->name, n, nn, sizeof(d->name));
            }
            char* v = p; trim(&v);
            copy_name(d->value, v, sdc_strlen(v), sizeof(d->value));
            return;
        }
        if (wn == 7 && sdc_strneq(w, "include", 7)) {
            char* v = p; trim(&v);
            sdc_size n = sdc_strlen(v);
            if (n >= 2 && (v[0] == '"' || v[0] == '<' || v[0] == '\'') ) { v[n - 1] = 0; v++; }
            include_file(a, v);
            return;
        }
        error(a, "unsupported preprocessor directive", s);
        return;
    }
    if (*s == '[') {                                         /* [bits 64], [section .text] */
        sdc_size n = sdc_strlen(s);
        if (s[n - 1] == ']') { s[n - 1] = 0; s++; trim(&s); }
    }
    statement(a, s, 0);
}

static void statement(struct Asm* a, char* s, int prefix) {
    /* label: */
    char* p = s;
    while (is_ident(*p)) p++;
    if (p > s && *p == ':' && p[1] != ':') {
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
            struct Sym* sym = add_sym(a, name);
            if (!sym) return;
            if (v.rel && !v.unknown) { sym->is_const = 0; }
            if (!sym->defined || sym->value != v.v || !sym->is_const) a->changed = 1;
            sym->defined = 1; sym->is_const = 1; sym->value = v.v; sym->seen_pass = a->pass;
            return;
        }
        define_label(a, s, wn);
        s = after; p = after + sn;
        copy_name(word, s, sn, sizeof(word));
        for (char* w = word; *w; w++) *w = (char)lower(*w);
    }
    char* rest = p; trim(&rest);
    if (sdc_streq(word, "bits")) { if (!sdc_streq(rest, "64")) error(a, "only bits 64 is supported", rest); return; }
    if (sdc_streq(word, "default")) { a->default_rel = sdc_strieq(rest, "rel"); return; }
    if (sdc_streq(word, "cpu") || sdc_streq(word, "use64")) return;
    if (sdc_streq(word, "section") || sdc_streq(word, "segment")) {
        char* n = rest; char* e2 = n; while (*e2 && !is_space(*e2)) e2++; *e2 = 0;
        if (sdc_streq(n, ".text") || sdc_strneq(n, ".text.", 6)) a->cur = SEC_TEXT;
        else if (sdc_streq(n, ".data") || sdc_streq(n, ".rodata") || sdc_strneq(n, ".data.", 6) || sdc_strneq(n, ".rodata.", 8)) a->cur = SEC_DATA;
        else if (sdc_streq(n, ".bss") || sdc_strneq(n, ".bss.", 5)) a->cur = SEC_BSS;
        else error(a, "unknown section (use .text, .data, .rodata or .bss)", n);
        return;
    }
    if (sdc_streq(word, "global")) {
        char* names[64]; int n = split_operands(rest, names, 64);
        for (int i = 0; i < n; i++) {
            char* t = names[i]; char* c = t; while (is_ident(*c)) c++; *c = 0;   /* drop ":function" etc. */
            struct Sym* sym = add_sym(a, t); if (sym) sym->global = 1;
        }
        return;
    }
    if (sdc_streq(word, "extern")) { error(a, "extern symbols are not supported (SDOS apps call the KernelApi)", rest); return; }
    if (sdc_streq(word, "align") || sdc_streq(word, "alignb")) {
        int ok; struct Val v = eval(a, rest, &ok);
        if (!ok) return;
        if (v.v <= 0 || (v.v & (v.v - 1)) || v.v > 4096) { error(a, "alignment must be a power of two up to 4096", rest); return; }
        if ((sdc_size)v.v > a->align) { a->align = (sdc_size)v.v; a->changed = 1; }
        while (a->size[a->cur] % (sdc_size)v.v) {
            sdc_u8 fill = a->cur == SEC_TEXT ? 0x90 : 0;
            emit_bytes(a, &fill, 1);
        }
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
        if (v.rel && !v.unknown) { error(a, "times count must be a number", rest); return; }
        char* body = stmt; trim(&body);
        if (v.v < 0) { if (!v.unknown) error(a, "negative times count", rest); return; }
        sdc_size n = sdc_strlen(body);
        char* copy = sdc_alloc(n + 1);
        if (!copy) return;
        for (sdc_i64 i = 0; i < v.v && i < 16 * 1024 * 1024; i++) { sdc_copy(copy, body, n + 1); statement(a, copy, 0); }
        sdc_free(copy);
        return;
    }
    if (sdc_streq(word, "db") || sdc_streq(word, "dw") || sdc_streq(word, "dd") || sdc_streq(word, "dq")) {
        data(a, word[1] == 'b' ? 1 : word[1] == 'w' ? 2 : word[1] == 'd' ? 4 : 8, rest);
        return;
    }
    if (sdc_strneq(word, "res", 3) && word[4] == 0 && (word[3] == 'b' || word[3] == 'w' || word[3] == 'd' || word[3] == 'q')) {
        int unit = word[3] == 'b' ? 1 : word[3] == 'w' ? 2 : word[3] == 'd' ? 4 : 8;
        int ok; struct Val v = eval(a, rest, &ok);
        if (!ok || v.v < 0) return;
        sdc_size bytes = (sdc_size)v.v * (sdc_size)unit;
        if (a->cur == SEC_BSS) a->size[SEC_BSS] += bytes;
        else { if (a->final) sdc_buf_zero(&a->sec[a->cur], bytes); a->size[a->cur] += bytes; }
        return;
    }
    if (sdc_streq(word, "rep") || sdc_streq(word, "repe") || sdc_streq(word, "repz") ||
        sdc_streq(word, "repne") || sdc_streq(word, "repnz") || sdc_streq(word, "lock")) {
        int pre = word[0] == 'l' ? 0xf0 : (word[3] == 'n' ? 0xf2 : 0xf3);
        if (!*rest) { error(a, "instruction expected after prefix", word); return; }
        statement(a, rest, pre);
        return;
    }
    char* texts[4];
    int count = split_operands(rest, texts, 4);
    struct Op ops[4];
    for (int i = 0; i < count; i++) if (!parse_operand(a, texts[i], &ops[i])) return;
    if (!instruction(a, word, ops, count, prefix)) error(a, "unknown instruction", word);
}

static void assemble_text(struct Asm* a, const char* text, sdc_size size, const char* file) {
    a->file = file; a->line = 0;
    char buffer[1024];
    sdc_size i = 0;
    while (i < size) {
        sdc_size n = 0;
        while (i < size && text[i] != '\n') { if (n < sizeof(buffer) - 1) buffer[n++] = text[i]; i++; }
        i++;
        buffer[n] = 0;
        a->line++;
        if (n == sizeof(buffer) - 1) { error(a, "line too long", 0); continue; }
        line(a, buffer);
    }
}

/* ---- ELF64 ------------------------------------------------------------- */
static void w16(struct SdcBuf* b, sdc_u64 v) { sdc_buf_byte(b, (int)(v & 255)); sdc_buf_byte(b, (int)((v >> 8) & 255)); }
static void w32(struct SdcBuf* b, sdc_u64 v) { w16(b, v & 0xffff); w16(b, (v >> 16) & 0xffff); }
static void w64(struct SdcBuf* b, sdc_u64 v) { w32(b, v & 0xffffffffULL); w32(b, v >> 32); }
static void pad(struct SdcBuf* b, sdc_size align) { while (b->len % align) sdc_buf_byte(b, 0); }
static void section_header(struct SdcBuf* b, sdc_u64 name, sdc_u64 type, sdc_u64 flags, sdc_u64 offset, sdc_u64 size,
                           sdc_u64 link, sdc_u64 info, sdc_u64 align, sdc_u64 entsize) {
    w32(b, name); w32(b, type); w64(b, flags); w64(b, 0); w64(b, offset); w64(b, size);
    w32(b, link); w32(b, info); w64(b, align); w64(b, entsize);
}
static int strtab_add(struct SdcBuf* t, const char* s) { int at = (int)t->len; sdc_buf_str(t, s); sdc_buf_byte(t, 0); return at; }

static void write_elf(struct Asm* a, struct SdcBuf* out) {
    /* image = text + pad + data; bss after it */
    struct SdcBuf image = {0};
    sdc_buf_put(&image, a->sec[SEC_TEXT].data, a->sec[SEC_TEXT].len);
    while (image.len < a->base[SEC_DATA]) sdc_buf_byte(&image, 0);
    sdc_buf_put(&image, a->sec[SEC_DATA].data, a->sec[SEC_DATA].len);
    sdc_size bss = a->size[SEC_BSS];
    /* symbols: null, .text section, locals, then globals */
    struct SdcBuf strtab = {0}, symtab = {0}, shstr = {0}, rela = {0};
    sdc_buf_byte(&strtab, 0);
    for (int i = 0; i < 24; i++) sdc_buf_byte(&symtab, 0);               /* null symbol */
    w32(&symtab, 0); sdc_buf_byte(&symtab, 3); sdc_buf_byte(&symtab, 0); w16(&symtab, 1); w64(&symtab, 0); w64(&symtab, 0);
    int locals = 2;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < a->nsyms; i++) {
            struct Sym* s = &a->syms[i];
            if (!s->defined || s->is_const || s->global != pass) continue;
            int shndx = s->section == SEC_BSS ? 2 : 1;
            sdc_u64 value = (sdc_u64)((sdc_i64)a->base[s->section] + s->value) - (s->section == SEC_BSS ? a->base[SEC_BSS] : 0);
            w32(&symtab, (sdc_u64)strtab_add(&strtab, s->name));
            sdc_buf_byte(&symtab, (pass ? 0x10 : 0x00) | 0);              /* STB_LOCAL/GLOBAL, STT_NOTYPE */
            sdc_buf_byte(&symtab, 0);
            w16(&symtab, bss || s->section != SEC_BSS ? (sdc_u64)shndx : 1);
            w64(&symtab, value); w64(&symtab, 0);
            if (!pass) locals++;
        }
    }
    for (int i = 0; i < a->nrels; i++) {
        w64(&rela, a->rels[i].offset);
        w64(&rela, ((sdc_u64)1 << 32) | 1);                                /* sym 1 (.text), R_X86_64_64 */
        w64(&rela, (sdc_u64)a->rels[i].addend);
    }
    sdc_buf_byte(&shstr, 0);
    int n_text = strtab_add(&shstr, ".text"), n_bss = strtab_add(&shstr, ".bss"), n_symtab = strtab_add(&shstr, ".symtab");
    int n_strtab = strtab_add(&shstr, ".strtab"), n_rela = strtab_add(&shstr, ".rela.text"), n_shstr = strtab_add(&shstr, ".shstrtab");
    /* layout: header, text, symtab, strtab, rela, shstrtab, section headers */
    out->len = 0;
    sdc_buf_zero(out, 64);
    sdc_size text_off = out->len; sdc_buf_put(out, image.data, image.len); pad(out, 8);
    sdc_size sym_off = out->len; sdc_buf_put(out, symtab.data, symtab.len);
    sdc_size str_off = out->len; sdc_buf_put(out, strtab.data, strtab.len); pad(out, 8);
    sdc_size rela_off = out->len; sdc_buf_put(out, rela.data, rela.len);
    sdc_size shstr_off = out->len; sdc_buf_put(out, shstr.data, shstr.len); pad(out, 8);
    sdc_size sh_off = out->len;
    int has_rela = a->nrels > 0;
    int shnum = 6 + has_rela;
    sdc_u64 align = a->align;
    section_header(out, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    section_header(out, (sdc_u64)n_text, 1, 7, text_off, image.len, 0, 0, align, 0);          /* PROGBITS, WAX */
    section_header(out, (sdc_u64)n_bss, 8, 3, text_off + image.len, bss, 0, 0, align, 0);      /* NOBITS, WA */
    section_header(out, (sdc_u64)n_symtab, 2, 0, sym_off, symtab.len, 4, (sdc_u64)locals, 8, 24);
    section_header(out, (sdc_u64)n_strtab, 3, 0, str_off, strtab.len, 0, 0, 1, 0);
    if (has_rela) section_header(out, (sdc_u64)n_rela, 4, 0x40, rela_off, rela.len, 3, 1, 8, 24);
    section_header(out, (sdc_u64)n_shstr, 3, 0, shstr_off, shstr.len, 0, 0, 1, 0);
    /* ELF header */
    struct SdcBuf h = {0};
    sdc_buf_put(&h, "\x7f" "ELF", 4); sdc_buf_byte(&h, 2); sdc_buf_byte(&h, 1); sdc_buf_byte(&h, 1); sdc_buf_zero(&h, 9);
    w16(&h, 1); w16(&h, 62); w32(&h, 1); w64(&h, 0); w64(&h, 0); w64(&h, sh_off);
    w32(&h, 0); w16(&h, 64); w16(&h, 0); w16(&h, 0); w16(&h, 64); w16(&h, (sdc_u64)shnum); w16(&h, (sdc_u64)(shnum - 1));
    if (!out->failed && !h.failed) sdc_copy(out->data, h.data, 64);
    if (h.failed || image.failed || symtab.failed || strtab.failed || rela.failed || shstr.failed) out->failed = 1;
    sdc_buf_free(&h); sdc_buf_free(&image); sdc_buf_free(&symtab); sdc_buf_free(&strtab); sdc_buf_free(&rela); sdc_buf_free(&shstr);
}

/* ---- driver ------------------------------------------------------------ */
static void reset_pass(struct Asm* a) {
    for (int i = 0; i < SEC_COUNT; i++) { a->size[i] = 0; a->sec[i].len = 0; }
    a->cur = SEC_TEXT; a->changed = 0; a->default_rel = 0; a->last_label[0] = 0; a->ndefs = 0; a->nrels = 0;
}
static void layout(struct Asm* a) {
    sdc_size al = a->align;
    sdc_size data = (a->size[SEC_TEXT] + al - 1) / al * al;
    sdc_size bss = (data + a->size[SEC_DATA] + al - 1) / al * al;
    if (data != a->base[SEC_DATA] || bss != a->base[SEC_BSS]) a->changed = 1;
    a->base[SEC_DATA] = data; a->base[SEC_BSS] = bss;
}

int sdc_assemble(const char* source, sdc_size size, const char* name, struct SdcBuf* out, struct SdcBuf* errors) {
    struct Asm a;
    sdc_fill(&a, 0, sizeof(a));
    a.name = name; a.errors = errors; a.align = 16;
    int stable = 0;
    for (a.pass = 1; a.pass <= 12; a.pass++) {
        reset_pass(&a);
        assemble_text(&a, source, size, name);
        int changed = a.changed;
        layout(&a);
        if (!changed && !a.changed && a.pass > 1) { stable = 1; break; }
    }
    a.final = 1; a.pass++;
    reset_pass(&a);
    assemble_text(&a, source, size, name);
    layout(&a);
    if (!stable && !a.error_count) { a.file = name; a.line = 0; error(&a, "label addresses did not settle", 0); }
    struct Sym* start = find_sym(&a, "_start");
    if (!a.error_count && (!start || !start->defined || !start->global)) {
        a.file = name; a.line = 0; error(&a, "no global _start (SDOS apps start at _start: add 'global _start')", 0);
    }
    if (!a.error_count) write_elf(&a, out);
    for (int i = 0; i < SEC_COUNT; i++) { if (a.sec[i].failed) out->failed = 1; sdc_buf_free(&a.sec[i]); }
    if (out->failed && !a.error_count) { a.file = name; a.line = 0; error(&a, "out of memory", 0); }
    for (int i = 0; i < a.nincs; i++) sdc_free(a.incs[i].text);
    if (a.incs) sdc_free(a.incs);
    if (a.syms) sdc_free(a.syms);
    if (a.defs) sdc_free(a.defs);
    if (a.rels) sdc_free(a.rels);
    return a.error_count;
}
