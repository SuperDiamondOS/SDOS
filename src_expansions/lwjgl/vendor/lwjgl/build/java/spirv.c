/* SPIR-V to GLSL, see spirv.h.
   Every result of an instruction is a variable of its function, assigned where the instruction
   stands; pointers are not variables but text that says where they point. What lies in a buffer
   is read from an array of vec4 at the byte that SPIR-V gives, so any layout works. */
#include "spirv.h"
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_VOID = 19, T_BOOL, T_INT, T_FLOAT, T_VEC, T_MAT, T_IMAGE, T_SAMPLER, T_SAMPLED, T_ARRAY, T_RUNTIME, T_STRUCT, T_POINTER = 32, T_FUNCTION };
enum { SC_CONST, SC_IN, SC_UNIFORM, SC_OUT, SC_PRIVATE = 6, SC_FUNCTION, SC_PUSH = 9, SC_STORAGE = 12 };
typedef struct { int off, stride, builtin, row; } Member;
typedef struct {
    int op; const uint32_t* w; int n;                                  /* the instruction that makes it: all its words */
    uint32_t type; char *name, *text;                                  /* text: a constant, or where a pointer points */
    int set, binding, location, component, builtin, flat, stride, block, spec;    /* decorations; -1: none */
    Member* member;
    /* pointers: what they point into. 0: a variable of the text; 1: a buffer: text is the byte, block its number + 1; 2: the parts of the variable are variables of their own; 3: an image or sampler */
    int place, from; uint32_t to; int split; int row; uint32_t image, sampler; int imagei, sampleri;
} Id;
typedef struct { char* s; size_t n, room; } Str;
typedef struct { const uint32_t* w; size_t count; Id* id; uint32_t ids; int fragment; Str head, body, *out; SpirvText* give; jmp_buf bad;
    const uint32_t* fn; uint32_t entry, result; uint32_t stop[64], brk[64], cont[64]; int depth, deep, phis; } Spv;
#define EACH(p, from, to_) for (const uint32_t* p = (from); p < (to_) && *p >> 16; p += *p >> 16)

static void bad(Spv* v, const char* f, ...) { va_list a; va_start(a, f); vsnprintf(v->give->error, sizeof(v->give->error), f, a); va_end(a); longjmp(v->bad, 1); }
static void more(Spv* v, Str* s, size_t n) { if (s->n + n + 1 <= s->room) return; size_t r = (s->n + n + 1) * 2 + 256; char* p = realloc(s->s, r); if (!p) bad(v, "out of memory"); s->s = p; s->room = r; }
static void add(Spv* v, Str* s, const char* f, ...) { va_list a; va_start(a, f); int n = vsnprintf(0, 0, f, a); va_end(a); more(v, s, (size_t)n); va_start(a, f); vsnprintf(s->s + s->n, (size_t)n + 1, f, a); va_end(a); s->n += (size_t)n; }
#define PUT(...) add(v, v->out, __VA_ARGS__)
/* Text that lives as long as the translation: kept in a chain behind a pointer. */
static struct Kept { struct Kept* next; char s[]; } *kept;
static char* fmt(Spv* v, const char* f, ...) { va_list a; va_start(a, f); int n = vsnprintf(0, 0, f, a); va_end(a); struct Kept* k = malloc(sizeof(*k) + (size_t)n + 1); if (!k) bad(v, "out of memory"); k->next = kept; kept = k; va_start(a, f); vsnprintf(k->s, (size_t)n + 1, f, a); va_end(a); return k->s; }
static Id* id_(Spv* v, uint32_t i) { if (i >= v->ids) bad(v, "a number too large"); return &v->id[i]; }

/* ---- types ---------------------------------------------------------------------- */
static uint32_t inner(Spv* v, uint32_t t) { const Id* i = id_(v, t); return i->op == T_POINTER ? i->w[3] : i->w[2]; }
static int kind(Spv* v, uint32_t t) { const Id* i = id_(v, t); while (i->op == T_VEC || i->op == T_MAT) i = id_(v, i->w[2]); return i->op == T_FLOAT ? 'f' : i->op == T_BOOL ? 'b' : i->op == T_INT ? i->w[3] ? 'i' : 'u' : 0; }
static int parts(Spv* v, uint32_t t) { const Id* i = id_(v, t); return i->op == T_VEC ? (int)i->w[3] : 1; }
static uint32_t number(Spv* v, uint32_t c) { const Id* i = id_(v, c); if (i->op == 46) return 0; if (i->op != 43 && i->op != 50) bad(v, "an array without a constant size"); return (uint32_t)strtoul(i->text[0] == '(' ? i->text + 1 : i->text, 0, 10); }
static const char* vec(int k, int n) {
    static const char* t[4][4] = {{"float", "vec2", "vec3", "vec4"}, {"int", "ivec2", "ivec3", "ivec4"}, {"uint", "uvec2", "uvec3", "uvec4"}, {"bool", "bvec2", "bvec3", "bvec4"}}; return t[k == 'f' ? 0 : k == 'i' ? 1 : k == 'u' ? 2 : 3][n - 1];
}
static const char* type_(Spv* v, uint32_t t) {
    const Id* i = id_(v, t); switch (i->op) {
    case T_VOID: return "void"; case T_BOOL: case T_INT: case T_FLOAT: if (i->op != T_BOOL && i->w[2] != 32) bad(v, "numbers of %u bits", i->w[2]); return vec(kind(v, t), 1); case T_VEC: return vec(kind(v, t), (int)i->w[3]);
    case T_MAT: { int c = (int)i->w[3], r = parts(v, i->w[2]); return c == r ? fmt(v, "mat%d", c) : fmt(v, "mat%dx%d", c, r); }
    case T_ARRAY: return type_(v, i->w[2]); case T_STRUCT: return fmt(v, "S%u", t);
    case T_SAMPLED: return type_(v, i->w[2]);
    case T_IMAGE: { int k = kind(v, i->w[2]); const char* p = k == 'i' ? "i" : k == 'u' ? "u" : ""; if (i->w[5] || i->w[6]) bad(v, "array or multisampled textures"); switch (i->w[3]) { case 0: return fmt(v, "%ssampler1D%s", p, i->w[4] == 1 ? "Shadow" : ""); case 1: return fmt(v, "%ssampler2D%s", p, i->w[4] == 1 ? "Shadow" : ""); case 2: return fmt(v, "%ssampler3D", p); case 3: return fmt(v, "%ssamplerCube", p); case 5: return fmt(v, "%ssamplerBuffer", p); case 6: return fmt(v, "%ssampler2D", p); } bad(v, "a kind of texture"); return ""; }
    default: bad(v, "type %d", i->op); } return "";
}
/* [n] behind a name, for arrays. */
static const char* dims(Spv* v, uint32_t t) { const Id* i = id_(v, t); if (i->op != T_ARRAY) return ""; if (id_(v, i->w[2])->op == T_ARRAY) bad(v, "arrays of arrays"); return fmt(v, "[%u]", number(v, i->w[3])); }
static int size_of_type(Spv* v, uint32_t t) {                            /* in a buffer, where SPIR-V says it */
    const Id* i = id_(v, t); switch (i->op) { case T_INT: case T_FLOAT: case T_BOOL: return 4; case T_VEC: return 4 * (int)i->w[3]; case T_ARRAY: return i->stride * (int)number(v, i->w[3]);
    case T_STRUCT: { int big = 0; for (int k = 0; k < i->n - 2; k++) { const Id* m = id_(v, i->w[2 + k]); int n = m->op == T_RUNTIME ? 65536 : m->op == T_MAT ? i->member[k].stride * (i->member[k].row ? parts(v, m->w[2]) : (int)m->w[3]) : size_of_type(v, i->w[2 + k]); if (i->member[k].off + n > big) big = i->member[k].off + n; } return big; }
    case T_MAT: return 16 * (int)i->w[3]; case T_RUNTIME: return 65536; } bad(v, "type %d in a buffer", i->op); return 0;
}

/* ---- values ------------------------------------------------------------------------- */
static char* literal(Spv* v, uint32_t t, uint32_t x) {
    const Id* i = id_(v, t); if (i->op == T_INT) return i->w[3] ? (int32_t)x < 0 ? fmt(v, x == 0x80000000u ? "(-2147483647 - 1)" : "(%d)", (int32_t)x) : fmt(v, "%d", (int32_t)x) : fmt(v, "%uu", x);
    float f; memcpy(&f, &x, 4); if (!isfinite(f)) return fmt(v, "uintBitsToFloat(%uu)", x); char* s = fmt(v, "%.9g", f); s = strpbrk(s, ".e") ? s : fmt(v, "%s.0", s); return f < 0 || (x >> 31) ? fmt(v, "(%s)", s) : s;
}
static const char* zero(Spv* v, uint32_t t) {
    const Id* i = id_(v, t); switch (i->op) { case T_BOOL: return "false"; case T_INT: return i->w[3] ? "0" : "0u"; case T_FLOAT: return "0.0"; case T_VEC: case T_MAT: return fmt(v, "%s(%s)", type_(v, t), zero(v, i->op == T_MAT ? inner(v, i->w[2]) : i->w[2]));
    case T_ARRAY: { const char* z = zero(v, i->w[2]); char* s = fmt(v, "%s%s(%s", type_(v, t), dims(v, t), z); for (uint32_t k = 1; k < number(v, i->w[3]); k++) s = fmt(v, "%s, %s", s, z); return fmt(v, "%s)", s); }
    case T_STRUCT: { char* s = fmt(v, "S%u(", t); for (int k = 0; k < i->n - 2; k++) s = fmt(v, "%s%s%s", s, k ? ", " : "", zero(v, i->w[2 + k])); return fmt(v, "%s)", s); } } bad(v, "no value for type %d", i->op); return "";
}
static const char* made(Spv* v, uint32_t t, const uint32_t* from, int n);
static const char* val(Spv* v, uint32_t i) { Id* a = id_(v, i); if (a->text && !a->place && !a->to) return a->text; if (a->op == 1 || a->op == 46) return a->text = (char*)zero(v, a->type); if (a->to || a->op == 0) bad(v, "%%%u is no value", i); return fmt(v, "_%u", i); }
static uint32_t type_of(Spv* v, uint32_t i) { return id_(v, i)->type; }
/* The value as whole number with or without sign. */
static const char* as(Spv* v, uint32_t i, int k) { uint32_t t = type_of(v, i); return kind(v, t) == k ? val(v, i) : fmt(v, "%s(%s)", vec(k, parts(v, t)), val(v, i)); }
static const char* made(Spv* v, uint32_t t, const uint32_t* from, int n) { const Id* i = id_(v, t); char* s = fmt(v, "%s%s(", type_(v, t), i->op == T_ARRAY ? dims(v, t) : ""); for (int k = 0; k < n; k++) s = fmt(v, "%s%s%s", s, k ? ", " : "", val(v, from[k])); return fmt(v, "%s)", s); }

/* ---- pointers ------------------------------------------------------------------------- */
/* One number of a buffer, by the text of its byte. */
static const char* word(Spv* v, int block, const char* at, int plus, int k) {
    const char* name = v->give->thing[block - 1].name; char* end; long fixed = strtol(at, &end, 10); const char* s;
    if (!*end) { long b = fixed + plus; s = fmt(v, "%s_d[%ld].%c", name, b / 16, "xyzw"[b / 4 % 4]); } else s = fmt(v, "%s_d[(%s + %d) / 16][(%s + %d) / 4 - (%s + %d) / 16 * 4]", name, at, plus, at, plus, at, plus);
    return k == 'f' ? s : k == 'i' ? fmt(v, "floatBitsToInt(%s)", s) : k == 'u' ? fmt(v, "floatBitsToUint(%s)", s) : fmt(v, "(floatBitsToInt(%s) != 0)", s);
}
static const char* offset(Spv* v, const char* at, int plus) { char* end; long fixed = strtol(at, &end, 10); return !*end ? fmt(v, "%ld", fixed + plus) : plus ? fmt(v, "(%s + %d)", at, plus) : at; }
static const char* from_buffer(Spv* v, int block, const char* at, uint32_t t, int stride, int row) {
    const Id* i = id_(v, t); char* s;
    switch (i->op) {
    case T_BOOL: case T_INT: case T_FLOAT: return word(v, block, at, 0, kind(v, t));
    case T_VEC: { int n = (int)i->w[3], k = kind(v, t), step = row ? stride : 4; char* end; long b = strtol(at, &end, 10);
        if (!row && !*end && b % 16 + n * 4 <= 16) { const char* q = fmt(v, "%s_d[%ld].%.*s", v->give->thing[block - 1].name, b / 16, n, "xyzw" + b % 16 / 4); return k == 'f' ? q : k == 'b' ? fmt(v, "notEqual(floatBitsToInt(%s), %s(0))", q, vec('i', n)) : fmt(v, "%s(%s)", k == 'i' ? "floatBitsToInt" : "floatBitsToUint", q); }
        s = fmt(v, "%s(", type_(v, t)); for (int j = 0; j < n; j++) s = fmt(v, "%s%s%s", s, j ? ", " : "", word(v, block, at, j * step, k)); return fmt(v, "%s)", s); }
    case T_MAT: { int c = (int)i->w[3]; if (!stride) stride = 16; s = fmt(v, "%s(", type_(v, t)); for (int j = 0; j < c; j++) s = fmt(v, "%s%s%s", s, j ? ", " : "", from_buffer(v, block, offset(v, at, row ? j * 4 : j * stride), i->w[2], stride, row)); return fmt(v, "%s)", s); }
    case T_ARRAY: { int n = (int)number(v, i->w[3]); s = fmt(v, "%s%s(", type_(v, t), dims(v, t)); for (int j = 0; j < n; j++) s = fmt(v, "%s%s%s", s, j ? ", " : "", from_buffer(v, block, offset(v, at, j * i->stride), i->w[2], stride, row)); return fmt(v, "%s)", s); }
    case T_STRUCT: s = fmt(v, "S%u(", t); for (int j = 0; j < i->n - 2; j++) s = fmt(v, "%s%s%s", s, j ? ", " : "", from_buffer(v, block, offset(v, at, i->member[j].off), i->w[2 + j], i->member[j].stride, i->member[j].row)); return fmt(v, "%s)", s); }
    bad(v, "type %d in a buffer", i->op); return "";
}
static int constant(Spv* v, uint32_t i, int* x) { const Id* a = id_(v, i); if (a->op == 46) { *x = 0; return 1; } if (a->op != 43 && a->op != 50) return 0; *x = atoi(a->text[0] == '(' ? a->text + 1 : a->text); return 1; }
static const char* builtin_name(Spv* v, int b) {
    switch (b) { case 0: return "gl_Position"; case 1: return "gl_PointSize"; case 15: return "gl_FragCoord"; case 16: return "gl_PointCoord"; case 17: return "gl_FrontFacing"; case 22: return "gl_FragDepth"; case 5: case 42: return "gl_VertexID"; case 6: case 43: return "gl_InstanceID"; case 3: return "gl_ClipDistance"; case 4: return "gl_CullDistance";
    case 4424: case 4425: case 4426: { static const char* n[3] = {"vk_base_vertex", "vk_base_instance", "vk_draw"}; const char* s = n[b - 4424]; if (!strstr(v->head.s, s)) add(v, &v->head, "uniform int %s;\n", s); return s; } }
    bad(v, "the builtin variable %d", b); return "";
}
static void chain(Spv* v, const uint32_t* w, int n) {
    Id *d = id_(v, w[2]), *b = id_(v, w[3]); d->place = b->place; d->text = b->text; d->from = b->from; d->to = b->to; d->split = b->split; d->row = b->row; d->stride = b->stride; d->image = b->image; d->sampler = b->sampler; d->imagei = b->imagei; d->sampleri = b->sampleri; if (!b->to) bad(v, "%%%u is no pointer", w[3]);
    for (int k = 4; k < n; k++) {
        const Id* t = id_(v, d->to); int x = 0, fixed = constant(v, w[k], &x); const char* i = fixed ? fmt(v, "%d", x) : as(v, w[k], 'i');
        if (d->place == 3) { if (!fixed) bad(v, "an array of textures with a number that is not constant"); d->imagei = x; d->to = t->w[2]; continue; }
        if (t->op == T_STRUCT) {
            const Member* m = &t->member[x]; uint32_t to = t->w[2 + x];
            if (d->place == 1) { d->text = (char*)offset(v, d->text, m->off); d->stride = m->stride; d->row = m->row; }
            else if (d->place == 2) { d->text = m->builtin >= 0 ? (char*)builtin_name(v, m->builtin) : fmt(v, "l%d_0", m->off); d->place = 0; }
            else d->text = fmt(v, "%s.m%d", d->text, x);
            d->to = to; continue;
        }
        uint32_t to = t->w[2];
        if (d->place == 1) {
            int step = t->op == T_ARRAY || t->op == T_RUNTIME ? t->stride : t->op == T_MAT ? d->row ? 4 : d->stride ? d->stride : 16 : d->row ? d->stride : 4;
            d->text = fixed ? (char*)offset(v, d->text, x * step) : !strcmp(d->text, "0") ? fmt(v, "(%s * %d)", i, step) : fmt(v, "(%s + %s * %d)", d->text, i, step);
        } else d->text = fmt(v, "%s[%s]", d->text, i);
        d->to = to;
    }
}
/* The sampler of the text for an image and a sampler; made when it is first used. */
static const char* sampler_of(Spv* v, const Id* a) {
    if (id_(v, a->image)->op == 55) return id_(v, a->image)->text; const Id *i = id_(v, a->image), *s = id_(v, a->sampler ? a->sampler : a->image); uint32_t t = inner(v, i->type); while (id_(v, t)->op == T_ARRAY) t = inner(v, t);
    SpirvThing x = {1, i->set, i->binding, a->imagei, s->set, s->binding, a->sampler ? a->sampleri : a->imagei, 0, 0, 0, ""}; snprintf(x.name, sizeof(x.name), "t%d_%d_%d_%d_%d_%d", x.set, x.binding, x.index, x.set2, x.binding2, x.index2);
    for (int k = 0; k < v->give->things; k++) if (!strcmp(v->give->thing[k].name, x.name)) return v->give->thing[k].name;
    SpirvThing* p = realloc(v->give->thing, (size_t)(v->give->things + 1) * sizeof(*p)); if (!p) bad(v, "out of memory"); v->give->thing = p; p[v->give->things++] = x; char* name = fmt(v, "%s", x.name); add(v, &v->head, "uniform %s %s;\n", type_(v, t), name); return name;
}

/* What goes from the vertex to the fragment shader has its place as name, the same in both. */
static int between(const Spv* v, int sc) { return (sc == SC_OUT) == !v->fragment; }
/* ---- variables and constants outside functions -------------------------------------------- */
static void variable(Spv* v, uint32_t i) {
    Id* a = id_(v, i); int sc = (int)a->w[3]; uint32_t t = inner(v, a->type); const Id* q = id_(v, t); a->to = t;
    if (sc == SC_CONST) { a->place = 3; a->text = fmt(v, "texture %u", i); uint32_t e = t; while (id_(v, e)->op == T_ARRAY) e = inner(v, e); if (id_(v, e)->op == T_SAMPLER) a->sampler = i; else a->image = i; return; }
    if (sc == SC_UNIFORM || sc == SC_STORAGE || sc == SC_PUSH) {
        while (q->op == T_ARRAY) { if (number(v, q->w[3]) != 1) bad(v, "arrays of buffers"); bad(v, "arrays of buffers"); }
        SpirvThing* p = realloc(v->give->thing, (size_t)(v->give->things + 1) * sizeof(*p)); if (!p) bad(v, "out of memory"); v->give->thing = p; p += v->give->things++; memset(p, 0, sizeof(*p)); p->set = a->set; p->binding = a->binding; p->push = sc == SC_PUSH; p->storage = sc == SC_STORAGE || q->block == 2; p->size = (size_of_type(v, t) + 15) / 16 * 16; if (p->size > 65536) p->size = 65536; if (p->push) strcpy(p->name, "push"); else { snprintf(p->name, sizeof(p->name), "b%d_%d", a->set, a->binding); for (int k = 0; k < v->give->things - 1; k++) if (!strcmp(v->give->thing[k].name, p->name)) snprintf(p->name, sizeof(p->name), "b%d_%d_%u", a->set, a->binding, i); }
        add(v, &v->head, "layout(std140) uniform %s { vec4 %s_d[%d]; };\n", p->name, p->name, p->size / 16); a->place = 1; a->text = "0"; a->from = v->give->things; return;
    }
    if (sc == SC_IN || sc == SC_OUT) {
        const char *way = sc == SC_IN ? "in" : "out"; if (a->builtin >= 0) { a->text = (char*)builtin_name(v, a->builtin); return; }
        if (q->op == T_STRUCT) { a->place = 2; a->text = fmt(v, "v%u", i); int at = a->location; for (int k = 0; k < q->n - 2; k++) if (q->member[k].builtin < 0) { int own = q->member[k].stride < 0 ? -1 - q->member[k].stride : at < 0 ? k : at; q->member[k].off = own; add(v, &v->head, "layout(location = %d) %s%s %s l%d_0%s;\n", own, q->member[k].row > 1 || a->flat ? "flat " : "", way, type_(v, q->w[2 + k]), own, dims(v, q->w[2 + k])); const Id* m = id_(v, q->w[2 + k]); at = own + (m->op == T_MAT ? (int)m->w[3] : m->op == T_ARRAY ? (int)number(v, m->w[3]) : 1); } return; }
        a->text = between(v, sc) ? fmt(v, "l%d_%d", a->location, a->component) : fmt(v, "%s%d_%u", way, a->location, i); add(v, &v->head, "layout(location = %d) %s%s %s %s%s;\n", a->location < 0 ? 0 : a->location, a->flat ? "flat " : "", way, type_(v, t), a->text, dims(v, t)); return;
    }
    a->text = fmt(v, "p%u", i); if (sc == SC_PRIVATE) add(v, &v->head, "%s %s%s;\n", type_(v, t), a->text, dims(v, t)); else if (sc != SC_FUNCTION) bad(v, "variables of class %d", sc);
}
static const char* operation(Spv* v, int op, uint32_t t, const uint32_t* a, int n);
static void constants(Spv* v, const uint32_t* w, int op, const SpirvSpec* spec, int specs) {
    Id* d = id_(v, w[2]); uint32_t t = w[1], x = (int)(*w >> 16) > 3 ? w[3] : 0; int sp = -1; if (d->spec >= 0) for (int k = 0; k < specs; k++) if (spec[k].id == (uint32_t)d->spec) sp = k;
    switch (op) { case 41: case 48: case 42: case 49: { int yes = op == 41 || op == 48; if (sp >= 0) yes = spec[sp].value != 0; d->text = yes ? "true" : "false"; return; }
    case 43: case 50: if (id_(v, t)->w[2] != 32) bad(v, "numbers of %u bits", id_(v, t)->w[2]); d->text = literal(v, t, sp >= 0 ? spec[sp].value : x); return;
    case 44: case 51: d->text = (char*)made(v, t, w + 3, (int)(*w >> 16) - 3); return; case 46: case 1: return;
    case 52: d->text = fmt(v, "(%s)", operation(v, (int)w[3], t, w + 4, (int)(*w >> 16) - 4)); }
}

/* ---- instructions ------------------------------------------------------------------------------ */
static const char* call(Spv* v, const char* f, const uint32_t* a, int n) { char* s = fmt(v, "%s(", f); for (int k = 0; k < n; k++) s = fmt(v, "%s%s%s", s, k ? ", " : "", val(v, a[k])); return fmt(v, "%s)", s); }
static const char* call_as(Spv* v, const char* f, const uint32_t* a, int n, int k_) { char* s = fmt(v, "%s(", f); for (int k = 0; k < n; k++) s = fmt(v, "%s%s%s", s, k ? ", " : "", as(v, a[k], k_)); return fmt(v, "%s)", s); }
static const char* extended(Spv* v, uint32_t t, int f, const uint32_t* a, int n) {
    static const char* names[82] = {[4] = "abs", [6] = "sign", [8] = "floor", [9] = "ceil", [10] = "fract", [11] = "radians", [12] = "degrees", [13] = "sin", [14] = "cos", [15] = "tan", [16] = "asin", [17] = "acos", [18] = "atan", [19] = "sinh", [20] = "cosh", [21] = "tanh", [25] = "atan", [26] = "pow", [27] = "exp", [28] = "log", [29] = "exp2", [30] = "log2", [31] = "sqrt", [32] = "inversesqrt", [33] = "determinant", [34] = "inverse",
        [37] = "min", [40] = "max", [43] = "clamp", [46] = "mix", [48] = "step", [49] = "smoothstep", [66] = "length", [67] = "distance", [68] = "cross", [69] = "normalize", [70] = "faceforward", [71] = "reflect", [72] = "refract", [79] = "min", [80] = "max", [81] = "clamp"};
    if (f < 82 && names[f]) return call(v, names[f], a, n);
    const char* w = type_(v, t); switch (f) {
    case 1: return fmt(v, "floor(%s + %s(0.5))", val(v, a[0]), w); case 2: return fmt(v, "roundEven(%s)", val(v, a[0])); case 3: return fmt(v, "trunc(%s)", val(v, a[0]));
    case 5: return fmt(v, "%s(%s)", w, call_as(v, "abs", a, n, 'i')); case 7: return fmt(v, "%s(%s)", w, call_as(v, "sign", a, n, 'i')); case 38: case 41: case 44: return fmt(v, "%s(%s)", w, call_as(v, f == 38 ? "min" : f == 41 ? "max" : "clamp", a, n, 'u')); case 39: case 42: case 45: return fmt(v, "%s(%s)", w, call_as(v, f == 39 ? "min" : f == 42 ? "max" : "clamp", a, n, 'i'));
    case 50: return fmt(v, "(%s * %s + %s)", val(v, a[0]), val(v, a[1]), val(v, a[2])); }
    bad(v, "the function %d of GLSL.std.450", f); return "";
}
static const char* infix(Spv* v, uint32_t t, const uint32_t* a, const char* op, int k) {                 /* k: a and b as these numbers; the result as t is */
    const char *x = k ? as(v, a[0], k) : val(v, a[0]), *y = k ? as(v, a[1], k) : val(v, a[1]); int r = kind(v, t); return k && r != k ? fmt(v, "%s(%s %s %s)", type_(v, t), x, op, y) : fmt(v, "(%s %s %s)", x, op, y);
}
static const char* compare(Spv* v, const uint32_t* a, const char* op, const char* f, int k) { const char *x = k ? as(v, a[0], k) : val(v, a[0]), *y = k ? as(v, a[1], k) : val(v, a[1]); return parts(v, type_of(v, a[0])) == 1 ? fmt(v, "(%s %s %s)", x, op, y) : fmt(v, "%s(%s, %s)", f, x, y); }
static const char* logic(Spv* v, uint32_t t, const uint32_t* a, const char* op) { int n = parts(v, t); if (n == 1) return fmt(v, "(%s %s %s)", val(v, a[0]), op, val(v, a[1])); char* s = fmt(v, "bvec%d(", n); for (int k = 0; k < n; k++) s = fmt(v, "%s%s%s.%c %s %s.%c", s, k ? ", " : "", val(v, a[0]), "xyzw"[k], op, val(v, a[1]), "xyzw"[k]); return fmt(v, "%s)", s); }
static const char* picked(Spv* v, const char* x, uint32_t t, const uint32_t* i, int n) { for (int k = 0; k < n; k++) { const Id* q = id_(v, t); if (q->op == T_STRUCT) { x = fmt(v, "%s.m%u", x, i[k]); t = q->w[2 + i[k]]; } else if (q->op == T_VEC) { x = fmt(v, "%s.%c", x, "xyzw"[i[k] & 3]); t = q->w[2]; } else { x = fmt(v, "%s[%u]", x, i[k]); t = q->w[2]; } } return x; }
static const char* operation(Spv* v, int op, uint32_t t, const uint32_t* a, int n) {
    int k = t ? kind(v, t) : 0; const char* w = t ? type_(v, t) : "";
    switch (op) {
    case 109: case 110: case 111: case 112: case 113: case 114: case 83: return op == 111 ? fmt(v, "%s(%s)", w, as(v, a[0], 'i')) : op == 112 ? fmt(v, "%s(%s)", w, as(v, a[0], 'u')) : op == 110 ? fmt(v, "%s(%s)", w, val(v, a[0])) : fmt(v, "%s(%s)", w, val(v, a[0]));
    case 124: { int from = kind(v, type_of(v, a[0])); if (from == k) return val(v, a[0]); return from == 'f' ? fmt(v, "%s(%s)", k == 'i' ? "floatBitsToInt" : "floatBitsToUint", val(v, a[0])) : k == 'f' ? fmt(v, "%s(%s)", from == 'i' ? "intBitsToFloat" : "uintBitsToFloat", val(v, a[0])) : fmt(v, "%s(%s)", w, val(v, a[0])); }
    case 126: return fmt(v, "%s(-%s)", w, as(v, a[0], 'i')); case 127: return fmt(v, "(-%s)", val(v, a[0]));
    case 128: return infix(v, t, a, "+", k); case 129: case 131: case 133: case 136: return infix(v, t, a, op == 129 ? "+" : op == 131 ? "-" : op == 133 ? "*" : "/", 0); case 130: return infix(v, t, a, "-", k); case 132: return infix(v, t, a, "*", k);
    case 134: return infix(v, t, a, "/", 'u'); case 135: return infix(v, t, a, "/", 'i'); case 137: return infix(v, t, a, "%", 'u'); case 138: case 139: return infix(v, t, a, "%", 'i');
    case 140: return fmt(v, "(%s - %s * trunc(%s / %s))", val(v, a[0]), val(v, a[1]), val(v, a[0]), val(v, a[1])); case 141: return fmt(v, "mod(%s, %s)", val(v, a[0]), val(v, a[1]));
    case 142: case 143: case 144: case 145: case 146: return infix(v, t, a, "*", 0); case 147: return call(v, "outerProduct", a, 2); case 148: return call(v, "dot", a, 2); case 84: return call(v, "transpose", a, 1);
    case 154: return parts(v, type_of(v, a[0])) == 1 ? val(v, a[0]) : call(v, "any", a, 1); case 155: return parts(v, type_of(v, a[0])) == 1 ? val(v, a[0]) : call(v, "all", a, 1); case 156: { const char* x = val(v, a[0]); int m = parts(v, t); return m == 1 ? fmt(v, "(%s != %s)", x, x) : fmt(v, "notEqual(%s, %s)", x, x); }
    case 157: return parts(v, t) == 1 ? fmt(v, "(abs(%s) > 3.40282347e38)", val(v, a[0])) : fmt(v, "greaterThan(abs(%s), %s(3.40282347e38))", val(v, a[0]), vec('f', parts(v, t)));
    case 164: return compare(v, a, "==", "equal", 0); case 165: return compare(v, a, "!=", "notEqual", 0); case 166: return logic(v, t, a, "||"); case 167: return logic(v, t, a, "&&"); case 168: return parts(v, t) == 1 ? fmt(v, "(!%s)", val(v, a[0])) : call(v, "not", a, 1);
    case 169: { int m = parts(v, t), c = parts(v, type_of(v, a[0])); if (c == 1) return fmt(v, "(%s ? %s : %s)", val(v, a[0]), val(v, a[1]), val(v, a[2])); char* s = fmt(v, "%s(", w); for (int j = 0; j < m; j++) s = fmt(v, "%s%s(%s.%c ? %s.%c : %s.%c)", s, j ? ", " : "", val(v, a[0]), "xyzw"[j], val(v, a[1]), "xyzw"[j], val(v, a[2]), "xyzw"[j]); return fmt(v, "%s)", s); }
    case 170: return compare(v, a, "==", "equal", kind(v, type_of(v, a[0]))); case 171: return compare(v, a, "!=", "notEqual", kind(v, type_of(v, a[0])));
    case 172: return compare(v, a, ">", "greaterThan", 'u'); case 173: return compare(v, a, ">", "greaterThan", 'i'); case 174: return compare(v, a, ">=", "greaterThanEqual", 'u'); case 175: return compare(v, a, ">=", "greaterThanEqual", 'i');
    case 176: return compare(v, a, "<", "lessThan", 'u'); case 177: return compare(v, a, "<", "lessThan", 'i'); case 178: return compare(v, a, "<=", "lessThanEqual", 'u'); case 179: return compare(v, a, "<=", "lessThanEqual", 'i');
    case 180: case 181: return compare(v, a, "==", "equal", 0); case 182: case 183: return compare(v, a, "!=", "notEqual", 0); case 184: case 185: return compare(v, a, "<", "lessThan", 0); case 186: case 187: return compare(v, a, ">", "greaterThan", 0); case 188: case 189: return compare(v, a, "<=", "lessThanEqual", 0); case 190: case 191: return compare(v, a, ">=", "greaterThanEqual", 0);
    case 194: return infix(v, t, a, ">>", 'u'); case 195: return infix(v, t, a, ">>", 'i'); case 196: return infix(v, t, a, "<<", k); case 197: return infix(v, t, a, "|", k); case 198: return infix(v, t, a, "^", k); case 199: return infix(v, t, a, "&", k); case 200: return fmt(v, "(~%s)", val(v, a[0]));
    case 207: return call(v, "dFdx", a, 1); case 208: return call(v, "dFdy", a, 1); case 209: return call(v, "fwidth", a, 1); case 210: case 213: return call(v, "dFdx", a, 1); case 211: case 214: return call(v, "dFdy", a, 1); case 212: case 215: return call(v, "fwidth", a, 1);
    case 80: return made(v, t, a, n);
    case 81: return picked(v, val(v, a[0]), type_of(v, a[0]), a + 1, n - 1);
    case 77: return fmt(v, "%s[%s]", val(v, a[0]), as(v, a[1], 'i'));
    case 79: { int one = parts(v, type_of(v, a[0])); char* s = fmt(v, "%s(", w); for (int j = 2; j < n; j++) { uint32_t c = a[j] == ~0u ? 0 : a[j]; const char* x = val(v, a[(int)c < one ? 0 : 1]); s = fmt(v, "%s%s%s.%c", s, j > 2 ? ", " : "", x, "xyzw"[((int)c < one ? c : c - (uint32_t)one) & 3]); } return fmt(v, "%s)", s); }
    }
    bad(v, "instruction %d", op); return "";
}
static const char* texture_(Spv* v, int op, const uint32_t* w, int n) {
    const Id* s = id_(v, w[3]); const char* name = sampler_of(v, s); uint32_t it = inner(v, id_(v, s->image)->type); while (id_(v, it)->op == T_ARRAY || id_(v, it)->op == T_SAMPLED) it = inner(v, it); int dim = (int)id_(v, it)->w[3], dims_ = dim == 0 || dim == 5 ? 1 : dim == 1 ? 2 : 3;
    int dref = op == 89 || op == 90 || op == 93 || op == 94, proj = op >= 91 && op <= 94, i = dref ? 6 : 5; uint32_t mask = n > i ? w[i++] : 0; const char *bias = 0, *lod = 0, *dx = 0, *dy = 0; if (mask & 1) bias = val(v, w[i++]); if (mask & 2) lod = val(v, w[i++]); if (mask & 4) { dx = val(v, w[i++]); dy = val(v, w[i++]); } const char* off = 0; if (mask & 8) off = val(v, w[i++]); if (mask & 0x10) off = val(v, w[i++]);
    const char* at = val(v, w[4]); int have = parts(v, type_of(v, w[4]));
    if (op == 95) { const char* c = as(v, w[4], 'i'); return dim == 5 ? fmt(v, "texelFetch(%s, %s)", name, c) : fmt(v, "texelFetch(%s, %s%s%s, %s)", name, c, off ? " + " : "", off ? off : "", lod ? lod : "0"); }
    char* c; if (proj) { c = fmt(v, "(%s.%.*s / %s.%c)", at, dims_, "xyz", at, "xyzw"[have - 1]); } else c = have > dims_ ? fmt(v, "%s.%.*s", at, dims_, "xyz") : (char*)at;
    if (off) c = fmt(v, "(%s + %s(%s) / %s(textureSize(%s, 0)))", c, vec('f', dims_), off, vec('f', dims_), name);
    if (dref) c = fmt(v, "vec%d(%s, %s)", dims_ == 1 ? 3 : dims_ + 1, dims_ == 1 ? fmt(v, "%s, 0.0", c) : c, proj ? fmt(v, "%s / %s.%c", val(v, w[5]), at, "xyzw"[have - 1]) : val(v, w[5]));
    return dx ? fmt(v, "textureGrad(%s, %s, %s, %s)", name, c, dx, dy) : lod ? fmt(v, "textureLod(%s, %s, %s)", name, c, lod) : bias ? fmt(v, "texture(%s, %s, %s)", name, c, bias) : fmt(v, "texture(%s, %s)", name, c);
}
static void store(Spv* v, uint32_t to, const char* x) { const Id* p = id_(v, to); if (!p->to || p->place) bad(v, p->place == 1 ? "writing to a buffer" : "writing to a texture"); PUT("%s = %s;\n", p->text, x); }
static const char* load(Spv* v, uint32_t from) { const Id* p = id_(v, from); if (!p->to) bad(v, "%%%u is no pointer", from); if (p->place == 1) return from_buffer(v, p->from, p->text, p->to, p->stride, p->row); if (p->place == 2) { const Id* t = id_(v, p->to); char* s = fmt(v, "S%u(", p->to); for (int k = 0; k < t->n - 2; k++) s = fmt(v, "%s%sl%d_0", s, k ? ", " : "", t->member[k].off); return fmt(v, "%s)", s); }
    return p->text; }
/* Ends with a result: does the instruction say type and number of one? */
static int has_result(int op) { return !(op < 1 || (op > 1 && op < 12) || (op > 12 && op < 41) || (op > 70 && op < 77) || (op >= 330 && op <= 332) || op >= 5000 || op == 62 || op == 63 || op == 8 || op == 317 || op == 3 || op == 5 || op == 6 || op == 0 || (op >= 246 && op <= 255) || op == 56 || op == 4416 || op == 256 || op == 257); }

/* ---- blocks ------------------------------------------------------------------------------------ */
static const uint32_t* label(Spv* v, uint32_t i) { const Id* a = id_(v, i); if (a->op != 248) bad(v, "%%%u is no block", i); return a->w; }
static void block(Spv* v, uint32_t from, uint32_t before);
/* To another block: its phis get their values, then on, out of the loop, or to its next turn. */
static void go(Spv* v, uint32_t to, uint32_t from) {
    int any = 0; EACH(p, label(v, to) + (*label(v, to) >> 16), v->w + v->count) { int op = *p & 0xffff; if (op == 8 || op == 317) continue; if (op != 245) break; for (int k = 3; k + 1 < (int)(*p >> 16); k += 2) if (p[k + 1] == from) { PUT("_%u_ = %s;\n", p[2], val(v, p[k])); any = 1; } } (void)any;
    if (v->deep && to == v->stop[v->deep - 1]) return;
    for (int k = v->depth - 1; k >= 0; k--) { if (to == v->brk[k]) { if (k != v->depth - 1) bad(v, "a jump out of two loops"); PUT("break;\n"); return; } if (v->cont[k] && to == v->cont[k]) { if (k != v->depth - 1) bad(v, "a jump out of two loops"); PUT("continue;\n"); return; } if (v->cont[k]) break; }
    for (int k = v->deep - 2; k >= 0; k--) if (to == v->stop[k]) bad(v, "a jump out of two branches");
    block(v, to, from);
}
static void until(Spv* v, uint32_t stop) { if (v->deep == 64) bad(v, "blocks too deep"); v->stop[v->deep++] = stop; }
static void instruction(Spv* v, const uint32_t* p, int op, int n);
static void block(Spv* v, uint32_t from, uint32_t before) {
    (void)before; const uint32_t* start = label(v, from); uint32_t merge = 0, cont = 0, sel = 0; if (++v->phis > 20000) bad(v, "blocks without end");
    EACH(p, start + (*start >> 16), v->w + v->count) { int op = *p & 0xffff; if (op == 246) { merge = p[1]; cont = p[2]; } else if (op == 247) sel = p[1]; if (op >= 249 && op <= 255) break; }
    if (merge) {                                          /* a loop: what is done before its next turn stands at its beginning */
        if (v->depth == 64) bad(v, "loops too deep"); PUT("bool again%u = false;\nwhile (true) {\n", from); PUT("if (again%u) {\n", from); v->brk[v->depth] = merge; v->cont[v->depth++] = 0; until(v, from); if (cont != from) block(v, cont, 0); v->deep--; v->depth--; PUT("}\nagain%u = true;\n", from);
        v->brk[v->depth] = merge; v->cont[v->depth++] = cont; until(v, 0);
    }
    EACH(p, start + (*start >> 16), v->w + v->count) {
        int op = *p & 0xffff, n = (int)(*p >> 16);
        if (op == 246 || op == 247) continue; if (op == 245) { PUT("_%u = _%u_;\n", p[2], p[2]); continue; }
        if (op == 249) { go(v, p[1], from); break; }
        if (op == 250) { uint32_t end = sel; if (end) until(v, end); PUT("if (%s) {\n", val(v, p[1])); go(v, p[2], from); PUT("} else {\n"); go(v, p[3], from); PUT("}\n"); if (end) { v->deep--; int used_ = 0; EACH(q, v->fn, v->w + v->count) { int o = *q & 0xffff; if (o == 56) break; if (o == 249 && q[1] == end) used_ = 1; if (o == 250 && (q[2] == end || q[3] == end)) used_ = 1; if (o == 251) used_ = 1; } if (used_) block(v, end, 0); } break; }
        if (op == 251) {                                   /* switch: a loop that runs once */
            if (v->depth == 64) bad(v, "loops too deep"); PUT("while (true) {\n"); v->brk[v->depth] = sel; v->cont[v->depth++] = 0; until(v, 0); const char* x = as(v, p[1], 'i');
            for (int k = 3; k + 1 < n; k += 2) { int seen = 0; for (int j = 3; j < k; j += 2) seen |= p[j + 1] == p[k + 1]; if (seen) continue; char* c = fmt(v, "%s == %d", x, (int)p[k]); for (int j = k + 2; j + 1 < n; j += 2) if (p[j + 1] == p[k + 1]) c = fmt(v, "%s || %s == %d", c, x, (int)p[j]); PUT("if (%s) {\n", c); go(v, p[k + 1], from); PUT("}\n"); }
            go(v, p[2], from); PUT("break;\n}\n"); v->deep--; v->depth--; if (sel) block(v, sel, 0); break;
        }
        if (op == 252 || op == 4416) { PUT("discard;\n"); break; } if (op == 255) break;
        if (op == 253) { if (p + n < v->w + v->count && (p[n] & 0xffff) == 56 && !v->deep) break; PUT("return;\n"); break; }
        if (op == 254) { PUT("return %s;\n", val(v, p[1])); break; }
        instruction(v, p, op, n);
    }
    if (merge) { v->deep--; v->depth--; PUT("}\n"); block(v, merge, 0); }
}
static void instruction(Spv* v, const uint32_t* p, int op, int n) {
    if (op == 8 || op == 317 || op == 0 || op == 256 || op == 257) return; if (op == 62) { store(v, p[1], val(v, p[2])); return; } if (op == 63) { store(v, p[1], load(v, p[2])); return; }
    Id* d = has_result(op) ? id_(v, p[2]) : 0; const char* x;
    switch (op) {
    case 59: if (n > 4) PUT("%s = %s;\n", d->text, val(v, p[4])); return; case 65: case 66: case 67: chain(v, p, n); return;
    case 61: { const Id* q = id_(v, p[3]); if (q->place == 3) { d->to = q->to; d->place = 3; d->image = q->image; d->sampler = q->sampler; d->imagei = q->imagei; d->sampleri = q->imagei; return; } x = load(v, p[3]); break; }
    case 86: { const Id *a = id_(v, p[3]), *b = id_(v, p[4]); d->place = 3; d->to = p[1]; d->image = a->image; d->imagei = a->imagei; d->sampler = b->sampler; d->sampleri = b->sampleri; return; }
    case 100: { const Id* a = id_(v, p[3]); d->place = 3; d->to = p[1]; d->image = a->image; d->imagei = a->imagei; d->sampler = a->sampler; d->sampleri = a->sampleri; return; }
    case 87: case 88: case 89: case 90: case 91: case 92: case 93: case 94: case 95: x = texture_(v, op, p, n); break;
    case 98: { const Id* a = id_(v, p[3]); uint32_t it = a->image ? inner(v, type_of(v, a->image)) : 0; while (id_(v, it)->op == T_ARRAY) it = inner(v, it); if (id_(v, it)->op != T_IMAGE || id_(v, it)->w[3] != 6) bad(v, "reading a storage image"); x = fmt(v, "texelFetch(%s, ivec2(gl_FragCoord.xy) + %s, 0)", sampler_of(v, a), as(v, p[4], 'i')); break; }      /* subpassLoad(): the same pixel of another attachment */
    case 103: case 104: { const Id* a = id_(v, p[3]); x = op == 103 ? fmt(v, "textureSize(%s, %s)", sampler_of(v, a), as(v, p[4], 'i')) : fmt(v, "textureSize(%s)", sampler_of(v, a)); if (kind(v, p[1]) == 'u') x = fmt(v, "%s(%s)", type_(v, p[1]), x); break; }
    case 12: x = extended(v, p[1], (int)p[4], p + 5, n - 5); break;
    case 57: { char* s = fmt(v, "f%u(", p[3]); for (int k = 4; k < n; k++) { const Id* a = id_(v, p[k]); const char* y; if (a->place == 3) y = sampler_of(v, a); else if (a->to) { if (a->place) bad(v, "a pointer into a buffer as argument"); y = a->text; } else y = val(v, p[k]); s = fmt(v, "%s%s%s", s, k > 4 ? ", " : "", y); } x = fmt(v, "%s)", s); if (id_(v, p[1])->op == T_VOID) { PUT("%s;\n", x); return; } break; }
    case 82: { PUT("_%u = %s;\n", p[2], val(v, p[4])); PUT("%s = %s;\n", picked(v, fmt(v, "_%u", p[2]), p[1], p + 5, n - 5), val(v, p[3])); return; }
    case 78: PUT("_%u = %s;\n_%u[%s] = %s;\n", p[2], val(v, p[3]), p[2], as(v, p[5], 'i'), val(v, p[4])); return;
    case 1: x = zero(v, p[1]); break;
    case 400: x = val(v, p[3]); break;
    default: if (!d) bad(v, "instruction %d", op); x = operation(v, op, p[1], p + 3, n - 3);
    }
    PUT("_%u = %s;\n", p[2], x);
}
static void function(Spv* v, const uint32_t* f, const uint32_t* end) {
    uint32_t first = 0; int k = 0; Id* me = id_(v, f[2]); (void)me; v->fn = f; v->deep = v->depth = 0; PUT("%s f%u(", type_(v, f[1]), f[2]);
    EACH(p, f + (*f >> 16), end) { int op = *p & 0xffff; if (op == 248) { first = p[1]; break; } if (op != 55) continue; Id* a = id_(v, p[2]); const Id* t = id_(v, p[1]);
        if (t->op == T_POINTER && t->w[2] != SC_CONST) { a->to = t->w[3]; a->text = fmt(v, "a%u", p[2]); PUT("%sinout %s %s%s", k++ ? ", " : "", type_(v, a->to), a->text, dims(v, a->to)); }
        else if (t->op == T_POINTER) { uint32_t e = t->w[3]; if (id_(v, e)->op != T_SAMPLED) bad(v, "a texture without its sampler as argument"); a->to = e; a->place = 3; a->image = p[2]; a->text = fmt(v, "a%u", p[2]); PUT("%s%s %s", k++ ? ", " : "", type_(v, e), a->text); } else PUT("%s%s _%u%s", k++ ? ", " : "", type_(v, p[1]), p[2], dims(v, p[1])); }
    PUT(") {\n"); if (!first) bad(v, "a function without blocks");
    EACH(p, f + (*f >> 16), end) { int op = *p & 0xffff; if (op == 56) break; if (op == 55 || op == 248 || !has_result(op) || op == 65 || op == 66 || op == 67 || op == 86 || op == 100) continue; if (op == 59) { variable(v, p[2]); const Id* a = id_(v, p[2]); PUT("%s %s%s;\n", type_(v, a->to), a->text, dims(v, a->to)); continue; }
        const Id* t = id_(v, p[1]); if (t->op == T_VOID || t->op == T_POINTER || t->op == T_IMAGE || t->op == T_SAMPLED || t->op == T_SAMPLER) continue; PUT("%s _%u%s;\n", type_(v, p[1]), p[2], dims(v, p[1])); if (op == 245) PUT("%s _%u_%s;\n", type_(v, p[1]), p[2], dims(v, p[1])); }
    block(v, first, 0); PUT("}\n");
}
static int text_is(const uint32_t* w, int n, const char* s) { return strlen(s) < (size_t)n * 4 && !strcmp((const char*)w, s); }
int spirv_to_glsl(const uint32_t* words, size_t count, int fragment, const char* entry, const SpirvSpec* spec, int specs, SpirvText* out) {
    memset(out, 0, sizeof(*out)); Spv* v = calloc(1, sizeof(*v)); if (!v) { strcpy(out->error, "out of memory"); return 0; } v->give = out; v->fragment = fragment; int good = 0; kept = 0;
    if (setjmp(v->bad)) goto end; if (count < 5 || words[0] != 0x07230203) bad(v, "no SPIR-V"); v->w = words; v->count = count; v->ids = words[3]; if (v->ids > count * 4 || !(v->id = calloc(v->ids, sizeof(Id)))) bad(v, "too many numbers");
    for (uint32_t i = 0; i < v->ids; i++) { Id* a = &v->id[i]; a->set = a->binding = 0; a->location = a->builtin = a->spec = -1; }
    const uint32_t *from = words + 5, *end = words + count; { const uint32_t* p = from; while (p < end) { int n = (int)(*p >> 16); if (!n || p + n > end) bad(v, "cut off"); p += n; } }
    EACH(p, from, end) {                                     /* who makes which number */
        int op = *p & 0xffff, n = (int)(*p >> 16);
        if (op == 15) { if ((p[1] == 4) == fragment && (p[1] == 4 || p[1] == 0) && n > 3 && text_is(p + 3, n - 3, entry)) v->entry = p[2]; continue; }
        if (op == 248 && n > 1) { Id* a = id_(v, p[1]); a->op = op; a->w = p; a->n = n; continue; } if (op >= 19 && op <= 33) { Id* a = id_(v, p[1]); a->op = op; a->w = p; a->n = n; if (op == T_STRUCT) { a->member = calloc((size_t)n, sizeof(Member)); if (!a->member) bad(v, "out of memory"); for (int k = 0; k < n; k++) a->member[k].builtin = -1; } continue; }
        if (n > 2 && has_result(op) && op != 11 && op != 15 && op != 16 && op != 17 && op != 14 && op != 71 && op != 72 && op != 331 && !(op >= 73 && op <= 75) && op != 7 && op != 10 && op != 332 && op != 5632 && op != 5633 && op != 39 && op != 4 && op != 9 && op != 2 && op != 13 && op != 73 && op != 74 && op != 75) { Id* a = id_(v, p[2]); a->op = op; a->w = p; a->n = n; a->type = p[1]; }
    }
    if (!v->entry) bad(v, "no function %s", entry);
    EACH(p, from, end) {
        int op = *p & 0xffff, n = (int)(*p >> 16);
        if (op == 71 && n > 2) { Id* a = id_(v, p[1]); uint32_t x = n > 3 ? p[3] : 0; switch (p[2]) { case 1: a->spec = (int)x; break; case 2: a->block = 1; break; case 3: a->block = 2; break; case 6: a->stride = (int)x; break; case 11: a->builtin = (int)x; break; case 14: a->flat = 1; break; case 30: a->location = (int)x; break; case 31: a->component = (int)x; break; case 33: a->binding = (int)x; break; case 34: a->set = (int)x; } }
        if (op == 72 && n > 3) { Id* a = id_(v, p[1]); if (!a->member || (int)p[2] >= a->n - 2) continue; Member* m = &a->member[p[2]]; uint32_t x = n > 4 ? p[4] : 0; switch (p[3]) { case 4: m->row = 1; break; case 7: m->stride = (int)x; break; case 11: m->builtin = (int)x; break; case 14: m->row = 2; break; case 30: m->stride = -1 - (int)x; break; case 35: m->off = (int)x; } }
    }
    v->out = &v->body; const uint32_t* functions = 0; add(v, &v->head, "#version 330\n");
    EACH(p, from, end) {
        int op = *p & 0xffff, n = (int)(*p >> 16); if (op == 54) { functions = p; break; }
        if (op >= 41 && op <= 52) constants(v, p, op, spec, specs); if (op == 1) continue;
        if (op == T_STRUCT) { int in_text = 1; const Id* a = id_(v, p[1]); for (int k = 0; k < n - 2; k++) if (id_(v, p[2 + k])->op == T_RUNTIME || a->member[k].builtin >= 0) in_text = 0; if (in_text && n > 2) { add(v, &v->head, "struct S%u {\n", p[1]); for (int k = 0; k < n - 2; k++) add(v, &v->head, "%s m%d%s;\n", type_(v, p[2 + k]), k, dims(v, p[2 + k])); add(v, &v->head, "};\n"); } }
        if (op == 59) variable(v, p[2]);
    }
    if (!functions) bad(v, "no functions");
    /* What is called has to stand first: over and over, until all are there. */
    { int left = 1; for (int turn = 0; left; turn++) { left = 0; if (turn > 200) bad(v, "functions that call each other"); int moved = 0;
        EACH(f, functions, end) if ((*f & 0xffff) == 54) { Id* me = id_(v, f[2]); if (me->block == 9) continue; int ready = 1; EACH(p, f, end) { if ((*p & 0xffff) == 56) break; if ((*p & 0xffff) == 57 && id_(v, p[3])->block != 9) ready = 0; } if (!ready) { left = 1; continue; } function(v, f, end); me->block = 9; moved = 1; }
        if (left && !moved) bad(v, "functions that call each other"); } }
    PUT("void main() {\n"); EACH(p, from, functions) if ((*p & 0xffff) == 59 && (*p >> 16) > 4) PUT("%s = %s;\n", id_(v, p[2])->text, val(v, p[4]));
    PUT("f%u();\n", v->entry); if (!fragment) PUT("gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;\n"); PUT("}\n");        /* the depth of Vulkan is 0 to 1 */
    out->text = malloc(v->head.n + v->body.n + 1); if (!out->text) bad(v, "out of memory"); memcpy(out->text, v->head.s, v->head.n); memcpy(out->text + v->head.n, v->body.s, v->body.n + 1); good = 1;
end:
    while (kept) { struct Kept* k = kept; kept = k->next; free(k); } if (v->id) for (uint32_t i = 0; i < v->ids; i++) free(v->id[i].member); free(v->id); free(v->head.s); free(v->body.s); free(v); return good;
}
void spirv_free(SpirvText* t) { free(t->text); free(t->thing); memset(t, 0, sizeof(*t)); }
