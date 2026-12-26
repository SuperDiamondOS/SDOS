/* For glsl.c, which includes this file: runs of plain instructions of a shader as x86-64 machine
   code (SSE2). glsl_run() stays in charge: it follows the branches and loops, looks up textures
   and calls sin() and its like; where a run was translated, it calls that instead.
   Every result has the bits that the loop in glsl_run() gives, except uint(x) of what does not fit
   in a uint. A shader is translated when it has run a while. Without memory for code, or on
   another processor, all goes on as before.
   An if or a function without anything that glsl_run() has to do becomes a part of such a run: both sides
   are worked out, and what they assign counts in their own lanes only.
   rdi: the registers of the shader, rsi: masks, the first one says which lanes take part, the others are
   made here (they have the numbers from X_MASK on). xmm4 to 15 hold
   shader registers that were used last (they are always in memory as well), xmm0 to 3 are free. */
enum { X_MASKS = 64, X_MASK = 1 << 24 };
#if defined(__x86_64__) && !defined(SDGL_NO_X64)
#include <sys/mman.h>
#define X64_CODE
typedef struct { uint8_t* p; int n, room, bad, at[16], used[16], clock, act, masks, deep; struct { int outer, other, ret; } in[X_MASKS]; } X64;
enum { X_ONE, X_MINUS, X_WHOLE, X_31, X_LOW, X_2P31, X_2P16, X_LANE0, X_LANE1, X_LANE2, X_LANE3, X_CONSTANTS };      /* numbers at the start of the code */
static const uint32_t x_numbers[X_CONSTANTS][4] = {
#define FOUR(v) {v, v, v, v}
    FOUR(0x3f800000u), FOUR(0x80000000u), FOUR(0x4b000000u), FOUR(31u), FOUR(0xffffu), FOUR(0x4f000000u), FOUR(0x47800000u), {~0u, 0, 0, 0}, {0, ~0u, 0, 0}, {0, 0, ~0u, 0}, {0, 0, 0, ~0u}};
#undef FOUR
static void x_byte(X64* x, int v) { if (x->n == x->room) { int r = x->room ? x->room * 2 : 4096; uint8_t* q = realloc(x->p, (size_t)r); if (!q) { x->bad = 1; x->n = 0; return; } x->p = q; x->room = r; } x->p[x->n++] = (uint8_t)v; }
static void x_int(X64* x, int v) { for (int i = 0; i < 4; i++) x_byte(x, v >> 8 * i & 255); }
static void x_head(X64* x, int prefix, int op, int a, int b) { if (prefix) x_byte(x, prefix); int rex = 0x40 | (a >> 3) << 2 | b >> 3; if (rex != 0x40) x_byte(x, rex); x_byte(x, 0x0f); x_byte(x, op); }
static void x_rr(X64* x, int prefix, int op, int a, int b) { x_head(x, prefix, op, a, b); x_byte(x, 0xc0 | (a & 7) << 3 | (b & 7)); }
static void x_rm(X64* x, int prefix, int op, int a, int reg) { x_head(x, prefix, op, a, 0); x_byte(x, (reg >= X_MASK ? 0x86 : 0x87) | (a & 7) << 3); x_int(x, (reg >= X_MASK ? reg - X_MASK : reg) * 16); }
static void x_rc(X64* x, int prefix, int op, int a, int number) { x_head(x, prefix, op, a, 0); x_byte(x, 0x05 | (a & 7) << 3); x_int(x, number * 16 - (x->n + 4)); }     /* no byte may follow */
enum { MOVAPS = 0x28, SQRTPS = 0x51, ANDPS = 0x54, ANDNPS, ORPS, XORPS, ADDPS, MULPS, SUBPS = 0x5c, MINPS, DIVPS, MAXPS, CMPPS = 0xc2, SHUFPS = 0xc6 };
static void x_cmp(X64* x, int a, int b, int how) { x_rr(x, 0, CMPPS, a, b); x_byte(x, how); }        /* 0 ==, 1 <, 2 <=, 4 !=, 5 not < */
static void x_zero(X64* x, int a) { x_rr(x, 0, XORPS, a, a); }
/* An xmm register for something new. The ones used by the instruction so far stay. */
static int x_new(X64* x) { int k = 4; for (int i = 5; i < 16; i++) if (x->used[i] < x->used[k]) k = i; x->at[k] = -1; x->used[k] = ++x->clock; return k; }
static int x_get(X64* x, int reg) { for (int i = 4; i < 16; i++) if (x->at[i] == reg) { x->used[i] = ++x->clock; return i; } int k = x_new(x); x_rm(x, 0, MOVAPS, k, reg); x->at[k] = reg; return k; }
static void x_put(X64* x, int reg, int k) { for (int i = 4; i < 16; i++) if (x->at[i] == reg) x->at[i] = -1; x->at[k] = reg; x_rm(x, 0, 0x29, k, reg); }
static void x_put0(X64* x, int reg) { int k = x_new(x); x_rr(x, 0, MOVAPS, k, 0); x_put(x, reg, k); }
/* xmm3 rounded down (or towards 0) into xmm0; changes 1 and 2. As ifloor() and itrunc(). */
static void x_round(X64* x, int down_) {
    x_rr(x, 0xf3, 0x5b, 1, 3); x_rr(x, 0, 0x5b, 1, 1); x_rc(x, 0, MOVAPS, 2, X_MINUS); x_rr(x, 0, ANDNPS, 2, 3); x_rc(x, 0, MOVAPS, 0, X_WHOLE); x_cmp(x, 2, 0, 5);
    if (down_) { x_rr(x, 0, MOVAPS, 0, 3); x_cmp(x, 0, 1, 1); { int k = x_new(x); x_rc(x, 0, MOVAPS, k, X_ONE); x_rr(x, 0, ANDPS, 0, k); } x_rr(x, 0, SUBPS, 1, 0); }
    x_rr(x, 0, MOVAPS, 0, 2); x_rr(x, 0, ANDPS, 0, 3); x_rr(x, 0, ANDNPS, 2, 1); x_rr(x, 0, ORPS, 0, 2);
}
static void x_and1(X64* x, int k) { x_rc(x, 0, ANDPS, k, X_ONE); }
/* t = a, then t = t op b, for register numbers of the shader. */
static int x_two(X64* x, int prefix, int op, int a, int b) { int A = x_get(x, a), B = x_get(x, b), t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, prefix, op, t, B); return t; }
static int x_known(const GlslShader* s, int reg, uint32_t* v) { for (int i = 0; i < s->constants; i++) if (s->constant[i].reg == reg) { memcpy(v, &s->constant[i].v, 4); return 1; } return 0; }
static int x_can(const GlslShader* s, const GlslOp* o) {
    uint32_t by; if (o->op == OP_BITS) return o->c == '&' || o->c == '|' || o->c == '^' || o->c == '%' || ((o->c == K_SHL || o->c == K_SHR) && (o->n == 1 || o->bb) && x_known(s, o->b, &by));
    if (o->op == OP_UINT) switch (o->c) { case '+': case '-': case '&': case '|': case '^': case '*': case '<': case K_LE: case K_EQ: case K_NE: case K_SHL: case K_SHR: return 1; default: return 0; }
    return o->op <= OP_SQRT || o->op == OP_RSQ || o->op == OP_MOD || o->op == OP_DOT || o->op == OP_DDX || o->op == OP_DDY || (o->op >= OP_FTOU && o->op <= OP_UTOI);
}
static void x_uint(X64* x, const GlslShader* s, int k, int d, int a, int b) {
    int t; switch (k) {
    case '+': t = x_two(x, 0x66, 0xfe, a, b); break; case '-': t = x_two(x, 0x66, 0xfa, a, b); break; case '&': t = x_two(x, 0x66, 0xdb, a, b); break; case '|': t = x_two(x, 0x66, 0xeb, a, b); break; case '^': t = x_two(x, 0x66, 0xef, a, b); break;
    case K_EQ: t = x_two(x, 0x66, 0x76, a, b); x_and1(x, t); break;
    case K_NE: t = x_two(x, 0x66, 0x76, a, b); x_rc(x, 0, ANDNPS, t, X_ONE); break;
    case '<': case K_LE: { int A = x_get(x, k == '<' ? b : a), B = x_get(x, k == '<' ? a : b); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, MOVAPS, 0, B); x_rc(x, 0, XORPS, t, X_MINUS); x_rc(x, 0, XORPS, 0, X_MINUS); x_rr(x, 0x66, 0x66, t, 0); x_rc(x, 0, k == '<' ? ANDPS : ANDNPS, t, X_ONE); break; }
    case '*': { int A = x_get(x, a), B = x_get(x, b); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0x66, 0xf4, t, B); x_rr(x, 0, MOVAPS, 0, A); x_rr(x, 0, MOVAPS, 1, B); for (int i = 0; i < 2; i++) { x_rr(x, 0x66, 0x73, 2, i); x_byte(x, 32); } x_rr(x, 0x66, 0xf4, 0, 1);
        x_rr(x, 0x66, 0x70, t, t); x_byte(x, 8); x_rr(x, 0x66, 0x70, 0, 0); x_byte(x, 8); x_rr(x, 0x66, 0x62, t, 0); break; }
    default: { uint32_t by; int A = x_get(x, a), op = k == K_SHL ? 6 : 2;                          /* psrld is /2, pslld /6 */
        if (x_known(s, b, &by)) { t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0x66, 0x72, op, t); x_byte(x, (int)(by & 31)); break; }
        int B = x_get(x, b); t = x_new(x); x_zero(x, t); x_rr(x, 0, MOVAPS, 0, B); x_rc(x, 0, ANDPS, 0, X_31);
        for (int i = 0; i < 4; i++) { x_rr(x, 0x66, 0x70, 1, 0); x_byte(x, i); x_rr(x, 0x66, 0x73, 6, 1); x_byte(x, 32); x_rr(x, 0x66, 0x73, 2, 1); x_byte(x, 32); x_rr(x, 0, MOVAPS, 2, A); x_rr(x, 0x66, k == K_SHL ? 0xf2 : 0xd2, 2, 1); x_rc(x, 0, ANDPS, 2, X_LANE0 + i); x_rr(x, 0, ORPS, t, 2); } }
    }
    x_put(x, d, t);
}
static void x_bits(X64* x, const GlslShader* s, int k, int d, int a, int b) {
    int A = x_get(x, a), t; uint32_t by; float f;
    if (k == '%') { int B = x_get(x, b); x_rr(x, 0, MOVAPS, 3, A); x_rr(x, 0, DIVPS, 3, B); x_round(x, 0); A = x_get(x, a); B = x_get(x, b); x_rr(x, 0, MULPS, 0, B); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, SUBPS, t, 0); x_zero(x, 1); x_cmp(x, 1, B, 4); x_rr(x, 0, ANDPS, t, 1); x_put(x, d, t); return; }
    if (k == K_SHL || k == K_SHR) { (void)x_known(s, b, &by); memcpy(&f, &by, 4); t = x_new(x); x_rr(x, 0xf3, 0x5b, t, A); x_rr(x, 0x66, 0x72, k == K_SHL ? 6 : 4, t); x_byte(x, (int)f & 31); }
    else { int B = x_get(x, b); t = x_new(x); x_rr(x, 0xf3, 0x5b, t, A); x_rr(x, 0xf3, 0x5b, 0, B); x_rr(x, 0x66, k == '&' ? 0xdb : k == '|' ? 0xeb : 0xef, t, 0); }
    x_rr(x, 0, 0x5b, t, t); x_put(x, d, t);
}
static int x_mask(X64* x, int k) { int m = X_MASK + ++x->masks; x_put(x, m, k); return m; }
/* if, else, return and the two ends of a function. */
static void x_flow(X64* x, const GlslOp* o) {
    __typeof__(x->in[0])* e = &x->in[x->deep]; int t, k;
    switch (o->op) {
    case OP_IF: { int C_ = x_get(x, o->a), A = x_get(x, x->act); t = x_new(x); x_zero(x, t); x_cmp(x, t, C_, 4); k = x_new(x); x_rr(x, 0, MOVAPS, k, t); x_rr(x, 0, ANDNPS, k, A); x_rr(x, 0, ANDPS, t, A); e->outer = x->act; e->ret = -1; e->other = x_mask(x, k); x->act = x_mask(x, t); x->deep++; break; }
    case OP_ELSE: x->act = e[-1].other; break;
    case OP_CALLB: e->outer = x->act; e->other = -1; e->ret = 0; x->deep++; break;
    case OP_RET: { int c = x->deep - 1; while (x->in[c].ret < 0) c--; e = &x->in[c]; if (!e->ret) e->ret = x->act; else { int A = x_get(x, x->act), R = x_get(x, e->ret); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, ORPS, t, R); e->ret = x_mask(x, t); } t = x_new(x); x_zero(x, t); x->act = x_mask(x, t); break; }
    default: x->deep--; e--; x->act = e->outer; if (o->op == OP_ENDIF) { int c = x->deep - 1; while (c >= 0 && x->in[c].ret < 0) c--; if (c >= 0 && x->in[c].ret) { int A = x_get(x, x->act), R = x_get(x, x->in[c].ret); t = x_new(x); x_rr(x, 0, MOVAPS, t, R); x_rr(x, 0, ANDNPS, t, A); x->act = x_mask(x, t); } }
    }
}
/* The end of the if or function that begins at i, if all of it can be translated; more: masks it may need. 0: no. */
static int x_region(const GlslShader* s, int i, int* more) {
    int deep = 0, calls = 0, work = 0, masks = 0;
    for (; i < s->ops; i++) { const GlslOp* o = &s->code[i];
        switch (o->op) {
        case OP_IF: deep++; masks += 3; break; case OP_CALLB: deep++; calls++; break; case OP_ELSE: break; case OP_RET: if (!calls) return 0; masks += 2; break;
        case OP_ENDIF: case OP_CALLE: calls -= o->op == OP_CALLE; if (!--deep) { *more = masks; return i; } break;
        default: if (!x_can(s, o)) return 0; work += o->op == OP_NOP ? 0 : o->op == OP_DOT ? 1 : o->n; if (work > 256) return 0; }
        if (deep >= 32) return 0; }
    return 0;
}
static void x_op(X64* x, const GlslShader* s, const GlslOp* o) {
    static const uint8_t plain_[] = {[OP_ADD] = ADDPS, [OP_SUB] = SUBPS, [OP_MUL] = MULPS, [OP_DIV] = DIVPS, [OP_MIN] = MINPS, [OP_MAX] = MAXPS, [OP_AND] = ANDPS, [OP_OR] = ORPS, [OP_XOR] = XORPS}, how[] = {[OP_LT] = 1, [OP_LE] = 2, [OP_EQ] = 0, [OP_NE] = 4};
    int n = o->n, t;
    if (o->op == OP_NOP) return; if (o->op >= OP_IF) { x_flow(x, o); return; }
    if (o->op == OP_DOT) { x_rr(x, 0, MOVAPS, 0, x_get(x, o->a)); x_rr(x, 0, MULPS, 0, x_get(x, o->b)); for (int i = 1; i < o->c; i++) { x_rr(x, 0, MOVAPS, 1, x_get(x, o->a + i)); x_rr(x, 0, MULPS, 1, x_get(x, o->b + i)); x_rr(x, 0, ADDPS, 0, 1); } x_put0(x, o->d); return; }
    if (o->op == OP_MOV && o->ba) x_rr(x, 0, MOVAPS, 0, x_get(x, o->a));
    if (o->op == OP_MAD && o->bb) x_rr(x, 0, MOVAPS, 0, x_get(x, o->b));
    if (o->op == OP_SEL) { x_zero(x, 3); x_cmp(x, 3, x_get(x, o->c), 4); }
    for (int i = 0; i < n; i++) {
        int d = o->d + i, a = o->ba ? o->a : o->a + i, b = o->bb ? o->b : o->b + i, one_ = o->a + i;      /* one_: instructions with one operand never repeat it */
        switch (o->op) {
        case OP_MOV: if (o->ba) { x_put0(x, d); break; } { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_put(x, d, t); } break;
        case OP_MOVM: { int A = x_get(x, one_), D = x_get(x, d), M = x_get(x, x->act); t = x_new(x); x_rr(x, 0, MOVAPS, 0, M); x_rr(x, 0, MOVAPS, t, 0); x_rr(x, 0, ANDPS, 0, A); x_rr(x, 0, ANDNPS, t, D); x_rr(x, 0, ORPS, t, 0); x_put(x, d, t); break; }
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MIN: case OP_MAX: case OP_AND: case OP_OR: case OP_XOR: x_put(x, d, x_two(x, 0, plain_[o->op], a, b)); break;
        case OP_IDIV: { int A = x_get(x, a), B = x_get(x, b); x_rr(x, 0, MOVAPS, 3, A); x_rr(x, 0, DIVPS, 3, B); x_round(x, 0); x_zero(x, 1); x_cmp(x, 1, B, 4); x_rr(x, 0, ANDPS, 0, 1); x_put0(x, d); break; }
        case OP_MAD: { int A = x_get(x, one_), B = o->bb ? 0 : x_get(x, o->b + i), C_ = x_get(x, o->c + i); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, MULPS, t, B); x_rr(x, 0, ADDPS, t, C_); x_put(x, d, t); break; }
        case OP_LT: case OP_LE: case OP_EQ: case OP_NE: { int A = x_get(x, a), B = x_get(x, b); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_cmp(x, t, B, how[o->op]); x_and1(x, t); x_put(x, d, t); break; }
        case OP_NOT: { int A = x_get(x, one_); t = x_new(x); x_rc(x, 0, MOVAPS, t, X_ONE); x_rr(x, 0, SUBPS, t, A); x_put(x, d, t); break; }
        case OP_SEL: { int A = x_get(x, o->a + i), B = x_get(x, o->b + i); t = x_new(x); x_rr(x, 0, MOVAPS, t, 3); x_rr(x, 0, MOVAPS, 0, 3); x_rr(x, 0, ANDPS, 0, B); x_rr(x, 0, ANDNPS, t, A); x_rr(x, 0, ORPS, t, 0); x_put(x, d, t); break; }
        case OP_NEG: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rc(x, 0, XORPS, t, X_MINUS); x_put(x, d, t); break; }
        case OP_ABS: { int A = x_get(x, one_); t = x_new(x); x_rc(x, 0, MOVAPS, t, X_MINUS); x_rr(x, 0, ANDNPS, t, A); x_put(x, d, t); break; }
        case OP_FLOOR: case OP_TRUNC: x_rr(x, 0, MOVAPS, 3, x_get(x, one_)); x_round(x, o->op == OP_FLOOR); x_put0(x, d); break;
        case OP_CEIL: x_rr(x, 0, MOVAPS, 3, x_get(x, one_)); x_rc(x, 0, XORPS, 3, X_MINUS); x_round(x, 1); x_rc(x, 0, XORPS, 0, X_MINUS); x_put0(x, d); break;
        case OP_FRACT: x_rr(x, 0, MOVAPS, 3, x_get(x, one_)); x_round(x, 1); x_rr(x, 0, SUBPS, 3, 0); x_rr(x, 0, MOVAPS, 0, 3); x_put0(x, d); break;
        case OP_MOD: { int A = x_get(x, a), B = x_get(x, b); x_rr(x, 0, MOVAPS, 3, A); x_rr(x, 0, DIVPS, 3, B); x_round(x, 1); A = x_get(x, a); B = x_get(x, b); x_rr(x, 0, MULPS, 0, B); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, SUBPS, t, 0); x_put(x, d, t); break; }
        case OP_SIGN: { int A = x_get(x, one_); t = x_new(x); x_zero(x, t); x_cmp(x, t, A, 1); x_and1(x, t); x_rr(x, 0, MOVAPS, 0, A); x_zero(x, 1); x_cmp(x, 0, 1, 1); x_and1(x, 0); x_rr(x, 0, SUBPS, t, 0); x_put(x, d, t); break; }
        case OP_SQRT: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, SQRTPS, t, A); x_put(x, d, t); break; }
        case OP_RSQ: { int A = x_get(x, one_); x_rr(x, 0, SQRTPS, 0, A); t = x_new(x); x_rc(x, 0, MOVAPS, t, X_ONE); x_rr(x, 0, DIVPS, t, 0); x_put(x, d, t); break; }
        case OP_DDX: case OP_DDY: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0, SHUFPS, t, t); x_byte(x, o->op == OP_DDX ? 0xf5 : 0xee); x_rr(x, 0, MOVAPS, 0, A); x_rr(x, 0, SHUFPS, 0, 0); x_byte(x, o->op == OP_DDX ? 0xa0 : 0x44); x_rr(x, 0, SUBPS, t, 0); x_put(x, d, t); break; }
        case OP_UINT: x_uint(x, s, o->c, d, a, b); break; case OP_BITS: x_bits(x, s, o->c, d, a, b); break;
        case OP_FTOU: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0xf3, 0x5b, t, A); x_rr(x, 0, MOVAPS, 0, A); x_rc(x, 0, MOVAPS, 1, X_2P31); x_rr(x, 0, SUBPS, 0, 1); x_rr(x, 0xf3, 0x5b, 0, 0); x_rr(x, 0, MOVAPS, 1, t); x_rr(x, 0x66, 0x72, 4, 1); x_byte(x, 31); x_rr(x, 0, ANDPS, 0, 1); x_rr(x, 0, ORPS, t, 0); x_put(x, d, t); break; }
        case OP_UTOF: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, MOVAPS, t, A); x_rr(x, 0x66, 0x72, 2, t); x_byte(x, 16); x_rr(x, 0, 0x5b, t, t); x_rc(x, 0, MULPS, t, X_2P16); x_rr(x, 0, MOVAPS, 0, A); x_rc(x, 0, ANDPS, 0, X_LOW); x_rr(x, 0, 0x5b, 0, 0); x_rr(x, 0, ADDPS, t, 0); x_put(x, d, t); break; }
        case OP_UTOI: { int A = x_get(x, one_); t = x_new(x); x_rr(x, 0, 0x5b, t, A); x_put(x, d, t); break; }
        }
    }
}
/* Memory for code: pieces of 256 KB that are used again when nothing in them is left. */
typedef struct Chunk { struct Chunk* next; size_t used; int live; } Chunk;
enum { CHUNK = 256 * 1024 };
static Chunk* chunks;
static uint8_t* x_room(size_t n, void** owner) {
    n = (n + 63) & ~(size_t)63; if (n > CHUNK - 64) return 0; Chunk* c = chunks; while (c && c->used + n > CHUNK) c = c->next;
    if (!c) { c = mmap(0, CHUNK, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (c == MAP_FAILED) return 0; c->next = chunks; c->used = 64; c->live = 0; chunks = c; }
    uint8_t* p = (uint8_t*)c + c->used; c->used += n; c->live++; *owner = c; return p;
}
static void x_free(GlslShader* s) { if (s->chunk) { Chunk* c = s->chunk; if (!--c->live) c->used = 64; } free(s->fast); s->fast = 0; s->chunk = 0; }
int glsl_plain;      /* for tests: 1 translates nothing */
static void x_translate(GlslShader* s) {
    GlslOp* f = malloc(((size_t)s->ops + 1) * sizeof(GlslOp)); if (!f) return; memcpy(f, s->code, (size_t)s->ops * sizeof(GlslOp)); X64 x = {0}; int some = 0;
    for (int i = 0; i < X_CONSTANTS * 16; i++) x_byte(&x, ((const uint8_t*)x_numbers)[i]);
    for (int i = 0; i < s->ops;) {
        int j = i, work = 0, masks = 0, more, end; while (j < s->ops) { if (x_can(s, &s->code[j])) work += s->code[j++].op != OP_NOP; else if ((s->code[j].op == OP_IF || s->code[j].op == OP_CALLB) && (end = x_region(s, j, &more)) && masks + more < X_MASKS) { work += 2; masks += more; j = end + 1; } else break; } if (work < 2) { i = j > i ? j : i + 1; continue; }
        for (int k = 0; k < 16; k++) { x.at[k] = -1; x.used[k] = 0; } x.clock = 0; x.act = X_MASK; x.masks = x.deep = 0; int start = x.n; for (int k = i; k < j; k++) x_op(&x, s, &s->code[k]); x_byte(&x, 0xc3);
        f[i] = (GlslOp){OP_X64, 0, 0, 0, j - i - 1, start, 0, 0}; some = 1; i = j;
    }
    uint8_t* p = some && !x.bad ? x_room((size_t)x.n, &s->chunk) : 0; if (p) { memcpy(p, x.p, (size_t)x.n); s->native = p; s->fast = f; } else free(f); free(x.p);
}
#else
int glsl_plain;
static void x_free(GlslShader* s) { (void)s; }
static void x_translate(GlslShader* s) { (void)s; }
#endif
