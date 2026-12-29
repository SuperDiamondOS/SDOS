/* The arm32 half of SDC_ASM_COMPILER, included by sdc_asm.c: GNU-style (UAL)
   A32 assembly for ARMv6 and ARMv7-A without VFP/NEON and Thumb. Sections,
   labels, expressions, data directives and the ELF writer are the ones the
   AT&T syntax uses.

   On top of the GNU directives there: .word and .align n (2^n) as on ARM,
   .ltorg/.pool, .macro/.endm (\name, defaults, \@), .type. "ldr rd, =value"
   puts the value into a literal pool, which goes to the next .ltorg or to
   the end of the section. */

struct ArmOp { char* t; };   /* operand text, trimmed */
#define ARM_MAX_OPS 8

static int arm_split(char* s, char** out) {
    int n = split_operands(s, out, ARM_MAX_OPS);
    return n;
}
static int arm_reg(const char* s) {
    static const struct { const char* name; int r; } names[] = {
        {"sp",13},{"lr",14},{"pc",15},{"fp",11},{"ip",12},{"sl",10},{"sb",9},{"a1",0},{"a2",1},{"a3",2},{"a4",3},
        {"v1",4},{"v2",5},{"v3",6},{"v4",7},{"v5",8},{"v6",9},{"v7",10},{"v8",11}};
    if (lower(s[0]) == 'r' && is_digit(s[1])) {
        int r = s[1] - '0';
        if (is_digit(s[2])) { r = r * 10 + s[2] - '0'; if (s[3] || r < 10) return -1; } else if (s[2]) return -1;
        return r < 16 ? r : -1;
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (sdc_strieq(s, names[i].name)) return names[i].r;
    return -1;
}
static int arm_need_reg(struct Asm* a, const char* s) {
    int r = arm_reg(s);
    if (r < 0) { error(a, "register expected", s); return 0; }
    return r;
}
/* #value (the # is optional) */
static struct Val arm_value(struct Asm* a, const char* s) {
    int ok;
    while (is_space(*s)) s++;
    if (*s == '#') s++;
    return eval(a, s, &ok);
}
static sdc_i64 arm_number(struct Asm* a, const char* s, sdc_i64 lo, sdc_i64 hi) {
    struct Val v = arm_value(a, s);
    if (v.unknown) return 0;
    if (!plain(&v)) { error(a, "a constant is needed here", s); return 0; }
    if (v.v < lo || v.v > hi) { error(a, "constant out of range", s); return 0; }
    return v.v;
}
/* The 12-bit immediate field: 8 bits rotated right by an even count, or -1. */
static int arm_rotated(sdc_i64 value) {
    unsigned v = (unsigned)value;
    for (int r = 0; r < 16; r++) {
        unsigned k = r ? v << (2 * r) | v >> (32 - 2 * r) : v;
        if (k <= 255) return r << 8 | (int)k;
    }
    return -1;
}
/* Marks where code and data start in executable sections ($a, $d). */
static void arm_map(struct Asm* a, int code) {
    struct Section* s = &a->secs[a->cur];
    if (!a->arm || !a->final || !s->exec || s->nobits || s->map == code + 1) return;
    s->map = code + 1;
    if (sdc_grow((void**)&a->maps, &a->capmaps, a->nmaps + 1, sizeof(struct ArmMap))) return;
    struct ArmMap* m = &a->maps[a->nmaps++];
    m->section = a->cur; m->code = code; m->offset = s->size;
}
static void arm_word(struct Asm* a, sdc_u64 w) {
    sdc_u8 b[4] = {(sdc_u8)w, (sdc_u8)(w >> 8), (sdc_u8)(w >> 16), (sdc_u8)(w >> 24)};
    struct Section* s = &a->secs[a->cur];
    if (s->nobits) { error(a, "code in a .bss section", 0); s->size += 4; return; }
    if (s->size & 3) error(a, "misaligned instruction", 0);
    arm_map(a, 1);
    a->arm_code = 1; emit_bytes(a, b, 4); a->arm_code = 0;
}

/* ---- literal pools ----------------------------------------------------- */
static void arm_flush_pool(struct Asm* a, int section) {
    int any = 0, saved = a->cur;
    for (int i = 0; i < a->nlits; i++) {
        struct ArmLit* l = &a->lits[i];
        if (l->done || l->section != section) continue;
        a->cur = section;
        if (!any) while (a->secs[section].size & 3) { sdc_u8 z = 0; emit_bytes(a, &z, 1); }
        any = 1; l->done = 1;
        sdc_i64 at = (sdc_i64)a->secs[section].size;
        if (l->at != at) { l->at = at; a->changed = 1; }
        int line = a->line; a->line = l->line;
        emit_value(a, l->val, 4);
        a->line = line;
    }
    a->cur = saved;
}
static void arm_flush_all(struct Asm* a) { for (int i = 0; i < a->nsecs; i++) arm_flush_pool(a, i); }

/* ---- operands ----------------------------------------------------------- */
static int arm_shift_type(const char* s, sdc_size n) {
    return word_is(s, n, "lsl") || word_is(s, n, "asl") ? 0 : word_is(s, n, "lsr") ? 1 : word_is(s, n, "asr") ? 2 : word_is(s, n, "ror") ? 3 : word_is(s, n, "rrx") ? 4 : -1;
}
static unsigned arm_shift_amount(struct Asm* a, int type, const char* amount) {
    sdc_i64 k = arm_number(a, amount, 0, 32);
    if (k == 32 && (type == 1 || type == 2)) k = 0;
    else if (k == 32) error(a, "shift count out of range", amount);
    else if (!k) type = 0;   /* no shift */
    return (unsigned)k << 7 | (unsigned)type << 5;
}
/* "lsl #n", "lsr rs", "rrx" as bits 4-11 of an instruction */
static unsigned arm_shift(struct Asm* a, char* s, int allow_reg) {
    char* p = s; while (is_ident(*p) && *p != '#') p++;
    int type = arm_shift_type(s, (sdc_size)(p - s));
    if (type < 0) { error(a, "shift expected", s); return 0; }
    if (type == 4) return 3 << 5;
    while (is_space(*p)) p++;
    int r = arm_reg(p);
    if (r >= 0) { if (!allow_reg) error(a, "a register shift is not possible here", s); return (unsigned)r << 8 | (unsigned)type << 5 | 0x10; }
    return arm_shift_amount(a, type, p);
}
/* Register list {r0, r2-r5, lr} */
static unsigned arm_list(struct Asm* a, char* s) {
    sdc_size n = sdc_strlen(s);
    if (n && s[n - 1] == '^') { s[--n] = 0; while (n && is_space(s[n - 1])) s[--n] = 0; }
    if (n < 2 || s[0] != '{' || s[n - 1] != '}') { error(a, "register list expected", s); return 0; }
    s[n - 1] = 0; s++;
    char* items[16]; int count = split_operands(s, items, 16);
    unsigned mask = 0;
    for (int i = 0; i < count; i++) {
        char* dash = items[i]; while (*dash && *dash != '-') dash++;
        int from, to;
        if (*dash) { *dash = 0; char* lo = items[i]; char* hi = dash + 1; trim(&lo); trim(&hi); from = arm_need_reg(a, lo); to = arm_need_reg(a, hi); }
        else from = to = arm_need_reg(a, items[i]);
        if (to < from) error(a, "bad register range", 0);
        for (int r = from; r <= to; r++) mask |= 1u << r;
    }
    if (!mask) error(a, "empty register list", 0);
    return mask;
}
/* Distance from the pc an instruction at the current place sees to a label
   of this section. */
static int arm_distance(struct Asm* a, struct Val x, sdc_i64* d) {
    *d = 0;
    if (x.unknown) return 1;
    if (!resolvable(a, &x)) { error(a, "the label must be in this section", 0); return 0; }
    *d = x.v - (origin(a, a->cur) + (sdc_i64)a->secs[a->cur].size + 8);
    return 1;
}
/* Address operands o[0..n): [rn], [rn, #x]{!}, [rn, {-}rm{, shift}]{!},
   [rn], #x, [rn], {-}rm{, shift} or a label. Adds P, U, W, Rn and offset
   to w; extra: the ldrh/ldrsb/ldrd group. */
static sdc_u64 arm_address(struct Asm* a, sdc_u64 w, char** o, int n, int extra) {
    int limit = extra ? 255 : 4095, wback = 0, pre = 1;
    sdc_i64 off = 0; char* reg = 0; char* shift = 0; int rn = 15;
    if (n < 1) { error(a, "address expected", 0); return w; }
    if (*o[0] != '[') {
        if (n > 1 || !arm_distance(a, arm_value(a, o[0]), &off)) { error(a, "bad address", o[0]); return w; }
    } else {
        char* s = o[0]; sdc_size l = sdc_strlen(s);
        if (s[l - 1] == '!') { wback = 1; s[--l] = 0; while (l && is_space(s[l - 1])) s[--l] = 0; }
        if (s[l - 1] != ']') { error(a, "bad address", s); return w; }
        s[l - 1] = 0; s++;
        char* in[3]; int k = split_operands(s, in, 3);
        if (!k) { error(a, "bad address", s); return w; }
        rn = arm_need_reg(a, in[0]);
        char* second = k > 1 ? in[1] : 0;
        if (k > 2) shift = in[2];
        if (n > 1) {
            if (k > 1 || wback) { error(a, "bad address", o[1]); return w; }
            pre = 0; second = o[1]; if (n > 2) shift = o[2];
        }
        if (second) {
            char* r = second; int minus = 0;
            if (*r == '-' || *r == '+') { minus = *r == '-'; r++; while (is_space(*r)) r++; }
            if (arm_reg(r) >= 0) { reg = r; off = minus ? -1 : 0; }
            else { off = arm_number(a, second, -limit, limit); }
        }
    }
    w |= (sdc_u64)rn << 16 | (pre ? 1u << 24 : 0) | (wback ? 1u << 21 : 0) | (off < 0 ? 0 : 1u << 23);
    if (reg) {
        w |= (sdc_u64)arm_need_reg(a, reg);
        if (extra) { if (shift) error(a, "no shift is possible in this address", shift); }
        else { w |= 1u << 25; if (shift) w |= arm_shift(a, shift, 0); }
        return w;
    }
    if (shift) error(a, "bad address", shift);
    if (off < 0) off = -off;
    if (off > limit) { error(a, "address out of range", 0); off = 0; }
    if (extra) return w | 1u << 22 | (sdc_u64)(off & 0xf0) << 4 | (sdc_u64)(off & 15);
    return w | (sdc_u64)off;
}
static int arm_cond(const char* s) {
    static const char* const names[] = {"eq","ne","cs","cc","mi","pl","vs","vc","hi","ls","ge","lt","gt","le","al"};
    if (!s[0]) return 14;
    for (int i = 0; i < 15; i++) if (sdc_streq(s, names[i])) return i;
    return sdc_streq(s, "hs") ? 2 : sdc_streq(s, "lo") ? 3 : -1;
}

/* ---- instructions --------------------------------------------------------- */
enum { AI_DP, AI_CMP, AI_MOV, AI_SHIFT, AI_MUL, AI_MLA, AI_LONG, AI_LS, AI_LSX, AI_LSD, AI_LDM, AI_PUSH, AI_B, AI_BX, AI_FIXED, AI_IMM24,
       AI_RR, AI_EXT, AI_EXTA, AI_LDREX, AI_STREX, AI_LDREXD, AI_STREXD, AI_MCR, AI_MCRR, AI_MRS, AI_MSR, AI_CPS, AI_SRS, AI_RFE, AI_BARRIER,
       AI_MOVW, AI_BF, AI_BFC, AI_DIV, AI_IMM16, AI_ADR, AI_PLD };
#define AF_S 1        /* may set flags (s suffix) */
#define AF_NC 2       /* no condition */
struct ArmInsn { const char* name; int kind; unsigned bits; int flags; };
static const struct ArmInsn arm_insns[] = {
    {"and",AI_DP,0,AF_S},{"eor",AI_DP,1,AF_S},{"sub",AI_DP,2,AF_S},{"rsb",AI_DP,3,AF_S},{"add",AI_DP,4,AF_S},{"adc",AI_DP,5,AF_S},{"sbc",AI_DP,6,AF_S},
    {"rsc",AI_DP,7,AF_S},{"orr",AI_DP,12,AF_S},{"bic",AI_DP,14,AF_S},{"tst",AI_CMP,8,0},{"teq",AI_CMP,9,0},{"cmp",AI_CMP,10,0},{"cmn",AI_CMP,11,0},
    {"mov",AI_MOV,13,AF_S},{"mvn",AI_MOV,15,AF_S},{"lsl",AI_SHIFT,0,AF_S},{"asl",AI_SHIFT,0,AF_S},{"lsr",AI_SHIFT,1,AF_S},{"asr",AI_SHIFT,2,AF_S},
    {"ror",AI_SHIFT,3,AF_S},{"rrx",AI_SHIFT,4,AF_S},{"neg",AI_SHIFT,5,AF_S},
    {"mul",AI_MUL,0x90,AF_S},{"mla",AI_MLA,0x200090,AF_S},{"mls",AI_MLA,0x600090,0},
    {"umull",AI_LONG,0x800090,AF_S},{"umlal",AI_LONG,0xa00090,AF_S},{"smull",AI_LONG,0xc00090,AF_S},{"smlal",AI_LONG,0xe00090,AF_S},{"umaal",AI_LONG,0x400090,0},
    {"ldr",AI_LS,0x04100000,0},{"str",AI_LS,0x04000000,0},{"ldrb",AI_LS,0x04500000,0},{"strb",AI_LS,0x04400000,0},
    {"ldrh",AI_LSX,0x001000b0,0},{"strh",AI_LSX,0x000000b0,0},{"ldrsb",AI_LSX,0x001000d0,0},{"ldrsh",AI_LSX,0x001000f0,0},
    {"ldrd",AI_LSD,0x000000d0,0},{"strd",AI_LSD,0x000000f0,0},
    {"ldm",AI_LDM,0x08900000,0},{"ldmia",AI_LDM,0x08900000,0},{"ldmfd",AI_LDM,0x08900000,0},{"ldmib",AI_LDM,0x09900000,0},{"ldmed",AI_LDM,0x09900000,0},
    {"ldmda",AI_LDM,0x08100000,0},{"ldmfa",AI_LDM,0x08100000,0},{"ldmdb",AI_LDM,0x09100000,0},{"ldmea",AI_LDM,0x09100000,0},
    {"stm",AI_LDM,0x08800000,0},{"stmia",AI_LDM,0x08800000,0},{"stmea",AI_LDM,0x08800000,0},{"stmib",AI_LDM,0x09800000,0},{"stmfa",AI_LDM,0x09800000,0},
    {"stmda",AI_LDM,0x08000000,0},{"stmed",AI_LDM,0x08000000,0},{"stmdb",AI_LDM,0x09000000,0},{"stmfd",AI_LDM,0x09000000,0},
    {"push",AI_PUSH,0x092d0000,0},{"pop",AI_PUSH,0x08bd0000,0},{"b",AI_B,0x0a000000,0},{"bl",AI_B,0x0b000000,0},{"bx",AI_BX,0x012fff10,0},{"blx",AI_BX,0x012fff30,0},
    {"nop",AI_FIXED,0x0320f000,0},{"yield",AI_FIXED,0x0320f001,0},{"wfe",AI_FIXED,0x0320f002,0},{"wfi",AI_FIXED,0x0320f003,0},{"sev",AI_FIXED,0x0320f004,0},
    {"clrex",AI_FIXED,0xf57ff01f,AF_NC},{"svc",AI_IMM24,0x0f000000,0},{"swi",AI_IMM24,0x0f000000,0},
    {"udf",AI_IMM16,0x07f000f0,0},{"bkpt",AI_IMM16,0x01200070,0},{"hvc",AI_IMM16,0x01400070,0},{"smc",AI_IMM16,0x01600070,0},
    {"clz",AI_RR,0x016f0f10,0},{"rev",AI_RR,0x06bf0f30,0},{"rev16",AI_RR,0x06bf0fb0,0},{"revsh",AI_RR,0x06ff0fb0,0},
    {"sxtb",AI_EXT,0x06af0070,0},{"sxth",AI_EXT,0x06bf0070,0},{"uxtb",AI_EXT,0x06ef0070,0},{"uxth",AI_EXT,0x06ff0070,0},
    {"sxtab",AI_EXTA,0x06a00070,0},{"sxtah",AI_EXTA,0x06b00070,0},{"uxtab",AI_EXTA,0x06e00070,0},{"uxtah",AI_EXTA,0x06f00070,0},
    {"ldrex",AI_LDREX,0x01900f9f,0},{"ldrexb",AI_LDREX,0x01d00f9f,0},{"ldrexh",AI_LDREX,0x01f00f9f,0},{"ldrexd",AI_LDREXD,0x01b00f9f,0},
    {"strex",AI_STREX,0x01800f90,0},{"strexb",AI_STREX,0x01c00f90,0},{"strexh",AI_STREX,0x01e00f90,0},{"strexd",AI_STREXD,0x01a00f90,0},
    {"mcr",AI_MCR,0x0e000010,0},{"mrc",AI_MCR,0x0e100010,0},{"mcrr",AI_MCRR,0x0c400000,0},{"mrrc",AI_MCRR,0x0c500000,0},
    {"mrs",AI_MRS,0x010f0000,0},{"msr",AI_MSR,0x0120f000,0},{"cps",AI_CPS,0xf1020000,AF_NC},{"cpsie",AI_CPS,0xf1080000,AF_NC},{"cpsid",AI_CPS,0xf10c0000,AF_NC},
    {"srsia",AI_SRS,0xf8c00500,AF_NC},{"srsib",AI_SRS,0xf9c00500,AF_NC},{"srsda",AI_SRS,0xf8400500,AF_NC},{"srsdb",AI_SRS,0xf9400500,AF_NC},
    {"srsfd",AI_SRS,0xf9400500,AF_NC},{"srsea",AI_SRS,0xf8c00500,AF_NC},
    {"rfeia",AI_RFE,0xf8900a00,AF_NC},{"rfeib",AI_RFE,0xf9900a00,AF_NC},{"rfeda",AI_RFE,0xf8100a00,AF_NC},{"rfedb",AI_RFE,0xf9100a00,AF_NC},{"rfefd",AI_RFE,0xf8900a00,AF_NC},
    {"dmb",AI_BARRIER,0xf57ff050,AF_NC},{"dsb",AI_BARRIER,0xf57ff040,AF_NC},{"isb",AI_BARRIER,0xf57ff060,AF_NC},
    {"movw",AI_MOVW,0x03000000,0},{"movt",AI_MOVW,0x03400000,0},{"ubfx",AI_BF,0x07e00050,0},{"sbfx",AI_BF,0x07a00050,0},{"bfi",AI_BF,0x07c00010,0},{"bfc",AI_BFC,0x07c0001f,0},
    {"sdiv",AI_DIV,0x0710f010,0},{"udiv",AI_DIV,0x0730f010,0},{"adr",AI_ADR,0,0},{"pld",AI_PLD,0xf550f000,AF_NC},{0,0,0,0}};

static const struct ArmInsn* arm_find(const char* m, int* cond, int* s) {
    for (const struct ArmInsn* i = arm_insns; i->name; i++) {
        sdc_size n = sdc_strlen(i->name);
        if (!sdc_strneq(m, i->name, n)) continue;
        const char* rest = m + n;
        *s = 0; *cond = 14;
        if (!*rest) return i;
        if (!(i->flags & AF_NC) && (*cond = arm_cond(rest)) >= 0) return i;
        if ((i->flags & AF_S) && *rest == 's' && (*cond = arm_cond(rest + 1)) >= 0) { *s = 1; return i; }
        if ((i->flags & AF_S) && sdc_strlen(rest) == 3 && rest[2] == 's') {   /* pre-UAL order: addeqs */
            char c[3] = {rest[0], rest[1], 0};
            if ((*cond = arm_cond(c)) >= 0) { *s = 1; return i; }
        }
    }
    return 0;
}
/* A data-processing instruction with its second operand in o[0..n). Swaps
   to the opposite operation when only that can hold the immediate. */
static void arm_dp(struct Asm* a, sdc_u64 cc, int op, int s, int rd, int rn, char** o, int n) {
    static const signed char inverse[16] = {14, -1, 4, -1, 2, 6, 5, -1, -1, -1, 11, 10, -1, 15, 0, 13};
    sdc_u64 w = cc | (sdc_u64)s << 20 | (sdc_u64)rn << 16 | (sdc_u64)rd << 12;
    if (n < 1) { error(a, "operand expected", 0); arm_word(a, 0); return; }
    int rm = arm_reg(o[0]);
    if (rm >= 0) {
        w |= (sdc_u64)op << 21 | (sdc_u64)rm;
        if (n > 1) w |= arm_shift(a, o[1], 1);
        if (n > 2) error(a, "too many operands", o[2]);
        arm_word(a, w);
        return;
    }
    struct Val v = arm_value(a, o[0]);
    int imm = 0;
    if (!v.unknown) {
        if (!plain(&v)) error(a, "a label address needs adr or ldr rd, =label", o[0]);
        else {
            imm = arm_rotated(v.v);
            if (imm < 0 && inverse[op] >= 0) {
                imm = arm_rotated(op == 2 || op == 4 || op == 10 || op == 11 ? -v.v : ~v.v);
                if (imm >= 0) op = inverse[op];
            }
            if (imm < 0 && op == 13 && !s && a->opt.arm_arch >= 7 && v.v >= 0 && v.v <= 0xffff) {   /* movw */
                arm_word(a, cc | 0x03000000 | (sdc_u64)rd << 12 | (sdc_u64)(v.v >> 12) << 16 | (sdc_u64)(v.v & 0xfff));
                return;
            }
            if (imm < 0) { error(a, "constant is not an A32 immediate (use ldr rd, =value)", o[0]); imm = 0; }
        }
    }
    if (n > 1) error(a, "too many operands", o[1]);
    arm_word(a, w | 1u << 25 | (sdc_u64)op << 21 | (sdc_u64)imm);
}
static int arm_psr(struct Asm* a, const char* s, int write, int* spsr) {   /* the mask field */
    static const char* const banks[] = {"cpsr", "spsr", "apsr"};
    for (int i = 0; i < 3; i++) {
        if (!word_is(s, sdc_strlen(s) < 4 ? 0 : 4, banks[i])) continue;
        *spsr = i == 1;
        s += 4;
        if (!*s) return i == 2 ? 8 : 9;
        if (!write || *s++ != '_') break;
        if (i == 2) return sdc_streq(s, "nzcvq") ? 8 : sdc_streq(s, "g") ? 4 : 12;
        int mask = 0;
        for (; *s; s++) { int c = lower(*s); int bit = c == 'c' ? 1 : c == 'x' ? 2 : c == 's' ? 4 : c == 'f' ? 8 : 0; if (!bit) { mask = 0; break; } mask |= bit; }
        if (mask) return mask;
        break;
    }
    error(a, "bad status register", s);
    return 9;
}
static int arm_named(struct Asm* a, const char* s, char prefix) {   /* p15, c7 */
    int v = 0;
    if (lower(*s) == 'c' && lower(s[1]) == 'r' && prefix == 'c') s++;
    if (lower(*s) != prefix || !is_digit(s[1])) { error(a, prefix == 'p' ? "coprocessor (p0-p15) expected" : "coprocessor register (c0-c15) expected", s); return 0; }
    for (s++; is_digit(*s); s++) v = v * 10 + *s - '0';
    if (*s || v > 15) error(a, "bad coprocessor operand", s);
    return v & 15;
}
static unsigned arm_iflags(struct Asm* a, const char* s) {
    unsigned f = 0;
    for (const char* p = s; *p; p++) { int c = lower(*p); if (c == 'a') f |= 0x100; else if (c == 'i') f |= 0x80; else if (c == 'f') f |= 0x40; else error(a, "a, i or f expected", s); }
    return f;
}
static void arm_instruction(struct Asm* a, char* s) {
    char* p = s; while (is_ident(*p) && *p != '#') p++;
    char m[16]; sdc_size mn = (sdc_size)(p - s);
    if (!mn || mn >= sizeof(m)) { error(a, "syntax error", s); return; }
    for (sdc_size i = 0; i < mn; i++) m[i] = (char)lower(s[i]);
    m[mn] = 0;
    char* o[ARM_MAX_OPS]; trim(&p);
    int n = *p ? arm_split(p, o) : 0;
    int cond, set;
    const struct ArmInsn* in = arm_find(m, &cond, &set);
    if (!in) { error(a, "unknown instruction", m); return; }
    sdc_u64 cc = in->flags & AF_NC ? 0 : (sdc_u64)cond << 28, w = cc | in->bits;
    int need[] = {2, 2, 2, 2, 2, 4, 4, 2, 2, 2, 2, 1, 1, 1, 0, 1, 2, 2, 3, 2, 3, 2, 4, 5, 5, 2, 2, 1, 2, 1, 0, 2, 4, 3, 2, 0, 2, 1};
    if (n < need[in->kind]) { error(a, "missing operands", m); arm_word(a, 0); return; }
#define REG(i) ((sdc_u64)arm_need_reg(a, o[i]))
    switch (in->kind) {
    case AI_DP: {
        int rd = arm_need_reg(a, o[0]), two = n == 2 || arm_reg(o[1]) < 0 || (arm_reg(o[1]) >= 0 && n > 2 && arm_reg(o[2]) < 0 && arm_shift_type(o[2], 3) >= 0);
        if (two) arm_dp(a, cc, (int)in->bits, set, rd, rd, o + 1, n - 1);
        else arm_dp(a, cc, (int)in->bits, set, rd, arm_need_reg(a, o[1]), o + 2, n - 2);
        return;
    }
    case AI_CMP: arm_dp(a, cc, (int)in->bits, 1, 0, arm_need_reg(a, o[0]), o + 1, n - 1); return;
    case AI_MOV: arm_dp(a, cc, (int)in->bits, set, arm_need_reg(a, o[0]), 0, o + 1, n - 1); return;
    case AI_SHIFT: {
        w = cc | 0x01a00000 | (sdc_u64)set << 20 | REG(0) << 12;
        if (in->bits == 5) { w = cc | 0x02600000 | (sdc_u64)set << 20 | REG(0) << 12 | REG(1) << 16; break; }
        if (in->bits == 4) { w |= 3 << 5 | REG(1); break; }
        int two = n == 2; int rs = arm_reg(o[n - 1]);
        w |= two ? REG(0) : REG(1);
        w |= rs >= 0 ? (sdc_u64)rs << 8 | in->bits << 5 | 0x10 : arm_shift_amount(a, (int)in->bits, o[n - 1]);
        break;
    }
    case AI_MUL: w |= (sdc_u64)set << 20 | REG(0) << 16 | REG(1) | (n > 2 ? REG(2) : REG(0)) << 8; break;
    case AI_MLA: w |= (sdc_u64)set << 20 | REG(0) << 16 | REG(1) | REG(2) << 8 | REG(3) << 12; break;
    case AI_LONG: w |= (sdc_u64)set << 20 | REG(0) << 12 | REG(1) << 16 | REG(2) | REG(3) << 8; break;
    case AI_LS:
        if (*o[1] == '=' && n == 2 && sdc_streq(in->name, "ldr")) {
            struct Val v = arm_value(a, o[1] + 1);
            if (is_const(&v) && !v.forward && arm_reg(o[0]) != 15 &&   /* no literal needed */
                (arm_rotated(v.v) >= 0 || arm_rotated(~v.v) >= 0 || (a->opt.arm_arch >= 7 && v.v >= 0 && v.v <= 0xffff))) {
                char* text[1]; text[0] = o[1] + 1;
                arm_dp(a, cc, 13, 0, arm_need_reg(a, o[0]), 0, text, 1);
                return;
            }
            int k = a->nlits;
            for (int i = k - 1; i >= 0 && !v.unknown; i--) {   /* the same value once per pool */
                struct Val* p = &a->lits[i].val;
                if (a->lits[i].done) { if (a->lits[i].section == a->cur) break; continue; }
                if (a->lits[i].section == a->cur && !p->unknown && p->v == v.v && p->bk == v.bk && p->bi == v.bi && p->minus == v.minus) { k = i; break; }
            }
            if (k >= a->litseen) {   /* first pass: the place is not known yet */
                if (sdc_grow((void**)&a->lits, &a->caplits, k + 1, sizeof(struct ArmLit))) return;
                a->lits[k].at = 0; a->litseen = k + 1; a->changed = 1;
            }
            struct ArmLit* l = &a->lits[k];
            if (k == a->nlits) { a->nlits++; l->val = v; l->section = a->cur; l->done = 0; l->line = a->line; }
            sdc_i64 d = l->at - (sdc_i64)a->secs[a->cur].size - 8;
            if (d > 4095 || d < -8) { error(a, "literal pool too far away (add .ltorg)", 0); d = 0; }
            w |= 1u << 24 | (d < 0 ? 0 : 1u << 23) | 15u << 16 | REG(0) << 12 | (sdc_u64)(d < 0 ? -d : d);
            break;
        }
        w = arm_address(a, w | REG(0) << 12, o + 1, n - 1, 0); break;
    case AI_LSX: w = arm_address(a, w | REG(0) << 12, o + 1, n - 1, 1); break;
    case AI_LSD: {
        int second = arm_reg(o[1]) >= 0, rt = arm_need_reg(a, o[0]);
        if ((rt & 1) || (second && arm_reg(o[1]) != rt + 1)) error(a, "an even register and the next one are needed", m);
        w = arm_address(a, w | (sdc_u64)rt << 12, o + 1 + second, n - 1 - second, 1); break;
    }
    case AI_LDM: {
        sdc_size l = sdc_strlen(o[0]); int user = o[1][0] && o[1][sdc_strlen(o[1]) - 1] == '^';
        if (l && o[0][l - 1] == '!') { o[0][l - 1] = 0; trim(&o[0]); w |= 1u << 21; }
        w |= REG(0) << 16 | arm_list(a, o[1]) | (user ? 1u << 22 : 0); break;
    }
    case AI_PUSH: {
        unsigned list = arm_list(a, o[0]);
        if (list && !(list & (list - 1))) {   /* one register: str/ldr with writeback, like GNU as */
            int r = 0; while (!(list >> r & 1)) r++;
            w = cc | (sdc_streq(in->name, "push") ? 0x052d0004u : 0x049d0004u) | (sdc_u64)r << 12;
        } else w |= list;
        break;
    }
    case AI_BX:
        if (arm_reg(o[0]) < 0) { error(a, "bx/blx need a register (use b or bl for labels)", o[0]); break; }
        w |= REG(0); break;
    case AI_B: {
        struct Val x = arm_value(a, o[0]);
        sdc_i64 d = 0; sdc_size at = a->secs[a->cur].size;
        if (x.unknown) {}
        else if (resolvable(a, &x)) {
            d = x.v - (origin(a, a->cur) + (sdc_i64)at + 8);
            if (d & 3 || d < -33554432 || d > 33554428) error(a, "branch out of range", o[0]);
        } else if (x.bk == B_NONE || x.minus >= 0) error(a, "bad branch target", o[0]);
        else { d = x.v - 8; reloc(a, at, 4, (in->bits >> 24 & 1) && cond == 14 ? 2 : 3, x, d, 1); }
        w |= (sdc_u64)(d >> 2) & 0xffffff; break;
    }
    case AI_FIXED: break;
    case AI_IMM24: w |= (sdc_u64)arm_number(a, o[0], 0, 0xffffff); break;
    case AI_IMM16: {
        if (in->bits != 0x01600070 && cond != 14) error(a, "no condition is possible here", m);
        sdc_u64 v = n ? (sdc_u64)arm_number(a, o[0], 0, 0xffff) : 0;
        w |= (v >> 4) << 8 | (v & 15); break;
    }
    case AI_RR: w |= REG(0) << 12 | REG(1); break;
    case AI_EXT: case AI_EXTA: {
        int k = in->kind == AI_EXTA;
        w |= REG(0) << 12 | REG(1 + k);
        if (k) w |= REG(1) << 16;
        if (n > 2 + k) {
            char* q = o[2 + k]; if (!word_is(q, 3, "ror")) { error(a, "ror #8, #16 or #24 expected", q); break; }
            sdc_i64 v = arm_number(a, q + 3, 0, 24); if (v & 7) error(a, "ror #8, #16 or #24 expected", q);
            w |= (sdc_u64)(v / 8) << 10;
        }
        break;
    }
    case AI_LDREX: case AI_LDREXD: case AI_STREX: case AI_STREXD: {
        char* t = o[n - 1]; sdc_size l = sdc_strlen(t);
        if (l < 3 || t[0] != '[' || t[l - 1] != ']') { error(a, "[register] expected", t); break; }
        t[l - 1] = 0; t++; trim(&t);
        w |= (sdc_u64)arm_need_reg(a, t) << 16 | REG(0) << 12;
        if (in->kind == AI_STREX || in->kind == AI_STREXD) w |= REG(1);
        break;
    }
    case AI_MCR:
        w |= (sdc_u64)arm_named(a, o[0], 'p') << 8 | (sdc_u64)arm_number(a, o[1], 0, 7) << 21;
        w |= (sdc_strneq(o[2], "apsr", 4) ? 15u : REG(2)) << 12 | (sdc_u64)arm_named(a, o[3], 'c') << 16 | (sdc_u64)arm_named(a, o[4], 'c');
        if (n > 5) w |= (sdc_u64)arm_number(a, o[5], 0, 7) << 5;
        break;
    case AI_MCRR:
        w |= (sdc_u64)arm_named(a, o[0], 'p') << 8 | (sdc_u64)arm_number(a, o[1], 0, 15) << 4 | REG(2) << 12 | REG(3) << 16 | (sdc_u64)arm_named(a, o[4], 'c'); break;
    case AI_MRS: { int spsr = 0; arm_psr(a, o[1], 0, &spsr); w |= REG(0) << 12 | (sdc_u64)spsr << 22; break; }
    case AI_MSR: {
        int spsr = 0, mask = arm_psr(a, o[0], 1, &spsr), r = arm_reg(o[1]);
        w |= (sdc_u64)mask << 16 | (sdc_u64)spsr << 22;
        if (r >= 0) { w |= (sdc_u64)r; break; }
        struct Val v = arm_value(a, o[1]); int imm = v.unknown ? 0 : arm_rotated(v.v);
        if (imm < 0) { error(a, "constant is not an A32 immediate", o[1]); imm = 0; }
        w |= 1u << 25 | (sdc_u64)imm; break;
    }
    case AI_CPS:
        if (sdc_streq(in->name, "cps")) { w |= (sdc_u64)arm_number(a, o[0], 0, 31); break; }
        w |= arm_iflags(a, o[0]);
        if (n > 1) w |= 1u << 17 | (sdc_u64)arm_number(a, o[1], 0, 31);
        break;
    case AI_SRS: {
        sdc_size l = sdc_strlen(o[0]);
        if (l && o[0][l - 1] == '!') { o[0][l - 1] = 0; trim(&o[0]); w |= 1u << 21; }
        if (arm_reg(o[0]) != 13) error(a, "srs stores at sp", o[0]);
        w |= 13u << 16 | (sdc_u64)arm_number(a, o[1], 0, 31); break;
    }
    case AI_RFE: {
        sdc_size l = sdc_strlen(o[0]);
        if (l && o[0][l - 1] == '!') { o[0][l - 1] = 0; trim(&o[0]); w |= 1u << 21; }
        w |= REG(0) << 16; break;
    }
    case AI_BARRIER: {
        static const struct { const char* name; int v; } options[] = {{"sy",15},{"st",14},{"ish",11},{"ishst",10},{"nsh",7},{"un",7},{"nshst",6},{"osh",3},{"oshst",2}};
        int v = n ? -1 : 15;
        for (unsigned i = 0; n && i < sizeof(options) / sizeof(options[0]); i++) if (sdc_strieq(o[0], options[i].name)) v = options[i].v;
        if (v < 0) v = (int)arm_number(a, o[0], 0, 15);
        w |= (sdc_u64)v; break;
    }
    case AI_MOVW: { sdc_u64 v = (sdc_u64)arm_number(a, o[1], 0, 0xffff); w |= REG(0) << 12 | (v >> 12) << 16 | (v & 0xfff); break; }
    case AI_BF: {
        sdc_i64 lsb = arm_number(a, o[2], 0, 31), width = arm_number(a, o[3], 1, 32 - lsb);
        w |= REG(0) << 12 | REG(1) | (sdc_u64)lsb << 7 | (sdc_u64)(sdc_streq(in->name, "bfi") ? lsb + width - 1 : width - 1) << 16; break;
    }
    case AI_BFC: { sdc_i64 lsb = arm_number(a, o[1], 0, 31), width = arm_number(a, o[2], 1, 32 - lsb); w |= REG(0) << 12 | (sdc_u64)lsb << 7 | (sdc_u64)(lsb + width - 1) << 16; break; }
    case AI_DIV: w |= REG(0) << 16 | (n > 2 ? REG(1) | REG(2) << 8 : REG(0) | REG(1) << 8); break;
    case AI_ADR: {
        sdc_i64 d;
        if (!arm_distance(a, arm_value(a, o[1]), &d)) break;
        int imm = arm_rotated(d), sub = 0;
        if (imm < 0) { imm = arm_rotated(-d); sub = 1; }
        if (imm < 0) { error(a, "label too far away for adr (use ldr rd, =label)", o[1]); imm = 0; }
        w = cc | (sub ? 0x024f0000u : 0x028f0000u) | REG(0) << 12 | (sdc_u64)imm; break;
    }
    case AI_PLD: w = arm_address(a, w & ~((sdc_u64)1 << 24), o, n, 0); break;
    default: break;
    }
#undef REG
    arm_word(a, w);
}

/* ---- statements ------------------------------------------------------------- */
static void arm_statement(struct Asm* a, char* s) {
    char* p = s; trim(&p);
    for (;;) {   /* labels */
        char* q = p;
        if (is_digit(*q)) {
            int v = 0; while (is_digit(*q) && v < 1000) v = v * 10 + *q++ - '0';
            if (*q != ':' || v >= 100) break;
            a->numlabel[v]++;
            struct SdcBuf t = {0}; sdc_buf_fmt(&t, ".Lsdc%d_%d", v, a->numlabel[v]);
            const char* nm = sdc_buf_cstr(&t); define_label(a, nm, sdc_strlen(nm)); sdc_buf_free(&t);
        } else {
            while (is_ident(*q) && *q != '#') q++;
            if (q == p || *q != ':') break;
            define_label(a, p, (sdc_size)(q - p));
        }
        p = q + 1; while (is_space(*p)) p++;
    }
    if (!*p) return;
    char* conv = sdc_alloc(LINE_CAP);
    if (!conv) return;
    att_numeric_refs(a, p, conv, LINE_CAP);
    p = conv;
    char* q = p; while (is_ident(*q) && *q != '#') q++;
    char* r = q; while (is_space(*r)) r++;
    if (q > p && *r == '=' && r[1] != '=') {   /* sym = expr */
        int ok; struct Val v = eval(a, r + 1, &ok);
        if (ok) { char full[NAME_MAX_LEN]; full_name(a, p, (sdc_size)(q - p), full); define_const(a, full, v); }
    } else if (*p != '.') arm_instruction(a, p);
    else {
        char w[32]; copy_name(w, p, (sdc_size)(q - p), sizeof(w));
        for (char* c = w; *c; c++) *c = (char)lower(*c);
        char* rest = q; trim(&rest);
        static const char* const ignored[] = {".syntax",".arm",".fpu",".cpu",".arch",".arch_extension",".eabi_attribute",".fnstart",".fnend",".cantunwind",0};
        if (in_list(w, ignored) || (sdc_streq(w, ".code") && sdc_streq(rest, "32"))) {}
        else if (sdc_streq(w, ".thumb") || sdc_streq(w, ".thumb_func") || sdc_streq(w, ".code")) error(a, "Thumb code is not supported", w);
        else if (sdc_streq(w, ".ltorg") || sdc_streq(w, ".pool")) arm_flush_pool(a, a->cur);
        else if (sdc_streq(w, ".word")) data(a, 4, rest, 1);
        else if (sdc_streq(w, ".inst")) { int ok; struct Val v = eval(a, rest, &ok); if (ok) arm_word(a, (sdc_u64)v.v); }
        else if (sdc_streq(w, ".align") && (!*rest || is_digit(*rest))) {
            int ok; sdc_i64 n = *rest ? eval(a, rest, &ok).v : 2; (void)ok;
            align_to(a, (sdc_size)1 << (n & 15), 0, a->secs[a->cur].exec);
        } else if (sdc_streq(w, ".type")) {
            char* items[2]; int n = split_operands(rest, items, 2);
            if (n == 2 && sdc_strieq(items[1] + 1, "function")) { struct Sym* sym = add_sym(a, items[0]); if (sym) sym->func = 1; }
        } else if (!gas_directive(a, w, rest)) error(a, "unknown directive", w);
    }
    sdc_free(conv);
}
/* .macro name a, b=1 ... \a ... .endm; body: the parameter line, then the text */
static void arm_define_macro(struct Asm* a, struct Lines* L, char* rest) {
    static const char* const open[] = {".macro", 0}; static const char* const close[] = {".endm", 0};
    char* p = rest; while (is_ident(*p)) p++;
    sdc_size n = (sdc_size)(p - rest);
    char* params = dup_text(p, sdc_strlen(p));
    char name[NAME_MAX_LEN]; copy_name(name, rest, n, sizeof(name));
    char* body = collect_body(a, L, open, close);
    if (params && body && !sdc_grow((void**)&a->macros, &a->capmacros, a->nmacros + 1, sizeof(struct Macro))) {
        struct Macro* m = &a->macros[a->nmacros++];
        sdc_fill(m, 0, sizeof(*m));
        copy_name(m->name, name, n, sizeof(m->name));
        struct SdcBuf t = {0}; sdc_buf_str(&t, params); sdc_buf_byte(&t, '\n'); sdc_buf_str(&t, body);
        m->body = dup_text(sdc_buf_cstr(&t), t.len); sdc_buf_free(&t);
    }
    if (params) sdc_free(params);
    if (body) sdc_free(body);
}
static void arm_call_macro(struct Asm* a, struct Macro* m, char* rest, const char* file) {
    if (a->depth >= 32) { error(a, "macros nested too deeply", m->name); return; }
    char* names[ARM_MAX_OPS]; char* values[ARM_MAX_OPS]; char* args[ARM_MAX_OPS];
    sdc_size n = 0; while (m->body[n] && m->body[n] != '\n') n++;
    char* line = dup_text(m->body, n); char* copy = dup_text(rest, sdc_strlen(rest)); char* text = copy;
    if (!line || !copy) return;
    for (char* c = line; *c; c++) if (*c == ' ' || *c == '\t') *c = ',';   /* commas are optional */
    int count = 0; char* all[32]; int k = split_operands(line, all, 32);
    for (int i = 0; i < k && count < ARM_MAX_OPS; i++) if (*all[i]) names[count++] = all[i];
    trim(&text);
    int given = *text ? split_operands(text, args, ARM_MAX_OPS) : 0;
    for (int i = 0; i < count; i++) {
        values[i] = (char*)"";
        char* c = names[i]; while (*c && *c != '=' && *c != ':') c++;
        if (*c == '=') values[i] = c + 1; else if (*c) { char* d = c; while (*d && *d != '=') d++; if (*d) values[i] = d + 1; }
        *c = 0;
        if (i < given && *args[i]) values[i] = args[i];
    }
    if (given > count) error(a, "too many macro arguments", m->name);
    struct SdcBuf out = {0}; int id = a->unique++;
    for (const char* p = m->body + n + (m->body[n] != 0); *p; ) {
        if (*p != '\\') { sdc_buf_byte(&out, *p++); continue; }
        if (p[1] == '@') { sdc_buf_num(&out, id); p += 2; continue; }
        if (p[1] == '(' && p[2] == ')') { p += 3; continue; }
        const char* e = p + 1; while (is_ident(*e) && *e != '#' && *e != '.') e++;
        int hit = -1;
        for (int i = 0; i < count; i++) if (sdc_strlen(names[i]) == (sdc_size)(e - p - 1) && sdc_strneq(names[i], p + 1, (sdc_size)(e - p - 1))) hit = i;
        if (hit < 0) { sdc_buf_byte(&out, *p++); continue; }
        sdc_buf_str(&out, values[hit]); p = e;
    }
    a->depth++;
    pp_text(a, sdc_buf_cstr(&out), out.len, file, a->line, 1);
    a->depth--;
    sdc_buf_free(&out); sdc_free(line); sdc_free(copy);
}
/* One source line: comments (@, // and a leading #), .macro/.rept/.include,
   macro calls, statements separated by ';'. */
static void arm_line(struct Asm* a, struct Lines* L, char* s, const char* file) {
    char quote = 0; char* p = s;
    while (is_space(*p)) p++;
    if (*p == '#') return;
    s = p;
    for (; *p; p++) {
        if (quote) { if (*p == '\\' && p[1]) p++; else if (*p == quote) quote = 0; continue; }
        if (*p == '"') quote = '"';
        else if (*p == '\'' && p[1]) p += p[1] == '\\' && p[2] ? 2 : 1;   /* 'c' or 'c */
        else if (*p == '@' || (*p == '/' && p[1] == '/')) { *p = 0; break; }
        else if (*p == '/' && p[1] == '*') {
            char* e = p + 2; while (*e && !(e[0] == '*' && e[1] == '/')) e++;
            if (!*e) { *p = 0; break; }
            *p = ' '; sdc_copy(p + 1, e + 2, sdc_strlen(e + 2) + 1);
        }
    }
    char* start = s; quote = 0;
    for (p = s;; p++) {
        if (quote) { if (*p == '\\' && p[1]) p++; else if (*p == quote) quote = 0; if (*p) continue; }
        if (*p == '"') { quote = '"'; continue; }
        if (*p == '\'' && p[1]) { p += p[1] == '\\' && p[2] ? 2 : 1; continue; }
        if (*p && *p != ';') continue;
        int end = !*p; *p = 0;
        char* t = start; trim(&t);
        char* q = t; while (is_ident(*q) && *q != '#') q++;
        sdc_size n = (sdc_size)(q - t);
        while (is_space(*q)) q++;
        struct Macro* m = n && *q != ':' && a->nmacros ? find_macro(a, t, n, -1) : 0;
        if (word_is(t, n, ".macro")) { arm_define_macro(a, L, q); return; }
        if (word_is(t, n, ".rept")) {
            static const char* const open[] = {".rept", 0}; static const char* const close[] = {".endr", 0};
            int ok; struct Val v = eval(a, q, &ok); int line = L->line;
            char* body = collect_body(a, L, open, close);
            if (body && ok) for (sdc_i64 i = 0; i < v.v && i < 1000000; i++) pp_text(a, body, sdc_strlen(body), file, line, 0);
            if (body) sdc_free(body);
            return;
        }
        if (word_is(t, n, ".include")) { sdc_size l = sdc_strlen(q); if (l >= 2 && *q == '"') { q[l - 1] = 0; q++; } include_file(a, q); }
        else if (m) arm_call_macro(a, m, q, file);
        else if (*t) arm_statement(a, t);
        if (end) return;
        start = p + 1;
    }
}
