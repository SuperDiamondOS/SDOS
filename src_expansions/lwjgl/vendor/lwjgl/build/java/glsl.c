/* The shading language: glsl.h. In the order of the work: words, the preprocessor, code,
   expressions, functions, statements, declarations, the processor.

   The compiler writes code while it reads. A call of a function reads the function's text again
   with the arguments in place (GLSL has no recursion), so there are no calls in the code. */
#include "glsl.h"
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- words --------------------------------------------------------------------- */
enum { K_END, K_ID = 256, K_INT, K_FLOAT, K_LE, K_GE, K_EQ, K_NE, K_AND, K_OR, K_XOR, K_INC, K_DEC, K_ADDA, K_SUBA, K_MULA, K_DIVA, K_SHL, K_SHR, K_PASTE, K_MODA, K_ANDA, K_ORA, K_XORA, K_SHLA, K_SHRA };
typedef struct { int k, line, first; char* s; float v; int uns; uint32_t u; } Tok;                       /* first: starts a line; uns: written with a u, u is its value */
typedef struct { Tok* t; int n, room; } Toks;
typedef struct Macro { struct Macro* next; char* name; int params, busy, line; char* param[16]; Toks body; } Macro;

typedef struct { char* name; GlslType t; int reg, qual, konst, builtin, flat, at, block, off; float cv; uint32_t cu; int known; float now; } Sym;
enum { Q_NONE, Q_CONST, Q_ATTRIBUTE, Q_VARYING, Q_UNIFORM, Q_IN, Q_OUT, Q_INOUT, Q_OUTPUT };
typedef struct { char* name; GlslType ret, t[24]; int qual[24], n, body, busy; char* pn[24]; } Func;
typedef struct { GlslType t; int reg, idx, lim, lv, swz, konst; uint8_t sw[4]; float cv; Sym* sym; uint32_t cu; int outside; } E;      /* cu: the value of a constant uint; outside: from or for another stage, where uint is a float */

#define TEMP (1 << 20)
#define SYMS 4096
static struct {
    jmp_buf out; char log[2048]; int stage, version, line; void** mem; int mems, mem_room; Macro* macro; Toks t; int p;
    GlslOp* code; int ops, op_room, barrier; int top, high, statics;
    Sym sym[SYMS]; int syms, base, globals; Func* fn; int fns, fn_room; GlslStruct st[64]; int structs; GlslBlock block[32]; int blocks;
    struct { int reg; float v; } con[2048]; int cons;
    int depth, masked, loop, discards; struct { GlslType t; int reg, end, returned, depth; } f; int in_fn; const char* const* attributes; int builtin;
    int simple, snap, zeros; __typeof__(((GlslShader*)0)->zero) zero;
} C;

static void* mem(size_t n) {
    if (C.mems == C.mem_room) { int r = C.mem_room ? C.mem_room * 2 : 256; void** m = realloc(C.mem, (size_t)r * sizeof(void*)); if (!m) longjmp(C.out, 1); C.mem = m; C.mem_room = r; }
    void* p = calloc(1, n ? n : 1); if (!p) longjmp(C.out, 1); C.mem[C.mems++] = p; return p;
}
static char* text(const char* s, size_t n) { char* p = mem(n + 1); memcpy(p, s, n); return p; }
__attribute__((noreturn, format(printf, 1, 2))) static void err(const char* f, ...) {
    va_list a; va_start(a, f); int n = snprintf(C.log, sizeof(C.log), "0:%d: error: ", C.line); vsnprintf(C.log + n, sizeof(C.log) - (size_t)n - 2, f, a); strcat(C.log, "\n"); va_end(a); longjmp(C.out, 1);
}
static void push(Toks* t, Tok k) {
    if (t->n == t->room) { int r = t->room ? t->room * 2 : 16; Tok* n = mem((size_t)r * sizeof(Tok)); if (t->n) memcpy(n, t->t, (size_t)t->n * sizeof(Tok)); t->t = n; t->room = r; }
    if (t->n > 2000000) err("the shader is too long");
    t->t[t->n++] = k;
}
static int is_name(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static Toks words(const char* p) {
    static const struct { char s[3]; int k; } two[] = {{"<=", K_LE}, {">=", K_GE}, {"==", K_EQ}, {"!=", K_NE}, {"&&", K_AND}, {"||", K_OR}, {"^^", K_XOR}, {"++", K_INC}, {"--", K_DEC}, {"+=", K_ADDA}, {"-=", K_SUBA}, {"*=", K_MULA}, {"/=", K_DIVA}, {"%=", K_MODA}, {"&=", K_ANDA}, {"|=", K_ORA}, {"^=", K_XORA}, {"<<", K_SHL}, {">>", K_SHR}, {"##", K_PASTE}};
    Toks o = {0}; int line = 1, first = 1;
    for (;;) {
        C.line = line; Tok t = {.line = line, .first = first};
        if (*p == '\n') { line++; first = 1; p++; continue; }
        if (*p == '\\' && (p[1] == '\n' || (p[1] == '\r' && p[2] == '\n'))) { p += p[1] == '\r' ? 3 : 2; line++; continue; }
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\f' || *p == '\v') { p++; continue; }
        if (*p == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (*p == '/' && p[1] == '*') { p += 2; while (*p && !(*p == '*' && p[1] == '/')) if (*p++ == '\n') { line++; first = 1; } if (!*p) err("a comment does not end"); p += 2; continue; }
        if (!*p) { t.k = K_END; t.first = 1; push(&o, t); return o; }
        const char* q = p;
        if (is_name(*p)) { while (is_name(*p) || is_digit(*p)) p++; t.k = K_ID; t.s = text(q, (size_t)(p - q)); t.v = *p == '('; }      /* 1: for #define NAME( */
        else if (is_digit(*p) || (*p == '.' && is_digit(p[1]))) {
            if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) { t.k = K_INT; char* e; t.u = (uint32_t)strtoul(p, &e, 16); t.v = (float)strtoul(p, &e, 16); p = e; if (*p == 'u' || *p == 'U') { t.uns = 1; p++; } }
            else {
                int f = 0; while (is_digit(*p)) p++; if (*p == '.') { f = 1; p++; while (is_digit(*p)) p++; }
                if ((*p == 'e' || *p == 'E') && (is_digit(p[1]) || ((p[1] == '+' || p[1] == '-') && is_digit(p[2])))) { f = 1; p += 2; while (is_digit(*p)) p++; }
                t.k = f ? K_FLOAT : K_INT; char* s = text(q, (size_t)(p - q)); t.v = !f && s[0] == '0' ? (float)strtoul(s, 0, 8) : strtof(s, 0); if (*p == 'f' || *p == 'F') { t.k = K_FLOAT; t.v = strtof(s, 0); p++; }
                if (t.k == K_INT && (*p == 'u' || *p == 'U')) { t.uns = 1; t.u = (uint32_t)strtoul(s, 0, s[0] == '0' ? 8 : 10); p++; }
            }
            t.s = text(q, (size_t)(p - q));
        } else {
            if ((*p == '<' || *p == '>') && p[1] == *p && p[2] == '=') { t.k = *p == '<' ? K_SHLA : K_SHRA; p += 3; }
            else for (size_t i = 0; i < sizeof(two) / sizeof(two[0]); i++) if (*p == two[i].s[0] && p[1] == two[i].s[1]) { t.k = two[i].k; p += 2; break; }
            if (!t.k) { if (*p < 33 || *p > 126 || strchr("@$`'\"", *p)) err("unexpected character (code %d)", *p & 255); t.k = *p++; }
            t.s = text(q, (size_t)(p - q));
        }
        push(&o, t); first = 0;
    }
}

/* ---- the preprocessor ------------------------------------------------------------ */
static Macro* macro(const char* s) { for (Macro* m = C.macro; m; m = m->next) if (!strcmp(m->name, s)) return m; return 0; }
static void expand(const Tok* in, int n, Toks* out);
/* One word, with the macros in it. Returns how many words were read. */
static int expand1(const Tok* in, int n, Toks* out) {
    Macro* m = in->k == K_ID ? macro(in->s) : 0; Tok t = *in;
    if (in->k == K_ID && !strcmp(in->s, "__LINE__")) { t.k = K_INT; t.v = (float)in->line; push(out, t); return 1; }
    if (in->k == K_ID && !strcmp(in->s, "__FILE__")) { t.k = K_INT; t.v = 0; push(out, t); return 1; }
    if (!m || m->busy || (m->params >= 0 && (n < 2 || in[1].k != '('))) { push(out, t); return 1; }
    Toks arg[16] = {{0}}, body = {0}; int used = 1;
    if (m->params >= 0) {
        int a = 0, deep = 0, i = 2, any = 0;
        for (; i < n; i++) { if (in[i].k == '(') deep++; if (in[i].k == ')' && !deep--) break; if (in[i].k == ',' && !deep) { if (++a >= 16) err("too many arguments for %s", m->name); continue; } any = 1; push(&arg[a], in[i]); }
        if (i == n) err("the arguments of %s do not end", m->name);
        if (a + (any || a || m->params == 1) != m->params) err("%s needs %d arguments", m->name, m->params);
        used = i + 1;
    }
    for (int i = 0; i < m->body.n; i++) {
        Tok b = m->body.t[i]; b.line = in->line; b.first = 0; int p = -1; if (b.k == K_ID) for (int j = 0; j < m->params; j++) if (!strcmp(m->param[j], b.s)) p = j;
        int glue = i + 1 < m->body.n && m->body.t[i + 1].k == K_PASTE, glued = i && m->body.t[i - 1].k == K_PASTE;
        if (b.k == K_PASTE) continue;
        int from = body.n; if (p < 0) push(&body, b); else if (glue || glued) for (int j = 0; j < arg[p].n; j++) push(&body, arg[p].t[j]); else expand(arg[p].t, arg[p].n, &body);
        if (glued && from && body.n > from) {
            char s[256]; if (snprintf(s, sizeof(s), "%s%s", body.t[from - 1].s, body.t[from].s) >= (int)sizeof(s)) err("a name is too long");
            Toks w = words(s); C.line = in->line; body.t[from - 1] = w.t[0]; body.t[from - 1].line = in->line; memmove(&body.t[from], &body.t[from + 1], (size_t)(body.n - from - 1) * sizeof(Tok)); body.n--;
        }
    }
    m->busy = 1; expand(body.t, body.n, out); m->busy = 0; return used;
}
static void expand(const Tok* in, int n, Toks* out) { for (int i = 0; i < n;) i += expand1(in + i, n - i, out); }
/* #if: whole numbers with the operators of C. */
static const Tok* cp; static const Tok* cend;
static long cond(int level) {
    static const struct { int k, level; } ops[] = {{K_OR, 1}, {K_AND, 2}, {'|', 3}, {'^', 4}, {'&', 5}, {K_EQ, 6}, {K_NE, 6}, {'<', 7}, {'>', 7}, {K_LE, 7}, {K_GE, 7}, {K_SHL, 8}, {K_SHR, 8}, {'+', 9}, {'-', 9}, {'*', 10}, {'/', 10}, {'%', 10}};
    if (cp >= cend) err("#if needs an expression");
    long a; int k = cp->k;
    if (k == '!') { cp++; a = !cond(11); } else if (k == '-') { cp++; a = -cond(11); } else if (k == '+') { cp++; a = cond(11); } else if (k == '~') { cp++; a = ~cond(11); }
    else if (k == '(') { cp++; a = cond(0); if (cp >= cend || cp->k != ')') err("#if: ')' is missing"); cp++; } else if (k == K_INT) a = (long)cp++->v; else if (k == K_ID) { cp++; a = 0; } else err("#if: not a whole number");
    for (;;) {
        int l = 0; if (cp < cend) for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) if (ops[i].k == cp->k) l = ops[i].level;
        if (!l || l <= level) return a;
        k = cp++->k; long b = cond(l);
        switch (k) { case K_OR: a = a || b; break; case K_AND: a = a && b; break; case '|': a |= b; break; case '^': a ^= b; break; case '&': a &= b; break; case K_EQ: a = a == b; break; case K_NE: a = a != b; break; case '<': a = a < b; break; case '>': a = a > b; break;
            case K_LE: a = a <= b; break; case K_GE: a = a >= b; break; case K_SHL: a = (long)((unsigned long)a << (b & 63)); break; case K_SHR: a >>= b & 63; break; case '+': a += b; break; case '-': a -= b; break; case '*': a *= b; break; default: if (!b) err("#if: division by zero"); if (k == '/') a /= b; else a %= b; }
    }
}
static int condition(const Tok* t, int n) {
    Toks a = {0}, b = {0};
    for (int i = 0; i < n; i++) if (t[i].k == K_ID && !strcmp(t[i].s, "defined")) { int par = i + 1 < n && t[i + 1].k == '('; i += 1 + par; if (i >= n || t[i].k != K_ID) err("defined needs a name"); Tok k = t[i]; k.k = K_INT; k.v = macro(k.s) != 0; push(&a, k); i += par; } else push(&a, t[i]);
    expand(a.t, a.n, &b); cp = b.t; cend = b.t + b.n; long v = cond(0); if (cp != cend) err("#if: unexpected %s", cp->s); return v != 0;
}
static void define(const char* name, float v) { Macro* m = mem(sizeof(*m)); m->name = text(name, strlen(name)); m->params = -1; Tok t = {.k = K_INT, .v = v, .s = (char*)"1"}; push(&m->body, t); m->next = C.macro; C.macro = m; }
static void preprocess(const char* source, Toks* out) {
    Toks in = words(source); int on[64], taken[64], d = 0; on[0] = 1; taken[0] = 1;
    for (int i = 0; in.t[i].k != K_END;) {
        int e = i + 1; C.line = in.t[i].line;
        if (in.t[i].k != '#' || !in.t[i].first) {      /* up to the next line that is for the preprocessor */
            while (in.t[e].k != K_END && !(in.t[e].k == '#' && in.t[e].first)) e++;
            if (on[d]) expand(&in.t[i], e - i, out);
            i = e; continue;
        }
        while (!in.t[e].first) e++;
        const Tok* a = &in.t[i + 1]; int n = e - i - 1; i = e; if (!n) continue;
        const char* w = a->k == K_ID ? a->s : "";
        if (!strcmp(w, "ifdef") || !strcmp(w, "ifndef") || !strcmp(w, "if")) {
            if (++d == 64) err("too many #if in one another");
            int v = 0; if (on[d - 1]) { if (w[2]) { if (n < 2 || a[1].k != K_ID) err("#%s needs a name", w); v = (macro(a[1].s) != 0) == (w[2] == 'd'); } else v = condition(a + 1, n - 1); }
            on[d] = v; taken[d] = v || !on[d - 1]; continue;
        }
        if (!strcmp(w, "elif") || !strcmp(w, "else")) { if (!d) err("#%s without #if", w); int v = !taken[d] && (w[2] == 's' || condition(a + 1, n - 1)); on[d] = v; taken[d] |= v; continue; }
        if (!strcmp(w, "endif")) { if (!d--) err("#endif without #if"); continue; }
        if (!on[d]) continue;
        if (!strcmp(w, "define")) {
            if (n < 2 || a[1].k != K_ID) err("#define needs a name");
            Macro* m = mem(sizeof(*m)); m->name = a[1].s; m->params = -1; int k = 2; if (macro(m->name) && !strncmp(m->name, "GL_", 3)) err("%s cannot be defined", m->name);
            if (k < n && a[k].k == '(' && a[1].v == 1) { m->params = 0; for (k++; k < n && a[k].k != ')'; k++) { if (a[k].k == ',') continue; if (a[k].k != K_ID || m->params == 16) err("wrong parameters of %s", m->name); m->param[m->params++] = a[k].s; } k++; }
            for (; k < n; k++) push(&m->body, a[k]);
            m->next = C.macro; C.macro = m;
        } else if (!strcmp(w, "undef")) { if (n > 1) for (Macro** m = &C.macro; *m; m = &(*m)->next) if (a[1].k == K_ID && !strcmp((*m)->name, a[1].s)) { *m = (*m)->next; if (!macro(a[1].s)) break; m = &C.macro; if (!*m) break; } }
        else if (!strcmp(w, "error")) { char s[512] = ""; for (int k = 1; k < n; k++) { strncat(s, a[k].s, sizeof(s) - strlen(s) - 2); strcat(s, " "); } err("#error %s", s); }
        else if (!strcmp(w, "version")) { C.version = n > 1 ? (int)a[1].v : 0; if (C.version != 110 && C.version != 120 && C.version != 130 && C.version != 140 && C.version != 150 && C.version != 330) err("version %d of the language is not supported (110 to 150 and 330 are)", C.version); for (Macro* m = C.macro; m; m = m->next) if (!strcmp(m->name, "__VERSION__")) m->body.t[0].v = (float)C.version; }
        else if (!strcmp(w, "extension")) { if (n > 3 && a[3].k == K_ID && !strcmp(a[3].s, "require") && strcmp(a[1].s, "GL_ARB_shader_texture_lod") && strcmp(a[1].s, "GL_ARB_separate_shader_objects") && strcmp(a[1].s, "GL_ARB_explicit_attrib_location") && strcmp(a[1].s, "GL_ARB_uniform_buffer_object")) err("the extension %s is not supported", a[1].s); }
        else if (strcmp(w, "pragma") && strcmp(w, "line")) err("unknown directive #%s", a->s);
    }
    if (d) err("#endif is missing");
}

/* ---- code -------------------------------------------------------------------------- */
enum { OP_NOP, OP_MOV, OP_MOVM, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_IDIV, OP_MAD, OP_LT, OP_LE, OP_EQ, OP_NE, OP_AND, OP_OR, OP_XOR, OP_NOT, OP_SEL, OP_MIN, OP_MAX, OP_NEG, OP_ABS, OP_FLOOR, OP_CEIL, OP_FRACT, OP_TRUNC, OP_SIGN,
       OP_SQRT, OP_RSQ, OP_EXP2, OP_LOG2, OP_EXP, OP_LOG, OP_POW, OP_SIN, OP_COS, OP_TAN, OP_ASIN, OP_ACOS, OP_ATAN, OP_ATAN2, OP_MOD, OP_DOT, OP_DDX, OP_DDY, OP_LOADI, OP_STOREI, OP_TEX, OP_BITS, OP_UINT, OP_FTOU, OP_UTOF, OP_UTOI,
       OP_IF, OP_ELSE, OP_ENDIF, OP_LOOP, OP_WHILE, OP_BREAK, OP_CONT, OP_NEXT, OP_ENDLOOP, OP_CALLB, OP_RET, OP_CALLE, OP_DISCARD, OP_END, OP_X64 };
static GlslOp* emit(int op, int n, int d, int a, int b, int c) {
    if (C.ops == C.op_room) { int r = C.op_room ? C.op_room * 2 : 1024; if (r > 1 << 20) err("the shader is too long"); GlslOp* p = realloc(C.code, (size_t)r * sizeof(GlslOp)); if (!p) longjmp(C.out, 1); C.code = p; C.op_room = r; }
    GlslOp* o = &C.code[C.ops++]; *o = (GlslOp){(uint8_t)op, (uint8_t)n, 0, 0, d, a, b, c}; if (op >= OP_IF) C.barrier = C.ops; return o;
}
static int temp(int n) { int r = C.top; C.top += n; if (C.top > C.high) C.high = C.top; if (C.top > 1 << 18) err("too many variables"); return TEMP + r; }
static int fixed(int n) { int r = C.statics; C.statics += n; if (C.statics > 1 << 16) err("too many variables"); return r; }
static int constant_u(uint32_t v) {
    for (int i = 0; i < C.cons; i++) if (!memcmp(&C.con[i].v, &v, 4)) return C.con[i].reg;
    if (C.cons == 2048) err("too many constants");
    C.con[C.cons].reg = fixed(1); memcpy(&C.con[C.cons].v, &v, 4); return C.con[C.cons++].reg;
}
static int constant(float v) { uint32_t u; memcpy(&u, &v, 4); return constant_u(u); }
#define REAL(n) ((GlslType){GB_FLOAT, (uint8_t)(n), 1, 0, 0})
static int elem(GlslType t) { return t.base == GB_STRUCT ? C.st[t.st].size : t.base == GB_VOID ? 0 : t.rows * t.cols; }
static int size_of(GlslType t) { return elem(t) * (t.array > 0 ? t.array : 1); }
static int same(GlslType a, GlslType b) { return a.base == b.base && a.rows == b.rows && a.cols == b.cols && a.array == b.array && (a.base != GB_STRUCT || a.st == b.st); }
static int plain(GlslType t) { return t.base >= GB_FLOAT && t.base <= GB_BOOL && !t.array; }
static int scalar(GlslType t) { return plain(t) && t.rows == 1 && t.cols == 1; }
static void move(int d, int a, int n, int masked) { for (int i = 0; i < n; i += 64) emit(masked ? OP_MOVM : OP_MOV, n - i < 64 ? n - i : 64, d + i, a + i, 0, 0); }
static E value(GlslType t, int reg) { E e; memset(&e, 0, sizeof(e)); e.t = t; e.reg = reg; e.idx = -1; return e; }
static E number(float v, int base) { E e = value((GlslType){(uint8_t)base, 1, 1, 0, 0}, constant(v)); e.konst = 1; e.cv = v; return e; }
static E unsigned_(uint32_t v) { E e = value((GlslType){GB_UINT, 1, 1, 0, 0}, constant_u(v)); e.konst = 1; e.cu = v; e.cv = (float)v; return e; }
static int op1(int op, int n, int a);
static int load_(E* e);
/* The registers of a value, one after the other. */
static int load(E* e) { int r = load_(e); return e->outside && e->t.base == GB_UINT ? op1(OP_FTOU, size_of(e->t), r) : r; }
static int load_(E* e) {
    int n = size_of(e->t);
    if (e->idx < 0) {
        if (!e->swz) return e->reg;
        int run = 1; for (int i = 1; i < n; i++) run &= e->sw[i] == e->sw[0] + i;
        if (run) return e->reg + e->sw[0];
        int t = temp(n); for (int i = 0; i < n; i++) emit(OP_MOV, 1, t + i, e->reg + e->sw[i], 0, 0);
        return t;
    }
    int t = temp(n); for (int i = 0; i < n; i++) { GlslOp* o = emit(OP_LOADI, 1, t + i, e->reg + (e->swz ? e->sw[i] : i), e->idx, e->lim); (void)o; }
    return t;
}
static void store(E* e, int src) {
    int n = size_of(e->t), m = C.masked;
    if (!e->lv) err("this cannot be assigned to"); if (e->sym) e->sym->known = 0;
    if (e->outside && e->t.base == GB_UINT) src = op1(OP_UTOF, n, src);
    if (e->idx >= 0) { for (int i = 0; i < n; i++) emit(OP_STOREI, 1, e->reg + (e->swz ? e->sw[i] : i), src + i, e->idx, e->lim); return; }
    if (e->swz) { for (int i = 0; i < n; i++) for (int j = 0; j < i; j++) if (e->sw[i] == e->sw[j]) err("the same component is assigned twice"); int t = src; if (n > 1) { t = temp(n); move(t, src, n, 0); } for (int i = 0; i < n; i++) emit(m ? OP_MOVM : OP_MOV, 1, e->reg + e->sw[i], t + i, 0, 0); return; }
    /* The last instruction may write to the right place at once. Only once: what it wrote to is a variable then, and "b = a" must not take the value away from a. */
    GlslOp* o = C.ops > C.barrier ? &C.code[C.ops - 1] : 0;
    if (!m && o && src >= TEMP && o->d == src && o->n == n && o->op >= OP_ADD && o->op <= OP_MOD && !(o->a < e->reg + n && o->a + n > e->reg) && !(o->b < e->reg + n && o->b + n > e->reg) && !(o->c < e->reg + n && o->c + n > e->reg)) { o->d = e->reg; C.barrier = C.ops; return; }
    move(e->reg, src, n, m);
}
static int op3(int op, int n, int a, int wa, int b, int wb, int c) { int d = temp(n); GlslOp* o = emit(op, n, d, a, b, c); o->ba = wa != 0; o->bb = wb != 0; return d; }     /* wa, wb: one register for all */
static int op2(int op, int n, int a, int wa, int b, int wb) { return op3(op, n, a, wa, b, wb, 0); }
static int op1(int op, int n, int a) { return op3(op, n, a, 0, 0, 0, 0); }
static int dot(int a, int b, int n) { int d = temp(1); emit(OP_DOT, 1, d, a, b, n); return d; }

/* ---- expressions ------------------------------------------------------------------- */
#define T (C.t.t[C.p])
static int peek(int k) { return T.k == k; }
static void next(void) { C.line = T.line; if (T.k != K_END) C.p++; C.line = T.line; }
static int take(int k) { if (T.k != k) return 0; next(); return 1; }
static void want(int k) { if (take(k)) return; if (k == K_ID) err("a name is expected before %s", T.s ? T.s : "the end"); err("'%c' is expected before %s", k, T.s ? T.s : "the end"); }
static int word(const char* s) { return T.k == K_ID && !strcmp(T.s, s); }
static int take_word(const char* s) { if (!word(s)) return 0; next(); return 1; }
static Sym* find(const char* s) {
    for (int i = C.syms - 1; i >= C.base; i--) if (!strcmp(C.sym[i].name, s)) return &C.sym[i];
    int g = C.in_fn ? C.globals : C.base; for (int i = g - 1; i >= 0; i--) if (!strcmp(C.sym[i].name, s)) return &C.sym[i];
    return 0;
}
static Sym* add_sym(const char* name, GlslType t, int qual) { if (C.syms == SYMS) err("too many names"); Sym* s = &C.sym[C.syms++]; memset(s, 0, sizeof(*s)); s->name = (char*)name; s->t = t; s->qual = qual; s->reg = s->at = -1; s->builtin = C.builtin; return s; }
static E expression(void); static E assignment(void); static E unary(void);
static int type_word(GlslType* o) {
    static const struct { const char* s; GlslType t; } names[] = {{"void", {GB_VOID, 1, 1, 0, 0}}, {"float", {GB_FLOAT, 1, 1, 0, 0}}, {"int", {GB_INT, 1, 1, 0, 0}}, {"bool", {GB_BOOL, 1, 1, 0, 0}}, {"vec2", {GB_FLOAT, 2, 1, 0, 0}}, {"vec3", {GB_FLOAT, 3, 1, 0, 0}}, {"vec4", {GB_FLOAT, 4, 1, 0, 0}},
        {"ivec2", {GB_INT, 2, 1, 0, 0}}, {"ivec3", {GB_INT, 3, 1, 0, 0}}, {"ivec4", {GB_INT, 4, 1, 0, 0}}, {"bvec2", {GB_BOOL, 2, 1, 0, 0}}, {"bvec3", {GB_BOOL, 3, 1, 0, 0}}, {"bvec4", {GB_BOOL, 4, 1, 0, 0}}, {"mat2", {GB_FLOAT, 2, 2, 0, 0}}, {"mat3", {GB_FLOAT, 3, 3, 0, 0}}, {"mat4", {GB_FLOAT, 4, 4, 0, 0}},
        {"mat2x2", {GB_FLOAT, 2, 2, 0, 0}}, {"mat2x3", {GB_FLOAT, 3, 2, 0, 0}}, {"mat2x4", {GB_FLOAT, 4, 2, 0, 0}}, {"mat3x2", {GB_FLOAT, 2, 3, 0, 0}}, {"mat3x3", {GB_FLOAT, 3, 3, 0, 0}}, {"mat3x4", {GB_FLOAT, 4, 3, 0, 0}}, {"mat4x2", {GB_FLOAT, 2, 4, 0, 0}}, {"mat4x3", {GB_FLOAT, 3, 4, 0, 0}}, {"mat4x4", {GB_FLOAT, 4, 4, 0, 0}},
        {"uint", {GB_UINT, 1, 1, 0, 0}}, {"uvec2", {GB_UINT, 2, 1, 0, 0}}, {"uvec3", {GB_UINT, 3, 1, 0, 0}}, {"uvec4", {GB_UINT, 4, 1, 0, 0}},
        {"sampler1D", {GB_1D, 1, 1, 0, 0}}, {"sampler2D", {GB_2D, 1, 1, 0, 0}}, {"sampler3D", {GB_3D, 1, 1, 0, 0}}, {"samplerCube", {GB_CUBE, 1, 1, 0, 0}}, {"sampler1DShadow", {GB_1DS, 1, 1, 0, 0}}, {"sampler2DShadow", {GB_2DS, 1, 1, 0, 0}}, {"samplerBuffer", {GB_BUF, 1, 1, 0, 0}}, {"isamplerBuffer", {GB_IBUF, 1, 1, 0, 0}}, {"usamplerBuffer", {GB_UBUF, 1, 1, 0, 0}}};
    if (T.k != K_ID) return 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(names[i].s, T.s)) { *o = names[i].t; return 1; }
    Sym* v = find(T.s); if (v) return 0;                        /* a variable hides a structure */
    for (int i = C.structs - 1; i >= 0; i--) if (!strcmp(C.st[i].name, T.s)) { *o = (GlslType){GB_STRUCT, 1, 1, (int16_t)i, 0}; return 1; }
    return 0;
}
static const char* type_name(GlslType t) {
    static char b[4][64]; static int k; char* s = b[k = (k + 1) & 3]; static const char* const n[] = {"void", "float", "int", "uint", "bool", "sampler1D", "sampler2D", "sampler3D", "samplerCube", "sampler1DShadow", "sampler2DShadow", "samplerBuffer", "isamplerBuffer", "usamplerBuffer"};
    if (t.base == GB_STRUCT) snprintf(s, 48, "%s", C.st[t.st].name); else if (t.cols > 1) snprintf(s, 48, t.cols == t.rows ? "mat%d" : "mat%dx%d", t.cols, t.rows); else if (t.rows > 1) snprintf(s, 48, "%svec%d", t.base == GB_INT ? "i" : t.base == GB_UINT ? "u" : t.base == GB_BOOL ? "b" : "", t.rows); else snprintf(s, 48, "%s", n[t.base]);
    if (t.array) strcat(s, "[]"); return s;
}
static void need_plain(const E* e) { if (!plain(e->t)) err("%s cannot be used in a calculation", type_name(e->t)); }
static uint32_t uint_of(int k, uint32_t a, uint32_t b) {
    switch (k) { case '+': return a + b; case '-': return a - b; case '*': return a * b; case '/': return b ? a / b : 0; case '%': return b ? a % b : 0; case '&': return a & b; case '|': return a | b; case '^': return a ^ b;
        case K_SHL: return a << (b & 31); case K_SHR: return a >> (b & 31); case '<': return a < b; case K_LE: return a <= b; case K_EQ: return a == b; case K_NE: return a != b; case 'm': return a < b ? a : b; default: return a > b ? a : b; }      /* m, M: min and max */
}
/* The value as another kind of number. */
static int cast(int reg, int n, int from, int to) {
    if (from == to) return reg;
    if (to == GB_UINT) return op1(OP_FTOU, n, reg);
    if (from == GB_UINT) return to == GB_BOOL ? op3(OP_UINT, n, reg, 0, constant_u(0), n > 1, K_NE) : op1(to == GB_INT ? OP_UTOI : OP_UTOF, n, reg);
    if (to == GB_INT && from == GB_FLOAT) return op1(OP_TRUNC, n, reg);
    if (to == GB_BOOL) return op2(OP_NE, n, reg, 0, constant(0), n > 1);
    return reg;
}
static E as(E e, int to) {
    int from = e.t.base; if (from == to || !plain(e.t)) return e;
    if (e.konst) return to == GB_UINT ? unsigned_((uint32_t)(int64_t)e.cv) : from == GB_UINT ? number(to == GB_INT ? (float)(int32_t)e.cu : to == GB_BOOL ? e.cu != 0 : (float)e.cu, to) : number(to == GB_INT ? truncf(e.cv) : to == GB_BOOL ? e.cv != 0 : e.cv, to);
    GlslType t = e.t; t.base = (uint8_t)to; int r = cast(load(&e), size_of(t), from, to); return value(t, r);
}
/* May a value be given to a variable of that type? The two kinds of whole numbers are not told apart here. */
static int fits(GlslType from, GlslType to) { return same(from, to) || (plain(from) && plain(to) && from.rows == to.rows && from.cols == to.cols && from.base != GB_BOOL && to.base != GB_BOOL && (from.base != GB_FLOAT)); }
/* Two operands: both uint if one is and the other is no float; a uint next to a float becomes one. Returns whether they are uint. */
static int alike(E* a, E* b) {
    if (!plain(a->t) || !plain(b->t) || (a->t.base != GB_UINT && b->t.base != GB_UINT)) return 0;
    int to = a->t.base == GB_FLOAT || b->t.base == GB_FLOAT ? GB_FLOAT : GB_UINT; *a = as(*a, to); *b = as(*b, to); return to == GB_UINT;
}
static E uint_op(int k, E a, E b) {
    int sa = scalar(a.t), sb = scalar(b.t), truth_ = k == '<' || k == K_LE || k == K_EQ || k == K_NE; if (a.konst && b.konst) { uint32_t v = uint_of(k, a.cu, b.cu); return truth_ ? number((float)v, GB_BOOL) : unsigned_(v); }
    if (!sa && !sb && a.t.rows != b.t.rows) err("%s and %s do not fit", type_name(a.t), type_name(b.t));
    GlslType t = sa ? b.t : a.t; if (truth_) t.base = GB_BOOL; int n = size_of(t), ra = load(&a), rb = load(&b); return value(t, op3(OP_UINT, n, ra, sa && n > 1, rb, sb && n > 1, k));
}
static E arith(int k, E a, E b) {
    need_plain(&a); need_plain(&b); if (a.t.base == GB_BOOL || b.t.base == GB_BOOL) err("truth values cannot be used in a calculation");
    if (alike(&a, &b)) return uint_op(k, a, b);
    int base = a.t.base == GB_INT && b.t.base == GB_INT ? GB_INT : GB_FLOAT, sa = scalar(a.t), sb = scalar(b.t);
    if (a.konst && b.konst) { float x = a.cv, y = b.cv, r = k == '+' ? x + y : k == '-' ? x - y : k == '*' ? x * y : base == GB_INT ? (y != 0 ? truncf(x / y) : 0) : x / y; return number(r, base); }
    int ra = load(&a), rb = load(&b);
    if (k == '*' && !sa && !sb && (a.t.cols > 1 || b.t.cols > 1)) {
        if (b.t.cols == 1 && a.t.cols > 1) {                 /* matrix * vector: a sum of columns */
            if (a.t.cols != b.t.rows) err("%s * %s does not fit", type_name(a.t), type_name(b.t));
            int r = op2(OP_MUL, a.t.rows, ra, 0, rb, 1); for (int i = 1; i < a.t.cols; i++) r = op3(OP_MAD, a.t.rows, ra + i * a.t.rows, 0, rb + i, 1, r);
            return value(REAL(a.t.rows), r);
        }
        if (a.t.cols == 1) { if (a.t.rows != b.t.rows) err("%s * %s does not fit", type_name(a.t), type_name(b.t)); int r = temp(b.t.cols); for (int i = 0; i < b.t.cols; i++) emit(OP_DOT, 1, r + i, ra, rb + i * b.t.rows, a.t.rows); return value(REAL(b.t.cols), r); }
        if (a.t.cols != b.t.rows) err("%s * %s does not fit", type_name(a.t), type_name(b.t));
        GlslType t = {GB_FLOAT, a.t.rows, b.t.cols, 0, 0}; int r = temp(size_of(t));
        for (int c = 0; c < b.t.cols; c++) for (int i = 0; i < a.t.cols; i++) { GlslOp* o = i ? emit(OP_MAD, a.t.rows, r + c * a.t.rows, ra + i * a.t.rows, rb + c * b.t.rows + i, r + c * a.t.rows) : emit(OP_MUL, a.t.rows, r + c * a.t.rows, ra, rb + c * b.t.rows, 0); o->bb = 1; }
        return value(t, r);
    }
    if (!sa && !sb && (a.t.rows != b.t.rows || a.t.cols != b.t.cols)) err("%s and %s do not fit", type_name(a.t), type_name(b.t));
    GlslType t = sa ? b.t : a.t; t.base = (uint8_t)base; int n = size_of(t);
    return value(t, op2(k == '+' ? OP_ADD : k == '-' ? OP_SUB : k == '*' ? OP_MUL : base == GB_INT ? OP_IDIV : OP_DIV, n, ra, sa && n > 1, rb, sb && n > 1));
}
/* % & | ^ << >>: whole numbers are floats, so they are exact up to 24 bits. */
static float bits_of(int k, float a, float b) {
    if (k == '%') return b != 0 ? a - b * truncf(a / b) : 0;
    int64_t x = (int64_t)a, y = (int64_t)b; return (float)(int32_t)(k == '&' ? x & y : k == '|' ? x | y : k == '^' ? x ^ y : k == K_SHL ? (int64_t)((uint64_t)x << (y & 31)) : x >> (y & 31));
}
static E whole(int k, E a, E b) {
    need_plain(&a); need_plain(&b); if ((k == K_SHL || k == K_SHR) && a.t.base == GB_INT) b = as(b, GB_INT); else if (alike(&a, &b)) return uint_op(k, a, b);
    if (a.t.base != GB_INT || b.t.base != GB_INT || a.t.cols > 1 || b.t.cols > 1) err("this needs whole numbers");
    if (a.konst && b.konst) return number(bits_of(k, a.cv, b.cv), GB_INT);
    int sa = scalar(a.t), sb = scalar(b.t); if (!sa && !sb && a.t.rows != b.t.rows) err("%s and %s do not fit", type_name(a.t), type_name(b.t));
    GlslType t = sa ? b.t : a.t; int n = size_of(t), ra = load(&a), rb = load(&b); return value(t, op3(OP_BITS, n, ra, sa && n > 1, rb, sb && n > 1, k));
}
static E truth(int reg, int n) { return value((GlslType){GB_BOOL, (uint8_t)n, 1, 0, 0}, reg); }
static E equal(E a, E b, int ne) {
    if (alike(&a, &b)) { if (size_of(a.t) != size_of(b.t)) err("%s and %s cannot be compared", type_name(a.t), type_name(b.t)); E e = uint_op(ne ? K_NE : K_EQ, a, b); int n = size_of(e.t); if (n == 1) return e; int r = e.reg; for (int i = 1; i < n; i++) r = op2(ne ? OP_OR : OP_AND, 1, r, 0, e.reg + i, 0); return truth(r, 1); }
    if (a.konst && b.konst) return number((a.cv == b.cv) != ne, GB_BOOL);
    if (size_of(a.t) != size_of(b.t) || a.t.array != b.t.array || (a.t.base == GB_STRUCT) != (b.t.base == GB_STRUCT)) err("%s and %s cannot be compared", type_name(a.t), type_name(b.t));
    int n = size_of(a.t), ra = load(&a), rb = load(&b), r = op2(OP_EQ, 1, ra, 0, rb, 0); for (int i = 1; i < n; i++) r = op2(OP_AND, 1, r, 0, op2(OP_EQ, 1, ra + i, 0, rb + i, 0), 0);
    return truth(ne ? op1(OP_NOT, 1, r) : r, 1);
}
static int as_bool(E* e) { if (!scalar(e->t) || e->t.base != GB_BOOL) err("a bool is expected, not %s", type_name(e->t)); return load(e); }
static E index_of(E e, E i) {
    if (scalar(i.t) && i.t.base == GB_UINT) i = as(i, GB_INT);
    if (!scalar(i.t) || i.t.base != GB_INT) err("an index has to be an int");
    GlslType t = e.t; int n, step, base = 0;
    if (t.array) { n = t.array; t.array = 0; step = elem(t); if (n < 0) err("the size of this array is not known"); }
    else if (plain(t) && t.cols > 1) { n = t.cols; step = t.rows; t.cols = 1; } else if (plain(t) && t.rows > 1) { n = t.rows; step = 1; t.rows = 1; if (e.swz) base = -1; } else err("%s has no elements", type_name(t));
    if (i.konst) {
        if (i.cv < 0 || i.cv >= (float)n) err("the index %d is outside of 0 to %d", (int)i.cv, n - 1);
        if (base) { e.sw[0] = e.sw[(int)i.cv]; } else e.reg += (int)i.cv * step;
        e.t = t; e.konst = 0; return e;
    }
    if (base) { int r = load(&e), lv = 0; E v = value(e.t, r); v.lv = lv; e = v; }
    int r = load(&i); if (step > 1) r = op2(OP_MUL, 1, r, 0, constant((float)step), 0);
    /* Each index stays in its own range: the sum then does, too. */
    r = op2(OP_MIN, 1, op2(OP_MAX, 1, r, 0, constant(0), 0), 0, constant((float)((n - 1) * step)), 0);
    e.idx = e.idx < 0 ? r : op2(OP_ADD, 1, e.idx, 0, r, 0); e.lim += (n - 1) * step; e.t = t; return e;
}
static int round_up(int x, int a); static int bytes_of(const GlslStruct* st, GlslType t, int* align);
/* For glsl_simple(): a whole number of a uniform block counts as 0, and is written down. */
static E taken_as_0(int block, int off) {
    int k = 0; while (k < C.zeros && (C.zero[k].block != block - 1 || C.zero[k].off != off)) k++; if (k == 8) err("too many whole numbers");
    C.zero[k].block = block - 1; C.zero[k].off = off; if (k == C.zeros) C.zeros++; return number(0, GB_INT);
}
static E field(E e) {
    if (T.k != K_ID) err("a component is expected after '.'");
    const char* s = T.s; next();
    if (e.t.base == GB_STRUCT && !e.t.array) { GlslStruct* st = &C.st[e.t.st]; for (int i = 0; i < st->n; i++) if (!strcmp(st->f[i].name, s)) { if (C.simple && e.sym && e.sym->block && e.reg == e.sym->reg && e.t.st == e.sym->t.st && e.sym->t.base == GB_STRUCT && !e.sym->off && st->f[i].t.base == GB_INT && scalar(st->f[i].t)) { int at = 0, a; for (int k = 0; k <= i; k++) { int n = bytes_of(C.st, st->f[k].t, &a); at = round_up(at, a); if (k < i) at += n; } return taken_as_0(e.sym->block, at); } e.reg += st->f[i].off; e.t = st->f[i].t; return e; } err("%s has no field %s", st->name, s); }
    if (e.t.array && !strcmp(s, "length") && take('(')) { want(')'); return number((float)e.t.array, GB_INT); }
    int n = (int)strlen(s), set = -1; uint8_t sw[4]; if (!plain(e.t) || e.t.cols > 1 || (e.t.rows < 2) || n > 4) err("%s has no component %s", type_name(e.t), s);
    for (int i = 0; i < n; i++) { static const char* const names[3] = {"xyzw", "rgba", "stpq"}; int k = -1; for (int j = 0; j < 3; j++) { const char* q = strchr(names[j], s[i]); if (q) { k = (int)(q - names[j]); if (set >= 0 && set != j) err("mixed names in %s", s); set = j; } } if (k < 0 || k >= e.t.rows) err("%s has no component %s", type_name(e.t), s); sw[i] = e.swz ? e.sw[k] : (uint8_t)k; }
    memcpy(e.sw, sw, 4); e.swz = 1; e.t.rows = (uint8_t)n; return e;
}
static int arguments(E* a, int max) {
    int n = 0; want('('); if (take(')')) return 0;
    if (word("void") && C.t.t[C.p + 1].k == ')') { next(); next(); return 0; }
    do { if (n == max) err("too many arguments"); a[n++] = assignment(); } while (take(',')); want(')'); return n;
}
static E construct(GlslType t) {
    static __thread int deep; (void)deep; E a[64]; int n = arguments(a, 64), total = 0; if (!n) err("%s() needs a value", type_name(t));
    if (t.array) { if (t.array < 0) t.array = n; if (n != t.array) err("%d values for %d elements", n, t.array); GlslType one = t; one.array = 0; int r = temp(size_of(t)); for (int i = 0; i < n; i++) { if (size_of(a[i].t) != size_of(one)) err("wrong type of an element"); if (plain(one)) a[i] = as(a[i], one.base); move(r + i * size_of(one), load(&a[i]), size_of(one), 0); } return value(t, r); }
    if (t.base == GB_STRUCT) { GlslStruct* st = &C.st[t.st]; if (n != st->n) err("%s has %d fields", st->name, st->n); int r = temp(st->size); for (int i = 0; i < n; i++) { if (size_of(a[i].t) != size_of(st->f[i].t)) err("wrong type for %s", st->f[i].name); if (plain(st->f[i].t)) a[i] = as(a[i], st->f[i].t.base); move(r + st->f[i].off, load(&a[i]), size_of(a[i].t), 0); } return value(t, r); }
    if (!plain(t)) err("%s cannot be made", type_name(t));
    for (int i = 0; i < n; i++) { need_plain(&a[i]); total += size_of(a[i].t); }
    int count = size_of(t);
    if (n == 1 && a[0].konst && count == 1) { E e = as(a[0], t.base); e.lv = 0; return e; }
    if (n == 1 && t.cols > 1 && a[0].t.base == GB_UINT) a[0] = as(a[0], GB_FLOAT);
    if (n == 1 && t.cols > 1) {
        int r = temp(count), s = load(&a[0]), m = a[0].t.cols > 1; if (!m && total > 1) goto list;
        for (int c = 0; c < t.cols; c++) for (int i = 0; i < t.rows; i++) emit(OP_MOV, 1, r + c * t.rows + i, m && c < a[0].t.cols && i < a[0].t.rows ? s + c * a[0].t.rows + i : !m && c == i ? s : constant(c == i), 0, 0);
        return value(t, r);
    }
    if (total == 1) { int s = cast(load(&a[0]), 1, a[0].t.base, t.base); if (count == 1) return value(t, s); int r = temp(count); emit(OP_MOV, count, r, s, 0, 0)->ba = 1; return value(t, r); }
list:;
    int r = temp(count), at = 0; for (int i = 0; i < n; i++) { if (at >= count) err("too many values for %s", type_name(t)); int k = size_of(a[i].t); if (k > count - at) { if (i + 1 < n) err("too many values for %s", type_name(t)); k = count - at; } move(r + at, cast(load(&a[i]), k, a[i].t.base, t.base), k, 0); at += k; }
    if (at < count) err("%d values for %s", at, type_name(t));
    return value(t, r);
}

/* ---- functions of the language ----------------------------------------------------- */
static E fit(E a, int n) { if (size_of(a.t) == n || size_of(a.t) == 1) return a; err("the arguments do not fit"); }
static E sample(const char* s, E* a, int n) {            /* texture2DProjLod and so on */
    const char* q = s; int shadow = 0, dim, proj = 0, lod = 0, mode; if (!strncmp(q, "shadow", 6)) { shadow = 1; q += 6; } else q += 7;
    if (!strncmp(q, "Cube", 4)) { dim = 4; q += 4; } else { dim = *q - '0'; q += 2; }
    if (!strncmp(q, "Proj", 4)) { proj = 1; q += 4; } if (!strncmp(q, "Lod", 3)) { lod = 1; q += 3; }
    static const int kinds[2][5] = {{0, GB_1D, GB_2D, GB_3D, GB_CUBE}, {0, GB_1DS, GB_2DS, 0, 0}}; if (n < 2 + lod || n > (lod ? 3 : 3) || a[0].t.base != kinds[shadow][dim]) err("wrong arguments of %s", s);
    int parts = size_of(a[1].t), c = load(&a[1]), t = temp(4), coords = dim == 4 ? 3 : dim, wants = shadow ? 3 : coords; if (parts < wants + proj && !(proj && parts >= wants + 1)) err("%s needs more coordinates", s);
    move(t, c, wants, 0); if (shadow && dim == 1) emit(OP_MOV, 1, t + 1, constant(0), 0, 0); if (!shadow && coords < 3) emit(OP_MOV, 3 - coords, t + coords, constant(0), 0, 0)->ba = 1;
    if (proj) { int w = c + parts - 1; emit(OP_DIV, 3, t, t, w, 0)->bb = 1; }
    mode = dim | shadow << 3 | (n == 3 ? lod ? 32 : 16 : 0); if (n == 3) move(t + 3, load(&a[2]), 1, 0); else emit(OP_MOV, 1, t + 3, constant(0), 0, 0);
    int r = temp(4); emit(OP_TEX, 4, r, t, load(&a[0]), mode); return value(REAL(4), r);
}
static int written(const GlslOp* p);
/* Follows a run of registers back through copies: the instruction that made it, or -1: it came from outside. */
static int maker(int* reg, int n, int before) {
    for (int i = before - 1; i >= 0; i--) {
        const GlslOp* o = &C.code[i]; int w = written(o); if (!w || o->d >= *reg + n || o->d + w <= *reg) continue;
        if (o->op != OP_MOV || o->ba || o->d > *reg || o->d + w < *reg + n) return i;
        *reg = o->a + (*reg - o->d);
    }
    return -1;
}
/* dx and dy are the slopes of one varying: its registers, or -1. */
static int slopes_of(int dx, int dy, int n) {
    int from[2], r[2] = {dx, dy};
    for (int i = 0; i < 2; i++) { int k = maker(&r[i], n, C.ops); if (k < 0 || C.code[k].op != (i ? OP_DDY : OP_DDX) || C.code[k].d > r[i] || C.code[k].d + C.code[k].n < r[i] + n) return -1; from[i] = C.code[k].a + (r[i] - C.code[k].d); if (maker(&from[i], n, k) >= 0 || from[i] >= TEMP) return -1; }
    return from[0] == from[1] ? from[0] : -1;
}
/* textureGrad(): the level follows from the slopes and the size of the texture. */
static E sample_grad(E* a, int n) {
    int dim = a[0].t.base - GB_1D + 1; if (n != 4 || dim > 3 || size_of(a[1].t) != dim || size_of(a[2].t) != dim || size_of(a[3].t) != dim) err("wrong arguments of textureGrad");
    int unit = load(&a[0]), c = load(&a[1]), dx = load(&a[2]), dy = load(&a[3]), t = temp(4), r = temp(4), own = C.simple ? slopes_of(dx, dy, dim) : -1; emit(OP_MOV, 4, t, constant(0), 0, 0)->ba = 1;
    if (own >= 0) { move(t, own, dim, 0); C.snap = 1; emit(OP_TEX, 4, r, t, unit, dim); return value(REAL(4), r); }
    int size = temp(4); emit(OP_TEX, 4, size, t, unit, dim | 64); int x = op2(OP_MUL, dim, dx, 0, size, 0), y = op2(OP_MUL, dim, dy, 0, size, 0), big = op2(OP_MAX, 1, dot(x, x, dim), 0, dot(y, y, dim), 0);
    move(t, c, dim, 0); emit(OP_MUL, 1, t + 3, op1(OP_LOG2, 1, op2(OP_MAX, 1, big, 0, constant(1e-30f), 0)), constant(.5f), 0); emit(OP_TEX, 4, r, t, unit, dim | 32); return value(REAL(4), r);
}
/* texture(), textureLod(), textureProj(), texelFetch(), textureSize(): the sampler says which kind. */
static E sample_any(const char* s, E* a, int n) {
    if (n < 1 || a[0].t.base < GB_1D || a[0].t.base > GB_UBUF || a[0].t.array) err("wrong arguments of %s", s);
    if (a[0].t.base >= GB_BUF) {                            /* one row of numbers in a buffer */
        int size = !strcmp(s, "textureSize"); if ((!size && strcmp(s, "texelFetch")) || n != 2 - size || (!size && (!scalar(a[1].t) || a[1].t.base != GB_INT))) err("wrong arguments of %s", s);
        int t = temp(4), r = temp(4); emit(OP_MOV, 4, t, constant(0), 0, 0)->ba = 1; if (!size) move(t, load(&a[1]), 1, 0); emit(OP_TEX, 4, r, t, load(&a[0]), 5 | (size ? 64 : a[0].t.base == GB_UBUF ? 128 | 256 : 128));
        return value((GlslType){(uint8_t)(size || a[0].t.base == GB_IBUF ? GB_INT : a[0].t.base == GB_UBUF ? GB_UINT : GB_FLOAT), (uint8_t)(size ? 1 : 4), 1, 0, 0}, r);
    }
    int base = a[0].t.base, shadow = base >= GB_1DS, dim = shadow ? base - GB_1DS + 1 : base - GB_1D + 1, coords = dim == 4 ? 3 : dim, unit = load(&a[0]);
    if (!strcmp(s, "textureGrad")) return sample_grad(a, n);
    int size = !strcmp(s, "textureSize"), fetch_ = !strcmp(s, "texelFetch"), lod = !strcmp(s, "textureLod") || !strcmp(s, "textureProjLod"), proj = !strncmp(s, "textureProj", 11);
    if (!size && !fetch_ && !lod && !proj && strcmp(s, "texture")) err("%s is not supported", s);
    int t = temp(4), r = temp(4); emit(OP_MOV, 4, t, constant(0), 0, 0)->ba = 1;
    if (size) { if (n > 1) move(t + 3, load(&a[1]), 1, 0); emit(OP_TEX, 4, r, t, unit, dim | 64); return value((GlslType){GB_INT, (uint8_t)(dim == 4 ? 2 : dim), 1, 0, 0}, r); }
    int least = 2 + lod + fetch_, parts = n > 1 ? size_of(a[1].t) : 0, wants = shadow ? 3 : coords; if (n < least || n > (lod || fetch_ ? least : 3) || parts < wants + proj) err("wrong arguments of %s", s);
    int c = load(&a[1]); move(t, c, wants, 0); if (proj) emit(OP_DIV, 3, t, t, c + parts - 1, 0)->bb = 1;
    if (n == 3) move(t + 3, load(&a[2]), 1, 0);
    emit(OP_TEX, 4, r, t, unit, dim | shadow << 3 | (fetch_ ? 128 : n < 3 ? 0 : lod ? 32 : 16)); return value(REAL(shadow ? 1 : 4), r);
}
static E inverted(E m) {                 /* cofactors; good for 2 x 2 to 4 x 4 */
    int n = m.t.rows, x = load(&m), r = temp(n * n), dst = temp(n * n); if (m.t.cols != n || n < 2) err("inverse needs a square matrix");
#define AT(i, j) (x + (i) * n + (j))
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) {
        int row[3], col[3], a_ = 0, b_ = 0, v; for (int k = 0; k < n; k++) { if (k != i) row[a_++] = k; if (k != j) col[b_++] = k; }
#define M2(p, q, u, w) op2(OP_SUB, 1, op2(OP_MUL, 1, AT(p, u), 0, AT(q, w), 0), 0, op2(OP_MUL, 1, AT(p, w), 0, AT(q, u), 0), 0)
        if (n == 2) v = AT(row[0], col[0]); else if (n == 3) v = M2(row[0], row[1], col[0], col[1]);
        else { v = op2(OP_MUL, 1, AT(row[0], col[0]), 0, M2(row[1], row[2], col[1], col[2]), 0); v = op2(OP_SUB, 1, v, 0, op2(OP_MUL, 1, AT(row[0], col[1]), 0, M2(row[1], row[2], col[0], col[2]), 0), 0); v = op2(OP_ADD, 1, v, 0, op2(OP_MUL, 1, AT(row[0], col[2]), 0, M2(row[1], row[2], col[0], col[1]), 0), 0); }
        emit((i + j) & 1 ? OP_NEG : OP_MOV, 1, r + j * n + i, v, 0, 0);
    }
    int det = temp(1); emit(OP_MUL, 1, det, AT(0, 0), r, 0); for (int j = 1; j < n; j++) det = op3(OP_MAD, 1, AT(0, j), 0, r + j * n, 0, det);
    emit(OP_DIV, n * n, dst, r, det, 0)->bb = 1; return value(m.t, dst);
}
static int builtin_call(const char* s, E* a, int n, E* out) {
    static const struct { const char* s; int op; } one[] = {{"sin", OP_SIN}, {"cos", OP_COS}, {"tan", OP_TAN}, {"asin", OP_ASIN}, {"acos", OP_ACOS}, {"exp", OP_EXP}, {"log", OP_LOG}, {"exp2", OP_EXP2}, {"log2", OP_LOG2}, {"sqrt", OP_SQRT}, {"inversesqrt", OP_RSQ}, {"abs", OP_ABS}, {"sign", OP_SIGN}, {"floor", OP_FLOOR}, {"ceil", OP_CEIL}, {"fract", OP_FRACT}, {"trunc", OP_TRUNC}, {"dFdx", OP_DDX}, {"dFdy", OP_DDY}, {"not", OP_NOT}},
        pair[] = {{"pow", OP_POW}, {"mod", OP_MOD}, {"min", OP_MIN}, {"max", OP_MAX}, {"atan", OP_ATAN2}, {"lessThan", OP_LT}, {"lessThanEqual", OP_LE}, {"equal", OP_EQ}, {"notEqual", OP_NE}};
#define IS(x) (!strcmp(s, x))
#define ARGS(k) do { if (n != (k)) err("%s needs %d arguments", s, (k)); } while (0)
    if ((!strncmp(s, "texture", 7) && ((s[7] >= '1' && s[7] <= '3' && s[8] == 'D') || !strncmp(s + 7, "Cube", 4))) || (!strncmp(s, "shadow", 6) && (s[6] == '1' || s[6] == '2') && s[7] == 'D')) { for (int i = 1; i < n; i++) if (a[i].t.base == GB_UINT) a[i] = as(a[i], GB_INT); *out = sample(s, a, n); return 1; }
    if (!strncmp(s, "texture", 7) || IS("texelFetch")) { for (int i = 1; i < n; i++) if (a[i].t.base == GB_UINT) a[i] = as(a[i], GB_INT); *out = sample_any(s, a, n); return 1; }
    if (IS("inverse")) { ARGS(1); need_plain(&a[0]); *out = inverted(a[0]); return 1; }
    for (int i = 0; i < n; i++) if (!plain(a[i].t) && !IS("ftransform")) return 0;
    if (IS("uintBitsToFloat") || IS("intBitsToFloat")) { ARGS(1); E x = as(a[0], GB_UINT); GlslType y = x.t; y.base = GB_FLOAT; *out = value(y, load(&x)); return 1; }
    if (C.simple && n == 1 && IS("floatBitsToInt") && a[0].sym && a[0].sym->block && a[0].idx < 0 && scalar(a[0].t) && a[0].sym->t.array && a[0].sym->t.base == GB_FLOAT && a[0].sym->t.rows == 4 && a[0].sym->t.cols == 1) { *out = taken_as_0(a[0].sym->block, a[0].sym->off + (a[0].reg - a[0].sym->reg + (a[0].swz ? a[0].sw[0] : 0)) * 4); return 1; }      /* as spirv.c writes it */
    if (IS("floatBitsToUint") || IS("floatBitsToInt")) { ARGS(1); E x = as(a[0], GB_FLOAT); GlslType y = x.t; y.base = GB_UINT; E z = value(y, load(&x)); *out = s[11] == 'I' ? as(z, GB_INT) : z; return 1; }
    int uns = 0, real = 0; for (int i = 0; i < n; i++) { uns |= a[i].t.base == GB_UINT; real |= a[i].t.base == GB_FLOAT; }
    if (uns) {
        static const struct { const char* s; int k; } whole_[] = {{"min", 'm'}, {"max", 'M'}, {"lessThan", '<'}, {"lessThanEqual", K_LE}, {"greaterThan", '<'}, {"greaterThanEqual", K_LE}, {"equal", K_EQ}, {"notEqual", K_NE}};
        for (int i = 0; i < n; i++) a[i] = as(a[i], real ? GB_FLOAT : a[i].t.base == GB_BOOL ? GB_BOOL : GB_UINT);
        if (!real && n == 2) for (size_t i = 0; i < sizeof(whole_) / sizeof(whole_[0]); i++) if (IS(whole_[i].s)) { *out = s[0] == 'g' ? uint_op(whole_[i].k, a[1], a[0]) : uint_op(whole_[i].k, a[0], a[1]); return 1; }
        if (!real && n == 3 && IS("clamp")) { *out = uint_op('m', uint_op('M', a[0], a[1]), a[2]); return 1; }
        for (int i = 0; i < n; i++) if (a[i].t.base == GB_UINT) a[i] = as(a[i], GB_FLOAT);
    }
    int c = n ? size_of(a[0].t) : 0; GlslType t = n ? a[0].t : REAL(1);
    if (n > 1 && size_of(a[1].t) > c && (IS("step") || IS("smoothstep"))) { E* w = &a[n - 1]; c = size_of(w->t); t = w->t; }
    if (n == 1) for (size_t i = 0; i < sizeof(one) / sizeof(one[0]); i++) if (IS(one[i].s)) { if (t.base == GB_INT && one[i].op != OP_ABS && one[i].op != OP_SIGN) t.base = GB_FLOAT; *out = value(t, op1(one[i].op, c, load(&a[0]))); return 1; }
    if (n == 1 && IS("atan")) { *out = value(t, op1(OP_ATAN, c, load(&a[0]))); return 1; }
    if (n == 2 && (IS("greaterThan") || IS("greaterThanEqual"))) { E x = a[0]; a[0] = a[1]; a[1] = x; s = s[11] ? "lessThanEqual" : "lessThan"; }
    if (n == 2) for (size_t i = 0; i < sizeof(pair) / sizeof(pair[0]); i++) if (IS(pair[i].s)) {
        E b = fit(a[1], c); int cmp = pair[i].op >= OP_LT && pair[i].op <= OP_NE; if (cmp) t.base = GB_BOOL; else if (b.t.base == GB_FLOAT) t.base = GB_FLOAT; int ra = load(&a[0]), rb = load(&b); *out = value(t, op2(pair[i].op, c, ra, 0, rb, c > 1 && size_of(b.t) == 1)); return 1; }
    if (IS("round") || IS("roundEven")) { ARGS(1); int r = load(&a[0]); *out = value(t, op1(OP_FLOOR, c, op2(OP_ADD, c, r, 0, constant(.5f), c > 1))); return 1; }
    if (IS("radians") || IS("degrees")) { ARGS(1); int r = load(&a[0]); *out = value(t, op2(OP_MUL, c, r, 0, constant(s[0] == 'r' ? 0.017453292519943295f : 57.29577951308232f), c > 1)); return 1; }
    if (IS("clamp")) { ARGS(3); E l = fit(a[1], c), h = fit(a[2], c); int x = load(&a[0]), rl = load(&l), rh = load(&h); *out = value(t, op2(OP_MIN, c, op2(OP_MAX, c, x, 0, rl, c > 1 && size_of(l.t) == 1), 0, rh, c > 1 && size_of(h.t) == 1)); return 1; }
    if (IS("mix")) { ARGS(3); E y = fit(a[1], c), k = fit(a[2], c); int rx = load(&a[0]), ry = load(&y), rk = load(&k), w = c > 1 && size_of(k.t) == 1; int d = op2(OP_SUB, c, ry, c > 1 && size_of(y.t) == 1, rx, 0); t.base = GB_FLOAT; *out = value(t, op3(OP_MAD, c, d, 0, rk, w, rx)); return 1; }
    if (IS("step")) { ARGS(2); E e = fit(a[0], c); int re = load(&e), rx = load(&a[1]); t.base = GB_FLOAT; *out = value(t, op2(OP_LE, c, re, c > 1 && size_of(e.t) == 1, rx, 0)); return 1; }
    if (IS("smoothstep")) {
        ARGS(3); E e0 = fit(a[0], c), e1 = fit(a[1], c); int w = c > 1 && size_of(e0.t) == 1, ne = size_of(e0.t), r0 = load(&e0), r1 = load(&e1), x = load(&a[2]), up = op2(OP_SUB, c, x, 0, r0, w), dn = op2(OP_SUB, ne, r1, 0, r0, 0);
        int k = op2(OP_DIV, c, up, 0, dn, w); k = op2(OP_MIN, c, op2(OP_MAX, c, k, 0, constant(0), c > 1), 0, constant(1), c > 1); int two = op2(OP_MUL, c, k, 0, constant(-2), c > 1); two = op2(OP_ADD, c, two, 0, constant(3), c > 1); *out = value(t, op2(OP_MUL, c, op2(OP_MUL, c, k, 0, k, 0), 0, two, 0)); return 1;
    }
    if (IS("dot") || IS("distance")) { ARGS(2); if (size_of(a[1].t) != c) err("the arguments of %s do not fit", s); int x = load(&a[0]), y = load(&a[1]); if (s[1] == 'i') { x = y = op2(OP_SUB, c, x, 0, y, 0); *out = value(REAL(1), op1(OP_SQRT, 1, dot(x, y, c))); } else *out = value(REAL(1), dot(x, y, c)); return 1; }
    if (IS("length")) { ARGS(1); int x = load(&a[0]); *out = value(REAL(1), op1(OP_SQRT, 1, dot(x, x, c))); return 1; }
    if (IS("normalize")) { ARGS(1); int x = load(&a[0]), l = op1(OP_RSQ, 1, dot(x, x, c)); *out = value(REAL(c), op2(OP_MUL, c, x, 0, l, c > 1)); return 1; }
    if (IS("cross")) { ARGS(2); if (c != 3 || size_of(a[1].t) != 3) err("cross needs two vec3"); int x = load(&a[0]), y = load(&a[1]), r = temp(3); for (int i = 0; i < 3; i++) { int j = (i + 1) % 3, k = (i + 2) % 3, m = op2(OP_MUL, 1, x + j, 0, y + k, 0), q = op2(OP_MUL, 1, x + k, 0, y + j, 0); emit(OP_SUB, 1, r + i, m, q, 0); } *out = value(REAL(3), r); return 1; }
    if (IS("faceforward")) { ARGS(3); int N = load(&a[0]), I = load(&a[1]), R = load(&a[2]), k = op2(OP_LT, 1, dot(R, I, c), 0, constant(0), 0), m = op1(OP_NEG, c, N), r = temp(c); emit(OP_SEL, c, r, N, m, k); *out = value(REAL(c), r); return 1; }
    if (IS("reflect")) { ARGS(2); int I = load(&a[0]), N = load(&a[1]), k = op2(OP_MUL, 1, dot(N, I, c), 0, constant(-2), 0); *out = value(REAL(c), op3(OP_MAD, c, N, 0, k, c > 1, I)); return 1; }
    if (IS("refract")) {
        ARGS(3); int I = load(&a[0]), N = load(&a[1]), e = load(&a[2]), d = dot(N, I, c), one_ = constant(1), k = op2(OP_SUB, 1, one_, 0, op2(OP_MUL, 1, op2(OP_MUL, 1, e, 0, e, 0), 0, op2(OP_SUB, 1, one_, 0, op2(OP_MUL, 1, d, 0, d, 0), 0), 0), 0);
        int f = op3(OP_MAD, 1, e, 0, d, 0, op1(OP_SQRT, 1, op2(OP_MAX, 1, k, 0, constant(0), 0))), v = op2(OP_SUB, c, op2(OP_MUL, c, I, 0, e, c > 1), 0, op2(OP_MUL, c, N, 0, f, c > 1), 0), z = temp(c), r = temp(c); emit(OP_MOV, c, z, constant(0), 0, 0)->ba = 1; emit(OP_SEL, c, r, v, z, op2(OP_LT, 1, k, 0, constant(0), 0)); *out = value(REAL(c), r); return 1;
    }
    if (IS("matrixCompMult")) { ARGS(2); if (!same(a[0].t, a[1].t)) err("the matrices do not fit"); int x = load(&a[0]), y = load(&a[1]); *out = value(t, op2(OP_MUL, c, x, 0, y, 0)); return 1; }
    if (IS("transpose")) { ARGS(1); int x = load(&a[0]), r = temp(c); GlslType o = t; o.rows = t.cols; o.cols = t.rows; for (int i = 0; i < t.cols; i++) for (int j = 0; j < t.rows; j++) emit(OP_MOV, 1, r + j * t.cols + i, x + i * t.rows + j, 0, 0); *out = value(o, r); return 1; }
    if (IS("outerProduct")) { ARGS(2); GlslType o = {GB_FLOAT, a[0].t.rows, a[1].t.rows, 0, 0}; int x = load(&a[0]), y = load(&a[1]), r = temp(size_of(o)); for (int i = 0; i < o.cols; i++) emit(OP_MUL, o.rows, r + i * o.rows, x, y + i, 0)->bb = 1; *out = value(o, r); return 1; }
    if (IS("any") || IS("all")) { ARGS(1); int x = load(&a[0]), r = x; for (int i = 1; i < c; i++) r = op2(s[1] == 'n' ? OP_OR : OP_AND, 1, r, 0, x + i, 0); *out = truth(r, 1); return 1; }
    if (IS("fwidth")) { ARGS(1); int x = load(&a[0]), p = op1(OP_ABS, c, op1(OP_DDX, c, x)), q = op1(OP_ABS, c, op1(OP_DDY, c, x)); *out = value(t, op2(OP_ADD, c, p, 0, q, 0)); return 1; }
    if (!strncmp(s, "noise", 5) && s[5] >= '1' && s[5] <= '4' && !s[6]) { ARGS(1); int k = s[5] - '0', r = temp(k); emit(OP_MOV, k, r, constant(0), 0, 0)->ba = 1; *out = value(REAL(k), r); return 1; }
    if (IS("ftransform")) { ARGS(0); if (C.stage != GLSL_VERTEX) err("ftransform is for vertex shaders"); Sym *m = find("gl_ModelViewProjectionMatrix"), *v = find("gl_Vertex"); if (m->reg < 0) m->reg = fixed(16); if (v->reg < 0) v->reg = fixed(4); *out = arith('*', value(m->t, m->reg), value(v->t, v->reg)); return 1; }
    return 0;
}
static void block(void);
static E call(const char* s) {
    E a[24], r; int n = arguments(a, 24); Func* best = 0;
    for (int pass = 0; pass < 2 && !best; pass++) for (int i = C.fns - 1; i >= 0 && !best; i--) { Func* f = &C.fn[i]; if (strcmp(f->name, s) || f->n != n) continue; int ok = 1; for (int k = 0; k < n; k++) ok &= pass && f->qual[k] < Q_OUT ? fits(a[k].t, f->t[k]) : same(a[k].t, f->t[k]); if (ok) best = f; }
    if (!best) { if (builtin_call(s, a, n, &r)) return r; char b[256] = ""; for (int k = 0; k < n; k++) { strncat(b, type_name(a[k].t), sizeof(b) - strlen(b) - 3); if (k + 1 < n) strcat(b, ", "); } err("no function %s(%s)", s, b); }
    if (best->body < 0) { for (int i = 0; i < C.fns; i++) { Func* f = &C.fn[i]; if (f->body >= 0 && !strcmp(f->name, s) && f->n == n) { int ok = 1; for (int k = 0; k < n; k++) ok &= same(f->t[k], best->t[k]); if (ok) best = f; } } }
    if (best->body < 0) { if (C.f.depth < 0) return value(best->ret, temp(size_of(best->ret) + 1)); err("the function %s has no body", s); }          /* only looked through: its body may come later */
    int fi = (int)(best - C.fn); if (best->busy) err("%s calls itself", s);
    /* The arguments get places of their own before the function's text is read. */
    int reg[24]; for (int k = 0; k < n; k++) { int z = size_of(best->t[k]); if (best->qual[k] >= Q_OUT && !a[k].lv) err("argument %d of %s has to be a variable", k + 1, s); reg[k] = temp(z); if (best->qual[k] != Q_OUT) { if (plain(best->t[k])) a[k] = as(a[k], best->t[k].base); move(reg[k], load(&a[k]), z, 0); } }
    int ret = temp(size_of(best->ret) + 1), line = C.line, p = C.p, base = C.base, syms = C.syms, in = C.in_fn, masked = C.masked, loop = C.loop; __typeof__(C.f) f = C.f; int globals = C.globals;
    if (!in) C.globals = C.syms;
    C.base = C.syms; C.in_fn = 1; C.loop = 0; for (int k = 0; k < n; k++) if (best->pn[k]) { Sym* v = add_sym(best->pn[k], best->t[k], best->qual[k] == Q_CONST ? Q_CONST : Q_NONE); v->reg = reg[k]; }
    C.fn[fi].busy = 1; C.f.t = best->ret; C.f.reg = ret; C.f.returned = 0; C.f.depth = C.depth; for (int i = 0, k = size_of(best->ret); i < k; i += 64) emit(OP_NOP, k - i < 64 ? k - i : 64, ret + i, 0, 0, 0); int mark = C.ops; emit(OP_CALLB, 0, 0, 0, 0, 0);
    C.p = C.fn[fi].body; int d = 0, e = C.p; do { if (C.t.t[e].k == K_END) err("'}' is missing"); if (C.t.t[e].k == '{') d++; if (C.t.t[e].k == '}') d--; e++; } while (d); C.f.end = e - 1; block();
    if (C.f.returned) emit(OP_CALLE, 0, 0, 0, 0, 0); else C.code[mark].op = OP_NOP;
    C.fn[fi].busy = 0; C.p = p; C.base = base; C.syms = syms; C.in_fn = in; C.masked = masked; C.loop = loop; C.f = f; C.line = line; C.globals = globals;
    for (int k = 0; k < n; k++) if (C.fn[fi].qual[k] >= Q_OUT) store(&a[k], reg[k]);
    return value(C.fn[fi].ret, ret);
}

/* ---- the rest of expressions --------------------------------------------------------- */
static int skip_array(void) { int i = C.p + 1, d = 0; if (C.t.t[i].k != '[') return 0; for (; C.t.t[i].k != K_END; i++) { if (C.t.t[i].k == '[') d++; if (C.t.t[i].k == ']' && !--d) return C.t.t[i + 1].k == '('; } return 0; }
static int array_size(void) { if (take(']')) return -1; E e = expression(); if (!e.konst || !scalar(e.t) || e.cv < 1 || e.cv > 65536) err("the size of an array has to be a constant above 0"); want(']'); return (int)e.cv; }
static void place(Sym* v) {        /* what comes from outside gets registers when it is used */
    if (v->reg >= 0) return;
    if (v->t.array < 0) err("the size of %s is not known", v->name);
    v->reg = fixed(size_of(v->t));
}
static E primary(void) {
    Tok t = T; C.line = t.line; GlslType y;
    if (t.k == K_INT || t.k == K_FLOAT) { next(); return t.uns ? unsigned_(t.u) : number(t.v, t.k == K_INT ? GB_INT : GB_FLOAT); }
    if (take('(')) { E e = expression(); want(')'); e.lv = 0; return e; }
    if (t.k != K_ID) err("unexpected %s", t.s ? t.s : "end");
    if (!strcmp(t.s, "true") || !strcmp(t.s, "false")) { next(); return number(t.s[0] == 't', GB_BOOL); }
    if (type_word(&y)) { if (C.t.t[C.p + 1].k == '(' || skip_array()) { next(); if (take('[')) y.array = array_size(); return construct(y); } err("unexpected %s", t.s); }
    next(); if (peek('(')) return call(t.s);
    Sym* v = find(t.s); if (!v) err("%s is not declared", t.s);
    if (v->konst) { E e = v->t.base == GB_UINT ? unsigned_(v->cu) : number(v->cv, v->t.base); e.t = v->t; return e; }
    if (C.simple && v->block && v->t.base == GB_INT && scalar(v->t)) return taken_as_0(v->block, v->off);
    place(v); E e = value(v->t, v->reg); e.sym = v; if (v->known) { e.konst = 1; e.cv = v->now; } e.outside = v->qual == Q_ATTRIBUTE || v->qual == Q_VARYING || v->qual == Q_OUTPUT; e.lv = v->qual == Q_NONE || v->qual == Q_OUTPUT || (v->qual == Q_VARYING && C.stage == GLSL_VERTEX); return e;
}
static E postfix(void) {
    E e = primary();
    for (;;) {
        if (take('[')) { E i = expression(); want(']'); e = index_of(e, i); }
        else if (take('.')) e = field(e);
        else if (peek(K_INC) || peek(K_DEC)) { int k = peek(K_INC) ? '+' : '-'; next(); int n = size_of(e.t), was = temp(n); move(was, load(&e), n, 0); E o = arith(k, value(e.t, was), e.t.base == GB_UINT ? unsigned_(1) : number(1, e.t.base)); store(&e, load(&o)); e = value(e.t, was); }
        else return e;
    }
}
static E unary(void) {
    if (peek(K_INC) || peek(K_DEC)) { int k = peek(K_INC) ? '+' : '-'; next(); E e = unary(), o = arith(k, e, e.t.base == GB_UINT ? unsigned_(1) : number(1, e.t.base)); store(&e, load(&o)); e.lv = 0; return e; }
    if (take('+')) { E e = unary(); need_plain(&e); e.lv = 0; return e; }
    if (take('-')) { E e = unary(); need_plain(&e); if (e.t.base == GB_UINT) return uint_op('-', unsigned_(0), e); if (e.konst) return number(-e.cv, e.t.base); return value(e.t, op1(OP_NEG, size_of(e.t), load(&e))); }
    if (take('~')) { E e = unary(); return whole('^', e, e.t.base == GB_UINT ? unsigned_(0xffffffffu) : number(-1, GB_INT)); }
    if (take('!')) { E e = unary(); int r = as_bool(&e); if (e.konst) return number(e.cv == 0, GB_BOOL); return truth(op1(OP_NOT, 1, r), 1); }
    return postfix();
}
static E binary(int level) {
    static const struct { int k, level; } ops[] = {{K_OR, 1}, {K_XOR, 2}, {K_AND, 3}, {'|', 4}, {'^', 5}, {'&', 6}, {K_EQ, 7}, {K_NE, 7}, {'<', 8}, {'>', 8}, {K_LE, 8}, {K_GE, 8}, {K_SHL, 9}, {K_SHR, 9}, {'+', 10}, {'-', 10}, {'*', 11}, {'/', 11}, {'%', 11}};
    E a = unary();
    for (;;) {
        int k = T.k, l = 0; for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) if (ops[i].k == k) l = ops[i].level;
        if (!l || l <= level) return a;
        next(); E b = binary(l);
        if (l >= 10 && k != '%') a = arith(k, a, b); else if (l >= 9 || (l >= 4 && l <= 6)) a = whole(k, a, b); else if (l == 7) a = equal(a, b, k == K_NE);
        else if (l == 8) { if (!scalar(a.t) || !scalar(b.t) || a.t.base == GB_BOOL || b.t.base == GB_BOOL) err("%s and %s cannot be compared in this way", type_name(a.t), type_name(b.t)); if (k == '>' || k == K_GE) { E x = a; a = b; b = x; k = k == '>' ? '<' : K_LE; } if (alike(&a, &b)) a = uint_op(k, a, b); else if (a.konst && b.konst) a = number(k == '<' ? a.cv < b.cv : a.cv <= b.cv, GB_BOOL); else { int x = load(&a), y = load(&b); a = truth(op2(k == '<' ? OP_LT : OP_LE, 1, x, 0, y, 0), 1); } }
        else { int x = as_bool(&a), y = as_bool(&b); if (a.konst && b.konst) { int p = a.cv != 0, q = b.cv != 0; a = number(k == K_OR ? p || q : k == K_AND ? p && q : p != q, GB_BOOL); } else a = truth(op2(k == K_OR ? OP_OR : k == K_AND ? OP_AND : OP_XOR, 1, x, 0, y, 0), 1); }
        a.lv = 0;
    }
}
static void cut(int ops) { C.ops = ops; if (C.barrier < ops) C.barrier = ops; if (C.barrier > ops) C.barrier = ops; }      /* the code from there on is not needed */
static E assignment(void) {
    E a = binary(0);
    if (take('?')) {        /* both sides are worked out; they rarely do anything else */
        int c = as_bool(&a), at = C.ops; E x = expression(); if (a.konst && a.cv == 0) cut(at); want(':'); at = C.ops; E y = assignment(); if (a.konst && a.cv != 0) cut(at); if (a.konst) return a.cv != 0 ? x : y; if (size_of(x.t) != size_of(y.t)) err("%s and %s in one ?:", type_name(x.t), type_name(y.t));
        if (plain(x.t) && plain(y.t)) (void)alike(&x, &y);
        int n = size_of(x.t), rx = load(&x), ry = load(&y), r = temp(n); emit(OP_SEL, n, r, ry, rx, c); if (y.t.base == GB_FLOAT) x.t = y.t; return value(x.t, r);
    }
    int k = T.k; if (k != '=' && (k < K_MODA || k > K_SHRA) && (k < K_ADDA || k > K_DIVA)) return a;
    if (!a.lv) err("this cannot be assigned to");
    next(); E b = assignment();
    if (k >= K_MODA && k <= K_SHRA) { static const int plain_[] = {'%', '&', '|', '^', K_SHL, K_SHR}; b = whole(plain_[k - K_MODA], a, b); } else if (k != '=') b = arith(k == K_ADDA ? '+' : k == K_SUBA ? '-' : k == K_MULA ? '*' : '/', a, b);
    if (!fits(b.t, a.t)) err("%s cannot be given to %s", type_name(b.t), type_name(a.t));
    if (plain(a.t)) b = as(b, a.t.base); store(&a, load(&b)); a.konst = 0;
    /* For glsl_simple(): a local variable that has a constant now. Only where the code runs in any case; loops forget it. */
    if (C.simple && b.konst && !C.masked && a.sym && a.sym - C.sym >= C.base && a.sym->qual == Q_NONE && scalar(a.sym->t) && (a.t.base == GB_INT || a.t.base == GB_BOOL)) { a.sym->known = 1; a.sym->now = b.cv; }
    return a;
}
static E expression(void) { E e = assignment(); while (take(',')) e = assignment(); return e; }

/* ---- statements ---------------------------------------------------------------------- */
static int declaration(int global);
static void statement(void);
static int starts_declaration(void) {
    static const char* const q[] = {"const", "attribute", "varying", "uniform", "in", "out", "inout", "invariant", "centroid", "struct", "lowp", "mediump", "highp", "precision", "flat", "smooth", "noperspective", "layout"}; GlslType t;
    if (T.k != K_ID) return 0;
    for (size_t i = 0; i < sizeof(q) / sizeof(q[0]); i++) if (word(q[i])) return 1;
    return type_word(&t) && C.t.t[C.p + 1].k != '(' && !skip_array();
}
static void block(void) { int s = C.syms, t = C.top; want('{'); while (!take('}')) { if (peek(K_END)) err("'}' is missing"); statement(); } C.syms = s; C.top = t; }
static void body(void) { int s = C.syms, m = C.masked; C.depth++; C.masked = 1; statement(); C.depth--; C.masked = m; C.syms = s; }
static void after_exit(void) { C.masked = 1; }
/* A side of an "if" whose condition is known: it always runs, or it is only read for mistakes. */
static void chosen(int runs) {
    int s = C.syms, at = C.ops, d = C.discards, ret = C.f.returned, m = C.masked, snap = C.snap; if (runs) { statement(); C.syms = s; return; }
    body(); cut(at); C.syms = s; C.discards = d; C.f.returned = ret; C.masked = m; C.snap = snap;
}
static void statement(void) {
    int top = C.top; C.line = T.line;
    if (peek('{')) { block(); return; }
    if (take(';')) return;
    if (starts_declaration()) { declaration(0); return; }
    if (take_word("if")) {
        want('('); E c = expression(); want(')'); int r = as_bool(&c), at = C.ops, ret = C.f.returned;
        if (c.konst) { chosen(c.cv != 0); if (take_word("else")) chosen(c.cv == 0); C.top = top; return; }
        emit(OP_IF, 0, 0, r, 0, 0); body();
        if (take_word("else")) { int m = C.ops; emit(OP_ELSE, 0, 0, 0, 0, 0); C.code[at].c = m; at = m; body(); }
        C.code[at].c = C.ops; emit(OP_ENDIF, 0, 0, 0, 0, 0); if (C.f.returned != ret) C.masked = 1;
    } else if (word("for") || word("while") || word("do")) {
        int kind = T.s[0], s = C.syms, m = C.masked, ret = C.f.returned, loop = C.loop, step = -1, start, whiles = -1; next(); C.depth++;
        if (kind == 'f') { want('('); if (!take(';')) { if (starts_declaration()) declaration(0); else { expression(); want(';'); } } }
        for (int i = 0; i < C.syms; i++) C.sym[i].known = 0;
        int keep = C.top; C.masked = 1; emit(OP_LOOP, 0, 0, 0, 0, 0); start = C.ops; C.loop = 1;
        if (kind == 'w') want('(');
        if (kind != 'd') { if (!(kind == 'f' && peek(';'))) { E c = expression(); int r = as_bool(&c); whiles = C.ops; emit(OP_WHILE, 0, 0, r, 0, 0); } if (kind == 'f') { want(';'); step = C.p; for (int d = 0; d || !peek(')'); next()) { if (peek('(')) d++; if (peek(')')) d--; if (peek(K_END)) err("')' is missing"); } } want(')'); }
        C.top = keep; statement(); emit(OP_NEXT, 0, 0, 0, 0, 0);
        if (step >= 0) { int p = C.p; C.p = step; if (!peek(')')) expression(); C.p = p; }
        if (kind == 'd') { if (!take_word("while")) err("while is expected"); want('('); E c = expression(); want(')'); want(';'); emit(OP_WHILE, 0, 0, as_bool(&c), 0, 0); C.code[C.ops - 1].c = C.ops; }
        emit(OP_ENDLOOP, 0, 0, 0, 0, start); if (whiles >= 0) C.code[whiles].c = C.ops - 1;
        C.code[start - 1].c = C.ops - 1; C.depth--; C.loop = loop; C.masked = m || C.f.returned != ret; C.syms = s;
    } else if (word("break") || word("continue")) { if (!C.loop) err("%s outside of a loop", T.s); emit(word("break") ? OP_BREAK : OP_CONT, 0, 0, 0, 0, 0); next(); want(';'); }
    else if (take_word("discard")) { if (C.stage != GLSL_FRAGMENT) err("discard is for fragment shaders"); want(';'); emit(OP_DISCARD, 0, 0, 0, 0, 0); C.discards = 1; }
    else if (take_word("return")) {
        if (!peek(';')) { E e = expression(); GlslType t = C.f.t; if (!fits(e.t, t)) err("%s is returned instead of %s", type_name(e.t), type_name(t)); if (plain(t)) e = as(e, t.base); E r = value(t, C.f.reg); r.lv = 1; store(&r, load(&e)); } else if (C.f.t.base != GB_VOID) err("a value has to be returned");
        want(';'); if (C.p != C.f.end) { emit(OP_RET, 0, 0, 0, 0, 0); C.f.returned = 1; after_exit(); }
    } else { expression(); want(';'); }
    C.top = top;
}

/* ---- declarations ---------------------------------------------------------------------- */
static int layout(void);
/* std140: vec3 and vec4, matrices, arrays and structures start at 16 bytes, their elements too. */
static int round_up(int x, int a) { return (x + a - 1) / a * a; }
static int bytes_of(const GlslStruct* st, GlslType t, int* align) {
    int al = 16, size;
    if (t.array) { int a; t.array = t.array < 0 ? 1 : t.array; GlslType one = t; one.array = 0; size = round_up(bytes_of(st, one, &a), 16) * t.array; }
    else if (t.base == GB_STRUCT) { size = 0; for (int i = 0; i < st[t.st].n; i++) { int a, k = bytes_of(st, st[t.st].f[i].t, &a); size = round_up(size, a) + k; } size = round_up(size, 16); }
    else if (t.cols > 1) size = t.cols * 16; else { size = t.rows * 4; al = t.rows == 1 ? 4 : t.rows == 2 ? 8 : 16; }
    *align = al; return size;
}
static int puts_of(const GlslStruct* st, GlslType t, int reg, int from, GlslPut* o) {
    int n = 0, a;
    if (t.array) { GlslType one = t; one.array = 0; int step = round_up(bytes_of(st, one, &a), 16), regs = t.base == GB_STRUCT ? st[t.st].size : t.rows * t.cols; for (int i = 0; i < t.array; i++) n += puts_of(st, one, reg + i * regs, from + i * step, o ? o + n : 0); return n; }
    if (t.base == GB_STRUCT) { int at = 0; for (int i = 0; i < st[t.st].n; i++) { const GlslField* f = &st[t.st].f[i]; int k = bytes_of(st, f->t, &a); at = round_up(at, a); n += puts_of(st, f->t, reg + f->off, from + at, o ? o + n : 0); at += k; } return n; }
    for (int c = 0; c < t.cols; c++) for (int r = 0; r < t.rows; r++, n++) if (o) o[n] = (GlslPut){reg + n, from + c * 16 + r * 4, t.base};
    return n;
}
int glsl_puts(const GlslShader* s, const GlslVar* v, GlslPut* o) { return puts_of(s->st, v->t, v->reg, v->off, o); }
static void structure(GlslType* t) {
    if (C.structs == 64) err("too many structures");
    int k = C.structs; GlslStruct s = {0}; s.name = T.k == K_ID ? T.s : (char*)""; if (T.k == K_ID) next(); s.f = mem(64 * sizeof(GlslField)); want('{');
    while (!take('}')) {
        while (take_word("lowp") || take_word("mediump") || take_word("highp") || (word("layout") && (next(), layout(), 1))) {} GlslType b; if (!type_word(&b)) err("a type is expected before %s", T.s ? T.s : "the end"); next();
        do { GlslType f = b; if (T.k != K_ID) err("a name is expected"); if (s.n == 64) err("too many fields"); s.f[s.n].name = T.s; next(); if (take('[')) { f.array = array_size(); if (f.array < 0) err("the array needs a size"); } s.f[s.n].t = f; s.f[s.n++].off = s.size; s.size += size_of(f); } while (take(','));
        want(';');
    }
    C.st[k] = s; C.structs++; *t = (GlslType){GB_STRUCT, 1, 1, (int16_t)k, 0};
}
static void function(char* name, GlslType ret) {
    Func f = {0}; f.name = name; f.ret = ret; f.body = -1;
    if (!take(')')) {
        if (word("void") && C.t.t[C.p + 1].k == ')') { next(); next(); }
        else { do {
            if (f.n == 24) err("too many parameters");
            int q = Q_IN, c = 0; for (;;) { if (take_word("const")) c = 1; else if (take_word("in")) q = Q_IN; else if (take_word("out")) q = Q_OUT; else if (take_word("inout")) q = Q_INOUT; else if (!take_word("lowp") && !take_word("mediump") && !take_word("highp")) break; }
            GlslType t; if (!type_word(&t)) err("a type is expected before %s", T.s ? T.s : "the end"); next(); if (take('[')) t.array = array_size();
            if (T.k == K_ID) { f.pn[f.n] = T.s; next(); } if (take('[')) t.array = array_size(); if (t.array < 0) err("the array needs a size"); f.t[f.n] = t; f.qual[f.n++] = c ? Q_CONST : q;
        } while (take(',')); want(')'); }
    }
    int proto = take(';'); if (!proto) { if (!peek('{')) err("'{' is expected before %s", T.s ? T.s : "the end"); f.body = C.p; }
    if (C.fns == C.fn_room) { int r = C.fn_room ? C.fn_room * 2 : 32; Func* n = mem((size_t)r * sizeof(Func)); if (C.fns) memcpy(n, C.fn, (size_t)C.fns * sizeof(Func)); C.fn = n; C.fn_room = r; }
    C.fn[C.fns++] = f; if (proto) return;
    /* Look through it once, to find mistakes also in functions that nobody calls. The code is thrown away. */
    int ops = C.ops, top = C.top, syms = C.syms, base = C.base, masked = C.masked, disc = C.discards, me = C.fns - 1, bar = C.barrier; __typeof__(C.f) old = C.f;
    C.globals = C.syms; C.base = C.syms; C.in_fn = 1; for (int k = 0; k < f.n; k++) if (f.pn[k]) add_sym(f.pn[k], f.t[k], f.qual[k] == Q_CONST ? Q_CONST : Q_NONE)->reg = temp(size_of(f.t[k]));
    C.fn[me].busy = 1; C.f.t = ret; C.f.reg = temp(size_of(ret) + 1); C.f.returned = 0; C.f.depth = -1; C.f.end = -1; C.loop = 0; block();
    C.fn[me].busy = 0; C.f = old; C.in_fn = 0; C.base = base; C.syms = syms; C.ops = ops; C.top = top; C.masked = masked; C.discards = disc; C.barrier = bar;
}
/* uniform NAME { ... } [INSTANCE]; without an instance its fields are names of their own. */
static void uniform_block(void) {
    char* name = T.s; GlslType t; int a; if (C.blocks == 32) err("too many uniform blocks"); for (int i = 0; i < C.blocks; i++) if (!strcmp(C.block[i].name, name)) err("%s is declared twice", name);
    structure(&t); GlslStruct* s = &C.st[t.st]; s->name = (char*)""; for (int i = 0; i < s->n; i++) if (s->f[i].t.base >= GB_1D && s->f[i].t.base <= GB_UBUF) err("samplers cannot be in a uniform block");
    C.block[C.blocks].name = name; C.block[C.blocks++].size = bytes_of(C.st, t, &a);
    if (T.k == K_ID) { if (find(T.s)) err("%s is declared twice", T.s); Sym* v = add_sym(T.s, t, Q_UNIFORM); v->block = C.blocks; next(); if (peek('[')) err("arrays of uniform blocks are not supported"); }
    else for (int i = 0, at = 0; i < s->n; i++) { const GlslField* f = &s->f[i]; if (find(f->name)) err("%s is declared twice", f->name); int k = bytes_of(C.st, f->t, &a); at = round_up(at, a); Sym* v = add_sym(f->name, f->t, Q_UNIFORM); v->block = C.blocks; v->off = at; at += k; }
    want(';');
}
/* layout(location = 1, ...): the place of an input or output; everything else is only read. */
static int layout(void) {
    int at = -1; want('('); for (int d = 0; d || !peek(')'); next()) { if (peek(K_END)) err("')' is missing"); if (peek('(')) d++; if (peek(')')) d--; if (word("row_major")) err("row_major is not supported"); if (word("location") && C.t.t[C.p + 1].k == '=' && C.t.t[C.p + 2].k == K_INT) at = (int)C.t.t[C.p + 2].v; } want(')'); return at;
}
static int declaration(int global) {
    int q = Q_NONE, inv = 0, flat = 0, at = -1; GlslType t; if (take_word("precision")) { while (!take(';')) next(); return 0; }
    for (;;) { if (take_word("const")) q = Q_CONST; else if (take_word("attribute")) q = Q_ATTRIBUTE; else if (take_word("varying")) q = Q_VARYING; else if (take_word("uniform")) q = Q_UNIFORM; else if (take_word("gl_output")) q = Q_OUTPUT; else if (take_word("invariant")) inv = 1; else if (take_word("flat")) flat = 1; else if (take_word("layout")) at = layout();
        else if (global && C.version >= 130 && take_word("in")) q = C.stage == GLSL_VERTEX ? Q_ATTRIBUTE : Q_VARYING; else if (global && C.version >= 130 && take_word("out")) q = C.stage == GLSL_VERTEX ? Q_VARYING : Q_OUTPUT;
        else if (!take_word("smooth") && !take_word("noperspective") && !take_word("centroid") && !take_word("lowp") && !take_word("mediump") && !take_word("highp")) break; }
    if (q > Q_CONST && !global) err("this can only be declared outside of functions");
    if (q == Q_ATTRIBUTE && C.stage != GLSL_VERTEX) err("attributes are for vertex shaders");
    if (inv && q == Q_NONE && T.k == K_ID && find(T.s)) { while (!take(';')) next(); return 0; }
    if (q == Q_UNIFORM && T.k == K_ID && !word("struct") && C.t.t[C.p + 1].k == '{') { uniform_block(); return 0; }
    if (take_word("struct")) { structure(&t); if (take(';')) return 0; } else { if (!type_word(&t)) err("unexpected %s", T.s ? T.s : "end"); next(); }
    if (take('[')) t.array = array_size();
    if (take(';')) return 0;
    for (;;) {
        char* name = T.s; if (T.k != K_ID) err("a name is expected before %s", T.s ? T.s : "the end"); GlslType v = t; next();
        if (peek('(') && global && q == Q_NONE) { next(); function(name, t); return 0; }
        if (!C.builtin && !strncmp(name, "gl_", 3) && !(find(name) && find(name)->builtin)) err("names with gl_ are reserved");
        if (v.base == GB_VOID) err("%s cannot be void", name);
        if (take('[')) v.array = array_size();
        if (v.base >= GB_1D && v.base <= GB_UBUF && q != Q_UNIFORM) err("samplers have to be uniform");
        Sym* old = find(name); int mine = old && old - C.sym >= (global ? 0 : C.base);
        if (mine && global && old->builtin && !C.builtin) { old->t.array = v.array ? v.array : old->t.array; }       /* gl_TexCoord with a size */
        else {
            if (mine && global && old->t.array < 0 && same((GlslType){v.base, v.rows, v.cols, v.st, 0}, (GlslType){old->t.base, old->t.rows, old->t.cols, old->t.st, 0})) old->t.array = v.array;
            else {
                if (mine && global && !old->builtin) err("%s is declared twice", name);
                int local = q <= Q_CONST ? 1 : 0, reg = -1, n = v.array < 0 ? 0 : size_of(v); if (local && n) reg = global ? fixed(n) : temp(n); int top = C.top;
                if (take('=')) {
                    if (q == Q_ATTRIBUTE || q == Q_VARYING) err("%s cannot have a value here", name);
                    E e = assignment(); if (v.array < 0) { v.array = e.t.array; n = size_of(v); reg = global ? fixed(n) : temp(n); }
                    if (size_of(e.t) != n || (e.t.base != v.base && !fits(e.t, v))) err("%s cannot be given to %s", type_name(e.t), type_name(v)); if (plain(v)) e = as(e, v.base);
                    Sym* s = add_sym(name, v, q); s->reg = reg; if (q == Q_CONST && e.konst) { s->konst = 1; s->cv = e.cv; s->cu = e.cu; }
                    if (q == Q_UNIFORM) { place(s); reg = s->reg; }       /* its start value: kept by the caller through a constant */
                    if (q == Q_UNIFORM && !e.konst) err("the start value of a uniform has to be a number"); if (q == Q_UNIFORM) { C.con[C.cons].reg = reg; if (v.base == GB_UINT) memcpy(&C.con[C.cons++].v, &e.cu, 4); else C.con[C.cons++].v = e.cv; } else { E d = value(v, reg); d.lv = 1; int from = load(&e), m = C.masked; C.masked = 0; store(&d, from); C.masked = m; }     /* it is new: nobody needs what other pixels had there */
                    C.top = top;
                } else { if (q == Q_CONST) err("%s needs a value", name); Sym* n_ = add_sym(name, v, q); n_->reg = reg; n_->flat = flat; n_->at = at; if (!global) for (int i = 0; i < n; i += 64) emit(OP_NOP, n - i < 64 ? n - i : 64, reg + i, 0, 0, 0); }
            }
        }
        if (take(';')) return 0;
        want(',');
    }
}
static const char common[] =
    "struct gl_DepthRangeParameters{float near;float far;float diff;};uniform gl_DepthRangeParameters gl_DepthRange;"
    "struct gl_FogParameters{vec4 color;float density;float start;float end;float scale;};uniform gl_FogParameters gl_Fog;"
    "struct gl_LightSourceParameters{vec4 ambient;vec4 diffuse;vec4 specular;vec4 position;vec4 halfVector;vec3 spotDirection;float spotExponent;float spotCutoff;float spotCosCutoff;float constantAttenuation;float linearAttenuation;float quadraticAttenuation;};uniform gl_LightSourceParameters gl_LightSource[8];"
    "struct gl_LightModelParameters{vec4 ambient;};uniform gl_LightModelParameters gl_LightModel;struct gl_LightModelProducts{vec4 sceneColor;};uniform gl_LightModelProducts gl_FrontLightModelProduct,gl_BackLightModelProduct;"
    "struct gl_LightProducts{vec4 ambient;vec4 diffuse;vec4 specular;};uniform gl_LightProducts gl_FrontLightProduct[8],gl_BackLightProduct[8];"
    "struct gl_MaterialParameters{vec4 emission;vec4 ambient;vec4 diffuse;vec4 specular;float shininess;};uniform gl_MaterialParameters gl_FrontMaterial,gl_BackMaterial;"
    "struct gl_PointParameters{float size;float sizeMin;float sizeMax;float fadeThresholdSize;float distanceConstantAttenuation;float distanceLinearAttenuation;float distanceQuadraticAttenuation;};uniform gl_PointParameters gl_Point;"
    "uniform mat4 gl_ModelViewMatrix,gl_ProjectionMatrix,gl_ModelViewProjectionMatrix,gl_ModelViewMatrixInverse,gl_ProjectionMatrixInverse,gl_ModelViewProjectionMatrixInverse,gl_ModelViewMatrixTranspose,gl_ProjectionMatrixTranspose,gl_ModelViewProjectionMatrixTranspose,"
    "gl_ModelViewMatrixInverseTranspose,gl_ProjectionMatrixInverseTranspose,gl_ModelViewProjectionMatrixInverseTranspose;uniform mat3 gl_NormalMatrix;uniform float gl_NormalScale;"
    "uniform mat4 gl_TextureMatrix[4],gl_TextureMatrixInverse[4],gl_TextureMatrixTranspose[4],gl_TextureMatrixInverseTranspose[4];uniform vec4 gl_ClipPlane[6],gl_TextureEnvColor[4],gl_EyePlaneS[4],gl_EyePlaneT[4],gl_EyePlaneR[4],gl_EyePlaneQ[4],gl_ObjectPlaneS[4],gl_ObjectPlaneT[4],gl_ObjectPlaneR[4],gl_ObjectPlaneQ[4];"
    "const int gl_MaxLights=8,gl_MaxClipPlanes=6,gl_MaxTextureUnits=4,gl_MaxTextureCoords=4,gl_MaxVertexAttribs=16,gl_MaxVertexUniformComponents=4096,gl_MaxVaryingFloats=64,gl_MaxVertexTextureImageUnits=4,gl_MaxCombinedTextureImageUnits=4,gl_MaxTextureImageUnits=4,gl_MaxFragmentUniformComponents=4096,gl_MaxDrawBuffers=1;"
    "varying vec4 gl_TexCoord[4];varying float gl_FogFragCoord;";
static const char vertex[] =
    "attribute vec4 gl_Vertex,gl_Color,gl_SecondaryColor,gl_MultiTexCoord0,gl_MultiTexCoord1,gl_MultiTexCoord2,gl_MultiTexCoord3,gl_MultiTexCoord4,gl_MultiTexCoord5,gl_MultiTexCoord6,gl_MultiTexCoord7;attribute vec3 gl_Normal;attribute float gl_FogCoord;attribute int gl_VertexID,gl_InstanceID;"
    "gl_output vec4 gl_Position,gl_ClipVertex;gl_output float gl_PointSize;varying vec4 gl_FrontColor,gl_BackColor,gl_FrontSecondaryColor,gl_BackSecondaryColor;";
static const char fragment[] = "varying vec4 gl_FragCoord,gl_Color,gl_SecondaryColor;varying bool gl_FrontFacing;varying vec2 gl_PointCoord;gl_output vec4 gl_FragColor,gl_FragData[1];gl_output float gl_FragDepth;";

static char* keep(const char* s) { size_t n = strlen(s) + 1; char* p = malloc(n); if (p) memcpy(p, s, n); return p; }
static void parse(const char* source, int builtin) {
    memset(&C.t, 0, sizeof(C.t)); C.p = 0; C.builtin = builtin; preprocess(source, &C.t); Tok e = {.k = K_END, .line = C.line}; push(&C.t, e); if (C.t.n > 1) C.line = C.t.t[0].line;
    while (!peek(K_END)) if (!take(';')) declaration(1);
}
int glsl_size(const GlslShader* s, GlslType t) { return (t.base == GB_STRUCT ? s->st[t.st].size : t.rows * t.cols) * (t.array > 0 ? t.array : 1); }
static int var(GlslVar** list, int* n, const Sym* s) { GlslVar* v = realloc(*list, (size_t)(*n + 1) * sizeof(GlslVar)); if (!v) return 0; *list = v; v[*n] = (GlslVar){keep(s->name), s->t, s->reg, s->builtin, s->flat, s->at, s->block, s->off}; return v[(*n)++].name != 0; }
static void mark(GlslShader* o, int r, int n) { for (int i = 0; i < n; i++) if (r + i >= 0 && r + i < o->statics) o->used[r + i] = 1; }
/* Temporary registers follow the static ones; which inputs does the code read? */
static int finish_code(GlslShader* o) {
#define MOVE(x) if (x >= TEMP) x = x - TEMP + o->statics
    if (!(o->used = calloc(1, (size_t)o->statics + 1))) return 0;
    for (int i = 0; i < o->ops; i++) {
        GlslOp* p = &o->code[i]; int n = p->n; MOVE(p->d); MOVE(p->a); MOVE(p->b); if (p->op != OP_LOADI && p->op != OP_STOREI && p->op != OP_BITS && p->op != OP_UINT && p->op < OP_IF) MOVE(p->c);
        if (p->op == OP_NOP || p->op == OP_END) continue;
        if (p->op == OP_LOADI) { mark(o, p->a, p->c + 1); mark(o, p->b, 1); } else if (p->op == OP_STOREI) { mark(o, p->a, 1); mark(o, p->b, 1); } else if (p->op == OP_DOT) { mark(o, p->a, p->c); mark(o, p->b, p->c); } else if (p->op == OP_TEX) { mark(o, p->a, 4); mark(o, p->b, 1); }
        else if (p->op >= OP_IF) { if (p->op == OP_IF || p->op == OP_WHILE) mark(o, p->a, 1); }
        else { mark(o, p->a, p->ba ? 1 : n); if ((p->op >= OP_ADD && p->op <= OP_XOR) || p->op == OP_SEL || p->op == OP_MIN || p->op == OP_MAX || p->op == OP_POW || p->op == OP_MOD || p->op == OP_ATAN2 || p->op == OP_BITS || p->op == OP_UINT) mark(o, p->b, p->bb ? 1 : n); if (p->op == OP_MAD) mark(o, p->c, n); if (p->op == OP_SEL) mark(o, p->c, 1); }
    }
    return 1;
}
static GlslShader* compile(int stage, const char* source, const char* const* attributes, int simple) {
    GlslShader* o = calloc(1, sizeof(*o)); if (!o) return 0;
    memset(&C, 0, sizeof(C)); C.stage = o->stage = stage; C.version = 110; C.attributes = attributes; C.f.end = -1; C.simple = simple;
    if (!setjmp(C.out)) {
        define("__VERSION__", 110); parse(common, 1); parse(stage == GLSL_VERTEX ? vertex : fragment, 1); C.macro = 0; define("__VERSION__", 110); define("GL_ARB_shader_texture_lod", 1); define("GL_ARB_separate_shader_objects", 1); parse(source, 0);
        Func* m = 0; for (int i = 0; i < C.fns; i++) if (!strcmp(C.fn[i].name, "main") && !C.fn[i].n && C.fn[i].body >= 0) m = &C.fn[i];
        C.line = 0; if (!m) err("there is no function main");
        Toks t = C.t; int p = C.p; Tok a = {.k = '('}, b = {.k = ')'}, c = {.k = K_END}; push(&t, a); push(&t, b); push(&t, c); C.t = t; C.p = t.n - 3; (void)p; C.f.depth = 0; call("main"); emit(OP_END, 0, 0, 0, 0, 0);
        o->ok = 1; o->ops = C.ops; o->code = C.code; C.code = 0; o->statics = C.statics; o->regs = C.statics + C.high; o->discards = C.discards; o->snap = C.snap; o->zeros = C.zeros; memcpy(o->zero, C.zero, sizeof(o->zero)); o->st = calloc((size_t)C.structs + 1, sizeof(GlslStruct)); o->constant = calloc((size_t)C.cons + 1, sizeof(o->constant[0])); if (!o->st || !o->constant) o->ok = 0;
        for (int i = 0; i < C.structs && o->ok; i++) { GlslStruct s = C.st[i]; s.name = keep(s.name); GlslField* f = calloc((size_t)s.n + 1, sizeof(*f)); if (!f) { o->ok = 0; s.n = 0; } for (int k = 0; k < s.n; k++) { f[k] = s.f[k]; f[k].name = keep(s.f[k].name); } s.f = f; o->st[o->structs++] = s; }
        for (int i = 0; i < C.cons && o->ok; i++) { o->constant[i].reg = C.con[i].reg; o->constant[i].v = C.con[i].v; o->constants++; }
        for (int i = 0; i < C.syms && o->ok; i++) { const Sym* s = &C.sym[i]; if (s->reg < 0 || s->reg >= TEMP) continue; if (s->qual == Q_UNIFORM) o->ok = var(&o->uniform, &o->uniforms, s); else if (s->qual == Q_ATTRIBUTE || (s->qual == Q_VARYING && stage == GLSL_FRAGMENT)) o->ok = var(&o->input, &o->inputs, s); else if (s->qual == Q_OUTPUT || s->qual == Q_VARYING) o->ok = var(&o->output, &o->outputs, s); }
        if (o->ok && C.blocks) { if (!(o->block = calloc((size_t)C.blocks, sizeof(GlslBlock)))) o->ok = 0; for (int i = 0; i < C.blocks && o->ok; i++) { o->block[i].size = C.block[i].size; o->block[o->blocks++].name = keep(C.block[i].name); o->ok = o->block[i].name != 0; } }
        if (o->ok) o->ok = finish_code(o);
        if (!o->ok) strcpy(C.log, "out of memory\n");
    }
    free(C.code); C.code = 0; for (int i = 0; i < C.mems; i++) free(C.mem[i]); free(C.mem); C.mem = 0;
    if (!(o->log = keep(C.log))) { glsl_free(o); return 0; }
    return o;
}
GlslShader* glsl_compile(int stage, const char* source, const char* const* attributes) { return compile(stage, source, attributes, 0); }
GlslShader* glsl_simple(int stage, const char* source) { return compile(stage, source, 0, 1); }
static void x_free(GlslShader* s);
void glsl_free(GlslShader* o) {
    if (!o) return; x_free(o);
    GlslVar* l[3] = {o->uniform, o->input, o->output}; int n[3] = {o->uniforms, o->inputs, o->outputs}; for (int k = 0; k < 3; k++) { for (int i = 0; i < n[k]; i++) free(l[k][i].name); free(l[k]); }
    for (int i = 0; i < o->structs; i++) { for (int k = 0; k < o->st[i].n; k++) free(o->st[i].f[k].name); free(o->st[i].f); free(o->st[i].name); }
    for (int i = 0; i < o->blocks; i++) free(o->block[i].name); free(o->block);
    free(o->st); free(o->constant); free(o->used); free(o->code); free(o->log); free(o);
}

/* ---- the processor ------------------------------------------------------------------------ */
typedef __m128 V;
static inline V ifloor(V x) { V t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x)), big = _mm_cmpnlt_ps(_mm_andnot_ps(_mm_set1_ps(-0.f), x), _mm_set1_ps(8388608.f)); t = _mm_sub_ps(t, _mm_and_ps(_mm_cmplt_ps(x, t), _mm_set1_ps(1))); return _mm_or_ps(_mm_and_ps(big, x), _mm_andnot_ps(big, t)); }
static inline V itrunc(V x) { V t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x)), big = _mm_cmpnlt_ps(_mm_andnot_ps(_mm_set1_ps(-0.f), x), _mm_set1_ps(8388608.f)); return _mm_or_ps(_mm_and_ps(big, x), _mm_andnot_ps(big, t)); }
static inline V pick(V m, V a, V b) { return _mm_or_ps(_mm_and_ps(m, a), _mm_andnot_ps(m, b)); }
static float sign1(float x) { return x > 0 ? 1.f : x < 0 ? -1.f : 0.f; }
static float pow1(float a, float b) { return b == 0 ? 1.f : a <= 0 ? 0.f : powf(a, b); }
typedef __m128i VI;
static VI uint4(int k, VI a, VI b) {
    const VI sign = _mm_set1_epi32((int)0x80000000u), one = _mm_castps_si128(_mm_set1_ps(1));
    switch (k) {
    case '+': return _mm_add_epi32(a, b); case '-': return _mm_sub_epi32(a, b); case '&': return _mm_and_si128(a, b); case '|': return _mm_or_si128(a, b); case '^': return _mm_xor_si128(a, b);
    case K_EQ: return _mm_and_si128(_mm_cmpeq_epi32(a, b), one); case K_NE: return _mm_andnot_si128(_mm_cmpeq_epi32(a, b), one);
    case '<': return _mm_and_si128(_mm_cmpgt_epi32(_mm_xor_si128(b, sign), _mm_xor_si128(a, sign)), one); case K_LE: return _mm_andnot_si128(_mm_cmpgt_epi32(_mm_xor_si128(a, sign), _mm_xor_si128(b, sign)), one);
    case K_SHL: case K_SHR: if (_mm_movemask_epi8(_mm_cmpeq_epi32(b, _mm_shuffle_epi32(b, 0))) == 0xffff) { VI by = _mm_cvtsi32_si128(_mm_cvtsi128_si32(b) & 31); return k == K_SHL ? _mm_sll_epi32(a, by) : _mm_srl_epi32(a, by); }
    }
    uint32_t x[4], y[4]; _mm_storeu_si128((VI*)x, a); _mm_storeu_si128((VI*)y, b); for (int i = 0; i < 4; i++) x[i] = uint_of(k, x[i], y[i]); return _mm_loadu_si128((const VI*)x);
}
static V to_uint(V a) { VI i = _mm_cvttps_epi32(a); if (!_mm_movemask_epi8(_mm_cmpeq_epi32(i, _mm_set1_epi32((int)0x80000000u)))) return _mm_castsi128_ps(i); float v[4]; uint32_t x[4]; _mm_storeu_ps(v, a); for (int k = 0; k < 4; k++) x[k] = v[k] > -9e18f && v[k] < 9e18f ? (uint32_t)(int64_t)v[k] : 0; return _mm_castsi128_ps(_mm_loadu_si128((const VI*)x)); }
static V from_uint(V a) { VI i = _mm_castps_si128(a); if (!_mm_movemask_ps(a)) return _mm_cvtepi32_ps(i); uint32_t x[4]; _mm_storeu_si128((VI*)x, i); return _mm_setr_ps((float)x[0], (float)x[1], (float)x[2], (float)x[3]); }
#include "glslx64.h"
#define LANE_BITS(i) {i & 1 ? ~0u : 0, i & 2 ? ~0u : 0, i & 4 ? ~0u : 0, i & 8 ? ~0u : 0}
static const uint32_t lane_bits[16][4] __attribute__((aligned(16))) = {LANE_BITS(0), LANE_BITS(1), LANE_BITS(2), LANE_BITS(3), LANE_BITS(4), LANE_BITS(5), LANE_BITS(6), LANE_BITS(7), LANE_BITS(8), LANE_BITS(9), LANE_BITS(10), LANE_BITS(11), LANE_BITS(12), LANE_BITS(13), LANE_BITS(14), LANE_BITS(15)};
int glsl_run(const GlslShader* s, __m128* r, int lanes, GlslTexture texture, void* user) {
    const V one = _mm_set1_ps(1), minus = _mm_set1_ps(-0.f); const V* bits = (const V*)lane_bits;
    if (s->heat >= 0 && !glsl_plain && ++((GlslShader*)s)->heat > 100) { ((GlslShader*)s)->heat = -1; x_translate((GlslShader*)s); }
    const GlslOp* const code = s->fast ? s->fast : s->code;
#ifdef X64_CODE
    V masks[X_MASKS];
#endif
    int cm = lanes, brk = 0, cnt = 0, ret = 0, kill = 0, deep = 0, turns = 0; struct { int cm, brk, cnt, ret; } st[256];
#define ACTIVE (cm & ~(brk | cnt | ret | kill))
#define EACH(x) for (int i = 0; i < n; i++) { V A = a[o->ba ? 0 : i], B = b[o->bb ? 0 : i]; (void)A; (void)B; d[i] = (x); } break
#define UNARY(x) for (int i = 0; i < n; i++) { V A = a[i]; d[i] = (x); } break
#define TRUE(m) _mm_and_ps(m, one)
#define LIBM(f) for (int i = 0; i < n; i++) { float v[4]; _mm_storeu_ps(v, a[i]); for (int k = 0; k < 4; k++) v[k] = f(v[k]); d[i] = _mm_loadu_ps(v); } break
#define LIBM2(f) for (int i = 0; i < n; i++) { float v[4], w[4]; _mm_storeu_ps(v, a[o->ba ? 0 : i]); _mm_storeu_ps(w, b[o->bb ? 0 : i]); for (int k = 0; k < 4; k++) v[k] = f(v[k], w[k]); d[i] = _mm_loadu_ps(v); } break
    for (const GlslOp* o = code;; o++) {
        V* d = r + o->d; const V *a = r + o->a, *b = r + o->b; int n = o->n;
        switch (o->op) {
        case OP_NOP: break;
        #ifdef X64_CODE
        case OP_X64: masks[0] = bits[ACTIVE]; ((void (*)(V*, V*))(void*)(s->native + o->a))(r, masks); o += o->d; break;
#endif
        case OP_MOV: if (o->ba) { V A = *a; for (int i = 0; i < n; i++) d[i] = A; } else for (int i = 0; i < n; i++) d[i] = a[i]; break;
        case OP_MOVM: { V m = bits[ACTIVE]; for (int i = 0; i < n; i++) d[i] = pick(m, a[i], d[i]); break; }
        case OP_ADD: EACH(_mm_add_ps(A, B)); case OP_SUB: EACH(_mm_sub_ps(A, B)); case OP_MUL: EACH(_mm_mul_ps(A, B)); case OP_DIV: EACH(_mm_div_ps(A, B));
        case OP_IDIV: EACH(_mm_and_ps(_mm_cmpneq_ps(B, _mm_setzero_ps()), itrunc(_mm_div_ps(A, B))));
        case OP_MAD: { const V* c = r + o->c; if (o->bb) { V B = *b; for (int i = 0; i < n; i++) d[i] = _mm_add_ps(_mm_mul_ps(a[i], B), c[i]); } else for (int i = 0; i < n; i++) d[i] = _mm_add_ps(_mm_mul_ps(a[i], b[i]), c[i]); break; }
        case OP_LT: EACH(TRUE(_mm_cmplt_ps(A, B))); case OP_LE: EACH(TRUE(_mm_cmple_ps(A, B))); case OP_EQ: EACH(TRUE(_mm_cmpeq_ps(A, B))); case OP_NE: EACH(TRUE(_mm_cmpneq_ps(A, B)));
        case OP_AND: EACH(_mm_and_ps(A, B)); case OP_OR: EACH(_mm_or_ps(A, B)); case OP_XOR: EACH(_mm_xor_ps(A, B)); case OP_NOT: UNARY(_mm_sub_ps(one, A));
        case OP_SEL: { V m = _mm_cmpneq_ps(r[o->c], _mm_setzero_ps()); for (int i = 0; i < n; i++) d[i] = pick(m, b[i], a[i]); break; }
        case OP_MIN: EACH(_mm_min_ps(A, B)); case OP_MAX: EACH(_mm_max_ps(A, B)); case OP_NEG: UNARY(_mm_xor_ps(A, minus)); case OP_ABS: UNARY(_mm_andnot_ps(minus, A));
        case OP_FLOOR: UNARY(ifloor(A)); case OP_CEIL: UNARY(_mm_xor_ps(minus, ifloor(_mm_xor_ps(A, minus)))); case OP_FRACT: UNARY(_mm_sub_ps(A, ifloor(A))); case OP_TRUNC: UNARY(itrunc(A)); case OP_SIGN: LIBM(sign1);
        case OP_SQRT: UNARY(_mm_sqrt_ps(A)); case OP_RSQ: UNARY(_mm_div_ps(one, _mm_sqrt_ps(A))); case OP_EXP2: LIBM(exp2f); case OP_LOG2: LIBM(log2f); case OP_EXP: LIBM(expf); case OP_LOG: LIBM(logf); case OP_POW: LIBM2(pow1);
        case OP_SIN: LIBM(sinf); case OP_COS: LIBM(cosf); case OP_TAN: LIBM(tanf); case OP_ASIN: LIBM(asinf); case OP_ACOS: LIBM(acosf); case OP_ATAN: LIBM(atanf); case OP_ATAN2: LIBM2(atan2f);
        case OP_MOD: EACH(_mm_sub_ps(A, _mm_mul_ps(B, ifloor(_mm_div_ps(A, B)))));
        case OP_DOT: { V t = _mm_mul_ps(a[0], b[0]); for (int i = 1; i < o->c; i++) t = _mm_add_ps(t, _mm_mul_ps(a[i], b[i])); *d = t; break; }
        case OP_DDX: UNARY(_mm_sub_ps(_mm_shuffle_ps(A, A, _MM_SHUFFLE(3, 3, 1, 1)), _mm_shuffle_ps(A, A, _MM_SHUFFLE(2, 2, 0, 0)))); case OP_DDY: UNARY(_mm_sub_ps(_mm_shuffle_ps(A, A, _MM_SHUFFLE(3, 2, 3, 2)), _mm_shuffle_ps(A, A, _MM_SHUFFLE(1, 0, 1, 0))));
        case OP_LOADI: case OP_STOREI: { float x[4], v[4]; _mm_storeu_ps(x, *b); int on = ACTIVE; if (o->op == OP_LOADI) { for (int k = 0; k < 4; k++) { int i = (int)x[k]; i = i < 0 ? 0 : i > o->c ? o->c : i; v[k] = ((const float*)&a[i])[k]; } *d = _mm_loadu_ps(v); } else { _mm_storeu_ps(v, *a); for (int k = 0; k < 4; k++) if (on >> k & 1) { int i = (int)x[k]; i = i < 0 ? 0 : i > o->c ? o->c : i; ((float*)&d[i])[k] = v[k]; } } break; }
        case OP_BITS: for (int i = 0; i < n; i++) { float v[4], w[4]; _mm_storeu_ps(v, a[o->ba ? 0 : i]); _mm_storeu_ps(w, b[o->bb ? 0 : i]); for (int k = 0; k < 4; k++) v[k] = bits_of(o->c, v[k], w[k]); d[i] = _mm_loadu_ps(v); } break;
        case OP_UINT: EACH(_mm_castsi128_ps(uint4(o->c, _mm_castps_si128(A), _mm_castps_si128(B)))); case OP_FTOU: UNARY(to_uint(A)); case OP_UTOF: UNARY(from_uint(A)); case OP_UTOI: UNARY(_mm_cvtepi32_ps(_mm_castps_si128(A)));
        case OP_TEX: { V out[4]; texture(user, (int)_mm_cvtss_f32(*b), o->c, a, out); memcpy(d, out, sizeof(out)); break; }
        case OP_IF: { if (deep == 256) return 0; int m = _mm_movemask_ps(_mm_cmpneq_ps(*a, _mm_setzero_ps())), now = ACTIVE; st[deep].cm = cm; st[deep].brk = now & ~m; deep++; cm = now & m; if (!cm) o = code + o->c - 1; break; }
        case OP_ELSE: cm = st[deep - 1].brk; if (!cm) o = code + o->c - 1; break;
        case OP_ENDIF: cm = st[--deep].cm; break;
        case OP_LOOP: if (deep == 256) return 0; st[deep].cm = cm; st[deep].brk = brk; st[deep].cnt = cnt; deep++; cm = ACTIVE; brk = cnt = 0; if (!cm) o = code + o->c - 1; break;
        case OP_WHILE: brk |= ACTIVE & ~_mm_movemask_ps(_mm_cmpneq_ps(*a, _mm_setzero_ps())); if (!ACTIVE) o = code + o->c - 1; break;
        case OP_BREAK: brk |= ACTIVE; break; case OP_CONT: cnt |= ACTIVE; break; case OP_NEXT: cnt = 0; break;
        case OP_ENDLOOP: if (ACTIVE && ++turns < 1000000) { o = code + o->c - 1; break; } deep--; cm = st[deep].cm; brk = st[deep].brk; cnt = st[deep].cnt; break;
        case OP_CALLB: if (deep == 256) return 0; st[deep].cm = cm; st[deep].ret = ret; deep++; cm = ACTIVE; ret = 0; break;
        case OP_RET: ret |= ACTIVE; break; case OP_CALLE: deep--; cm = st[deep].cm; ret = st[deep].ret; break;
        case OP_DISCARD: kill |= ACTIVE; if (!(lanes & ~kill)) return 0; break;
        case OP_END: return lanes & ~kill;
        }
    }
}

/* ---- parts of a shader --------------------------------------------------------------------- */
typedef struct { GlslOp* p; int n, room, bad; } Code;
static void add_op(Code* c, GlslOp o) { if (c->n == c->room) { int r = c->room ? c->room * 2 : 256; GlslOp* q = realloc(c->p, (size_t)r * sizeof(GlslOp)); if (!q) { c->bad = 1; return; } c->p = q; c->room = r; } c->p[c->n++] = o; }
/* The registers an instruction reads: up to three runs. */
static int reads(const GlslOp* p, int** at, int* n) {
    GlslOp* o = (GlslOp*)p; int k = p->n, a = p->ba ? 1 : k, b = p->bb ? 1 : k; at[0] = &o->a; at[1] = &o->b; at[2] = &o->c; n[0] = a; n[1] = b; n[2] = k;
    switch (p->op) {
    case OP_NOP: return 0; case OP_LOADI: n[0] = p->c + 1; n[1] = 1; return 2; case OP_STOREI: n[0] = n[1] = 1; return 2; case OP_DOT: n[0] = n[1] = p->c; return 2; case OP_TEX: n[0] = 4; n[1] = 1; return 2; case OP_MAD: return 3; case OP_SEL: n[2] = 1; return 3;
    case OP_POW: case OP_MOD: case OP_ATAN2: case OP_BITS: case OP_UINT: case OP_MIN: case OP_MAX: return 2; case OP_IF: case OP_WHILE: n[0] = 1; return 1; }
    return p->op >= OP_IF ? 0 : p->op >= OP_ADD && p->op <= OP_XOR ? 2 : 1;
}
static int written(const GlslOp* p) { return p->op == OP_NOP || p->op >= OP_IF ? 0 : p->op == OP_TEX ? 4 : p->op == OP_DOT ? 1 : p->op == OP_STOREI ? p->c + 1 : p->n; }
/* Without what nobody needs at the end. live: registers, changed. No loops. */
static Code needed(const GlslOp* code, int ops, uint8_t* live, int discards) {
    Code out = {0}; uint8_t* keep_ = calloc(1, (size_t)ops + 1); int* pos = malloc(((size_t)ops + 1) * sizeof(int)); struct { int kept, end, other, call; } st[256]; int deep = 0, kept = 0;
    if (!keep_ || !pos) { out.bad = 1; free(keep_); free(pos); return out; }
    for (int i = ops - 1; i >= 0; i--) {
        const GlslOp* p = &code[i];
        switch (p->op) {
        case OP_NOP: memset(live + p->d, 0, p->n); continue; case OP_END: keep_[i] = 1; continue;        /* a NOP with registers: from here on they hold something new, what was in them is not needed */
        case OP_ENDIF: case OP_CALLE: if (deep == 256) { out.bad = 1; goto end; } st[deep].kept = kept; st[deep].end = i; st[deep].other = -1; st[deep++].call = p->op == OP_CALLE; continue;
        case OP_ELSE: st[deep - 1].other = i; continue;
        case OP_IF: case OP_CALLB: deep--; if (kept > st[deep].kept) { keep_[i] = keep_[st[deep].end] = 1; if (st[deep].other >= 0) keep_[st[deep].other] = 1; if (p->op == OP_IF) live[p->a] = 1; } continue;
        case OP_RET: { int k = deep - 1; while (k >= 0 && !st[k].call) k--; if (kept > (k < 0 ? 0 : st[k].kept)) { keep_[i] = 1; kept++; } continue; }
        case OP_DISCARD: if (discards) { keep_[i] = 1; kept++; } continue;
        }
        int w = written(p), any = 0; for (int k = 0; k < w; k++) any |= live[p->d + k]; if (!any) continue;
        keep_[i] = 1; kept++; if (p->op != OP_MOVM && p->op != OP_STOREI) memset(live + p->d, 0, (size_t)w);
        int *at[3], n[3], r = reads(p, at, n); for (int k = 0; k < r; k++) memset(live + *at[k], 1, (size_t)n[k]);
    }
    for (int i = 0; i < ops; i++) { pos[i] = out.n; if (keep_[i]) add_op(&out, code[i]); }
    for (int i = 0; i < out.n && !out.bad; i++) if (out.p[i].op == OP_IF || out.p[i].op == OP_ELSE) out.p[i].c = pos[out.p[i].c];
end: free(keep_); free(pos); return out;
}
typedef struct { Code main, once; int* map; uint8_t* same; int regs, fresh; } Split;
static void put_back(Split* s, int r) { if (s->map[r] >= 0) add_op(&s->main, (GlslOp){OP_MOV, 1, 0, 0, r, s->map[r], 0, 0}); s->map[r] = -1; if (r >= 0) s->same[r] = 0; }
/* Where a run of registers that are the same for all vertices lies; gathered if it lies in pieces. */
static int gathered(Split* s, int a, int n) {
#define AT_(i) (s->map[a + (i)] >= 0 ? s->map[a + (i)] : a + (i))
    int run = 1; for (int i = 1; i < n; i++) run &= AT_(i) == AT_(0) + i; if (run) return AT_(0);
    int f = s->fresh; s->fresh += n; for (int i = 0; i < n; i++) add_op(&s->once, (GlslOp){OP_MOV, 1, 0, 0, f + i, AT_(i), 0, 0}); return f;
}
/* What depends on uniforms only is moved to code that runs once. */
static Split split(const GlslShader* sh, const GlslOp* code, int ops, const uint8_t* live, int from) {
    Split s = {0}; int* pos = malloc(((size_t)ops + 1) * sizeof(int)); s.regs = sh->regs; s.fresh = from > s.regs ? from : s.regs; s.map = malloc((size_t)sh->regs * sizeof(int) + 4); s.same = calloc(1, (size_t)sh->regs + 1); int deep = 0;
    if (!pos || !s.map || !s.same) { s.main.bad = 1; free(pos); return s; }
    for (int i = 0; i < sh->regs; i++) s.map[i] = -1; for (int i = 0; i < sh->constants; i++) s.same[sh->constant[i].reg] = 1;
    for (int i = 0; i < sh->uniforms; i++) memset(s.same + sh->uniform[i].reg, 1, (size_t)glsl_size(sh, sh->uniform[i].t));
    uint8_t* fixed_ = malloc((size_t)sh->regs + 1); if (!fixed_) { s.main.bad = 1; free(pos); return s; } memcpy(fixed_, s.same, (size_t)sh->regs);
    for (int i = 0; i < ops; i++) {
        GlslOp o = code[i]; pos[i] = s.main.n; int *at[3], n[3], r = reads(&o, at, n), w = written(&o), all = 1;
        if (o.op == OP_IF) { deep++; for (int k = 0; k < s.regs; k++) if (s.map[k] >= 0) put_back(&s, k); }
        if (o.op == OP_ENDIF) deep--;
        for (int k = 0; k < r; k++) for (int j = 0; j < n[k]; j++) all &= s.same[*at[k] + j];
        if (o.op == OP_END) for (int k = 0; k < sh->statics; k++) if (live[k] && s.map[k] >= 0) put_back(&s, k);
        if (o.op == OP_MOVM || o.op == OP_STOREI) for (int k = 0; k < w; k++) if (s.map[o.d + k] >= 0) put_back(&s, o.d + k);
        if (all && r && w && !deep && o.op != OP_MOVM && o.op != OP_STOREI && o.op != OP_TEX && o.op != OP_DDX && o.op != OP_DDY) {
            for (int k = 0; k < r; k++) *at[k] = gathered(&s, *at[k], n[k]);
            int d = o.d; o.d = s.fresh; s.fresh += w; add_op(&s.once, o); for (int k = 0; k < w; k++) { s.map[d + k] = o.d + k; s.same[d + k] = 1; } continue;
        }
        for (int k = 0; k < r; k++) {
            int some = 0, same_ = 1; for (int j = 0; j < n[k]; j++) { some |= s.map[*at[k] + j] >= 0; same_ &= s.same[*at[k] + j]; } if (!some) continue;
            if (same_) *at[k] = gathered(&s, *at[k], n[k]); else for (int j = 0; j < n[k]; j++) if (s.map[*at[k] + j] >= 0) put_back(&s, *at[k] + j);
        }
        for (int k = 0; k < w; k++) { s.map[o.d + k] = -1; s.same[o.d + k] = fixed_[o.d + k]; }
        if (i < ops) add_op(&s.main, o);
    }
    for (int i = 0; i < s.main.n && !s.main.bad; i++) if (s.main.p[i].op == OP_IF || s.main.p[i].op == OP_ELSE) s.main.p[i].c = pos[s.main.p[i].c];
    add_op(&s.once, (GlslOp){OP_END, 0, 0, 0, 0, 0, 0, 0}); free(fixed_); free(pos); return s;
}
static GlslShader* only_code(const GlslShader* s, Code* c, int regs) { GlslShader* o = calloc(1, sizeof(*o)); if (!o || c->bad) { free(o); free(c->p); return 0; } o->ok = 1; if (s->constants && (o->constant = malloc((size_t)s->constants * sizeof(*s->constant)))) { memcpy(o->constant, s->constant, (size_t)s->constants * sizeof(*s->constant)); o->constants = s->constants; } o->code = c->p; o->ops = c->n; o->regs = regs; return o; }
GlslShader* glsl_part(const GlslShader* s, const uint8_t* wanted, int discards, int from, GlslShader** once) {
    if (once) *once = 0;
    for (int i = 0; i < s->ops; i++) if (s->code[i].op >= OP_LOOP && s->code[i].op <= OP_ENDLOOP) return 0;
    uint8_t* live = calloc(1, (size_t)s->regs + 1); if (!live) return 0; memcpy(live, wanted, (size_t)s->statics); Code a = needed(s->code, s->ops, live, discards); if (a.bad) { free(live); free(a.p); return 0; }
    if (!once) { free(live); return only_code(s, &a, s->regs); }
    Split p = split(s, a.p, a.n, wanted, from); free(a.p); free(p.map); free(p.same); if (p.main.bad || p.once.bad) { free(live); free(p.main.p); free(p.once.p); return 0; }
    /* once more: what was put back for nothing goes */
    uint8_t* l = realloc(live, (size_t)p.fresh + 1); if (!l) { free(live); free(p.main.p); free(p.once.p); return 0; } memset(l, 0, (size_t)p.fresh); memcpy(l, wanted, (size_t)s->statics);
    Code b = needed(p.main.p, p.main.n, l, discards); free(p.main.p); free(l); GlslShader* o = only_code(s, &b, p.fresh); *once = only_code(s, &p.once, p.fresh); if (!o || !*once) { glsl_free(o); glsl_free(*once); *once = 0; return 0; } return o;
}
/* j: which part of the texel l and q are times of, -1: none; in: 1 + the number of an input. */
typedef struct { int in, j; float k, l, m, q; } Tv;
static int tv_add(Tv a, Tv b, float times, Tv* o) { if (a.in || b.in || (a.j >= 0 && b.j >= 0 && a.j != b.j)) return 0; *o = (Tv){0, a.j >= 0 ? a.j : b.j, a.k + b.k * times, a.l + b.l * times, a.m + b.m * times, a.q + b.q * times}; return 1; }
static int tv_mul(Tv a, Tv b, Tv* o) {
    if (a.in || b.in) return 0; if (a.j >= 0) { Tv t = a; a = b; b = t; } if (a.j >= 0 || (a.m != 0 && (b.m != 0 || b.q != 0))) return 0;
    *o = (Tv){0, b.j, a.k * b.k, a.k * b.l, a.k * b.m + a.m * b.k, a.k * b.q + a.m * b.l}; return 1;
}
int glsl_texel(const GlslShader* s, const __m128* regs, const int* in, int ins, int out, GlslTexel* to) {
    static __thread Tv* v; static __thread int room; if (s->regs > room) { free(v); v = malloc((size_t)s->regs * sizeof(Tv)); room = v ? s->regs : 0; if (!v) return 0; }
    for (int i = 0; i < s->ops; i++) { int o = s->code[i].op; if (o >= OP_IF && o != OP_CALLB && o != OP_CALLE && o != OP_RET && o != OP_END) return 0; }
    for (int i = 0; i < s->regs; i++) v[i] = (Tv){0, -1, _mm_cvtss_f32(regs[i]), 0, 0, 0}; for (int i = 0; i < ins; i++) v[in[i]].in = i + 1;
    to->unit = -1; int deep = 0;
#define FIXED(x) ((x).j < 0 && !(x).in && (x).m == 0)
    for (int i = 0; i < s->ops; i++) {
        const GlslOp* o = &s->code[i]; Tv *d = v + o->d, *a = v + o->a, *b = v + o->b; int n = o->n;
        switch (o->op) {
        case OP_NOP: break; case OP_CALLB: deep++; break; case OP_CALLE: deep--; break; case OP_END: goto end;
        case OP_RET: if (!deep) goto end; for (int k = deep; ; i++) { if (s->code[i].op == OP_CALLB) k++; if (s->code[i].op == OP_CALLE && --k < deep) break; } deep--; break;
        case OP_MOV: { Tv A = *a; for (int k = 0; k < n; k++) d[k] = o->ba ? A : a[k]; break; }
        case OP_ADD: case OP_SUB: for (int k = 0; k < n; k++) if (!tv_add(a[o->ba ? 0 : k], b[o->bb ? 0 : k], o->op == OP_ADD ? 1 : -1, &d[k])) return 0; break;
        case OP_MUL: for (int k = 0; k < n; k++) if (!tv_mul(a[o->ba ? 0 : k], b[o->bb ? 0 : k], &d[k])) return 0; break;
        case OP_MAD: { const Tv* c = v + o->c; Tv B = *b; for (int k = 0; k < n; k++) { Tv t; if (!tv_mul(a[k], o->bb ? B : b[k], &t) || !tv_add(t, c[k], 1, &d[k])) return 0; } break; }
        case OP_NEG: for (int k = 0; k < n; k++) if (!tv_add((Tv){0, -1, 0, 0, 0, 0}, a[k], -1, &d[k])) return 0; break;
        case OP_DIV: case OP_MIN: case OP_MAX: for (int k = 0; k < n; k++) { Tv A = a[o->ba ? 0 : k], B = b[o->bb ? 0 : k]; if (!FIXED(A) || !FIXED(B)) return 0; d[k] = (Tv){0, -1, o->op == OP_DIV ? A.k / B.k : (o->op == OP_MIN ? A.k < B.k : A.k > B.k) ? A.k : B.k, 0, 0, 0}; } break;
        case OP_FLOOR: case OP_ABS: for (int k = 0; k < n; k++) { if (!FIXED(a[k])) return 0; d[k] = (Tv){0, -1, o->op == OP_ABS ? fabsf(a[k].k) : floorf(a[k].k), 0, 0, 0}; } break;
        case OP_TEX: {
            if (to->unit >= 0 || !FIXED(*b) || !a[0].in || !a[1].in || (o->c != 2 && o->c != (2 | 32)) || (o->c & 32 && !FIXED(a[3]))) return 0; to->unit = (int)b->k; to->mode = o->c; to->level = o->c & 32 ? a[3].k : 0; to->u = a[0].in - 1; to->v = a[1].in - 1;
            for (int k = 0; k < 3; k++) d[k] = (Tv){0, k, 0, 1, 0, 0}; d[3] = (Tv){0, -1, 0, 0, 1, 0}; break; }
        default: return 0;
        }
    }
end:
    if (to->unit < 0) return 0;
    for (int k = 0; k < 4; k++) { Tv x = v[out + k]; if (x.in || (x.j >= 0 && x.j != k && (x.l != 0 || x.q != 0)) || !(fabsf(x.k) + fabsf(x.l) + fabsf(x.m) + fabsf(x.q) < 1e6f)) return 0; if (k == 3) { if (x.j >= 0 && (x.l != 0 || x.q != 0)) return 0; x.l = x.m; x.m = x.q = 0; } to->k[k] = x.k; to->l[k] = x.l; to->m[k] = x.m; to->q[k] = x.q; }
    return 1;
#undef FIXED
}
int glsl_uses(const GlslShader* s, int reg, int n) { for (int i = 0; i < s->ops; i++) { int *at[3], k[3], r = reads(&s->code[i], at, k); for (int j = 0; j < r; j++) if (*at[j] < reg + n && *at[j] + k[j] > reg) return 1; } return 0; }
int glsl_linear(const GlslShader* s, int in, int out) {
    uint8_t* d = calloc(1, (size_t)s->regs + 1); int good = d != 0; if (!d) return 0; memset(d + in, 1, 3);        /* 0: the same for all, 1: a sum as wanted, 2: something else */
    for (int i = 0; i < s->ops && good; i++) {
        const GlslOp* o = &s->code[i]; if (o->op == OP_NOP) continue; if (o->op == OP_END) break; if (o->op >= OP_IF || o->op == OP_MOVM || o->op == OP_STOREI) { good = 0; break; }
#define MORE(a, b) ((a) > (b) ? (a) : (b))
#define TIMES(a, b) ((a) && (b) ? 2 : MORE(a, b))
        if (o->op == OP_MOV || (o->op >= OP_ADD && o->op <= OP_DIV) || o->op == OP_MAD || o->op == OP_NEG) {
            for (int k = 0; k < o->n; k++) { int a = d[o->a + (o->ba ? 0 : k)], b = o->op == OP_MOV || o->op == OP_NEG ? 0 : d[o->b + (o->bb ? 0 : k)]; d[o->d + k] = (uint8_t)(o->op == OP_MUL ? TIMES(a, b) : o->op == OP_DIV ? b ? 2 : a : o->op == OP_MAD ? MORE(TIMES(a, b), d[o->c + k]) : MORE(a, b)); }
        } else if (o->op == OP_DOT) { int m = 0; for (int k = 0; k < o->c; k++) { int t = TIMES(d[o->a + k], d[o->b + k]); m = MORE(m, t); } d[o->d] = (uint8_t)m; }
        else { int *at[3], n[3], r = reads(o, at, n), any = 0; for (int k = 0; k < r; k++) for (int j = 0; j < n[k]; j++) any |= d[*at[k] + j]; memset(d + o->d, any ? 2 : 0, (size_t)written(o)); }
    }
    for (int k = 0; k < 4; k++) good &= d[out + k] < 2; free(d); return good;
}
/* cls: 1 always the same, 2 a constant, 3 of inner, 4 of outer. */
int glsl_cut(const GlslShader* s, const GlslShader* once, int id, const int* out, int outs, int linear, int from, GlslShader** inner, GlslShader** outer, int* unit, int* key, int* made) {
    int ops = s->ops, most = linear ? 3 : GLSL_CUTS, regs = from + most, keys = -1, room = 1, cuts = 0, cut[GLSL_CUTS][2] = {{0}}; if (regs < s->regs) regs = s->regs; Code a = {0}, b = {0}, c = {0}, d = {0}; *inner = *outer = 0; *unit = -1;
    for (int i = 0; i < ops; i++) { const GlslOp* o = &s->code[i]; int *at[3], n[3], r; if (o->op == OP_END) { ops = i; break; } if (o->op >= OP_IF || o->op == OP_MOVM || o->op == OP_STOREI || o->op == OP_LOADI || o->op == OP_DDX || o->op == OP_DDY || (o->op == OP_TEX && ((o->c & 7) != 5 ? linear : o->c & 64))) return -1; r = reads(o, at, n); for (int k = 0; k < r; k++) room += n[k]; }
    uint8_t *cls = calloc((size_t)ops + 1, 1), *addr = calloc((size_t)ops + 1, 1), *fixed_ = calloc((size_t)regs + 1, 1), *live = calloc((size_t)regs + 1, 1); int *def = malloc(((size_t)regs + 1) * sizeof(int)), *link = malloc((size_t)room * sizeof(int)), *start = malloc(((size_t)ops + 1) * sizeof(int)), used = 0;
    if (!cls || !addr || !fixed_ || !live || !def || !link || !start) goto end;
    for (int i = 0; i < s->constants; i++) fixed_[s->constant[i].reg] = 1;
    for (int i = 0; once && i < once->ops; i++) { const GlslOp* o = &once->code[i]; int *at[3], n[3], r = reads(o, at, n), w = written(o), all = o->op < OP_IF && o->op != OP_LOADI && o->op != OP_STOREI && o->op != OP_TEX; for (int k = 0; k < r; k++) for (int j = 0; j < n[k]; j++) all &= fixed_[*at[k] + j]; if (o->op != OP_NOP) for (int k = 0; k < w; k++) fixed_[o->d + k] = (uint8_t)all; }
    for (int i = 0; i <= regs; i++) def[i] = -1;
#define EACH_READ(o) int *at[3], n[3], r = reads(o, at, n); for (int k = 0; k < r; k++) for (int j = 0; j < n[k]; j++)
    for (int i = 0; i < ops; i++) {                                     /* who made what it reads; does it depend on the corner? */
        const GlslOp* o = &s->code[i]; start[i] = used; if (o->op == OP_NOP) continue; int moves = 0, all = 1;
        EACH_READ(o) { int q = *at[k] + j, e = def[q]; link[used++] = e; moves |= e >= 0 ? cls[e] >= 3 : q == id; all &= e >= 0 ? cls[e] == 2 : fixed_[q]; }
        int tex = o->op == OP_TEX && (o->c & 7) == 5; cls[i] = tex ? 3 : o->op == OP_TEX ? 4 : moves ? 3 : all ? 2 : 1; if (tex) { if (def[o->b] >= 0 || (*unit >= 0 && *unit != o->b)) goto end; *unit = o->b; } for (int k = 0; k < written(o); k++) def[o->d + k] = i;
    }
    if (*unit < 0) goto end; for (int k = 0; k < outs && linear; k++) if (def[out[k]] < 0) goto end;
    for (int i = ops - 1; i >= 0; i--) { const GlslOp* o = &s->code[i]; if (o->op == OP_NOP) continue; int u = start[i], tex = o->op == OP_TEX && cls[i] == 3; EACH_READ(o) { int e = link[u++]; if (e >= 0 && (addr[i] || (tex && !k))) addr[e] = 1; } }
    for (int i = 0; i < ops; i++) {                                     /* the camera comes in: from there on it is outer */
        const GlslOp* o = &s->code[i]; if (cls[i] != 3) continue; int u = start[i], all = 1, far_ = 0; EACH_READ(o) { int q = *at[k] + j, e = link[u++]; all &= e >= 0 ? cls[e] == 2 || cls[e] == 3 : fixed_[q] || q == id; far_ |= e >= 0 && cls[e] == 4; }
        if (addr[i] || o->op == OP_TEX) { if (far_) goto end; } else if (!all) cls[i] = 4;
    }
    for (int i = 0; i < ops; i++) {
        const GlslOp* o = &s->code[i]; if (cls[i] != 4) continue; int u = start[i];
        EACH_READ(o) { int q = *at[k] + j, e = link[u++], m = 0; if (e < 0 && q == id) goto end; if (e < 0 || cls[e] != 3) continue; while (m < cuts && (cut[m][0] != e || cut[m][1] != q)) m++; if (m < cuts) continue; if (cuts == most) goto end; cut[cuts][0] = e; cut[cuts++][1] = q; }
    }
    for (int k = 0; k < outs; k++) { int e = def[out[k]], m = 0; if (e < 0 || cls[e] != 3) continue; if (linear) goto end; while (m < cuts && (cut[m][0] != e || cut[m][1] != out[k])) m++; if (m < cuts) continue; if (cuts == most) goto end; cut[cuts][0] = e; cut[cuts++][1] = out[k]; }
    if (linear ? cuts != 3 : !cuts) goto end;
    for (int i = 0; i < ops; i++) {
        if (s->code[i].op == OP_NOP) continue; if (cls[i] < 4) add_op(&a, s->code[i]); if (cls[i] != 3) add_op(&b, s->code[i]);
        for (int m = 0; m < cuts; m++) if (cut[m][0] == i) { add_op(&a, (GlslOp){OP_MOV, 1, 0, 0, from + m, cut[m][1], 0, 0}); add_op(&b, (GlslOp){OP_MOV, 1, 0, 0, cut[m][1], from + m, 0, 0}); }
    }
    add_op(&a, (GlslOp){OP_END, 0, 0, 0, 0, 0, 0, 0}); add_op(&b, (GlslOp){OP_END, 0, 0, 0, 0, 0, 0, 0}); if (a.bad || b.bad) goto end;
    memset(live + from, 1, (size_t)cuts); c = needed(a.p, a.n, live, 0); memset(live, 0, (size_t)regs); for (int k = 0; k < outs; k++) live[out[k]] = 1; d = needed(b.p, b.n, live, 0); if (c.bad || d.bad) goto end;
    keys = 0; memset(live, 0, (size_t)regs); live[id] = 1;              /* what is there or known */
    for (int i = 0; i < c.n && keys >= 0; i++) { const GlslOp* o = &c.p[i]; { EACH_READ(o) { int q = *at[k] + j; if (live[q] || fixed_[q]) continue; live[q] = 1; if (keys == 32) { keys = -1; goto end; } key[keys++] = q; } } for (int k = 0; k < written(o); k++) live[o->d + k] = 1; }
    *inner = only_code(s, &c, regs); *outer = only_code(s, &d, regs); c.p = d.p = 0; *made = cuts; if (!*inner || !*outer || (linear && !glsl_linear(*outer, from, out[0]))) { glsl_free(*inner); glsl_free(*outer); *inner = *outer = 0; keys = -1; }
end: free(cls); free(addr); free(fixed_); free(live); free(def); free(link); free(start); free(a.p); free(b.p); free(c.p); free(d.p); return keys;
}
static unsigned unit_of(const GlslShader* s, const __m128* regs, int i) {
        int r = s->code[i].b; for (int j = i - 1; j >= 0 && r >= s->statics; j--) { const GlslOp* o = &s->code[j]; int w = written(o); if (r < o->d || r >= o->d + w) continue; if (o->op != OP_MOV) return ~0u; r = o->a + (o->ba ? 0 : r - o->d); } if (r >= s->statics) return ~0u;       /* a sampler is never assigned, only handed to functions: the copy before counts */
        for (int j = 0; j < s->ops; j++) { const GlslOp* o = &s->code[j]; int w = written(o); if (r >= o->d && r < o->d + w) return ~0u; } int u = (int)_mm_cvtss_f32(regs[r]); return u >= 0 && u < 32 ? 1u << u : 0;
}
void glsl_units(const GlslShader* s, const __m128* regs, unsigned by[8]) { for (int i = 0; i < s->ops; i++) if (s->code[i].op == OP_TEX) by[s->code[i].c & 7] |= unit_of(s, regs, i); }
int glsl_count(const GlslShader* s, int what) {
    int k = 0; for (int i = 0; i < s->ops; i++) { int o = s->code[i].op; k += what == GLSL_TEXTURES ? o == OP_TEX : what == GLSL_SLOPES ? o == OP_DDX || o == OP_DDY : what == GLSL_DISCARDS ? o == OP_DISCARD : 1; } return k;
}
