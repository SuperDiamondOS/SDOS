/* 32-bit code generation for SDC_C_COMPILER (i686 and arm32), included by
   sdc_cc.c. The parser, types and statements are shared with x86_64.

   A value of up to 32 bits is in A (eax / r0), sign- or zero-extended from
   its type; a 64-bit value is in edx:eax / r1:r0; a struct value is its
   address. B is the second operand or the address of a store (ecx / r2,
   with r3 for a 64-bit operand on arm32). r12 is scratch: it holds the
   address of anything a load or store cannot reach directly. Temporaries
   are pushed; c->depth counts them in 32-bit words.

   Frames: ebp / r11. Arguments are at frame + 8, one word after the other
   (arm32 pushes r0-r3 first, so register and stack arguments are one
   block, as AAPCS lays them out); locals are below the frame pointer.

   i686 output is NASM-style assembly, arm32 output GNU-style A32 for ARMv6
   and later: no movw/movt, no udiv/sdiv, no unaligned access. 64-bit
   division calls helpers: on i686 local ones emitted with the code
   (helpers32), on arm32 the __aeabi_* functions of libgcc, which apps get
   from here too. */

enum { MB_FRAME, MB_LABEL, MB_A, MB_B, MB_IP };
struct Mem { int base; sdc_i64 disp; const char* label; };
enum { OP32_NONE, OP32_CONST, OP32_MEM, OP32_ADDR };

static int wide(struct Type* t) { return is_integer(t) && t->size == 8; }
static int power_of_two(sdc_i64 v) { if (v <= 0 || (v & (v - 1))) return -1; int k = 0; while (v >>= 1) k++; return k; }
/* An A32 immediate: 8 bits rotated right by an even number. */
static int arm_imm(sdc_i64 value) {
    unsigned v = (unsigned)value;
    for (int r = 0; r < 32; r += 2) if ((r ? v << r | v >> (32 - r) : v) <= 255) return 1;
    return 0;
}
static void arm_const(struct Cc* c, const char* reg, sdc_i64 value) {
    sdc_i64 v = (unsigned)value, n = (unsigned)~value;
    if (arm_imm(v)) emit(c, "mov %s, #%D", reg, v);
    else if (arm_imm(n)) emit(c, "mvn %s, #%D", reg, n);
    else emit(c, "ldr %s, =%D", reg, v);
}
/* reg = label + disp. Objects are position-independent, like the clang code
   they are linked with; only weak symbols that may stay 0 are absolute. */
static int may_be_null(struct Cc* c, const char* name) {
    for (struct Var* v = c->vars; v; v = v->next) if (v->label == name) return v->is_weak && !v->defined;
    return 0;
}
static void arm_label(struct Cc* c, const char* reg, const char* name, sdc_i64 disp) {
    struct SdcBuf b = {0};
    if (disp) sdc_buf_fmt(&b, disp < 0 ? "%s%D" : "%s+%D", name, disp); else sdc_buf_str(&b, name);
    if (!c->object || may_be_null(c, name)) emit(c, "ldr %s, =%s", reg, sdc_buf_cstr(&b));
    else {
        int at = c->labels++;
        emit(c, "ldr %s, =%s-(__P%d+8)", reg, sdc_buf_cstr(&b), at);
        sdc_buf_fmt(c->code, "__P%d:\n    add %s, pc, %s\n", at, reg, reg);
    }
    sdc_buf_free(&b);
}
static const char* base_name(struct Cc* c, int base) {
    if (c->arm) return base == MB_FRAME ? "r11" : base == MB_A ? "r0" : base == MB_B ? "r2" : "r12";
    return base == MB_FRAME ? "ebp" : base == MB_A ? "eax" : "ecx";
}
/* reg += disp from base */
static void arm_add(struct Cc* c, const char* reg, const char* base, sdc_i64 disp) {
    if (!disp) { if (!sdc_streq(reg, base)) emit(c, "mov %s, %s", reg, base); }
    else if (arm_imm(disp)) emit(c, "add %s, %s, #%D", reg, base, disp);
    else if (arm_imm(-disp)) emit(c, "sub %s, %s, #%D", reg, base, -disp);
    else { const char* t = sdc_streq(reg, base) ? "r12" : reg; arm_const(c, t, disp); emit(c, "add %s, %s, %s", reg, base, t); }
}
/* arm32: makes m reachable with offsets up to limit, through r12 if needed. */
static void reach(struct Cc* c, struct Mem* m, int limit) {
    if (!c->arm) return;
    if (m->base == MB_LABEL) arm_label(c, "r12", m->label, m->disp);
    else if (m->disp > limit || m->disp < -limit) arm_add(c, "r12", base_name(c, m->base), m->disp);
    else return;
    m->base = MB_IP; m->disp = 0;
}
static const char* mem_text(struct Cc* c, struct Mem m, int extra) {
    struct SdcBuf b = {0};
    sdc_i64 d = m.disp + extra;
    if (c->arm) { if (d) sdc_buf_fmt(&b, "[%s, #%D]", base_name(c, m.base), d); else sdc_buf_fmt(&b, "[%s]", base_name(c, m.base)); }
    else {
        const char* base = m.base == MB_LABEL ? m.label : base_name(c, m.base);
        if (d) sdc_buf_fmt(&b, d < 0 ? "[%s%D]" : "[%s+%D]", base, d); else sdc_buf_fmt(&b, "[%s]", base);
    }
    const char* r = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
    sdc_buf_free(&b);
    return r;
}
static void lea32(struct Cc* c, struct Mem m, const char* reg) {
    if (c->arm) {
        if (m.base == MB_LABEL) arm_label(c, reg, m.label, m.disp);
        else arm_add(c, reg, base_name(c, m.base), m.disp);
    } else if (m.base == MB_LABEL) {
        if (m.disp) emit(c, m.disp < 0 ? "mov %s, %s%D" : "mov %s, %s+%D", reg, m.label, m.disp); else emit(c, "mov %s, %s", reg, m.label);
    } else if (m.disp) emit(c, "lea %s, %s", reg, mem_text(c, m, 0));
    else if (!sdc_streq(reg, base_name(c, m.base))) emit(c, "mov %s, %s", reg, base_name(c, m.base));
}
static const char* reg_a(struct Cc* c) { return c->arm ? "r0" : "eax"; }
static const char* reg_b(struct Cc* c) { return c->arm ? "r2" : "ecx"; }
/* arm32 has no unaligned access: members of packed structs go byte by byte
   (member() gives them types with the alignment they really have). */
static int unaligned(struct Cc* c, struct Type* t) { return c->arm && is_scalar(t) && t->kind != TY_ARRAY && t->align < (t->size > 4 ? 4 : t->size); }
static void load32(struct Cc* c, struct Mem m, struct Type* t, int b) {
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->kind == TY_FUNC) { lea32(c, m, b ? reg_b(c) : reg_a(c)); return; }
    int size = t->size, u = t->is_unsigned;
    if (!c->arm) {
        const char* r = b ? "ecx" : "eax";
        if (size == 8) { emit(c, "mov edx, %s", mem_text(c, m, 4)); emit(c, "mov eax, %s", mem_text(c, m, 0)); }
        else if (size == 4) emit(c, "mov %s, dword %s", r, mem_text(c, m, 0));
        else emit(c, "%s %s, %s %s", u ? "movzx" : "movsx", r, size == 1 ? "byte" : "word", mem_text(c, m, 0));
        return;
    }
    if (unaligned(c, t)) {   /* A only; uses r3 */
        lea32(c, m, "r0");
        emit(c, "ldrb r12, [r0]");
        for (int i = 1; i < size && i < 4; i++) { emit(c, "ldrb r3, [r0, #%d]", i); emit(c, "orr r12, r12, r3, lsl #%d", 8 * i); }
        if (size == 8) {
            emit(c, "ldrb r1, [r0, #4]");
            for (int i = 5; i < 8; i++) { emit(c, "ldrb r3, [r0, #%d]", i); emit(c, "orr r1, r1, r3, lsl #%d", 8 * (i - 4)); }
        }
        if (size == 2 && !u) emit(c, "sxth r0, r12"); else emit(c, "mov r0, r12");
        return;
    }
    reach(c, &m, size == 2 || (size == 1 && !u) ? 255 : 4088);
    if (size == 8) { emit(c, "ldr %s, %s", b ? "r3" : "r1", mem_text(c, m, 4)); emit(c, "ldr %s, %s", b ? "r2" : "r0", mem_text(c, m, 0)); }
    else emit(c, "%s %s, %s", size == 4 ? "ldr" : size == 2 ? (u ? "ldrh" : "ldrsh") : u ? "ldrb" : "ldrsb", b ? "r2" : "r0", mem_text(c, m, 0));
}
/* Stores A at m (never relative to A itself). */
static void store32(struct Cc* c, struct Mem m, struct Type* t) {
    int size = t->size;
    if (!c->arm) {
        emit(c, "mov %s, %s", mem_text(c, m, 0), size == 1 ? "al" : size == 2 ? "ax" : "eax");
        if (size == 8) emit(c, "mov %s, edx", mem_text(c, m, 4));
        return;
    }
    if (unaligned(c, t)) {
        lea32(c, m, "r2");
        for (int i = 0; i < size; i++) {
            const char* r = i < 4 ? "r0" : "r1";
            if (i & 3) { emit(c, "mov r12, %s, lsr #%d", r, 8 * (i & 3)); r = "r12"; }
            emit(c, i ? "strb %s, [r2, #%d]" : "strb %s, [r2]", r, i);
        }
        return;
    }
    reach(c, &m, size == 2 ? 255 : 4088);
    emit(c, "%s r0, %s", size == 1 ? "strb" : size == 2 ? "strh" : "str", mem_text(c, m, 0));
    if (size == 8) emit(c, "str r1, %s", mem_text(c, m, 4));
}
static void push_a(struct Cc* c, int words) {
    if (c->arm) emit(c, words == 2 ? "push {r0, r1}" : "push {r0}");
    else { if (words == 2) emit(c, "push edx"); emit(c, "push eax"); }
    c->depth += words;
}
static void pop_a(struct Cc* c, int words) {
    if (c->arm) emit(c, words == 2 ? "pop {r0, r1}" : "pop {r0}");
    else { emit(c, "pop eax"); if (words == 2) emit(c, "pop edx"); }
    c->depth -= words;
}
static void pop_b(struct Cc* c) { emit(c, c->arm ? "pop {r2}" : "pop ecx"); c->depth--; }
static void move_sp(struct Cc* c, int words) {   /* words > 0: reserve */
    if (!words) return;
    int n = (words < 0 ? -words : words) * 4;
    if (!c->arm) emit(c, words > 0 ? "sub esp, %d" : "add esp, %d", n);
    else if (arm_imm(n)) emit(c, words > 0 ? "sub sp, sp, #%d" : "add sp, sp, #%d", n);
    else { arm_const(c, "r12", n); emit(c, words > 0 ? "sub sp, sp, r12" : "add sp, sp, r12"); }
    c->depth += words;
}
/* Calls a runtime helper whose arguments are in registers (arm32). */
static void arm_helper(struct Cc* c, const char* name) {
    int pad = c->depth & 1;
    move_sp(c, pad); emit(c, "bl %s", name); move_sp(c, -pad);
}
static void num32(struct Cc* c, sdc_i64 v, struct Type* t) {
    sdc_i64 lo = (unsigned)v, hi = (unsigned)((sdc_u64)v >> 32);
    if (c->arm) { arm_const(c, "r0", lo); if (wide(t)) arm_const(c, "r1", hi); return; }
    if (lo) emit(c, "mov eax, %D", lo); else emit(c, "xor eax, eax");
    if (wide(t)) { if (hi) emit(c, "mov edx, %D", hi); else emit(c, "xor edx, edx"); }
}
/* A: from one type to another */
static void test32(struct Cc* c, struct Type* t) {   /* flags: A == 0 */
    if (c->arm) emit(c, wide(t) ? "orrs r0, r0, r1" : "cmp r0, #0");
    else emit(c, wide(t) ? "or eax, edx" : "test eax, eax");
}
static void conv32(struct Cc* c, struct Type* from, struct Type* to) {
    if (!is_scalar(to) || !is_scalar(from) || from == to) return;
    if (to->is_bool) {
        if (from->is_bool) return;
        test32(c, from);
        if (c->arm) emit(c, "movne r0, #1"); else { emit(c, "setne al"); emit(c, "movzx eax, al"); }
        return;
    }
    if (wide(to)) {
        if (wide(from)) return;
        int zero = from->is_unsigned || is_pointer(from);
        if (c->arm) emit(c, zero ? "mov r1, #0" : "asr r1, r0, #31"); else emit(c, zero ? "xor edx, edx" : "cdq");
        return;
    }
    if (to->kind == TY_ARRAY || to->size >= 4) return;
    /* already extended from a type whose values all fit */
    if (from->size == to->size && from->is_unsigned == to->is_unsigned) return;
    if (from->size < to->size && (from->is_unsigned || !to->is_unsigned)) return;
    if (c->arm) emit(c, to->size == 1 ? (to->is_unsigned ? "uxtb r0, r0" : "sxtb r0, r0") : to->is_unsigned ? "uxth r0, r0" : "sxth r0, r0");
    else emit(c, "%s eax, %s", to->is_unsigned ? "movzx" : "movsx", to->size == 1 ? "al" : "ax");
}
/* A frame object, global, static or member of one: no code needed for its address. */
static int fixed_mem(struct Node* n, struct Mem* m) {
    sdc_i64 disp = 0;
    while (n->op == N_MEMBER) { disp += n->member->offset; n = n->l; }
    m->label = 0; m->base = MB_FRAME;
    if (n->op == N_FRAME) m->disp = n->value + disp;
    else if (n->op == N_VAR && n->var->is_local) m->disp = -(sdc_i64)n->var->offset + disp;
    else if (n->op == N_VAR && n->var->label) { m->base = MB_LABEL; m->label = n->var->label; m->disp = disp; }
    else return 0;
    return 1;
}
/* A value that can be loaded into B without touching A. */
static int simple32(struct Cc* c, struct Node* n, struct Mem* m, sdc_i64* v, struct Node** value) {
    *value = n;
    if (is_scalar(n->type) && n->type->kind != TY_ARRAY && const_value(c, n, v)) return OP32_CONST;
    while (n->op == N_CAST && is_scalar(n->type) && is_scalar(n->l->type) && !n->type->is_bool && !wide(n->type) && !wide(n->l->type) &&
           (n->type->kind == TY_ARRAY || n->type->size == 4)) n = n->l;
    *value = n;
    if (n->op == N_STR) {
        struct SdcBuf b = {0}; sdc_buf_fmt(&b, "__S%D", n->value);
        m->base = MB_LABEL; m->label = dup_text(c, sdc_buf_cstr(&b), (int)b.len); m->disp = 0;
        sdc_buf_free(&b);
        return OP32_ADDR;
    }
    if (n->op == N_ADDR) return fixed_mem(n->l, m) ? OP32_ADDR : OP32_NONE;
    if ((n->op == N_VAR || n->op == N_FRAME || n->op == N_MEMBER) && is_scalar(n->type) && !unaligned(c, n->type) && fixed_mem(n, m))
        return n->type->kind == TY_ARRAY ? OP32_ADDR : OP32_MEM;
    return OP32_NONE;
}
static void expr32(struct Cc* c, struct Node* n);
static void as32(struct Cc* c, struct Node* n, struct Type* t) {
    sdc_i64 v;
    if (is_integer(n->type) && is_scalar(t) && t->kind != TY_ARRAY && const_value(c, n, &v)) { num32(c, truncate(v, t), t); return; }
    expr32(c, n);
    conv32(c, n->type, t);
}
/* Loads a simple32 value as type t into B; 0 when it is not one (or when
   i686 would need a register pair). */
static int load_b(struct Cc* c, struct Node* n, struct Type* t) {
    struct Mem m; sdc_i64 v; struct Type* from = n->type;
    if (wide(t) && !c->arm) return 0;
    int kind = simple32(c, n, &m, &v, &n);
    if (kind == OP32_NONE) return 0;
    if (kind == OP32_CONST) {
        v = truncate(v, t);
        if (c->arm) { arm_const(c, "r2", v); if (wide(t)) arm_const(c, "r3", (sdc_i64)((sdc_u64)v >> 32)); }
        else if (v) emit(c, "mov ecx, %D", (sdc_i64)(unsigned)v); else emit(c, "xor ecx, ecx");
        return 1;
    }
    if (kind == OP32_ADDR) lea32(c, m, reg_b(c));
    else load32(c, m, wide(n->type) && !wide(t) ? c->t_uint : n->type, 1);
    if (wide(t) && !wide(n->type)) emit(c, from->is_unsigned || is_pointer(from) ? "mov r3, #0" : "asr r3, r2, #31");
    return 1;
}
static int can_load_b(struct Cc* c, struct Node* n, struct Type* t) {
    struct Mem m; sdc_i64 v;
    return !(wide(t) && !c->arm) && simple32(c, n, &m, &v, &n) != OP32_NONE;
}
/* l in A and r in B, both as type t (not for 64-bit values on i686) */
static void operands32(struct Cc* c, struct Node* l, struct Type* lt, struct Node* r, struct Type* rt) {
    if (can_load_b(c, r, rt)) { as32(c, l, lt); load_b(c, r, rt); return; }
    as32(c, l, lt); push_a(c, wide(lt) ? 2 : 1);
    as32(c, r, rt);
    if (c->arm) { emit(c, "mov r2, r0"); if (wide(rt)) emit(c, "mov r3, r1"); } else emit(c, "mov ecx, eax");
    pop_a(c, wide(lt) ? 2 : 1);
}
/* A = address of n */
static void addr32(struct Cc* c, struct Node* n) {
    struct Mem m;
    if (fixed_mem(n, &m)) { lea32(c, m, reg_a(c)); return; }
    switch (n->op) {
    case N_DEREF: expr32(c, n->l); return;
    case N_MEMBER:
        addr32(c, n->l);
        if (n->member->offset) { if (c->arm) arm_add(c, "r0", "r0", n->member->offset); else emit(c, "add eax, %d", n->member->offset); }
        return;
    case N_COMMA: expr32(c, n->l); addr32(c, n->r); return;
    case N_CALL: case N_APICALL: case N_CALLPTR: case N_ASSIGN: case N_COND:
        if (n->type->kind == TY_STRUCT) { expr32(c, n); return; }   /* a struct value is its address */
        break;
    default: break;
    }
    fail_at(c, n->tok, "not a variable", 0, 0);
}
/* Splits an lvalue into a pointer expression and a constant offset. */
static struct Node* pointer_part(struct Cc* c, struct Node* n, sdc_i64* disp) {
    sdc_i64 v;
    *disp = 0;
    while (n->op == N_MEMBER) { *disp += n->member->offset; n = n->l; }
    if (n->op != N_DEREF) return 0;
    n = n->l;
    if (n->op == N_ADD && n->type->kind == TY_PTR && const_value(c, n->r, &v) && v > -100000 && v < 100000000) { *disp += v; n = n->l; }
    return n;
}
/* A memory operand for an lvalue; code may put its address in A. */
static struct Mem lvalue32(struct Cc* c, struct Node* n) {
    struct Mem m;
    if (fixed_mem(n, &m)) return m;
    sdc_i64 disp;
    struct Node* p = pointer_part(c, n, &disp);
    if (p) expr32(c, p); else addr32(c, n);
    m.base = MB_A; m.disp = p ? disp : 0; m.label = 0;
    return m;
}
/* Copies size bytes from [A] to [B]; A keeps its value. */
static void copy32(struct Cc* c, int size, int align) {
    int i = 0;
    if (!c->arm) {
        if (size > 32) {
            emit(c, "push esi"); emit(c, "push edi"); emit(c, "mov esi, eax"); emit(c, "mov edi, ecx");
            emit(c, "mov ecx, %d", size / 4); emit(c, "rep movsd");
            if (size & 2) emit(c, "movsw");
            if (size & 1) emit(c, "movsb");
            emit(c, "pop edi"); emit(c, "pop esi");
            return;
        }
        for (; i + 4 <= size; i += 4) { emit(c, "mov edx, [eax+%d]", i); emit(c, "mov [ecx+%d], edx", i); }
        if (i + 2 <= size) { emit(c, "mov dx, [eax+%d]", i); emit(c, "mov [ecx+%d], dx", i); i += 2; }
        if (i < size) { emit(c, "mov dl, [eax+%d]", i); emit(c, "mov [ecx+%d], dl", i); }
        return;
    }
    int step = align >= 4 ? 4 : 1, whole = size / step * step;
    if (whole > 12 * step) {
        int top = c->labels++;
        arm_const(c, "r3", whole);
        label(c, top);
        emit(c, "subs r3, r3, #%d", step);
        emit(c, step == 4 ? "ldr r12, [r0, r3]" : "ldrb r12, [r0, r3]");
        emit(c, step == 4 ? "str r12, [r2, r3]" : "strb r12, [r2, r3]");
        emit(c, "bne __L%d", top);
        i = whole;
    } else for (; i < whole; i += step) { emit(c, step == 4 ? "ldr r12, [r0, #%d]" : "ldrb r12, [r0, #%d]", i); emit(c, step == 4 ? "str r12, [r2, #%d]" : "strb r12, [r2, #%d]", i); }
    if (i == size) return;
    if (i > 4000) { arm_const(c, "r3", i); emit(c, "add r0, r0, r3"); emit(c, "add r2, r2, r3"); }
    int at = i > 4000 ? 0 : i;
    for (int k = i; k < size; k++) { emit(c, "ldrb r12, [r0, #%d]", at + k - i); emit(c, "strb r12, [r2, #%d]", at + k - i); }
    if (i > 4000) emit(c, "sub r0, r0, r3");
}
static int copy_align(struct Type* a, struct Type* b) { return a->align < b->align ? a->align : b->align; }
/* Zeroes the frame object at frame - at. */
static void zero32(struct Cc* c, int at, int size) {
    struct Mem m = {MB_FRAME, -(sdc_i64)at, 0};
    int i = 0;
    if (!c->arm) {
        if (size > 32) {
            emit(c, "push edi"); lea32(c, m, "edi"); emit(c, "mov ecx, %d", size / 4); emit(c, "xor eax, eax"); emit(c, "rep stosd"); emit(c, "pop edi");
            i = size / 4 * 4;
        }
        for (; i + 4 <= size; i += 4) emit(c, "mov dword %s, 0", mem_text(c, m, i));
        for (; i < size; i++) emit(c, "mov byte %s, 0", mem_text(c, m, i));
        return;
    }
    emit(c, "mov r0, #0");
    int words = at % 4 ? 0 : size / 4 * 4;   /* byte objects can sit at any address */
    lea32(c, m, "r2");
    if (words > 48) {
        int top = c->labels++;
        arm_const(c, "r3", words); label(c, top);
        emit(c, "subs r3, r3, #4"); emit(c, "str r0, [r2, r3]"); emit(c, "bne __L%d", top);
    } else for (; i < words; i += 4) emit(c, "str r0, [r2, #%d]", i);
    if (size - words > 12) {
        int top = c->labels++;
        if (words) arm_add(c, "r2", "r2", words);
        arm_const(c, "r3", size - words); label(c, top);
        emit(c, "subs r3, r3, #1"); emit(c, "strb r0, [r2, r3]"); emit(c, "bne __L%d", top);
        return;
    }
    if (words != size && words > 4000) { arm_add(c, "r2", "r2", words); size -= words; words = 0; }
    for (i = words; i < size; i++) emit(c, "strb r0, [r2, #%d]", i);
}

/* ---- arithmetic --------------------------------------------------------- */
/* A = A op v (32-bit); 0 when the operator needs v in a register. */
static int const_op32(struct Cc* c, int op, struct Type* t, sdc_i64 v) {
    int k = power_of_two((unsigned)v);
    if (op == N_MUL && k >= 0) { op = N_SHL; v = k; }
    else if (op == N_DIV && t->is_unsigned && k >= 0) { op = N_SHR; v = k; }
    else if (op == N_MOD && t->is_unsigned && k >= 0) { op = N_AND; v = (unsigned)v - 1; }
    int sv = (int)v;
    if (op == N_SHL || op == N_SHR) {
        sv &= 31;
        const char* name = op == N_SHL ? "l" : t->is_unsigned ? "r" : "a";
        if (!sv) return 1;
        if (c->arm) emit(c, "%s r0, r0, #%d", *name == 'l' ? "lsl" : *name == 'r' ? "lsr" : "asr", sv);
        else emit(c, "%s eax, %d", *name == 'l' ? "shl" : *name == 'r' ? "shr" : "sar", sv);
        return 1;
    }
    if (op == N_DIV || op == N_MOD) return 0;
    if (op == N_MUL) { if (c->arm) return 0; emit(c, "imul eax, eax, %d", sv); return 1; }
    if (op == N_AND ? sv == -1 : !sv) return 1;
    if (!c->arm) { emit(c, "%s eax, %d", op == N_ADD ? "add" : op == N_SUB ? "sub" : op == N_AND ? "and" : op == N_OR ? "or" : "xor", sv); return 1; }
    if (op == N_SUB) { op = N_ADD; sv = (int)(0u - (unsigned)sv); }
    if (op == N_ADD && arm_imm(sv)) emit(c, "add r0, r0, #%D", (sdc_i64)(unsigned)sv);
    else if (op == N_ADD && arm_imm(-(sdc_i64)sv)) emit(c, "sub r0, r0, #%D", (sdc_i64)(0u - (unsigned)sv));
    else if (op == N_AND && !arm_imm(sv) && arm_imm(~sv)) emit(c, "bic r0, r0, #%D", (sdc_i64)(unsigned)~sv);
    else {
        const char* name = op == N_ADD ? "add" : op == N_AND ? "and" : op == N_OR ? "orr" : "eor";
        if (arm_imm(sv)) emit(c, "%s r0, r0, #%D", name, (sdc_i64)(unsigned)sv);
        else { arm_const(c, "r2", sv); emit(c, "%s r0, r0, r2", name); }
    }
    return 1;
}
/* A = A op B (32-bit) */
static void op32(struct Cc* c, int op, struct Type* t) {
    int u = t->is_unsigned;
    if (c->arm) {
        switch (op) {
        case N_ADD: emit(c, "add r0, r0, r2"); return;
        case N_SUB: emit(c, "sub r0, r0, r2"); return;
        case N_MUL: emit(c, "mul r0, r2, r0"); return;
        case N_AND: emit(c, "and r0, r0, r2"); return;
        case N_OR: emit(c, "orr r0, r0, r2"); return;
        case N_XOR: emit(c, "eor r0, r0, r2"); return;
        case N_SHL: emit(c, "lsl r0, r0, r2"); return;
        case N_SHR: emit(c, u ? "lsr r0, r0, r2" : "asr r0, r0, r2"); return;
        case N_DIV: emit(c, "mov r1, r2"); arm_helper(c, u ? "__aeabi_uidiv" : "__aeabi_idiv"); return;
        default: emit(c, "mov r1, r2"); arm_helper(c, u ? "__aeabi_uidivmod" : "__aeabi_idivmod"); emit(c, "mov r0, r1"); return;
        }
    }
    switch (op) {
    case N_ADD: emit(c, "add eax, ecx"); return;
    case N_SUB: emit(c, "sub eax, ecx"); return;
    case N_MUL: emit(c, "imul eax, ecx"); return;
    case N_AND: emit(c, "and eax, ecx"); return;
    case N_OR: emit(c, "or eax, ecx"); return;
    case N_XOR: emit(c, "xor eax, ecx"); return;
    case N_SHL: emit(c, "shl eax, cl"); return;
    case N_SHR: emit(c, u ? "shr eax, cl" : "sar eax, cl"); return;
    default:
        if (u) { emit(c, "xor edx, edx"); emit(c, "div ecx"); } else { emit(c, "cdq"); emit(c, "idiv ecx"); }
        if (op == N_MOD) emit(c, "mov eax, edx");
    }
}
/* 64-bit shift of A by the constant k (0..63) */
static void shift64_const(struct Cc* c, int op, int u, int k) {
    if (!k) return;
    if (c->arm) {
        const char* right = u ? "lsr" : "asr";
        if (op == N_SHL) {
            if (k < 32) { emit(c, "lsl r1, r1, #%d", k); emit(c, "orr r1, r1, r0, lsr #%d", 32 - k); emit(c, "lsl r0, r0, #%d", k); }
            else { if (k == 32) emit(c, "mov r1, r0"); else emit(c, "lsl r1, r0, #%d", k - 32); emit(c, "mov r0, #0"); }
        } else if (k < 32) { emit(c, "lsr r0, r0, #%d", k); emit(c, "orr r0, r0, r1, lsl #%d", 32 - k); emit(c, "%s r1, r1, #%d", right, k); }
        else { if (k == 32) emit(c, "mov r0, r1"); else emit(c, "%s r0, r1, #%d", right, k - 32); emit(c, u ? "mov r1, #0" : "asr r1, r1, #31"); }
        return;
    }
    const char* right = u ? "shr" : "sar";
    if (op == N_SHL) {
        if (k < 32) { emit(c, "shld edx, eax, %d", k); emit(c, "shl eax, %d", k); }
        else { if (k > 32) emit(c, "shl eax, %d", k - 32); emit(c, "mov edx, eax"); emit(c, "xor eax, eax"); }
    } else if (k < 32) { emit(c, "shrd eax, edx, %d", k); emit(c, "%s edx, %d", right, k); }
    else { emit(c, "mov eax, edx"); if (k > 32) emit(c, "%s eax, %d", right, k - 32); if (u) emit(c, "xor edx, edx"); else emit(c, "sar edx, 31"); }
}
/* 64-bit shift of A by the count in B */
static void shift64(struct Cc* c, int op, int u) {
    if (c->arm) {
        emit(c, "subs r3, r2, #32"); emit(c, "rsb r12, r2, #32");
        if (op == N_SHL) { emit(c, "movmi r1, r1, lsl r2"); emit(c, "movpl r1, r0, lsl r3"); emit(c, "orrmi r1, r1, r0, lsr r12"); emit(c, "mov r0, r0, lsl r2"); }
        else {
            emit(c, "movmi r0, r0, lsr r2"); emit(c, u ? "movpl r0, r1, lsr r3" : "movpl r0, r1, asr r3");
            emit(c, "orrmi r0, r0, r1, lsl r12"); emit(c, u ? "mov r1, r1, lsr r2" : "mov r1, r1, asr r2");
        }
        return;
    }
    int out = c->labels++;
    if (op == N_SHL) { emit(c, "shld edx, eax, cl"); emit(c, "shl eax, cl"); emit(c, "test cl, 32"); emit(c, "je __L%d", out); emit(c, "mov edx, eax"); emit(c, "xor eax, eax"); }
    else {
        emit(c, "shrd eax, edx, cl"); emit(c, u ? "shr edx, cl" : "sar edx, cl"); emit(c, "test cl, 32"); emit(c, "je __L%d", out);
        emit(c, "mov eax, edx"); emit(c, u ? "xor edx, edx" : "sar edx, 31");
    }
    label(c, out);
}
/* The 32-bit value a 64-bit operand was widened from, if any. */
static struct Node* narrow_source(struct Cc* c, struct Node* n, struct Type* t) {
    sdc_i64 v;
    while (n->op == N_CAST && wide(n->type)) n = n->l;
    if (is_integer(n->type) && const_value(c, n, &v)) return (t->is_unsigned ? (sdc_u64)v <= 0xffffffffULL : v == (int)v) ? n : 0;
    if (!is_scalar(n->type) || wide(n->type)) return 0;
    /* smaller unsigned types fit in int */
    int u = n->type->is_unsigned && (n->type->size == 4 || is_pointer(n->type));
    if (n->type->is_unsigned && !u) return n;
    return u == t->is_unsigned ? n : 0;
}
static void binary64(struct Cc* c, struct Node* n) {
    struct Type* t = n->type;
    int op = n->op, u = t->is_unsigned;
    sdc_i64 v;
    int constant = const_value(c, n->r, &v);
    if (op == N_SHL || op == N_SHR) {
        if (constant) { as32(c, n->l, t); shift64_const(c, op, u, (int)(v & 63)); return; }
        operands32(c, n->l, t, n->r, c->t_int);
        shift64(c, op, u);
        return;
    }
    if (constant) {
        v = truncate(v, t);
        int k = power_of_two(v);
        if (k >= 0 && (op == N_MUL || (u && op == N_DIV))) { as32(c, n->l, t); shift64_const(c, op == N_MUL ? N_SHL : N_SHR, u, k); return; }
        if (k >= 0 && u && op == N_MOD) { op = N_AND; v--; }
        sdc_i64 lo = (int)v, hi = (int)((sdc_u64)v >> 32);
        if (!c->arm && op != N_MUL && op != N_DIV && op != N_MOD) {
            as32(c, n->l, t);
            static const char* const names[2][5] = {{"add", "sub", "and", "or", "xor"}, {"adc", "sbb", "and", "or", "xor"}};
            int i = op == N_ADD ? 0 : op == N_SUB ? 1 : op == N_AND ? 2 : op == N_OR ? 3 : 4;
            if (i < 2 || lo != (i == 2 ? -1 : 0)) emit(c, "%s eax, %D", names[0][i], lo);
            if (i < 2 || hi != (i == 2 ? -1 : 0)) emit(c, "%s edx, %D", names[1][i], hi);
            return;
        }
    }
    if (op == N_MUL) {
        struct Node* a = narrow_source(c, n->l, t); struct Node* b = narrow_source(c, n->r, t);
        if (a && b) {   /* 32 x 32 -> 64 */
            struct Type* s = u ? c->t_uint : c->t_int;
            operands32(c, a, s, b, s);
            if (c->arm) { emit(c, "mov r12, r0"); emit(c, u ? "umull r0, r1, r12, r2" : "smull r0, r1, r12, r2"); } else emit(c, u ? "mul ecx" : "imul ecx");
            return;
        }
    }
    if (c->arm) {
        if (constant && op != n->op) { as32(c, n->l, t); arm_const(c, "r2", v); arm_const(c, "r3", (sdc_i64)((sdc_u64)v >> 32)); }
        else operands32(c, n->l, t, n->r, t);
        switch (op) {
        case N_ADD: emit(c, "adds r0, r0, r2"); emit(c, "adc r1, r1, r3"); return;
        case N_SUB: emit(c, "subs r0, r0, r2"); emit(c, "sbc r1, r1, r3"); return;
        case N_AND: emit(c, "and r0, r0, r2"); emit(c, "and r1, r1, r3"); return;
        case N_OR: emit(c, "orr r0, r0, r2"); emit(c, "orr r1, r1, r3"); return;
        case N_XOR: emit(c, "eor r0, r0, r2"); emit(c, "eor r1, r1, r3"); return;
        case N_MUL: emit(c, "mul r1, r2, r1"); emit(c, "mla r1, r0, r3, r1"); emit(c, "umull r0, r12, r2, r0"); emit(c, "add r1, r12, r1"); return;
        default:
            arm_helper(c, u ? "__aeabi_uldivmod" : "__aeabi_ldivmod");
            if (op == N_MOD) { emit(c, "mov r0, r2"); emit(c, "mov r1, r3"); }
            return;
        }
    }
    /* i686: the left operand on the stack, the right one in edx:eax */
    as32(c, n->l, t); push_a(c, 2);
    as32(c, n->r, t);
    switch (op) {
    case N_ADD: emit(c, "add eax, [esp]"); emit(c, "adc edx, [esp+4]"); break;
    case N_SUB:
        emit(c, "mov ecx, eax"); emit(c, "pop eax"); emit(c, "sub eax, ecx");
        emit(c, "mov ecx, edx"); emit(c, "pop edx"); emit(c, "sbb edx, ecx");
        c->depth -= 2;
        return;
    case N_AND: emit(c, "and eax, [esp]"); emit(c, "and edx, [esp+4]"); break;
    case N_OR: emit(c, "or eax, [esp]"); emit(c, "or edx, [esp+4]"); break;
    case N_XOR: emit(c, "xor eax, [esp]"); emit(c, "xor edx, [esp+4]"); break;
    case N_MUL:
        emit(c, "imul edx, [esp]"); emit(c, "mov ecx, [esp+4]"); emit(c, "imul ecx, eax"); emit(c, "add ecx, edx");
        emit(c, "mul dword [esp]"); emit(c, "add edx, ecx");
        break;
    default:
        push_a(c, 2);
        emit(c, "call %s", op == N_DIV ? (u ? "__sdc_udiv64" : "__sdc_div64") : u ? "__sdc_umod64" : "__sdc_mod64");   /* pops both */
        c->depth -= 4;
        return;
    }
    move_sp(c, -2);
}
/* Compares and returns the condition (0-5 as N_EQ.. , +6 unsigned). */
static int compare32(struct Cc* c, struct Node* n) {
    struct Type* t = arith_type(c, n->l->type, n->r->type);
    int k = n->op - N_EQ, u = t->is_unsigned;
    sdc_i64 v;
    int constant = const_value(c, n->r, &v);
    if (constant) v = truncate(v, t);
    if (!wide(t)) {
        if (constant) {
            as32(c, n->l, t);
            if (c->arm) {
                if (arm_imm(v)) emit(c, "cmp r0, #%D", (sdc_i64)(unsigned)v);
                else if (arm_imm(-v)) emit(c, "cmn r0, #%D", (sdc_i64)(unsigned)-v);
                else { arm_const(c, "r2", v); emit(c, "cmp r0, r2"); }
            } else if (v) emit(c, "cmp eax, %d", (int)v); else emit(c, "test eax, eax");
        } else { operands32(c, n->l, t, n->r, t); emit(c, c->arm ? "cmp r0, r2" : "cmp eax, ecx"); }
        return u ? k + 6 : k;
    }
    int swap = k == 3 || k == 4;   /* l > r and l <= r are r < l and r >= l */
    if (c->arm) {
        operands32(c, n->l, t, n->r, t);
        if (k < 2) { emit(c, "cmp r1, r3"); emit(c, "cmpeq r0, r2"); return k; }
        emit(c, swap ? "cmp r2, r0" : "cmp r0, r2"); emit(c, swap ? "sbcs r12, r3, r1" : "sbcs r12, r1, r3");
    } else if (constant && (k < 2 || !swap)) {
        int lo = (int)v, hi = (int)((sdc_u64)v >> 32);
        as32(c, n->l, t);
        if (k < 2) { if (lo) emit(c, "xor eax, %d", lo); if (hi) emit(c, "xor edx, %d", hi); emit(c, "or eax, edx"); return k; }
        emit(c, "cmp eax, %d", lo); emit(c, "sbb edx, %d", hi);
    } else {
        as32(c, n->l, t); push_a(c, 2);
        as32(c, n->r, t);
        if (k < 2) { emit(c, "xor eax, [esp]"); emit(c, "xor edx, [esp+4]"); move_sp(c, -2); emit(c, "or eax, edx"); return k; }
        if (swap) { emit(c, "cmp eax, [esp]"); emit(c, "sbb edx, [esp+4]"); emit(c, "lea esp, [esp+8]"); }
        else { emit(c, "pop ecx"); emit(c, "cmp ecx, eax"); emit(c, "pop ecx"); emit(c, "sbb ecx, edx"); }
        c->depth -= 2;
    }
    if (swap) k = k == 4 ? 2 : 5;
    return u ? k + 6 : k;
}
static const char* const cond_x86[12] = {"e", "ne", "l", "le", "g", "ge", "e", "ne", "b", "be", "a", "ae"};
static const char* const cond_arm[12] = {"eq", "ne", "lt", "le", "gt", "ge", "eq", "ne", "lo", "ls", "hi", "hs"};
static void set32(struct Cc* c, int cond) {
    if (c->arm) { emit(c, "mov r0, #0"); emit(c, "mov%s r0, #1", cond_arm[cond]); }
    else { emit(c, "set%s al", cond_x86[cond]); emit(c, "movzx eax, al"); }
}
static void branch32(struct Cc* c, int cond, int target) { emit(c, "%s%s __L%d", c->arm ? "b" : "j", c->arm ? cond_arm[cond] : cond_x86[cond], target); }
/* Jumps to target when the condition's truth equals when. */
static void cond32(struct Cc* c, struct Node* n, int target, int when) {
    static const int inverse[6] = {1, 0, 5, 4, 3, 2};
    sdc_i64 v;
    if (is_scalar(n->type) && n->type->kind != TY_ARRAY && const_value(c, n, &v)) { if ((v != 0) == when) jump(c, target); return; }
    switch (n->op) {
    case N_NOT: cond32(c, n->l, target, !when); return;
    case N_LAND: case N_LOR:
        if ((n->op == N_LAND) == !when) { cond32(c, n->l, target, when); cond32(c, n->r, target, when); }
        else {
            int skip = c->labels++;
            cond32(c, n->l, skip, !when);
            cond32(c, n->r, target, when);
            label(c, skip);
        }
        return;
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE: {
        int k = compare32(c, n);
        branch32(c, when ? k : k >= 6 ? inverse[k - 6] + 6 : inverse[k], target);
        return;
    }
    default:
        expr32(c, n);
        test32(c, n->type);
        branch32(c, when ? 1 : 0, target);
    }
}

/* ---- calls ---------------------------------------------------------------- */
static struct Type* canon(struct Type* t) { return t->origin ? t->origin : t; }
static int arg_words(struct Type* t) { return t->kind == TY_STRUCT ? (t->size + 3) / 4 : wide(t) ? 2 : 1; }
/* i386: every struct result is written through a hidden first argument (the
   callee pops it); AAPCS: structs over 4 bytes, smaller ones are in r0. */
static int hidden32(struct Cc* c, struct Type* t) { return t->kind == TY_STRUCT && (!c->arm || t->size > 4); }
static struct Type* param_type(struct Cc* c, struct Type* f, int i, struct Node* a) {
    struct Type* p = f && i < f->nparams ? canon(f->params[i]) : a->type->kind == TY_STRUCT ? canon(a->type) : promote(c, a->type);
    if ((p->kind == TY_STRUCT) != (a->type->kind == TY_STRUCT) || (p->kind == TY_STRUCT && p->size != a->type->size))
        fail_at(c, a->tok, "argument type does not match the parameter", 0, 0);
    return p;
}
static void push_arg(struct Cc* c, struct Node* a, struct Type* t) {
    if (t->kind == TY_STRUCT) {
        expr32(c, a);
        move_sp(c, arg_words(t));
        emit(c, c->arm ? "mov r2, sp" : "mov ecx, esp");
        copy32(c, t->size, a->type->align);
        return;
    }
    struct Mem m; sdc_i64 v; struct Node* s;
    int kind = c->arm ? OP32_NONE : simple32(c, a, &m, &v, &s);
    if (kind == OP32_CONST) {
        v = truncate(v, t);
        if (wide(t)) emit(c, "push %d", (int)((sdc_u64)v >> 32));
        emit(c, "push %d", (int)v);
        c->depth += arg_words(t);
    } else if (kind == OP32_ADDR && m.base == MB_LABEL && !wide(t)) {
        if (m.disp) emit(c, m.disp < 0 ? "push %s%D" : "push %s+%D", m.label, m.disp); else emit(c, "push %s", m.label);
        c->depth++;
    } else if (kind == OP32_MEM && s->type->size == 4 && !wide(t) && t->size == 4) { emit(c, "push dword %s", mem_text(c, m, 0)); c->depth++; }
    else { as32(c, a, t); push_a(c, arg_words(t)); }
}
static void call32(struct Cc* c, struct Node* n) {
    struct Node* args[MAX_ARGS]; struct Type* types[MAX_ARGS]; int at[MAX_ARGS];
    struct Type* f = n->op == N_CALL ? n->var->type : n->op == N_CALLPTR ? n->ftype : 0;
    struct Type* ret = canon(n->type);
    int hidden = hidden32(c, ret), count = 0, words = hidden;
    for (struct Node* a = n->args; a; a = a->next, count++) {
        args[count] = a; types[count] = param_type(c, f, count, a);
        if (c->arm && types[count]->align >= 8) words = (words + 1) & ~1;
        at[count] = words; words += arg_words(types[count]);
    }
    int regs = !c->arm ? 0 : words < 4 ? words : 4;
    int stack = words - regs, align = c->arm ? 2 : 4, pad = (align - (c->depth + stack) % align) % align;
    move_sp(c, pad);
    int top = words;
    for (int i = count - 1; i >= 0; i--) {
        move_sp(c, top - at[i] - arg_words(types[i]));
        push_arg(c, args[i], types[i]);
        top = at[i];
    }
    move_sp(c, top - hidden);
    struct Mem temp = {MB_FRAME, 0, 0};
    if (ret->kind == TY_STRUCT) temp.disp = -(sdc_i64)alloc_local(c, hidden ? ret : c->t_int);
    if (hidden) { lea32(c, temp, reg_a(c)); push_a(c, 1); }
    if (n->op == N_CALLPTR) { expr32(c, n->l); if (c->arm) emit(c, "mov r12, r0"); }
    if (regs) { emit(c, regs == 1 ? "pop {r0}" : "pop {r0-r%d}", regs - 1); c->depth -= regs; }
    if (n->op == N_CALL) emit(c, c->arm ? "bl %s" : "call %s", n->var->label);
    else if (n->op == N_CALLPTR) emit(c, c->arm ? "blx r12" : "call eax");
    else if (c->arm) { arm_label(c, "r12", "__sdc_api", 0); emit(c, "ldr r12, [r12]"); emit(c, "ldr r12, [r12, #%d]", sdc_api_table[n->api].offset / 2); emit(c, "blx r12"); }
    else { emit(c, "mov eax, [__sdc_api]"); emit(c, "call [eax+%d]", sdc_api_table[n->api].offset / 2); }
    if (hidden && !c->arm) { c->depth--; stack--; }
    move_sp(c, -(stack + pad));
    if (ret->kind == TY_STRUCT) {
        if (!hidden) store32(c, temp, c->t_int);
        lea32(c, temp, reg_a(c));
    } else if (is_scalar(ret) && ret->size < 4) {   /* i386 callees may leave the upper bits unset */
        if (c->arm) emit(c, ret->size == 1 ? (ret->is_unsigned ? "uxtb r0, r0" : "sxtb r0, r0") : ret->is_unsigned ? "uxth r0, r0" : "sxth r0, r0");
        else emit(c, "%s eax, %s", ret->is_unsigned ? "movzx" : "movsx", ret->size == 1 ? "al" : "ax");
    }
}

/* ---- builtins --------------------------------------------------------------- */
static void arm_barrier(struct Cc* c) {
    if (c->arm_arch >= 7) emit(c, "dmb sy");
    else { emit(c, "mov r12, #0"); emit(c, "mcr p15, 0, r12, c7, c10, 5"); }
}
static void builtin32(struct Cc* c, struct Node* n) {
    struct Node* a0 = n->args; struct Node* a1 = a0 ? a0->next : 0; struct Node* a2 = a1 ? a1->next : 0;
    struct Type* t = n->api <= 5 ? a0->type->base : 0;
    if (t && t->size == 8) fail_at(c, n->tok, "64-bit atomic builtins are not supported for this target", 0, 0);
    int s = !t ? 0 : t->size == 1 ? 0 : t->size == 2 ? 1 : 2;
    static const char* const x86_a[] = {"al", "ax", "eax"}; static const char* const x86_d[] = {"dl", "dx", "edx"};
    static const char* const x86_size[] = {"byte", "word", "dword"}; static const char* const ex[] = {"b", "h", ""};
    int top = 0, out = 0;
    if (c->arm && n->api <= 5) { top = c->labels++; out = c->labels++; }
    switch (n->api) {
    case 0: case 4: case 5:   /* lock_test_and_set, fetch_and_add/sub(p, v) */
        expr32(c, a0); push_a(c, 1); as32(c, a1, t); pop_b(c);
        if (!c->arm) {
            if (n->api == 5) emit(c, "neg eax");
            emit(c, n->api ? "lock xadd [ecx], %s" : "xchg [ecx], %s", x86_a[s]);
        } else {
            arm_barrier(c); label(c, top);
            emit(c, "ldrex%s r3, [r2]", ex[s]);
            if (n->api) emit(c, n->api == 4 ? "add r1, r3, r0" : "sub r1, r3, r0"); else emit(c, "mov r1, r0");
            emit(c, "strex%s r12, r1, [r2]", ex[s]); emit(c, "cmp r12, #0"); emit(c, "bne __L%d", top);
            arm_barrier(c); emit(c, "mov r0, r3");
        }
        conv32(c, c->t_int, t);
        return;
    case 1:
        expr32(c, a0);
        if (!c->arm) { emit(c, "mov %s [eax], 0", x86_size[s]); return; }
        arm_barrier(c); emit(c, "mov r1, #0"); emit(c, "str%s r1, [r0]", ex[s]);
        return;
    case 2: case 3:   /* bool/val_compare_and_swap(p, old, new) */
        expr32(c, a0); push_a(c, 1); as32(c, a1, t); push_a(c, 1); as32(c, a2, t);
        if (!c->arm) {
            emit(c, "mov edx, eax"); pop_a(c, 1); pop_b(c);
            emit(c, "lock cmpxchg [ecx], %s", x86_d[s]);
            if (n->api == 2) set32(c, 0); else conv32(c, c->t_int, t);
            return;
        }
        emit(c, "pop {r1}"); c->depth--; pop_b(c);
        if (s < 2) emit(c, s ? "uxth r1, r1" : "uxtb r1, r1");   /* ldrexb/ldrexh zero-extend */
        arm_barrier(c); label(c, top);
        emit(c, "ldrex%s r3, [r2]", ex[s]); emit(c, "cmp r3, r1"); emit(c, "bne __L%d", out);
        emit(c, "strex%s r12, r0, [r2]", ex[s]); emit(c, "cmp r12, #0"); emit(c, "bne __L%d", top);
        label(c, out);
        arm_barrier(c);
        if (n->api == 2) { emit(c, "cmp r3, r1"); set32(c, 0); } else { emit(c, "mov r0, r3"); conv32(c, c->t_int, t); }
        return;
    case 6: if (c->arm) arm_barrier(c); else emit(c, "lock or dword [esp], 0"); return;
    case 7: emit(c, c->arm ? "udf #0" : "ud2"); return;
    case 8:
        as32(c, a0, c->t_uint);
        if (c->arm) { emit(c, "rev16 r0, r0"); emit(c, "uxth r0, r0"); } else { emit(c, "rol ax, 8"); emit(c, "movzx eax, ax"); }
        return;
    case 9: as32(c, a0, c->t_uint); emit(c, c->arm ? "rev r0, r0" : "bswap eax"); return;
    case 10:
        as32(c, a0, c->t_ullong);
        if (c->arm) { emit(c, "rev r12, r1"); emit(c, "rev r1, r0"); emit(c, "mov r0, r12"); }
        else { emit(c, "bswap eax"); emit(c, "bswap edx"); emit(c, "xchg eax, edx"); }
        return;
    case 11: expr32(c, a0); return;
    default: return;   /* __builtin_unreachable, __builtin_va_end */
    }
}

/* ---- expressions ------------------------------------------------------------ */
static void assign32(struct Cc* c, struct Node* n) {
    struct Type* t = n->type; struct Mem m; sdc_i64 disp;
    int fixed = fixed_mem(n->l, &m);
    struct Node* p = fixed ? 0 : pointer_part(c, n->l, &disp);
    int simple = p && can_load_b(c, p, c->t_uint);
    struct Mem b = {MB_B, simple ? disp : 0, 0};
    if (t->kind == TY_STRUCT) {   /* the value stays the source's address: the bytes are the same */
        expr32(c, n->r);
        if (fixed) lea32(c, m, reg_b(c));
        else if (simple) { load_b(c, p, c->t_uint); if (disp) { if (c->arm) arm_add(c, "r2", "r2", disp); else emit(c, "add ecx, %D", disp); } }
        else { push_a(c, 1); addr32(c, n->l); emit(c, c->arm ? "mov r2, r0" : "mov ecx, eax"); pop_a(c, 1); }
        copy32(c, t->size, copy_align(n->l->type, n->r->type));
        return;
    }
    if (fixed) { as32(c, n->r, t); store32(c, m, t); return; }
    if (simple) { as32(c, n->r, t); load_b(c, p, c->t_uint); store32(c, b, t); return; }
    b = lvalue32(c, n->l); push_a(c, 1);
    as32(c, n->r, t);
    pop_b(c);
    b.base = MB_B;
    store32(c, b, t);
}
/* An lvalue that is used twice: its address goes to a frame slot unless it is fixed. */
static struct Node* once(struct Cc* c, struct Node* l) {
    struct Mem m;
    if (fixed_mem(l, &m)) return l;
    struct Type* p = pointer_to(c, l->type);
    struct Mem slot = {MB_FRAME, -(sdc_i64)alloc_local(c, p), 0};
    addr32(c, l); store32(c, slot, p);
    struct Node* d = new_node(c, N_DEREF, l->type, l->tok);
    d->l = new_node(c, N_FRAME, p, l->tok); d->l->value = slot.disp;
    return d;
}
static int has_call(struct Node* n) {
    if (!n) return 0;
    if (n->op == N_CALL || n->op == N_CALLPTR || n->op == N_APICALL || n->op == N_BUILTIN) return 1;
    for (struct Node* a = n->args; a; a = a->next) if (has_call(a)) return 1;
    return has_call(n->l) || has_call(n->r) || has_call(n->c3);
}
static void add_const(struct Cc* c, sdc_i64 v, struct Type* t) {
    if (!wide(t)) { const_op32(c, N_ADD, t, v); return; }
    if (!c->arm) { emit(c, "add eax, %d", (int)v); emit(c, "adc edx, %d", (int)((sdc_u64)v >> 32)); return; }
    if (v >= 0) { emit(c, "adds r0, r0, #%D", v); emit(c, "adc r1, r1, #0"); }   /* v is +-1 */
    else { emit(c, "subs r0, r0, #%D", -v); emit(c, "sbc r1, r1, #0"); }
}
static void expr32(struct Cc* c, struct Node* n) {
    sdc_i64 v;
    if (n->type && is_integer(n->type) && const_value(c, n, &v)) { num32(c, v, n->type); return; }
    struct Type* t = n->type;
    switch (n->op) {
    case N_NUM: num32(c, n->value, t); return;
    case N_STR: { struct Mem m; struct Node* s; simple32(c, n, &m, &v, &s); lea32(c, m, reg_a(c)); return; }
    case N_VAR: case N_FRAME: case N_MEMBER: case N_DEREF:
        if (t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->kind == TY_FUNC) addr32(c, n);
        else load32(c, lvalue32(c, n), t, 0);
        return;
    case N_ADDR: addr32(c, n->l); return;
    case N_ASSIGN: assign32(c, n); return;
    case N_OPASSIGN: {
        struct Node* l = once(c, n->l); struct Node a = {0};
        if (has_call(n->r)) {   /* the function may change l: read l after the call */
            struct Type* rt = n->r->type;
            struct Mem slot = {MB_FRAME, -(sdc_i64)alloc_local(c, rt), 0};
            expr32(c, n->r); store32(c, slot, rt);
            struct Node* r = new_node(c, N_FRAME, rt, n->tok); r->value = slot.disp;
            n->r = r;
        }
        a.op = N_ASSIGN; a.type = t; a.tok = n->tok; a.l = l;
        a.r = n->binop == N_ADD || n->binop == N_SUB ? add(c, l, n->r, n->tok, n->binop == N_SUB) : binary(c, n->binop, l, n->r, n->tok);
        assign32(c, &a);
        return;
    }
    case N_INC: case N_POSTINC: {
        struct Mem m = lvalue32(c, n->l);
        if (m.base == MB_A) {
            if (unaligned(c, t)) fail_at(c, n->tok, "++/-- on an unaligned packed member is not supported", 0, 0);
            emit(c, c->arm ? "mov r2, r0" : "mov ecx, eax"); m.base = MB_B;
        } else if (unaligned(c, t)) fail_at(c, n->tok, "++/-- on an unaligned packed member is not supported", 0, 0);
        load32(c, m, t, 0);
        int keep = n->op == N_POSTINC && t->is_bool;   /* the old value of a _Bool does not follow from the new one */
        if (keep) emit(c, c->arm ? "push {r0}" : "push eax");
        add_const(c, n->value, t);
        if (t->is_bool || t->size < 4) conv32(c, c->t_int, t);
        store32(c, m, t);
        if (keep) emit(c, c->arm ? "pop {r0}" : "pop eax");
        else if (n->op == N_POSTINC) { add_const(c, -n->value, t); if (t->size < 4) conv32(c, c->t_int, t); }
        return;
    }
    case N_CAST: expr32(c, n->l); conv32(c, n->l->type, t); return;
    case N_NEG:
        as32(c, n->l, t);
        if (c->arm) { if (wide(t)) { emit(c, "rsbs r0, r0, #0"); emit(c, "rsc r1, r1, #0"); } else emit(c, "rsb r0, r0, #0"); }
        else { emit(c, "neg eax"); if (wide(t)) { emit(c, "adc edx, 0"); emit(c, "neg edx"); } }
        return;
    case N_BITNOT:
        as32(c, n->l, t);
        emit(c, c->arm ? "mvn r0, r0" : "not eax");
        if (wide(t)) emit(c, c->arm ? "mvn r1, r1" : "not edx");
        return;
    case N_NOT: expr32(c, n->l); test32(c, n->l->type); set32(c, 0); return;
    case N_LAND: case N_LOR: {
        int no = c->labels++, out = c->labels++;
        cond32(c, n, no, 0);
        num32(c, 1, c->t_int); jump(c, out);
        label(c, no); num32(c, 0, c->t_int);
        label(c, out);
        return;
    }
    case N_COND: {
        int other = c->labels++, out = c->labels++;
        cond32(c, n->l, other, 0);
        as32(c, n->r, t); jump(c, out);
        label(c, other); as32(c, n->c3, t);
        label(c, out);
        return;
    }
    case N_COMMA: discard32(c, n->l); expr32(c, n->r); return;
    case N_CALL: case N_APICALL: case N_CALLPTR: call32(c, n); return;
    case N_BUILTIN: builtin32(c, n); return;
    default: break;
    }
    if (n->op >= N_EQ) { set32(c, compare32(c, n)); return; }
    if (wide(t)) { binary64(c, n); return; }
    /* pointers and pointer differences are 32-bit arithmetic */
    struct Type* s = t->kind == TY_PTR || is_pointer(n->l->type) ? c->t_uint : t;
    if (n->op == N_DIV || n->op == N_MOD || n->op == N_SHR) s = t;
    if (const_value(c, n->r, &v)) {
        int shift = n->op == N_SHL || n->op == N_SHR;
        if (!shift) v = truncate(v, s);
        if ((n->op == N_DIV || n->op == N_MOD) && !(s->is_unsigned && power_of_two((unsigned)v) >= 0)) {}
        else if (!(c->arm && n->op == N_MUL && power_of_two((unsigned)v) < 0)) { as32(c, n->l, s); const_op32(c, n->op, s, v); return; }
    }
    operands32(c, n->l, s, n->r, n->op == N_SHL || n->op == N_SHR ? c->t_int : s);
    op32(c, n->op, s);
}
/* An expression whose value is not used. */
static void discard32(struct Cc* c, struct Node* n) {
    if (n->op == N_COMMA) { discard32(c, n->l); discard32(c, n->r); return; }
    if (n->op == N_CAST && n->type->kind == TY_VOID) { discard32(c, n->l); return; }
    if (n->op == N_POSTINC) n->op = N_INC;
    if (!c->arm && (n->op == N_INC || n->op == N_OPASSIGN) && is_scalar(n->type) && !n->type->is_bool) {
        static const char* const ops[2][5] = {{"add", "sub", "and", "or", "xor"}, {"adc", "sbb", "and", "or", "xor"}};
        int size = n->type->size, k = 0; sdc_i64 v = n->value;
        if (n->op == N_OPASSIGN) {
            k = n->binop == N_ADD ? 0 : n->binop == N_SUB ? 1 : n->binop == N_AND ? 2 : n->binop == N_OR ? 3 : n->binop == N_XOR ? 4 : -1;
            if (k < 0 || !const_value(c, n->r, &v)) { expr32(c, n); return; }
            if (k < 2 && n->value > 1) v *= n->value;
            v = truncate(v, arith_type(c, n->type, n->r->type));
        }
        struct Mem m = lvalue32(c, n->l);
        int lo = size == 1 ? (signed char)v : size == 2 ? (short)v : (int)v;
        emit(c, "%s %s %s, %d", ops[0][k], size == 1 ? "byte" : size == 2 ? "word" : "dword", mem_text(c, m, 0), lo);
        if (size == 8) emit(c, "%s dword %s, %d", ops[1][k], mem_text(c, m, 4), (int)((sdc_u64)v >> 32));
        return;
    }
    expr32(c, n);
}

/* ---- statements --------------------------------------------------------------- */
/* Dispatch of a switch whose value was stored at frame - slot. */
static void switch32(struct Cc* c, struct Switch* sw, struct Type* t, int slot) {
    struct Mem m = {MB_FRAME, -(sdc_i64)slot, 0};
    load32(c, m, t, 0);
    for (struct Case* k = sw->cases; k; k = k->next) {
        sdc_i64 v = truncate(k->value, t);
        int lo = (int)v, hi = (int)((sdc_u64)v >> 32);
        if (c->arm) {
            if (arm_imm(lo)) emit(c, "cmp r0, #%D", (sdc_i64)(unsigned)lo); else { arm_const(c, "r2", lo); emit(c, "cmp r0, r2"); }
            if (wide(t)) { if (arm_imm(hi)) emit(c, "cmpeq r1, #%D", (sdc_i64)(unsigned)hi); else { emit(c, "ldr r2, =%D", (sdc_i64)(unsigned)hi); emit(c, "cmpeq r1, r2"); } }
            branch32(c, 0, k->label);
        } else if (!wide(t)) { emit(c, "cmp eax, %d", lo); branch32(c, 0, k->label); }
        else {
            int no = c->labels++;
            emit(c, "cmp eax, %d", lo); branch32(c, 1, no);
            emit(c, "cmp edx, %d", hi); branch32(c, 0, k->label);
            label(c, no);
        }
    }
}
static void return32(struct Cc* c, struct Node* e, struct Type* ret) {
    if (ret->kind != TY_STRUCT) { as32(c, e, ret); return; }
    expr32(c, e);   /* A = address of the value */
    if (hidden32(c, ret)) {
        struct Mem m = {MB_FRAME, 8, 0};
        load32(c, m, c->t_uint, 1);
        copy32(c, ret->size, copy_align(e->type, ret));
        load32(c, m, c->t_uint, 0);
        return;
    }
    struct Mem temp = {MB_FRAME, -(sdc_i64)alloc_local(c, c->t_int), 0};
    lea32(c, temp, "r2");
    copy32(c, ret->size, copy_align(e->type, ret));
    load32(c, temp, c->t_uint, 0);
}
static void string32(struct Cc* c, sdc_i64 at, struct Node* s, int length) {
    int n = length < s->argc ? length : s->argc;   /* the array was zeroed */
    if (n <= 0) return;
    struct Mem m; sdc_i64 v; struct Node* node; struct Mem dest = {MB_FRAME, at, 0};
    simple32(c, s, &m, &v, &node);
    lea32(c, m, reg_a(c)); lea32(c, dest, reg_b(c));
    copy32(c, n, 1);
}

/* ---- functions ------------------------------------------------------------------ */
static void function32(struct Cc* c, struct Var* f, const char** names, struct Token* t) {
    struct Type* ft = f->type;
    int hidden = hidden32(c, ft->base), words = hidden;
    for (int i = 0; i < ft->nparams; i++) {
        if (!names[i]) fail_at(c, t, "parameter without a name", 0, 0);
        struct Type* pt = canon(ft->params[i]);
        if (c->arm && pt->align >= 8) words = (words + 1) & ~1;
        struct Var* p = add_var(c, names[i], pt);
        p->is_local = 1; p->offset = -(8 + 4 * words);
        words += arg_words(pt);
    }
    c->va_first = 8 + 4 * words;   /* the first variable argument */
    expect(c, "{");
    c->pos--;
    statement(c);
    leave_scope(c);
    struct SdcBuf* body = c->code;
    sdc_buf_fmt(body, c->arm ? "    mov r0, #0\n__L%d:\n" : "    xor eax, eax\n__L%d:\n", c->ret_label);
    peephole(body, c->arm);
    if (!c->arm) {
        if (c->object) sdc_buf_fmt(&c->text, "\nsection .text.%s progbits alloc exec nowrite align=16", f->label);
        /* esp is 16-byte aligned at calls, so ebp is 8 above a multiple of 16 */
        sdc_buf_fmt(&c->text, "\n%s:\n    push ebp\n    mov ebp, esp\n    sub esp, %d\n", f->label, (c->frame + 7) / 16 * 16 + 8);
        sdc_buf_put(&c->text, body->data, body->len);
        sdc_buf_str(&c->text, hidden ? "    leave\n    ret 4\n" : "    leave\n    ret\n");
        return;
    }
    int saved = ft->variadic || words > 4 ? 4 : (words + 1) & ~1, frame = (c->frame + 7) / 8 * 8;
    if (c->object) sdc_buf_fmt(&c->text, "\n    .section .text.%s,\"ax\",%%progbits\n    .balign 4\n    .type %s, %%function", f->label, f->label);
    sdc_buf_fmt(&c->text, "\n%s:\n", f->label);
    if (saved) sdc_buf_fmt(&c->text, "    push {r0-r%d}\n", saved - 1);
    sdc_buf_str(&c->text, "    push {r11, lr}\n    mov r11, sp\n");
    if (frame) {
        c->code = &c->text; c->pool = 0;
        if (arm_imm(frame)) emit(c, "sub sp, sp, #%d", frame); else { arm_const(c, "r12", frame); emit(c, "sub sp, sp, r12"); }
        c->code = body;
        /* a literal used here is reached from the first pool of the body */
    }
    sdc_buf_put(&c->text, body->data, body->len);
    sdc_buf_str(&c->text, "    mov sp, r11\n");
    if (saved) sdc_buf_fmt(&c->text, "    pop {r11, lr}\n    add sp, sp, #%d\n    bx lr\n", saved * 4);
    else sdc_buf_str(&c->text, "    pop {r11, pc}\n");
    sdc_buf_str(&c->text, "    .ltorg\n");
}

/* ---- inline assembly --------------------------------------------------------------- */
static const char* const arm_regs[16] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc"};
static int asm_reg32(struct Cc* c, const char* s) {
    if (*s == '%') s++;
    if (!c->arm) { for (int r = 0; r < 8; r++) for (int k = 0; k < 5; k++) if (gpr_names[r][k] && sdc_streq(s, gpr_names[r][k])) return r; return -1; }
    for (int r = 0; r < 16; r++) if (sdc_streq(s, arm_regs[r])) return r;
    return sdc_streq(s, "fp") ? 11 : sdc_streq(s, "ip") ? 12 : sdc_streq(s, "sl") ? 10 : -1;
}
static void asm_text32(struct Cc* c, struct SdcBuf* b, struct AsmOp* o, char modifier) {
    if (o->kind == AK_IMM) {
        if (modifier != 'c' && modifier != 'P' && modifier != 'n') sdc_buf_byte(b, c->arm ? '#' : '$');
        sdc_buf_num(b, modifier == 'n' ? -o->imm : o->imm);
        return;
    }
    if (o->kind == AK_MEM) {
        if (o->direct) sdc_buf_str(b, o->direct);
        else if (c->arm) sdc_buf_fmt(b, "[%s]", arm_regs[o->reg]);
        else sdc_buf_fmt(b, "(%%%s)", gpr_names[o->reg][2]);
        return;
    }
    if (c->arm) {
        int second = o->size == 8 && (modifier == 'H' || modifier == 'R');
        if (modifier == 'H' && o->size != 8) fail(c, "asm operand has no second register");
        sdc_buf_str(b, arm_regs[o->reg + second]);
        return;
    }
    int index = size_index(o->size > 4 ? 4 : o->size);
    if (modifier == 'b') index = 0; else if (modifier == 'w') index = 1; else if (modifier == 'k') index = 2;
    const char* name = modifier == 'h' ? gpr_names[o->reg][4] : gpr_names[o->reg][index];
    if (!name || modifier == 'q' || (index == 0 && o->reg > 3) || (modifier == 'h' && o->reg > 3)) fail(c, "asm operand has no such register form");
    if (modifier != 'c' && modifier != 'P') sdc_buf_byte(b, '%');
    sdc_buf_str(b, name);
}
static void slot32(struct Cc* c, int store, int reg, int slot) {
    struct Mem m = {MB_FRAME, -(sdc_i64)slot, 0};
    if (!c->arm) { if (store) emit(c, "mov %s, %s", mem_text(c, m, 0), gpr_names[reg][2]); else emit(c, "mov %s, %s", gpr_names[reg][2], mem_text(c, m, 0)); return; }
    reach(c, &m, 4088);
    emit(c, "%s %s, %s", store ? "str" : "ldr", arm_regs[reg], mem_text(c, m, 0));
}
static void asm32(struct Cc* c, struct Token* t, const char* templ, int tlen, struct AsmOp* ops, int nops, int nout,
                  const char** clobbers, int nclobbers, const char** labels, int nlabels) {
    int used[16] = {0}, saved[16] = {0};
    if (c->arm) used[11] = used[12] = used[13] = used[14] = used[15] = 1; else used[4] = used[5] = 1;
    for (int i = 0; i < nclobbers; i++) {
        int r = asm_reg32(c, clobbers[i]);
        if (r < 0) continue;   /* memory, cc */
        if (c->arm ? r == 11 || r == 13 || r == 15 : r == 4 || r == 5) fail_at(c, t, "asm cannot clobber the frame or stack pointer", 0, 0);
        used[r] = 1;
    }
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        int want = -1, reg = 0, mem = 0, imm = 0, byte = 0;
        struct Type* ty = o->e->type;
        o->size = is_scalar(ty) && ty->kind != TY_ARRAY ? ty->size : ty->kind == TY_STRUCT ? ty->size : 4;
        for (const char* p = o->constraint; *p; p++) {
            if (*p == '=' || *p == '&' || *p == '%' || *p == '?' || *p == '!' || *p == '*' || *p == ',' || *p == ' ') continue;
            if (*p == '+') { o->rw = 1; continue; }
            if (*p >= '0' && *p <= '9') { o->tie = *p - '0'; continue; }
            if (*p == 'm' || *p == 'o' || *p == 'V') { mem = 1; continue; }
            if (*p == 'g' || *p == 'X') { reg = mem = imm = 1; continue; }
            if (*p == 'r') { reg = 1; continue; }
            if (*p == 'i' || *p == 'n' || (*p >= 'I' && *p <= 'O') || *p == 's') { imm = 1; continue; }
            if (c->arm && *p == 'Q') { mem = 1; continue; }
            if (c->arm && (*p == 'l' || *p == 'h')) { reg = 1; continue; }
            if (!c->arm) {
                static const char fixed[] = "acdbSD"; static const int number[] = {0, 1, 2, 3, 6, 7};
                int k = 0; while (fixed[k] && fixed[k] != *p) k++;
                if (fixed[k]) { want = number[k]; continue; }
                if (*p == 'A') { want = 0; if (o->size == 8) used[2] = 1; continue; }
                if (*p == 'q' || *p == 'Q') { reg = byte = 1; continue; }
                if (*p == 'R' || *p == 'l') { reg = 1; continue; }
                if (*p == 'e' || *p == 'Z') { imm = 1; continue; }
            }
            fail_at(c, t, "unsupported asm constraint", o->constraint, -1);
        }
        if (o->e->op == N_VAR && o->e->var->asm_reg && reg) {   /* register T v asm("r0") */
            want = asm_reg32(c, o->e->var->asm_reg);
            if (want < 0 || (c->arm && want > 10) || (!c->arm && (want == 4 || want == 5))) fail_at(c, t, "unsupported register variable", o->e->var->asm_reg, -1);
        }
        if (ty->kind == TY_STRUCT && !mem) fail_at(c, t, "struct values cannot be asm register operands", 0, 0);
        if (o->tie >= 0) {
            if (o->out || o->tie >= nout) fail_at(c, t, "bad matching asm constraint", o->constraint, -1);
            o->kind = AK_REG;
            continue;
        }
        sdc_i64 v;
        if (want >= 0) { o->kind = AK_REG; o->reg = want; used[want] = 1; }
        else if (!o->out && imm && const_value(c, o->e, &v)) { o->kind = AK_IMM; o->imm = v; }
        else if (reg) { o->kind = AK_REG; o->byte = byte || o->size == 1; }
        else if (mem) o->kind = AK_MEM;
        else fail_at(c, t, "asm operand needs a constant", o->constraint, -1);
        if (o->kind == AK_REG && o->size == 8 && !c->arm && *o->constraint && !(want == 0 && used[2])) fail_at(c, t, "64-bit asm operands need the A constraint", 0, 0);
        if ((o->out || o->kind == AK_MEM) && !is_lvalue(o->e)) fail_at(c, t, "asm output or memory operand needs a variable", o->constraint, -1);
        if (o->kind == AK_MEM && !c->arm) {
            struct Mem m;
            if (fixed_mem(o->e, &m)) {
                struct SdcBuf b = {0};
                if (m.base == MB_LABEL) sdc_buf_fmt(&b, m.disp < 0 ? "%s%D" : "%s+%D", m.label, m.disp); else sdc_buf_fmt(&b, "%D(%%ebp)", m.disp);
                o->direct = dup_text(c, sdc_buf_cstr(&b), (int)b.len);
                sdc_buf_free(&b);
            }
        }
    }
    /* registers for the rest: caller-saved ones and byte registers first */
    static const int pool_x86[] = {1, 2, 0, 3, 6, 7}; static const int pool_arm[] = {2, 3, 0, 1, 4, 5, 6, 7, 8, 9, 10};
    const int* pool = c->arm ? pool_arm : pool_x86; int npool = c->arm ? 11 : 6;
    for (int pass = 0; pass < 2; pass++)   /* pairs and byte operands choose first */
        for (int i = 0; i < nops; i++) {
            struct AsmOp* o = &ops[i];
            if (o->tie >= 0 || o->kind == AK_IMM || o->direct || o->reg >= 0) continue;
            int pair = c->arm && o->kind == AK_REG && o->size == 8;
            if (!pass && !pair && !(o->byte && !c->arm)) continue;
            for (int k = 0; k < npool && o->reg < 0; k++) {
                int r = pool[k];
                if (used[r] || (o->byte && !c->arm && r > 3)) continue;
                if (pair && (r & 1 || r > 8 || used[r + 1])) continue;
                o->reg = r; used[r] = 1; if (pair) used[r + 1] = 1;
            }
            if (o->reg < 0) fail_at(c, t, "asm needs more registers than are free", 0, 0);
        }
    for (int i = 0; i < nops; i++) if (ops[i].tie >= 0) {
        struct AsmOp* target = &ops[ops[i].tie];
        if (target->kind != AK_REG) fail_at(c, t, "a matching asm constraint needs a register output", 0, 0);
        ops[i].reg = target->reg;
        if ((ops[i].size == 8) != (target->size == 8)) fail_at(c, t, "matching asm operands differ in size", 0, 0);
    }
    /* outputs are stored through a free register (r12 on arm32) */
    int scratch = 12;
    if (!c->arm) {
        static const int order[] = {1, 2, 0, 3, 6, 7};
        scratch = -1;
        for (int k = 0; k < 6 && scratch < 0; k++) {
            int taken = 0;
            for (int i = 0; i < nout; i++) if (ops[i].kind == AK_REG && (ops[i].reg == order[k] || (ops[i].size == 8 && order[k] == 2))) taken = 1;
            if (!taken) scratch = order[k];
        }
        if (scratch < 0) fail_at(c, t, "asm needs more registers than are free", 0, 0);
        used[scratch] = 1;
    }
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind == AK_IMM || o->direct) continue;
        if (o->kind == AK_MEM || o->out) { o->aslot = alloc_local(c, c->t_uint); addr32(c, o->e); slot32(c, 1, 0, o->aslot); }
        if (o->kind == AK_REG && (!o->out || o->rw)) {
            o->slot = alloc_local(c, o->size == 8 ? c->t_ullong : c->t_uint);
            expr32(c, o->e);
            struct Mem m = {MB_FRAME, -(sdc_i64)o->slot, 0};
            store32(c, m, o->size == 8 ? c->t_ullong : c->t_uint);
        }
    }
    int nsaved = 0;
    for (int r = 0; r < 16; r++) if (used[r] && (c->arm ? r >= 4 && r <= 10 : r == 3 || r == 6 || r == 7)) { saved[r] = 1; nsaved++; emit(c, c->arm ? "push {%s}" : "push %s", c->arm ? arm_regs[r] : gpr_names[r][2]); }
    for (int i = 0; i < nops; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind == AK_MEM && !o->direct) slot32(c, 0, o->reg, o->aslot);
        else if (o->kind == AK_REG && o->slot) { slot32(c, 0, o->reg, o->slot); if (o->size == 8) slot32(c, 0, c->arm ? o->reg + 1 : 2, o->slot - 4); }
    }
    struct SdcBuf b = {0};
    asm_template(c, t, templ, tlen, ops, nops, labels, nlabels, &b);
    if (!c->arm) sdc_buf_str(c->code, "    .att_syntax\n");
    sdc_buf_str(c->code, "    ");
    for (sdc_size k = 0; k < b.len; k++) { sdc_buf_byte(c->code, b.data[k]); if (b.data[k] == '\n') sdc_buf_str(c->code, "    "); if (b.data[k] == '\n' || b.data[k] == ';') c->pool++; }
    sdc_buf_str(c->code, c->arm ? "\n" : "\n    .intel_syntax noprefix\n");
    sdc_buf_free(&b);
    for (int i = 0; i < nout; i++) {
        struct AsmOp* o = &ops[i];
        if (o->kind != AK_REG) continue;
        slot32(c, 0, scratch, o->aslot);
        if (!c->arm) {
            emit(c, "mov [%s], %s", gpr_names[scratch][2], gpr_names[o->reg][size_index(o->size > 4 ? 4 : o->size)]);
            if (o->size == 8) emit(c, "mov [%s+4], edx", gpr_names[scratch][2]);
        } else {
            if (unaligned(c, o->e->type)) fail_at(c, t, "asm output to an unaligned packed member is not supported", 0, 0);
            emit(c, "%s %s, [r12]", o->size == 1 ? "strb" : o->size == 2 ? "strh" : "str", arm_regs[o->reg]);
            if (o->size == 8) emit(c, "str %s, [r12, #4]", arm_regs[o->reg + 1]);
        }
    }
    for (int r = 15; r >= 0; r--) if (saved[r]) emit(c, c->arm ? "pop {%s}" : "pop %s", c->arm ? arm_regs[r] : gpr_names[r][2]);
}

/* ---- runtime helpers ------------------------------------------------------------------- */
struct Helper { const char* names[4]; const char* needs; const char* text; };
/* i686: the divisor is at [esp+4], the dividend at [esp+12]; both are popped
   and the result is in edx:eax. __sdc_udm64 leaves the quotient in edx:eax
   and the remainder in ebx:ecx (high:low). */
static const struct Helper helpers_x86[] = {
    {{"__sdc_udiv64", 0, 0, 0}, "__sdc_udm64",
     "__sdc_udiv64:\n    push ebx\n    mov eax, [esp+16]\n    mov edx, [esp+20]\n    push dword [esp+12]\n    push dword [esp+12]\n"
     "    call __sdc_udm64\n    pop ebx\n    ret 16\n"},
    {{"__sdc_umod64", 0, 0, 0}, "__sdc_udm64",
     "__sdc_umod64:\n    push ebx\n    mov eax, [esp+16]\n    mov edx, [esp+20]\n    push dword [esp+12]\n    push dword [esp+12]\n"
     "    call __sdc_udm64\n    mov eax, ecx\n    mov edx, ebx\n    pop ebx\n    ret 16\n"},
    {{"__sdc_div64", 0, 0, 0}, "__sdc_udm64",
     "__sdc_div64:\n    push ebx\n    mov eax, [esp+8]\n    mov edx, [esp+12]\n    test edx, edx\n    jns .a\n    neg eax\n    adc edx, 0\n    neg edx\n"
     ".a:\n    push edx\n    push eax\n    mov eax, [esp+24]\n    mov edx, [esp+28]\n    test edx, edx\n    jns .b\n    neg eax\n    adc edx, 0\n    neg edx\n"
     ".b:\n    call __sdc_udm64\n    mov ecx, [esp+12]\n    xor ecx, [esp+20]\n    jns .c\n    neg eax\n    adc edx, 0\n    neg edx\n.c:\n    pop ebx\n    ret 16\n"},
    {{"__sdc_mod64", 0, 0, 0}, "__sdc_udm64",
     "__sdc_mod64:\n    push ebx\n    mov eax, [esp+8]\n    mov edx, [esp+12]\n    test edx, edx\n    jns .a\n    neg eax\n    adc edx, 0\n    neg edx\n"
     ".a:\n    push edx\n    push eax\n    mov eax, [esp+24]\n    mov edx, [esp+28]\n    test edx, edx\n    jns .b\n    neg eax\n    adc edx, 0\n    neg edx\n"
     ".b:\n    call __sdc_udm64\n    mov eax, ecx\n    mov edx, ebx\n    cmp dword [esp+20], 0\n    jge .c\n    neg eax\n    adc edx, 0\n    neg edx\n.c:\n    pop ebx\n    ret 16\n"},
    /* dividend edx:eax, divisor pushed (popped here) */
    {{"__sdc_udm64", 0, 0, 0}, 0,
     "__sdc_udm64:\n    push ebp\n    mov ebp, esp\n    push esi\n    push edi\n    mov ebx, [ebp+8]\n    mov ecx, [ebp+12]\n    test ecx, ecx\n    jnz .wide\n"
     "    mov ecx, eax\n    mov eax, edx\n    xor edx, edx\n    div ebx\n    mov esi, eax\n    mov eax, ecx\n    div ebx\n"
     "    mov ecx, edx\n    xor ebx, ebx\n    mov edx, esi\n    jmp .done\n"
     /* divisor over 32 bits: the quotient fits in 32; estimate it from the
        top 32 bits (at most one too high), then correct */
     ".wide:\n    push edx\n    push eax\n"
     ".shift:\n    shr ecx, 1\n    rcr ebx, 1\n    shr edx, 1\n    rcr eax, 1\n    test ecx, ecx\n    jnz .shift\n"
     "    div ebx\n    mov edi, eax\n    mov esi, eax\n    imul esi, [ebp+12]\n    mul dword [ebp+8]\n    add edx, esi\n    jc .high\n"
     "    pop ecx\n    pop ebx\n    sub ecx, eax\n    sbb ebx, edx\n    jnc .ok\n    jmp .fix\n"
     ".high:\n    pop ecx\n    pop ebx\n    sub ecx, eax\n    sbb ebx, edx\n.fix:\n    dec edi\n    add ecx, [ebp+8]\n    adc ebx, [ebp+12]\n"
     ".ok:\n    mov eax, edi\n    xor edx, edx\n.done:\n    pop edi\n    pop esi\n    pop ebp\n    ret 8\n"},
    {{0, 0, 0, 0}, 0, 0}};
/* arm32: the run-time ABI names; quotient in r0 (r1:r0), remainder in r1 (r3:r2) */
static const struct Helper helpers_arm[] = {
    {{"__aeabi_idiv", "__aeabi_idivmod", 0, 0}, "__aeabi_uidivmod",
     "__aeabi_idiv:\n__aeabi_idivmod:\n    push {r4, lr}\n    push {r0, r1}\n    cmp r0, #0\n    rsblt r0, r0, #0\n    cmp r1, #0\n    rsblt r1, r1, #0\n"
     "    bl __aeabi_uidivmod\n    pop {r2, r3}\n    eors r3, r2, r3\n    rsbmi r0, r0, #0\n    cmp r2, #0\n    rsblt r1, r1, #0\n    pop {r4, pc}\n"},
    {{"__aeabi_ldivmod", 0, 0, 0}, "__aeabi_uldivmod",
     "__aeabi_ldivmod:\n    push {r4, r5, r6, lr}\n    mov r4, r1\n    eor r5, r1, r3\n    cmp r1, #0\n    bge __aeabi_ld1\n    rsbs r0, r0, #0\n    rsc r1, r1, #0\n"
     "__aeabi_ld1:\n    cmp r3, #0\n    bge __aeabi_ld2\n    rsbs r2, r2, #0\n    rsc r3, r3, #0\n__aeabi_ld2:\n    bl __aeabi_uldivmod\n"
     "    cmp r5, #0\n    bge __aeabi_ld3\n    rsbs r0, r0, #0\n    rsc r1, r1, #0\n__aeabi_ld3:\n    cmp r4, #0\n    bge __aeabi_ld4\n    rsbs r2, r2, #0\n    rsc r3, r3, #0\n"
     "__aeabi_ld4:\n    pop {r4, r5, r6, pc}\n"},
    {{"__aeabi_uldivmod", 0, 0, 0}, "__aeabi_uidivmod",
     "__aeabi_uldivmod:\n    orrs r12, r1, r3\n    bne __aeabi_ul1\n    push {r4, lr}\n    mov r1, r2\n    bl __aeabi_uidivmod\n    mov r2, r1\n    mov r1, #0\n    mov r3, #0\n    pop {r4, pc}\n"
     "__aeabi_ul1:\n    push {r4, r5, r6, r7, r8, r9, r10, lr}\n    mov r4, #0\n    mov r5, #0\n    mov r6, #64\n    cmp r1, #0\n    moveq r1, r0\n    moveq r0, #0\n    moveq r6, #32\n"
     "__aeabi_ul2:\n    adds r0, r0, r0\n    adcs r1, r1, r1\n    adcs r4, r4, r4\n    adcs r5, r5, r5\n    mov r7, #0\n    adc r7, r7, #0\n"
     "    subs r8, r4, r2\n    sbcs r9, r5, r3\n    sbcs r7, r7, #0\n    movhs r4, r8\n    movhs r5, r9\n    orrhs r0, r0, #1\n    subs r6, r6, #1\n    bne __aeabi_ul2\n"
     "    mov r2, r4\n    mov r3, r5\n    pop {r4, r5, r6, r7, r8, r9, r10, pc}\n"},
    {{"__aeabi_uidiv", "__aeabi_uidivmod", 0, 0}, 0,
     "__aeabi_uidiv:\n__aeabi_uidivmod:\n    cmp r1, #0\n    moveq r0, #0\n    bxeq lr\n    clz r3, r0\n    clz r12, r1\n    subs r3, r12, r3\n    movlt r1, r0\n    movlt r0, #0\n    bxlt lr\n"
     "    mov r2, r1, lsl r3\n    mov r12, #0\n__aeabi_ui1:\n    cmp r0, r2\n    subhs r0, r0, r2\n    adc r12, r12, r12\n    mov r2, r2, lsr #1\n    subs r3, r3, #1\n    bge __aeabi_ui1\n"
     "    mov r1, r0\n    mov r0, r12\n    bx lr\n"},
    {{0, 0, 0, 0}, 0, 0}};
/* Adds the helpers the code calls (and the ones those call). */
static void helpers32(struct Cc* c) {
    if (c->arm && c->object) return;   /* libgcc */
    const struct Helper* h = c->arm ? helpers_arm : helpers_x86;
    const char* needed[8]; int nneeded = 0, first = 1;
    for (; h->text; h++) {
        int want = 0;
        for (int i = 0; i < 4 && h->names[i]; i++) {
            if (mentions(&c->text, h->names[i])) want = 1;
            for (int k = 0; k < nneeded; k++) if (sdc_streq(needed[k], h->names[i])) want = 1;
        }
        if (!want) continue;
        if (c->object && first) sdc_buf_str(&c->text, "\nsection .text\n");
        first = 0;
        sdc_buf_str(&c->text, h->text);
        if (h->needs && nneeded < 8) needed[nneeded++] = h->needs;
    }
}
