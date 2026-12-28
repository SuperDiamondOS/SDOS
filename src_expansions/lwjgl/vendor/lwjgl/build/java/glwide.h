/* Everything of OpenGL 1.2 to 2.1 that the quick way in gl.c does not know; gl.c includes this
   file. draw_all() comes here when a shader program is in use or some unusual state is on
   (wide_needed()). Pixels are worked out in memory, four at a time (2 x 2), in floating point;
   with a graphics card the picture is fetched first and given back afterwards, which is slow.

   Not there: evaluators, selection, feedback, accumulation, stipples, a back material of its own
   (nop.c), compressed textures of three dimensions, more than one draw buffer. Uniforms set while a display list
   is made are set at once and not put in the list. */
#include "glsl.h"
#include <stdio.h>
enum { V_FC, V_BC = 4, V_FS = 8, V_BS = 12, V_FOG = 16, V_PS, V_PC, V_CLIP = 20, V_TC = 26, V_USER = 42, V_ALL = V_USER + 64 };   /* what a vertex hands on */
typedef struct { float x, y, z, w, v[V_ALL]; } WV;
typedef struct { float x, y, z, a[1 + V_ALL]; } WS;                             /* a[0]: 1/w, then the slots of act, each * 1/w */

/* ---- shaders and programs ------------------------------------------------ */
typedef struct Shader { GLuint id; struct Shader* next; GLenum type; char *text, *log; int ok, deleted, uses; } Shader;
typedef struct { char* name; GlslType t; int count, reg[2], loc; } Uni;
typedef struct { char* name; GlslType t; int loc, reg; } Att;
/* A uniform block: had is what its numbers were made from last time. */
typedef struct { char* name; int size, bind, puts, full; struct { GlslPut p; int stage; } *put; unsigned char* had; } Block;
typedef struct Program {
    GLuint id; struct Program* next; Shader* part[2]; struct { char name[128]; int loc; } bind[32]; int binds, linked, deleted, locs, valid; char log[2048];
    GlslShader* code[2]; __m128* regs[2]; Uni* uni; int unis; Att* att; int atts; Block* block; int blocks;
    struct Program* simple; struct { int block, off; } zero[8]; int zeros;      /* a plainer one for glquick.h, while these numbers are 0 */
    struct { int reg, slot, n, flat; } out[64], in[64]; int outs, ins, position, clipvertex, color, fragdepth;
    /* glquick.h: gl_Position alone, the other outputs, the colour without discard, all of the fragment shader; ...1: what runs once; inner, outer: glfetch.h */
    GlslShader *place, *place1, *rest, *rest1, *paint, *paint1, *test, *inner, *outer, *inner2, *outer2; int unit_, points, keys, key[32], unit2, points2, keys2, key2[32], cuts2; int scene[16], scened; int quick, dirty, flat, textures, looks, builtins, id_, turn, place_at; unsigned place_atts, rest_atts;
} Program;
static Shader* shaders; static Program *programs, *program; static GLuint next_object = 1;
#define L1(f) static void r_##f(const int* i);
L1(attribute) L1(second) L1(fog_at) L1(glUseProgram) L1(glStencilFuncSeparate) L1(glStencilOpSeparate) L1(glStencilMaskSeparate) L1(glClearStencil) L1(glLogicOp) L1(glBlendColor) L1(glBlendEquationSeparate) L1(glClipPlane) L1(glPointParameterfv) L1(glDrawBuffer) L1(glTexGenfv) L1(glRasterPos4f) L1(glWindowPos3f) L1(glPixelZoom)
static Shader* shader(GLuint id) { Shader* p = shaders; while (p && p->id != id) p = p->next; if (!p) fail(GL_INVALID_VALUE); return p; }
static Program* prog(GLuint id) { Program* p = programs; while (p && p->id != id) p = p->next; if (!p) fail(GL_INVALID_VALUE); return p; }
static void drop_shader(Shader* p) { if (!p || --p->uses > 0 || !p->deleted) return; for (Shader** q = &shaders; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; } free(p->text); free(p->log); free(p); }
static void drop_parts(Program* p); static void prepare_quick(Program* p);
static void unlink_program(Program* p) {
    drop_parts(p); if (p->simple) { unlink_program(p->simple); free(p->simple); p->simple = 0; }
    for (int i = 0; i < 2; i++) { glsl_free(p->code[i]); p->code[i] = 0; _mm_free(p->regs[i]); p->regs[i] = 0; }
    for (int i = 0; i < p->unis; i++) free(p->uni[i].name); for (int i = 0; i < p->atts; i++) free(p->att[i].name);
    for (int i = 0; i < p->blocks; i++) { free(p->block[i].name); free(p->block[i].put); free(p->block[i].had); }
    free(p->uni); free(p->att); free(p->block); p->uni = 0; p->att = 0; p->block = 0; p->blocks = p->unis = p->atts = p->locs = p->outs = p->ins = p->linked = 0;
}
static void drop_program(Program* p) {
    if (!p || !p->deleted || p == program) return;
    unlink_program(p); for (int i = 0; i < 2; i++) if (p->part[i]) { p->part[i]->uses--; if (!p->part[i]->uses) { p->part[i]->uses = 1; drop_shader(p->part[i]); } }
    for (Program** q = &programs; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; } free(p);
}
API GLuint glCreateShader(GLenum type) { if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER) { fail(GL_INVALID_ENUM); return 0; } Shader* p = calloc(1, sizeof(*p)); if (!p) { fail(GL_OUT_OF_MEMORY); return 0; } p->id = next_object++; p->type = type; p->next = shaders; shaders = p; return p->id; }
API GLuint glCreateProgram(void) { Program* p = calloc(1, sizeof(*p)); if (!p) { fail(GL_OUT_OF_MEMORY); return 0; } p->id = next_object++; p->next = programs; programs = p; return p->id; }
API void glDeleteShader(GLuint id) { if (!id) return; Shader* p = shader(id); if (!p || p->deleted) return; p->deleted = 1; if (!p->uses) { p->uses = 1; drop_shader(p); } }
API void glDeleteProgram(GLuint id) { if (!id) return; Program* p = prog(id); if (p) { p->deleted = 1; drop_program(p); } }
API GLboolean glIsShader(GLuint id) { for (Shader* p = shaders; p; p = p->next) if (p->id == id) return 1; return 0; }
API GLboolean glIsProgram(GLuint id) { for (Program* p = programs; p; p = p->next) if (p->id == id) return 1; return 0; }
API void glShaderSource(GLuint id, GLsizei n, const GLchar* const* text, const GLint* length) {
    Shader* p = shader(id); size_t all = 0; if (!p || n < 0) return;
    for (int i = 0; i < n; i++) all += length && length[i] >= 0 ? (size_t)length[i] : strlen(text[i]);
    char* t = malloc(all + 1), *q = t; if (!t) { fail(GL_OUT_OF_MEMORY); return; }
    for (int i = 0; i < n; i++) { size_t k = length && length[i] >= 0 ? (size_t)length[i] : strlen(text[i]); memcpy(q, text[i], k); q += k; } *q = 0; free(p->text); p->text = t;
}
static GlslShader* compiled(const Shader* p) { return glsl_compile(p->type == GL_VERTEX_SHADER ? GLSL_VERTEX : GLSL_FRAGMENT, p->text ? p->text : "", 0); }
API void glCompileShader(GLuint id) { Shader* p = shader(id); if (!p) return; GlslShader* c = compiled(p); free(p->log); p->log = 0; p->ok = c && c->ok; if (c) { p->log = strdup(c->log); glsl_free(c); } }
API void glAttachShader(GLuint id, GLuint sh) { Program* p = prog(id); Shader* q = p ? shader(sh) : 0; if (!q) return; int k = q->type == GL_FRAGMENT_SHADER; if (p->part[k]) { fail(GL_INVALID_OPERATION); return; } p->part[k] = q; q->uses++; }
API void glDetachShader(GLuint id, GLuint sh) { Program* p = prog(id); Shader* q = p ? shader(sh) : 0; if (!q) return; for (int k = 0; k < 2; k++) if (p->part[k] == q) { p->part[k] = 0; if (q->uses == 1 && !q->deleted) q->uses = 0; else drop_shader(q); return; } fail(GL_INVALID_OPERATION); }
API void glBindAttribLocation(GLuint id, GLuint at, const GLchar* name) {
    Program* p = prog(id); if (!p) return; if (at >= 16 || strlen(name) > 127) { fail(GL_INVALID_VALUE); return; } if (!strncmp(name, "gl_", 3)) { fail(GL_INVALID_OPERATION); return; }
    int i = 0; while (i < p->binds && strcmp(p->bind[i].name, name)) i++; if (i == 32) { fail(GL_OUT_OF_MEMORY); return; } if (i == p->binds) p->binds++; strcpy(p->bind[i].name, name); p->bind[i].loc = (int)at;
}
/* Structures become one uniform for each number, vector, matrix or array in them. */
static int flatten(Program* p, int stage, const char* name, GlslType t, int reg) {
    const GlslShader* c = p->code[stage]; char s[256];
    if (t.base == GB_STRUCT) {
        const GlslStruct* st = &c->st[t.st];
        for (int i = 0; i < (t.array ? t.array : 1); i++) for (int k = 0; k < st->n; k++) { if (t.array) snprintf(s, sizeof(s), "%s[%d].%s", name, i, st->f[k].name); else snprintf(s, sizeof(s), "%s.%s", name, st->f[k].name); if (!flatten(p, stage, s, st->f[k].t, reg + i * st->size + st->f[k].off)) return 0; }
        return 1;
    }
    for (int i = 0; i < p->unis; i++) if (!strcmp(p->uni[i].name, name)) { Uni* u = &p->uni[i]; if (u->t.base != t.base || u->t.rows != t.rows || u->t.cols != t.cols) { snprintf(p->log, sizeof(p->log), "error: the uniform %s has two types\n", name); return 0; } u->reg[stage] = reg; return 1; }
    Uni* n = realloc(p->uni, (size_t)(p->unis + 1) * sizeof(Uni)); if (!n) return 0;
    p->uni = n; n[p->unis].name = strdup(name); if (!n[p->unis].name) return 0;
    Uni* u = &n[p->unis++]; u->t = t; u->count = t.array ? t.array : 1; u->reg[0] = u->reg[1] = -1; u->reg[stage] = reg; u->loc = p->locs; p->locs += u->count; return 1;
}
/* The blocks of one shader join those of the program. */
static int link_blocks(Program* p, int stage) {
    const GlslShader* c = p->code[stage];
    for (int i = 0; i < c->blocks; i++) {
        int k = 0; while (k < p->blocks && strcmp(p->block[k].name, c->block[i].name)) k++;
        if (k == p->blocks) {
            Block* n = realloc(p->block, (size_t)(k + 1) * sizeof(Block)); if (!n) return 0; p->block = n; memset(&n[k], 0, sizeof(Block)); p->blocks++;
            n[k].size = c->block[i].size; n[k].name = strdup(c->block[i].name); n[k].had = calloc(1, (size_t)n[k].size + 4); if (!n[k].name || !n[k].had) return 0;
        } else if (p->block[k].size != c->block[i].size) { snprintf(p->log, sizeof(p->log), "error: the uniform block %s has two sizes\n", c->block[i].name); return 0; }
        Block* b = &p->block[k];
        for (int j = 0; j < c->uniforms; j++) if (c->uniform[j].block == i + 1) {
            int n = glsl_puts(c, &c->uniform[j], 0); GlslPut* q = malloc((size_t)n * sizeof(*q) + 1); __typeof__(b->put) more = realloc(b->put, (size_t)(b->puts + n) * sizeof(*more) + 1); if (more) b->put = more; if (!q || !more) { free(q); return 0; }
            glsl_puts(c, &c->uniform[j], q); for (int m = 0; m < n; m++) { b->put[b->puts].p = q[m]; b->put[b->puts++].stage = stage; } free(q);
        }
    }
    return 1;
}
/* Before drawing: the numbers of the buffers go where the shaders look for uniforms, if they changed. */
static void fill_blocks(Program* p) {
    for (int i = 0; i < p->blocks; i++) {
        Block* b = &p->block[i]; const __typeof__(block_buf[0])* u = &block_buf[b->bind]; size_t n = 0; if (u->buf && u->buf->data && u->at < u->buf->size) { n = u->buf->size - u->at; if (n > u->n) n = u->n; if (n > (size_t)b->size) n = (size_t)b->size; }
        if (!n || (b->full && !memcmp(b->had, u->buf->data + u->at, n))) continue;
        memcpy(b->had, u->buf->data + u->at, n); b->full = n == (size_t)b->size; p->dirty = 1;
        for (int k = 0; k < b->puts; k++) { const GlslPut* q = &b->put[k].p; float f; int32_t x; memcpy(&f, b->had + q->from, 4); memcpy(&x, b->had + q->from, 4); p->regs[b->put[k].stage][q->reg] = _mm_set1_ps(q->base == GB_FLOAT || q->base == GB_UINT ? f : q->base == GB_BOOL ? x != 0 : (float)x); }
    }
}
static int slot_of(const char* s) {
    static const struct { const char* s; int slot; } k[] = {{"gl_FrontColor", V_FC}, {"gl_BackColor", V_BC}, {"gl_FrontSecondaryColor", V_FS}, {"gl_BackSecondaryColor", V_BS}, {"gl_FogFragCoord", V_FOG}, {"gl_PointSize", V_PS}, {"gl_TexCoord", V_TC}, {"gl_Color", V_FC}, {"gl_SecondaryColor", V_FS}, {"gl_PointCoord", V_PC}, {"gl_FragCoord", -2}, {"gl_FrontFacing", -3}};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) if (!strcmp(k[i].s, s)) return k[i].slot; return -1;
}
static void link_program(Program* p, int simple) {
    unlink_program(p); p->log[0] = 0; p->position = p->clipvertex = p->color = p->fragdepth = -1;
#define LINK_ERROR(...) do { snprintf(p->log, sizeof(p->log), __VA_ARGS__); unlink_program(p); return; } while (0)
    if (!p->part[0] && !p->part[1]) LINK_ERROR("error: no shader is attached\n");
    for (int k = 0; k < 2; k++) if (p->part[k]) {
        GlslShader* c = simple && k ? glsl_simple(GLSL_FRAGMENT, p->part[k]->text ? p->part[k]->text : "") : compiled(p->part[k]); p->code[k] = c; if (!c || !c->ok || !p->part[k]->ok) LINK_ERROR("error: the %s shader is not compiled\n%.1500s", k ? "fragment" : "vertex", c ? c->log : "");
        __m128* r = _mm_malloc((size_t)(c->regs + 1) * 16, 16); if (!r) LINK_ERROR("error: out of memory\n"); memset(r, 0, (size_t)(c->regs + 1) * 16); p->regs[k] = r;
        for (int i = 0; i < c->constants; i++) r[c->constant[i].reg] = _mm_set1_ps(c->constant[i].v);
        for (int i = 0; i < c->uniforms; i++) if (!c->uniform[i].builtin && !c->uniform[i].block && !flatten(p, k, c->uniform[i].name, c->uniform[i].t, c->uniform[i].reg)) { char was[2048]; strcpy(was, p->log[0] ? p->log : "error: out of memory\n"); unlink_program(p); strcpy(p->log, was); return; }
        if (!link_blocks(p, k)) { char was[2048]; strcpy(was, p->log[0] ? p->log : "error: out of memory\n"); unlink_program(p); strcpy(p->log, was); return; }
    }
    for (int i = 0; i < p->unis; i++) if (p->uni[i].reg[0] >= 0 && p->uni[i].reg[1] >= 0) { int n = p->uni[i].count * p->uni[i].t.rows * p->uni[i].t.cols; for (int k = 0; k < n; k++) { __m128 *a = &p->regs[0][p->uni[i].reg[0] + k], *b = &p->regs[1][p->uni[i].reg[1] + k]; if (_mm_cvtss_f32(*b) != 0) *a = *b; else *b = *a; } }
    const GlslShader *v = p->code[0], *f = p->code[1]; int user = V_USER;
    if (f) {
        for (int i = 0; i < f->inputs; i++) {
            const GlslVar* q = &f->input[i]; int n = glsl_size(f, q->t), at = slot_of(q->name), any = 0; for (int k = 0; k < n; k++) any |= f->used[q->reg + k]; if (!any) continue;
            if (!q->builtin) { const GlslVar* o = 0; for (int k = 0; v && k < v->outputs; k++) if (q->at >= 0 && v->output[k].at >= 0 ? q->at == v->output[k].at : !strcmp(v->output[k].name, q->name)) o = &v->output[k];      /* by place or by name */
                if (!o) LINK_ERROR("error: the vertex shader does not write the varying %s\n", q->name);
                if (o->t.base != q->t.base || glsl_size(v, o->t) != n) LINK_ERROR("error: the varying %s has two types\n", q->name);
                at = user; user += n; if (user > V_ALL) LINK_ERROR("error: more than %d numbers in varyings\n", V_ALL - V_USER);
                if (p->outs < 64) { p->out[p->outs].reg = o->reg; p->out[p->outs].slot = at; p->out[p->outs++].n = n; } }
            if (p->ins < 64) { p->in[p->ins].reg = q->reg; p->in[p->ins].flat = q->flat; p->in[p->ins].slot = at; p->in[p->ins++].n = n > 16 && q->builtin ? 16 : n; }
        }
        for (int i = 0; i < f->outputs; i++) { const GlslVar* q = &f->output[i]; if (!strcmp(q->name, "gl_FragDepth")) p->fragdepth = q->reg; else if (p->color < 0 || !strcmp(q->name, "gl_FragColor")) p->color = q->reg; }
    }
    if (v) {
        for (int i = 0; i < v->outputs; i++) { const GlslVar* q = &v->output[i]; int at = q->builtin ? slot_of(q->name) : -1; if (!strcmp(q->name, "gl_Position")) p->position = q->reg; else if (!strcmp(q->name, "gl_ClipVertex")) p->clipvertex = q->reg; else if (at >= 0 && p->outs < 64) { int n = glsl_size(v, q->t); p->out[p->outs].reg = q->reg; p->out[p->outs].slot = at; p->out[p->outs++].n = n > 16 ? 16 : n; } }
        if (p->position < 0) LINK_ERROR("error: the vertex shader does not write gl_Position\n");
        unsigned taken = 0; if (!(p->att = calloc((size_t)v->inputs + 1, sizeof(Att)))) LINK_ERROR("error: out of memory\n");
        for (int pass = 0; pass < 2; pass++) for (int i = 0; i < v->inputs; i++) {
            const GlslVar* q = &v->input[i]; if (q->builtin) { if (!pass && !strcmp(q->name, "gl_Vertex")) taken |= 1; continue; }
            int at = q->at; for (int k = 0; at < 0 && k < p->binds; k++) if (!strcmp(p->bind[k].name, q->name)) at = p->bind[k].loc; if ((at >= 0) == pass) continue;
            unsigned want = (1u << q->t.cols) - 1; if (pass) for (at = 0; at < 16 && taken & want << at; at++); if (at + q->t.cols > 16) LINK_ERROR("error: too many attributes\n");
            taken |= want << at; Att* a = &p->att[p->atts]; if (!(a->name = strdup(q->name))) LINK_ERROR("error: out of memory\n"); a->t = q->t; a->loc = at; a->reg = q->reg; p->atts++;
        }
    }
    p->linked = 1; prepare_quick(p);
}
/* 1: what draws cost, 2: also the text of the programs */
API void glLinkProgram(GLuint id) {
    Program* p = prog(id); if (!p) return; link_program(p, 0); if (sdgl_costs_on > 1) for (int k = 0; k < 2; k++) if (p->part[k] && p->part[k]->text) fprintf(stderr, "GLTEXT program %u part %d\n%s\nGLTEXT end\n", id, k, p->part[k]->text); if (!p->linked || p->quick == 1 || !p->part[0] || !p->part[1] || !strstr(p->part[1]->text, "textureGrad")) return;
    Program* q = calloc(1, sizeof(*q)); if (!q) return; memcpy(q->part, p->part, sizeof(p->part)); memcpy(q->bind, p->bind, sizeof(p->bind)); q->binds = p->binds; link_program(q, 1);
    int same = q->quick == 1 && q->blocks == p->blocks; for (int i = 0; same && i < p->blocks; i++) same = !strcmp(q->block[i].name, p->block[i].name);
    const GlslShader* c = q->code[1]; for (int i = 0; same && i < c->zeros; i++) { int k = 0; while (k < p->blocks && strcmp(p->block[k].name, c->block[c->zero[i].block].name)) k++; if (k == p->blocks) same = 0; else { p->zero[i].block = k; p->zero[i].off = c->zero[i].off; } }
    if (!same) { unlink_program(q); free(q); return; } p->zeros = c->zeros; p->simple = q;
}
API void glUseProgram(GLuint id) { LISTED(glUseProgram, (int)id); Program *was = program, *p = id ? prog(id) : 0; if (id && !p) return; if (p && !p->linked) { fail(GL_INVALID_OPERATION); return; } program = p; if (was != p) drop_program(was); }
API void glValidateProgram(GLuint id) { Program* p = prog(id); if (p) p->valid = p->linked; }
API void glGetShaderiv(GLuint id, GLenum n, GLint* v) { Shader* p = shader(id); if (!p) return; switch (n) { case GL_SHADER_TYPE: *v = (GLint)p->type; break; case GL_DELETE_STATUS: *v = p->deleted; break; case GL_COMPILE_STATUS: *v = p->ok; break; case GL_INFO_LOG_LENGTH: *v = p->log && *p->log ? (GLint)strlen(p->log) + 1 : 0; break; case GL_SHADER_SOURCE_LENGTH: *v = p->text ? (GLint)strlen(p->text) + 1 : 0; break; default: fail(GL_INVALID_ENUM); } }
API void glGetProgramiv(GLuint id, GLenum n, GLint* v) {
    Program* p = prog(id); if (!p) return; int m = 0;
    switch (n) { case GL_DELETE_STATUS: *v = p->deleted; break; case GL_LINK_STATUS: *v = p->linked; break; case GL_VALIDATE_STATUS: *v = p->valid; break; case GL_INFO_LOG_LENGTH: *v = *p->log ? (GLint)strlen(p->log) + 1 : 0; break; case GL_ATTACHED_SHADERS: *v = !!p->part[0] + !!p->part[1]; break; case GL_ACTIVE_UNIFORMS: *v = p->unis; break; case GL_ACTIVE_ATTRIBUTES: *v = p->atts; break;
    case GL_ACTIVE_UNIFORM_BLOCKS: *v = p->blocks; break; case GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH: for (int i = 0; i < p->blocks; i++) if ((int)strlen(p->block[i].name) + 1 > m) m = (int)strlen(p->block[i].name) + 1; *v = m; break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH: for (int i = 0; i < p->unis; i++) if ((int)strlen(p->uni[i].name) + 4 > m) m = (int)strlen(p->uni[i].name) + 4; *v = m; break; case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: for (int i = 0; i < p->atts; i++) if ((int)strlen(p->att[i].name) + 1 > m) m = (int)strlen(p->att[i].name) + 1; *v = m; break; default: fail(GL_INVALID_ENUM); }
}
static void hand_out(const char* s, GLsizei room, GLsizei* n, GLchar* to) { size_t k = s ? strlen(s) : 0; if (room <= 0) { if (n) *n = 0; return; } if (k >= (size_t)room) k = (size_t)room - 1; if (to) { memcpy(to, s ? s : "", k); to[k] = 0; } if (n) *n = (GLsizei)k; }
API void glGetShaderInfoLog(GLuint id, GLsizei room, GLsizei* n, GLchar* to) { Shader* p = shader(id); if (p) hand_out(p->log, room, n, to); }
API void glGetProgramInfoLog(GLuint id, GLsizei room, GLsizei* n, GLchar* to) { Program* p = prog(id); if (p) hand_out(p->log, room, n, to); }
API void glGetShaderSource(GLuint id, GLsizei room, GLsizei* n, GLchar* to) { Shader* p = shader(id); if (p) hand_out(p->text, room, n, to); }
API void glGetAttachedShaders(GLuint id, GLsizei room, GLsizei* n, GLuint* to) { Program* p = prog(id); int k = 0; if (!p) return; for (int i = 0; i < 2; i++) if (p->part[i] && k < room) to[k++] = p->part[i]->id; if (n) *n = k; }
static GLenum type_enum(GlslType t) {
    static const GLenum v[4][4] = {{GL_FLOAT, GL_FLOAT_VEC2, GL_FLOAT_VEC3, GL_FLOAT_VEC4}, {GL_INT, GL_INT_VEC2, GL_INT_VEC3, GL_INT_VEC4}, {GL_UNSIGNED_INT, GL_UNSIGNED_INT_VEC2, GL_UNSIGNED_INT_VEC3, GL_UNSIGNED_INT_VEC4}, {GL_BOOL, GL_BOOL_VEC2, GL_BOOL_VEC3, GL_BOOL_VEC4}}, m[3][3] = {{GL_FLOAT_MAT2, GL_FLOAT_MAT2x3, GL_FLOAT_MAT2x4}, {GL_FLOAT_MAT3x2, GL_FLOAT_MAT3, GL_FLOAT_MAT3x4}, {GL_FLOAT_MAT4x2, GL_FLOAT_MAT4x3, GL_FLOAT_MAT4}}, s_[9] = {GL_SAMPLER_1D, GL_SAMPLER_2D, GL_SAMPLER_3D, GL_SAMPLER_CUBE, GL_SAMPLER_1D_SHADOW, GL_SAMPLER_2D_SHADOW, GL_SAMPLER_BUFFER, GL_INT_SAMPLER_BUFFER, GL_UNSIGNED_INT_SAMPLER_BUFFER};
    return t.base >= GB_1D ? s_[t.base - GB_1D] : t.cols > 1 ? m[t.cols - 2][t.rows - 2] : v[t.base - GB_FLOAT][t.rows - 1];
}
API void glGetActiveUniform(GLuint id, GLuint i, GLsizei room, GLsizei* n, GLint* size, GLenum* type, GLchar* to) { Program* p = prog(id); if (!p) return; if (i >= (GLuint)p->unis) { fail(GL_INVALID_VALUE); return; } const Uni* u = &p->uni[i]; char s[300]; snprintf(s, sizeof(s), "%s%s", u->name, u->t.array ? "[0]" : ""); *size = u->count; *type = type_enum(u->t); hand_out(s, room, n, to); }
API void glGetActiveAttrib(GLuint id, GLuint i, GLsizei room, GLsizei* n, GLint* size, GLenum* type, GLchar* to) { Program* p = prog(id); if (!p) return; if (i >= (GLuint)p->atts) { fail(GL_INVALID_VALUE); return; } *size = 1; *type = type_enum(p->att[i].t); hand_out(p->att[i].name, room, n, to); }
API GLint glGetAttribLocation(GLuint id, const GLchar* name) { Program* p = prog(id); if (p && !p->linked) fail(GL_INVALID_OPERATION); if (p) for (int i = 0; i < p->atts; i++) if (!strcmp(p->att[i].name, name)) return p->att[i].loc; return -1; }
API GLint glGetUniformLocation(GLuint id, const GLchar* name) {
    Program* p = prog(id); if (!p) return -1; if (!p->linked) { fail(GL_INVALID_OPERATION); return -1; }
    size_t n = strlen(name); int at = 0; if (n && name[n - 1] == ']') { const char* b = strrchr(name, '['); if (!b) return -1; at = atoi(b + 1); n = (size_t)(b - name); if (at < 0) return -1; }
    for (int i = 0; i < p->unis; i++) { const Uni* u = &p->uni[i]; if (!strcmp(u->name, name)) return u->loc; if (name[n] && strlen(u->name) == n && !strncmp(u->name, name, n) && u->t.array && at < u->count) return u->loc + at; } return -1;
}
static Uni* uniform_at(Program* p, int loc, int* at) { for (int i = 0; p && i < p->unis; i++) if (loc >= p->uni[i].loc && loc < p->uni[i].loc + p->uni[i].count) { *at = loc - p->uni[i].loc; return &p->uni[i]; } return 0; }
static void tell_simple(const Program* p, const Uni* u) {
    Program* q = p->simple; int k = u->reg[0] >= 0 ? 0 : 1, n = u->count * u->t.rows * u->t.cols; q->dirty = 1;
    for (int i = 0; i < q->unis; i++) if (!strcmp(q->uni[i].name, u->name) && q->uni[i].count == u->count) for (int j = 0; j < 2; j++) if (q->uni[i].reg[j] >= 0) memcpy(q->regs[j] + q->uni[i].reg[j], p->regs[k] + u->reg[k], (size_t)n * 16);
}
static void set_uniform(int loc, int rows, int cols, int n, const float* f, const int* i, int turned) {
    int at = 0; if (loc == -1) return; Uni* u = program ? uniform_at(program, loc, &at) : 0;
    if (!u || n < 0 || u->t.rows != rows || u->t.cols != cols || (i && u->t.base == GB_FLOAT) || (f && u->t.base != GB_FLOAT && u->t.base != GB_BOOL) || (n > 1 && !u->t.array)) { fail(GL_INVALID_OPERATION); return; } program->dirty = 1;
    for (int e = 0; e < n && at + e < u->count; e++) for (int c = 0; c < cols; c++) for (int r = 0; r < rows; r++) {
        int k = turned ? r * cols + c : c * rows + r; float v = f ? f[e * rows * cols + k] : (float)i[e * rows + r]; if (u->t.base == GB_BOOL) v = v != 0; else if (u->t.base == GB_UINT) memcpy(&v, &i[e * rows + r], 4);
        if (u->t.base >= GB_1D && (v < 0 || v >= XU)) { fail(GL_INVALID_VALUE); return; }
        for (int s_ = 0; s_ < 2; s_++) if (u->reg[s_] >= 0) program->regs[s_][u->reg[s_] + (at + e) * rows * cols + c * rows + r] = _mm_set1_ps(v);
    }
    if (program->simple) tell_simple(program, u);
}
#define A1(t) (GLint l, t a)
#define A2(t) (GLint l, t a, t b)
#define A3(t) (GLint l, t a, t b, t c)
#define A4(t) (GLint l, t a, t b, t c, t d)
#define L_(...) {__VA_ARGS__}
API void glUniform1f A1(GLfloat) { set_uniform(l, 1, 1, 1, &a, 0, 0); } API void glUniform1i A1(GLint) { set_uniform(l, 1, 1, 1, 0, &a, 0); }
API void glUniform2f A2(GLfloat) { float v[] = L_(a, b); set_uniform(l, 2, 1, 1, v, 0, 0); } API void glUniform2i A2(GLint) { int v[] = L_(a, b); set_uniform(l, 2, 1, 1, 0, v, 0); }
API void glUniform3f A3(GLfloat) { float v[] = L_(a, b, c); set_uniform(l, 3, 1, 1, v, 0, 0); } API void glUniform3i A3(GLint) { int v[] = L_(a, b, c); set_uniform(l, 3, 1, 1, 0, v, 0); }
API void glUniform4f A4(GLfloat) { float v[] = L_(a, b, c, d); set_uniform(l, 4, 1, 1, v, 0, 0); } API void glUniform4i A4(GLint) { int v[] = L_(a, b, c, d); set_uniform(l, 4, 1, 1, 0, v, 0); }
#define UNIFORMV(n) API void glUniform##n##fv(GLint l, GLsizei k, const GLfloat* v) { set_uniform(l, n, 1, k, v, 0, 0); } API void glUniform##n##iv(GLint l, GLsizei k, const GLint* v) { set_uniform(l, n, 1, k, 0, v, 0); }
UNIFORMV(1) UNIFORMV(2) UNIFORMV(3) UNIFORMV(4)
#define UNIFORMM(name, c, r) API void glUniformMatrix##name##fv(GLint l, GLsizei k, GLboolean t, const GLfloat* v) { set_uniform(l, r, c, k, v, 0, t); }
UNIFORMM(2, 2, 2) UNIFORMM(3, 3, 3) UNIFORMM(4, 4, 4) UNIFORMM(2x3, 2, 3) UNIFORMM(3x2, 3, 2) UNIFORMM(2x4, 2, 4) UNIFORMM(4x2, 4, 2) UNIFORMM(3x4, 3, 4) UNIFORMM(4x3, 4, 3)
static int get_uniform(GLuint id, GLint loc, float* o) { Program* p = prog(id); int at = 0; Uni* u = uniform_at(p, loc, &at); if (!u) { fail(GL_INVALID_OPERATION); return 0; } int k = u->reg[0] >= 0 ? 0 : 1, n = u->t.rows * u->t.cols; for (int i = 0; i < n; i++) { __m128 x = p->regs[k][u->reg[k] + at * n + i]; o[i] = u->t.base == GB_UINT ? (float)(uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(x)) : _mm_cvtss_f32(x); } return n; }
API void glGetUniformfv(GLuint id, GLint loc, GLfloat* v) { (void)get_uniform(id, loc, v); }
API void glGetUniformiv(GLuint id, GLint loc, GLint* v) { float f[16]; int n = get_uniform(id, loc, f); for (int i = 0; i < n; i++) v[i] = (GLint)f[i]; }

/* ---- vertex attributes ------------------------------------------------------ */
static void attribute(GLuint n, float a, float b, float c, float d) {
    if (n >= 16) { fail(GL_INVALID_VALUE); return; } if (!n) { if (inside) { vertex(a, b, c, d); return; } }
    if (rec && !inside) { int v[] = {(int)n, bits(a), bits(b), bits(c), bits(d)}; put_call(r_attribute, 5, v); }
    if (inside && !extras) start_extra(); float* o = s.at[n]; o[0] = a; o[1] = b; o[2] = c; o[3] = d;
}
static void r_attribute(const int* i) { const float* f = (const float*)i; attribute((GLuint)i[0], f[1], f[2], f[3], f[4]); }
#define ATTRIBUTE(x, t) \
    API void glVertexAttrib1##x(GLuint n, t a) { attribute(n, (float)a, 0, 0, 1); } API void glVertexAttrib2##x(GLuint n, t a, t b) { attribute(n, (float)a, (float)b, 0, 1); } \
    API void glVertexAttrib3##x(GLuint n, t a, t b, t c) { attribute(n, (float)a, (float)b, (float)c, 1); } API void glVertexAttrib4##x(GLuint n, t a, t b, t c, t d) { attribute(n, (float)a, (float)b, (float)c, (float)d); } \
    API void glVertexAttrib1##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], 0, 0, 1); } API void glVertexAttrib2##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], 0, 1); } \
    API void glVertexAttrib3##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], (float)a[2], 1); } API void glVertexAttrib4##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], (float)a[2], (float)a[3]); }
ATTRIBUTE(s, GLshort) ATTRIBUTE(f, GLfloat) ATTRIBUTE(d, GLdouble)
#define ATTRIBUTE4(x, t, by) API void glVertexAttrib4##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], (float)a[2], (float)a[3]); } API void glVertexAttrib4N##x##v(GLuint n, const t* a) { attribute(n, (float)a[0] / by, (float)a[1] / by, (float)a[2] / by, (float)a[3] / by); }
ATTRIBUTE4(b, GLbyte, 127.f) ATTRIBUTE4(i, GLint, 2147483647.f) ATTRIBUTE4(ub, GLubyte, 255.f) ATTRIBUTE4(us, GLushort, 65535.f) ATTRIBUTE4(ui, GLuint, 4294967295.f)
API void glVertexAttrib4Nsv(GLuint n, const GLshort* a) { attribute(n, (float)a[0] / 32767.f, (float)a[1] / 32767.f, (float)a[2] / 32767.f, (float)a[3] / 32767.f); }
API void glVertexAttrib4Nub(GLuint n, GLubyte a, GLubyte b, GLubyte c, GLubyte d) { attribute(n, a / 255.f, b / 255.f, c / 255.f, d / 255.f); }
/* glVertexAttribPointer() in the words of gl4.h: the attribute has its own place. */
static void own_place(GLuint n) { Array* a = &attr[n].a; attr[n].place = attr[n].rel = 0; attr[n].vb = a->buf; attr[n].vo = (size_t)a->p; attr[n].vs = a->stride ? a->stride : a->size * type_size(a->type); attr[n].div = attr[n].vd; }
API void glVertexAttribPointer(GLuint n, GLint size, GLenum t, GLboolean unit, GLsizei st, const void* p) { if (n >= 16) { fail(GL_INVALID_VALUE); return; } set(&attr[n].a, size, t, st, p); attr[n].unit = unit; own_place(n); }
API void glEnableVertexAttribArray(GLuint n) { if (n >= 16) fail(GL_INVALID_VALUE); else attr_on |= 1 << n; }
API void glDisableVertexAttribArray(GLuint n) { if (n >= 16) fail(GL_INVALID_VALUE); else attr_on &= ~(1 << n); }
API void glGetVertexAttribPointerv(GLuint n, GLenum p, void** v) { (void)p; if (n < 16) *v = (void*)attr[n].a.p; else fail(GL_INVALID_VALUE); }
static int get_attribute(GLuint n, GLenum p, double* o) {
    if (n >= 16) { fail(GL_INVALID_VALUE); return 0; } const Array* a = &attr[n].a;
    switch (p) { case GL_CURRENT_VERTEX_ATTRIB: for (int i = 0; i < 4; i++) o[i] = s.at[n][i]; return 4; case GL_VERTEX_ATTRIB_ARRAY_ENABLED: o[0] = attr_on >> n & 1; return 1; case GL_VERTEX_ATTRIB_ARRAY_SIZE: o[0] = a->size ? a->size : 4; return 1; case GL_VERTEX_ATTRIB_ARRAY_STRIDE: o[0] = a->stride; return 1;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE: o[0] = a->type ? a->type : GL_FLOAT; return 1; case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: o[0] = attr[n].unit; return 1; case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: o[0] = a->buf ? a->buf->id : 0; return 1; } fail(GL_INVALID_ENUM); return 0;
}
API void glGetVertexAttribfv(GLuint n, GLenum p, GLfloat* v) { double o[4]; int k = get_attribute(n, p, o); while (k--) v[k] = (float)o[k]; }
API void glGetVertexAttribdv(GLuint n, GLenum p, GLdouble* v) { double o[4]; int k = get_attribute(n, p, o); while (k--) v[k] = o[k]; }
API void glGetVertexAttribiv(GLuint n, GLenum p, GLint* v) { double o[4]; int k = get_attribute(n, p, o); while (k--) v[k] = (GLint)o[k]; }
static void extra_element(int i, Extra* x) {
    x->id = i;
    for (int u = 0; u < XU; u++) if (arr.t[u].on) { float* t = x->tc[u]; t[0] = t[1] = t[2] = 0; t[3] = 1; fetch(&arr.t[u], i, t, 0); }
    if (arr.sec.on) fetch(&arr.sec, i, x->sec, 1); if (arr.fog.on) fetch(&arr.fog, i, &x->fog, 0);
    for (int k = 0; k < 16; k++) if (attr_on >> k & 1) { float* t = x->at[k]; t[0] = t[1] = t[2] = 0; t[3] = 1; fetch(&attr[k].a, ELEMENT(k, i), t, attr[k].unit); }
}

/* ---- textures of all kinds --------------------------------------------------- */
static float byte_to[256];
#ifndef SDGL_EXACT
#define SDGL_EXACT 0
#endif
extern int sdgl_exact;
static int wrap_any(int i, int n, GLenum m) { if (m == GL_REPEAT) { i %= n; return i < 0 ? i + n : i; } if (m == GL_MIRRORED_REPEAT) { int k = 2 * n; i %= k; if (i < 0) i += k; return i < n ? i : k - 1 - i; } if (m == GL_CLAMP_TO_BORDER) return i < 0 || i >= n ? -1 : i; return i < 0 ? 0 : i >= n ? n - 1 : i; }
static void texel_at(const Tex* t, const Level* l, int x, int y, int z, float ref, float k, float* o) {
    if (k == 0) return;
    if (x < 0 || y < 0 || z < 0) { if (t->base == GL_DEPTH_COMPONENT) { float d = t->border[0]; if (t->cmp) d = (float)compare(t->cmpfunc, ref, d); o[0] += d * k; o[1] += d * k; o[2] += d * k; o[3] += k; } else for (int c = 0; c < 4; c++) o[c] += t->border[c] * k; return; }
    uint32_t v = l->px[((size_t)z * (size_t)l->h + (size_t)y) * (size_t)l->w + (size_t)x];
    if (t->base == GL_DEPTH_COMPONENT) { float d; memcpy(&d, &v, 4); if (t->cmp) d = (float)compare(t->cmpfunc, ref, d); if (t->dmode == GL_ALPHA) o[3] += d * k; else { o[0] += d * k; o[1] += d * k; o[2] += d * k; o[3] += t->dmode == GL_INTENSITY ? d * k : k; } return; }
    o[0] += byte_to[v & 255] * k; o[1] += byte_to[v >> 8 & 255] * k; o[2] += byte_to[v >> 16 & 255] * k; o[3] += byte_to[v >> 24] * k;
}
static void sample_level(const Tex* t, const Level* l, int dims, float x, float y, float z, float ref, int linear, float k, float* o) {
    float c[3] = {x, dims > 1 ? y : 0, dims == 3 ? z : 0}; int n[3] = {l->w, l->h, l->d ? l->d : 1}, a[3] = {0}, b[3] = {0}; GLenum m[3] = {t->ws, t->wt, t->wr}; float f[3] = {0};
    for (int i = 0; i < (dims == 4 ? 2 : dims); i++) {
        if (dims == 4) m[i] = GL_CLAMP_TO_EDGE;
        float v = c[i]; if (!(fabsf(v) < 1e9f)) v = 0; if (m[i] == GL_REPEAT) v -= floorf(v); v *= (float)n[i]; if (linear) v -= .5f; if (v < -1e8f) v = -1e8f; if (v > 1e8f) v = 1e8f;
        float w = floorf(v); int j = (int)w; f[i] = linear ? v - w : 0; a[i] = wrap_any(j, n[i], m[i]); b[i] = linear ? wrap_any(j + 1, n[i], m[i]) : a[i];
    }
    if (!linear) { texel_at(t, l, a[0], a[1], a[2], ref, k, o); return; }
    for (int i = 0; i < 8; i++) texel_at(t, l, i & 1 ? b[0] : a[0], i & 2 ? b[1] : a[1], i & 4 ? b[2] : a[2], ref, k * (i & 1 ? f[0] : 1 - f[0]) * (i & 2 ? f[1] : 1 - f[1]) * (i & 4 ? f[2] : 1 - f[2]), o);
}
static int cube_face(const float* r) { float x = fabsf(r[0]), y = fabsf(r[1]), z = fabsf(r[2]); return x >= y && x >= z ? r[0] < 0 : y >= z ? 2 + (r[1] < 0) : 4 + (r[2] < 0); }
static void cube_at(int face, const float* r, float* o) { float m, a, b; switch (face) { case 0: m = r[0]; a = -r[2]; b = -r[1]; break; case 1: m = -r[0]; a = r[2]; b = -r[1]; break; case 2: m = r[1]; a = r[0]; b = r[2]; break; case 3: m = -r[1]; a = r[0]; b = -r[2]; break; case 4: m = r[2]; a = r[0]; b = -r[1]; break; default: m = -r[2]; a = -r[0]; b = -r[1]; } if (!(m > 1e-20f)) m = 1; o[0] = (a / m + 1) * .5f; o[1] = (b / m + 1) * .5f; }
/* Four pixels at once: their neighbours tell how small the texture gets. slope 0: use lod alone. */
static void sample_quad(const Tex* t, int dims, const __m128* at, int slope, const float* more, __m128* out) {
    float c[4][4], q[4][3], o[4][4] = {{0}}; for (int i = 0; i < 3; i++) { float v[4]; _mm_storeu_ps(v, at[i]); for (int k = 0; k < 4; k++) c[k][i] = v[k]; }
    if (!t || !LOW(t)->px) { out[0] = out[1] = out[2] = _mm_setzero_ps(); out[3] = _mm_set1_ps(1); return; }
    const Level* l0 = LOW(t); float base = 0; int face = dims == 4 ? cube_face(c[0]) : 0; for (int k = 0; k < 4; k++) if (dims == 4) { cube_at(face, c[k], q[k]); q[k][2] = 0; } else memcpy(q[k], c[k], 12);
    if (slope) { float n[3] = {(float)l0->w, dims > 1 ? (float)l0->h : 0, dims == 3 ? (float)l0->d : 0}, big = 0; for (int k = 1; k < 3; k++) { float sum = 0; for (int i = 0; i < 3; i++) { float d = (q[k][i] - q[0][i]) * n[i]; sum += d * d; } if (sum > big) big = sum; } base = big > 0 && big < 1e30f ? .5f * log2f(big) : big > 0 ? 100 : -100; }
    int last = last_level(t);
    for (int k = 0; k < 4; k++) {
        float lod = base + (more ? more[k] : 0) + t->bias; int f = 0; if (dims == 4) { f = cube_face(c[k]); cube_at(f, c[k], q[k]); } const Level* l = f && t->more ? &t->more[(f - 1) * LEVELS + t->low] : l0; if (!l->px) { o[k][3] = 1; continue; }
        float ref = c[k][2]; if (t->cmp) ref = ref < 0 ? 0 : ref > 1 ? 1 : ref; if (lod < t->lodmin) lod = t->lodmin; if (lod > t->lodmax) lod = t->lodmax; int mip = t->min != GL_NEAREST && t->min != GL_LINEAR;
        if (lod <= (t->mag == GL_LINEAR && (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR) ? .5f : 0)) { sample_level(t, l, dims, q[k][0], q[k][1], q[k][2], ref, t->mag == GL_LINEAR, 1, o[k]); continue; }
        int linear = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR; if (!mip) { sample_level(t, l, dims, q[k][0], q[k][1], q[k][2], ref, linear, 1, o[k]); continue; }
        if (lod > (float)last) lod = (float)last;
        if (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_NEAREST) { int i = (int)(lod + .5f); if (i > last) i = last; sample_level(t, l[i].px ? &l[i] : l, dims, q[k][0], q[k][1], q[k][2], ref, linear, 1, o[k]); continue; }
        int i = (int)lod; float w = lod - (float)i; sample_level(t, l[i].px ? &l[i] : l, dims, q[k][0], q[k][1], q[k][2], ref, linear, 1 - w, o[k]); if (w > 0 && i < last) sample_level(t, l[i + 1].px ? &l[i + 1] : l, dims, q[k][0], q[k][1], q[k][2], ref, linear, w, o[k]);
    }
    for (int i = 0; i < 4; i++) out[i] = _mm_setr_ps(o[0][i], o[1][i], o[2][i], o[3][i]);
}
static Tex* bound_tex(int unit, int dims) { return unit < 0 || unit >= XU ? 0 : dims == 2 ? cur[unit] : curx[unit][dims == 1 ? 0 : dims - 2]; }
/* A buffer texture: how many numbers a texel has, how many bytes each; kind: 0 whole, 1 whole without sign, 2 of 0 to 1, 3 float. */
static int buffer_format(GLenum f, int* bytes, int* kind) {
    if (f == GL_RGBA32UI) { *bytes = 4; *kind = 1; return 4; }
    static const struct { GLenum f; signed char n, b, k; } t[] = {{GL_R8, 1, 1, 2}, {GL_R16, 1, 2, 2}, {GL_R32F, 1, 4, 3}, {GL_R8I, 1, 1, 0}, {GL_R16I, 1, 2, 0}, {GL_R32I, 1, 4, 0}, {GL_R8UI, 1, 1, 1}, {GL_R16UI, 1, 2, 1}, {GL_R32UI, 1, 4, 1}, {GL_RG8, 2, 1, 2}, {GL_RG16, 2, 2, 2}, {GL_RG32F, 2, 4, 3}, {GL_RG8I, 2, 1, 0}, {GL_RG16I, 2, 2, 0}, {GL_RG32I, 2, 4, 0}, {GL_RG8UI, 2, 1, 1}, {GL_RG16UI, 2, 2, 1}, {GL_RG32UI, 2, 4, 1},
        {GL_RGB32F, 3, 4, 3}, {GL_RGB32I, 3, 4, 0}, {GL_RGB32UI, 3, 4, 1}, {GL_RGBA8, 4, 1, 2}, {GL_RGBA16, 4, 2, 2}, {GL_RGBA32F, 4, 4, 3}, {GL_RGBA8I, 4, 1, 0}, {GL_RGBA16I, 4, 2, 0}, {GL_RGBA32I, 4, 4, 0}, {GL_RGBA8UI, 4, 1, 1}, {GL_RGBA16UI, 4, 2, 1}, {GL_RGBA32UI, 4, 4, 1}};
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (t[i].f == f) { *bytes = t[i].b; *kind = t[i].k; return t[i].n; } return 0;
}
static void buffer_texels(const Tex* t, int size, int bits, const __m128* at, __m128* out) {
    int b = 1, kind = 0, n = t && t->buf && t->buf->data ? buffer_format(t->bufform, &b, &kind) : 0; size_t all = n ? (size ? t->buf->full : t->buf->size) / (size_t)(n * b) : 0; if (size) { out[0] = _mm_set1_ps((float)all); out[1] = out[2] = out[3] = _mm_setzero_ps(); return; }
    float x[4], o[4][4] = {{0}}; _mm_storeu_ps(x, at[0]);
    if (n == 4 && b == 4 && (bits || kind == 3)) {                      /* Minecraft 26's scenery */
        const __m128 none = bits ? _mm_castsi128_ps(_mm_setr_epi32(0, 0, 0, 1)) : _mm_setr_ps(0, 0, 0, 1); __m128 r[4]; for (int k = 0; k < 4; k++) r[k] = x[k] >= 0 && x[k] < (float)all ? _mm_loadu_ps((const float*)(t->buf->data + (size_t)x[k] * 16)) : none;
        _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]); memcpy(out, r, sizeof(r)); return;
    }
    for (int k = 0; k < 4; k++) { if (bits) memcpy(&o[k][3], &(uint32_t){1}, 4); else o[k][3] = 1; if (!(x[k] >= 0 && x[k] < (float)all)) continue; const unsigned char* p = t->buf->data + (size_t)x[k] * (size_t)(n * b);
        for (int i = 0; i < n; i++, p += b) { uint32_t u = 0; memcpy(&u, p, (size_t)b); if (bits && !kind && b < 4) u = (uint32_t)(b == 1 ? (int)(int8_t)u : (int)(int16_t)u); if (kind == 3 || bits) memcpy(&o[k][i], &u, 4); else if (kind) o[k][i] = kind == 1 ? (float)u : (float)u / (b == 1 ? 255.f : 65535.f); else o[k][i] = (float)(b == 1 ? (int)(int8_t)u : b == 2 ? (int)(int16_t)u : (int)u); } }
    for (int i = 0; i < 4; i++) out[i] = _mm_setr_ps(o[0][i], o[1][i], o[2][i], o[3][i]);
}
#define UNPACK(p) _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)(p)), none), none))
/* Four places of one level, repeated or clamped; o: 0 to 255, a pixel in each. */
static void four_texels(const Tex* t, const Level* e, const float* u, const float* v, int linear, __m128* o) {
    const __m128i none = _mm_setzero_si128();
    __m128 X = _mm_loadu_ps(u), Y = _mm_loadu_ps(v); const __m128 plain = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff)), far_ = _mm_set1_ps(1e5f), off = _mm_set1_ps(linear ? .5f : 0);
    X = _mm_sub_ps(_mm_and_ps(_mm_mul_ps(X, _mm_set1_ps((float)e->w)), _mm_cmplt_ps(_mm_and_ps(X, plain), far_)), off); Y = _mm_sub_ps(_mm_and_ps(_mm_mul_ps(Y, _mm_set1_ps((float)e->h)), _mm_cmplt_ps(_mm_and_ps(Y, plain), far_)), off);
    __m128i I = _mm_cvttps_epi32(X), J = _mm_cvttps_epi32(Y); I = _mm_add_epi32(I, _mm_castps_si128(_mm_cmpgt_ps(_mm_cvtepi32_ps(I), X))); J = _mm_add_epi32(J, _mm_castps_si128(_mm_cmpgt_ps(_mm_cvtepi32_ps(J), Y)));
    int is[4], js[4]; float xs[4], ys[4]; _mm_storeu_si128((__m128i*)is, I); _mm_storeu_si128((__m128i*)js, J); _mm_storeu_ps(xs, _mm_sub_ps(X, _mm_cvtepi32_ps(I))); _mm_storeu_ps(ys, _mm_sub_ps(Y, _mm_cvtepi32_ps(J)));
    for (int k = 0; k < 4; k++) { int i = is[k], j = js[k];
        const uint32_t* r0 = e->px + wrap(j, e->h, t->wt) * e->w; int i0 = wrap(i, e->w, t->ws); if (!linear) { o[k] = UNPACK(r0[i0]); continue; }
        const uint32_t* r1 = e->px + wrap(j + 1, e->h, t->wt) * e->w; int i1 = wrap(i + 1, e->w, t->ws); if (r0[i0] == r0[i1] && r0[i0] == r1[i0] && r0[i0] == r1[i1]) { o[k] = UNPACK(r0[i0]); continue; }
        int part_ = (int)(xs[k] * 16384 + .5f); const __m128i m = _mm_set1_epi32((16384 - part_) | part_ << 16);      /* two texels of a row at once, exact to 1/64 */
#define ROW(r) _mm_cvtepi32_ps(_mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)(r)[i0]), _mm_cvtsi32_si128((int)(r)[i1])), none), m))
        __m128 p = ROW(r0), q = ROW(r1); o[k] = _mm_mul_ps(_mm_add_ps(p, _mm_mul_ps(_mm_sub_ps(q, p), _mm_set1_ps(ys[k]))), _mm_set1_ps(1 / 16384.f)); }
#undef ROW
}
/* What sample_quad() does, for a usual texture of two dimensions in a fragment shader. 0: it is not one. */
static int usual_texture(const Tex* t, const __m128* at, __m128* out) {
    if (!t || !LOW(t)->px || t->base == GL_DEPTH_COMPONENT || !(t->ws == GL_REPEAT || t->ws == GL_CLAMP_TO_EDGE || t->ws == GL_CLAMP) || !(t->wt == GL_REPEAT || t->wt == GL_CLAMP_TO_EDGE || t->wt == GL_CLAMP)) return 0;
    const Level* e = LOW(t); float u[4], v[4]; _mm_storeu_ps(u, at[0]); _mm_storeu_ps(v, at[1]); __m128 r[4]; int mip = t->min != GL_NEAREST && t->min != GL_LINEAR, linear = t->mag == GL_LINEAR;
    if (mip || t->min != t->mag) {
        float big = 0; for (int k = 1; k < 3; k++) { float a = (u[k] - u[0]) * (float)e->w, b = (v[k] - v[0]) * (float)e->h, sum = a * a + b * b; if (sum > big) big = sum; }
        float lod = (big > 0 && big < 1e30f ? .5f * log2f(big) : big > 0 ? 100 : -100) + t->bias; if (lod < t->lodmin) lod = t->lodmin; if (lod > t->lodmax) lod = t->lodmax;
        if (lod > (t->mag == GL_LINEAR && (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR) ? .5f : 0)) {
            linear = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR; int last = mip ? last_level(t) : 0; if (lod > (float)last) lod = (float)last;
            if (mip && (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_NEAREST)) { int i = (int)(lod + .5f); if (i > last) i = last; if (e[i].px) e += i; }
            else if (mip) { int i = (int)lod; float part_ = lod - (float)i; const Level* f = i < last && e[i + 1].px ? &e[i + 1] : e; if (e[i].px) e += i;
                if (part_ > 0 && i < last) { __m128 q[4], k_ = _mm_set1_ps(part_); four_texels(t, e, u, v, linear, r); four_texels(t, f, u, v, linear, q); for (int k = 0; k < 4; k++) r[k] = _mm_add_ps(r[k], _mm_mul_ps(_mm_sub_ps(q[k], r[k]), k_)); goto done; } }
        }
    }
    four_texels(t, e, u, v, linear, r);
done:
    _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]); for (int k = 0; k < 4; k++) out[k] = _mm_mul_ps(r[k], _mm_set1_ps(1 / 255.f)); return 1;
}
int sdgl_exact = SDGL_EXACT;      /* for tests: 1 takes the way without these two */
static void shader_texture(void* fragment, int unit, int mode, const __m128* at, __m128* out) {
    if (mode == 2 && fragment && !sdgl_exact && usual_texture(bound_tex(unit, 2), at, out)) return;
    int dims = mode & 7; float m[4]; if (dims == 5) { buffer_texels(unit < 0 || unit >= XU ? 0 : curx[unit][3], mode & 64, mode & 256, at, out); return; } _mm_storeu_ps(m, at[3]); const Tex* t = bound_tex(unit, dims);
    if (mode & 64) { int l = (int)m[0]; const Level* e = t && l >= 0 && l + t->low < LEVELS ? LOW(t) + l : 0; out[0] = _mm_set1_ps(e ? (float)FULL_W(e) : 0); out[1] = _mm_set1_ps(e ? (float)FULL_H(e) : 0); out[2] = _mm_set1_ps(e ? (float)e->d : 0); out[3] = _mm_setzero_ps(); return; }
    int plain_ = t && t->base != GL_DEPTH_COMPONENT;
    if (mode & 128) {                                   /* whole texels */
        float c[3][4], o[4][4] = {{0}}; for (int i = 0; i < 3; i++) _mm_storeu_ps(c[i], at[i]);
        for (int k = 0; k < 4 && t; k++) { int x = (int)c[0][k], y = dims > 1 ? (int)c[1][k] : 0, z = dims == 3 ? (int)c[2][k] : 0, l = (int)m[k]; const Level* e = l >= 0 && l + t->low < LEVELS ? LOW(t) + l : 0; if (e && e->half) { x >>= 1; y >>= 1; } if (e && e->px && x >= 0 && y >= 0 && z >= 0 && x < e->w && y < e->h && z < (e->d ? e->d : 1)) texel_at(t, e, x, y, z, 0, 1, o[k]); }
        for (int i = 0; i < 4; i++) out[i] = _mm_setr_ps(o[0][i], o[1][i], o[2][i], o[3][i]); return;
    }
    if (dims == 2 && !fragment && (!(mode & ~7) || (mode == (2 | 32) && m[0] <= 0 && m[1] <= 0 && m[2] <= 0 && m[3] <= 0)) && plain_ && LOW(t)->px && t->lodmin <= 0 && t->bias <= 0 && (t->ws == GL_REPEAT || t->ws == GL_CLAMP_TO_EDGE || t->ws == GL_CLAMP) && (t->wt == GL_REPEAT || t->wt == GL_CLAMP_TO_EDGE || t->wt == GL_CLAMP)) { /* light maps */
        const Level* e = LOW(t); int linear = t->mag == GL_LINEAR; float u[4], v[4]; _mm_storeu_ps(u, at[0]); _mm_storeu_ps(v, at[1]); __m128 r[4]; const __m128i none = _mm_setzero_si128();
        for (int k = 0; k < 4; k++) { float x = fabsf(u[k]) < 1e5f ? u[k] * (float)e->w : 0, y = fabsf(v[k]) < 1e5f ? v[k] * (float)e->h : 0; if (linear) { x -= .5f; y -= .5f; } float a = floorf(x), b = floorf(y); int i = (int)a, j = (int)b;
            const uint32_t* r0 = e->px + wrap(j, e->h, t->wt) * e->w; int i0 = wrap(i, e->w, t->ws); if (!linear) { r[k] = UNPACK(r0[i0]); continue; }
            const uint32_t* r1 = e->px + wrap(j + 1, e->h, t->wt) * e->w; int i1 = wrap(i + 1, e->w, t->ws); __m128 fx = _mm_set1_ps(x - a), fy = _mm_set1_ps(y - b), p = UNPACK(r0[i0]), q = UNPACK(r1[i0]); p = _mm_add_ps(p, _mm_mul_ps(_mm_sub_ps(UNPACK(r0[i1]), p), fx)); q = _mm_add_ps(q, _mm_mul_ps(_mm_sub_ps(UNPACK(r1[i1]), q), fx)); r[k] = _mm_add_ps(p, _mm_mul_ps(_mm_sub_ps(q, p), fy)); }
        _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]); for (int k = 0; k < 4; k++) out[k] = _mm_mul_ps(r[k], _mm_set1_ps(1 / 255.f)); return;
    }
    if (mode & 8 && t && !t->cmp && t->base == GL_DEPTH_COMPONENT) { Tex c = *t; c.cmp = 1; sample_quad(&c, dims, at, fragment && !(mode & 32), m, out); return; }
    sample_quad(t, dims, at, fragment && !(mode & 32), m, out);
}

/* ---- the state, prepared for drawing --------------------------------------------- */
static struct { int act[V_ALL], n, unit[XU], back, slots; float mvp[16]; Mat inv; } w; static int samples_on; static uint64_t samples;
static Mat inverse(const Mat* a) {
    double m[4][8]; Mat r = identity; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { m[i][j] = a->m[j * 4 + i]; m[i][4 + j] = i == j; }
    for (int c = 0; c < 4; c++) { int p = c; for (int i = c + 1; i < 4; i++) if (fabs(m[i][c]) > fabs(m[p][c])) p = i; if (m[p][c] == 0) return r; for (int j = 0; j < 8; j++) { double x = m[c][j]; m[c][j] = m[p][j]; m[p][j] = x; } double d = m[c][c]; for (int j = 0; j < 8; j++) m[c][j] /= d; for (int i = 0; i < 4; i++) if (i != c) { double k = m[i][c]; for (int j = 0; j < 8; j++) m[i][j] -= k * m[c][j]; } }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r.m[j * 4 + i] = (float)m[i][4 + j]; return r;
}
static Mat turned(const Mat* a) { Mat r; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r.m[i * 4 + j] = a->m[j * 4 + i]; return r; }
static int shines(void) {      /* light that shade_vertex() does not do */
    if (s.twoside) return 1;
    int spec = s.m_spec[0] > 0 || s.m_spec[1] > 0 || s.m_spec[2] > 0 || (s.color_material && s.cm_mode == GL_SPECULAR);
    for (int i = 0; i < 8; i++) if (s.l[i].on) { const Light* l = &s.l[i]; if ((spec && (l->specular[0] > 0 || l->specular[1] > 0 || l->specular[2] > 0)) || l->cutoff != 180 || l->att[0] != 1 || l->att[1] != 0 || l->att[2] != 0) return 1; }
    return 0;
}
static int plain_tex(const Tex* t, GLenum env) { return t->base != GL_ALPHA && t->base != GL_DEPTH_COMPONENT && (env == GL_MODULATE || t->base == GL_RGBA || !t->base) && t->ws != GL_MIRRORED_REPEAT && t->wt != GL_MIRRORED_REPEAT && t->ws != GL_CLAMP_TO_BORDER && t->wt != GL_CLAMP_TO_BORDER; }
static int constant_factor(GLenum f) { return f >= GL_CONSTANT_COLOR && f <= GL_ONE_MINUS_CONSTANT_ALPHA; }
/* Is x the texture and y what came before (or the other way round)? */
static int two_of(const GLenum* a, int u, int unit, int first) { for (int i = 0; i < 2; i++) { GLenum x = a[i], y = a[!i]; if ((x == GL_TEXTURE0 + (GLenum)unit || (x == GL_TEXTURE && u == unit)) && (y == GL_PREVIOUS || (first && y == GL_PRIMARY_COLOR))) return 1; } return 0; }
/* A combiner that only multiplies; its alpha for easy, or -1: something else. unit: whose texture. */
static int multiplies(int u, int unit, int first) {
    const Comb* c = &s.comb[u]; if (c->scale[0] != 1 || c->scale[1] != 1 || c->f[0] != GL_MODULATE || c->op[0][0] != GL_SRC_COLOR || c->op[0][1] != GL_SRC_COLOR || c->op[1][0] != GL_SRC_ALPHA || !two_of(c->src[0], u, unit, first)) return -1;
    GLenum a = c->src[1][0]; if (c->f[1] == GL_MODULATE) return c->op[1][1] == GL_SRC_ALPHA && two_of(c->src[1], u, unit, first) ? 0 : -1;
    return c->f[1] != GL_REPLACE ? -1 : a == GL_PREVIOUS || (first && a == GL_PRIMARY_COLOR) ? 1 : a == GL_TEXTURE0 + (GLenum)unit || (a == GL_TEXTURE && u == unit) ? 2 : -1;
}
static int has_tex(int u) { return s.tex2d[u] && cur[u] && LOW(cur[u])->px; }
/* The combiners of Minecraft 1.8: 1 if the quick way can do them. A hurt creature: unit 1 mixes
   in its constant colour, unit 2 multiplies with the texture of unit 1.
   1.15 and 1.16: unit 2 has the light, unit 1 mixes in the colour of a texture that says how
   hurt a creature is; all corners of a triangle have the same place in it. */
static int is_overlay(void) {
    const Comb* c = &s.comb[1]; if (!has_tex(1) || s.env[1] != GL_COMBINE || c->f[0] != GL_INTERPOLATE || c->src[0][2] != GL_TEXTURE || c->op[0][0] != GL_SRC_COLOR || c->op[0][1] != GL_SRC_COLOR || c->op[0][2] != GL_SRC_ALPHA) return 0;
    if (c->scale[0] != 1 || c->scale[1] != 1 || c->f[1] != GL_REPLACE || c->src[1][0] != GL_PREVIOUS || c->op[1][0] != GL_SRC_ALPHA || !plain_tex(cur[1], GL_REPLACE)) return 0;
    return c->src[0][0] == GL_PREVIOUS && c->src[0][1] == GL_TEXTURE ? 1 : c->src[0][0] == GL_TEXTURE && c->src[0][1] == GL_PREVIOUS ? 2 : 0;
}
static float overlay_place[2]; static int overlay_known;
static void overlay_at(const Vert* v) {
    if (overlay_known && v->t[1][0] == overlay_place[0] && v->t[1][1] == overlay_place[1]) return;
    float t[4] = {v->t[1][0], v->t[1][1], 0, 1}, c[4]; apply(&tx[1][txi[1]], t, c); if (c[3] != 0 && c[3] != 1) { c[0] /= c[3]; c[1] /= c[3]; } memcpy(overlay_place, v->t[1], 8); overlay_known = 1;
    uint32_t p = texel(cur[1], &cur[1]->level[0], c[0], c[1], cur[1]->mag == GL_LINEAR), a = p >> 24; easy.color = (p & 0xffffff) | (easy.overlay == 1 ? 255 - a : a) << 24;
}
/* Once easy_units() has found an overlay. 0: its place changes inside a triangle. */
static int easy_overlay(GLenum mode, const Vert* v, int n) {
    int same = 1, k = mode == GL_QUADS ? 4 : mode == GL_TRIANGLES ? 3 : n; overlay_known = 0; gpu_fetch(&cur[1]->level[0]);
    for (int i = 1; i < n; i++) if (memcmp(v[i].t[1], v[i - 1].t[1], 8)) { if (i % k) return 0; same = 0; }
    easy.tint = 1; easy.each = !same; overlay_at(v); if (same && !(easy.color >> 24)) easy.tint = 0;
    return 1;
}
static int easy_units(void) {
    easy.tint = easy.alpha[0] = easy.alpha[1] = easy.each = 0; easy.from[1] = 1; int on = 0;
    if ((easy.overlay = is_overlay()) || (has_tex(2) && !has_tex(1))) { if (s.genon[1]) return 0; easy.from[1] = 2; }
    for (int u = 0; u < XU; u++) if (has_tex(u)) {
        const Comb* c = &s.comb[u]; int to = !u ? 0 : u == easy.from[1] ? 1 : -1; if (u == 1 && easy.overlay) { on = 1; continue; }
        if (u == 1 && s.env[1] == GL_COMBINE && c->f[0] == GL_INTERPOLATE) {
            if (c->scale[0] != 1 || c->scale[1] != 1 || c->src[0][0] != GL_CONSTANT || c->src[0][1] != GL_PREVIOUS || c->src[0][2] != GL_CONSTANT || c->op[0][0] != GL_SRC_COLOR || c->op[0][1] != GL_SRC_COLOR || c->op[0][2] != GL_SRC_ALPHA || c->f[1] != GL_REPLACE || c->src[1][0] != GL_PREVIOUS || c->op[1][0] != GL_SRC_ALPHA) return 0;
            if (!has_tex(2) || s.env[2] != GL_COMBINE || multiplies(2, 1, 0) != 1 || has_tex(3) || !plain_tex(cur[1], GL_MODULATE)) return 0;
            for (int k = 1; k < 3; k++) if (s.genon[k] || s.texx[k][0] || s.texx[k][1] || s.texx[k][2]) return 0;
            easy.tint = 1; easy.color = gpu_color(s.envc[1], .5f); easy.alpha[1] = 1; return 1;
        }
        if (to < 0 || s.genon[u] || !plain_tex(cur[u], s.env[u] == GL_COMBINE ? GL_MODULATE : s.env[u])) return 0;
        if (s.env[u] == GL_COMBINE && (easy.alpha[to] = multiplies(u, u, !on)) < 0) return 0;
        on = 1;
    }
    return 1;
}
static int wide_needed(GLenum mode, const Vert* v, int n) {
    if (program || samples_on || s.stencil || s.logic || s.colorsum || s.clipon || s.nodraw || (s.fog && s.fogsrc == GL_FOG_COORDINATE)) return 1;
    if (s.blend && (s.beq[0] != GL_FUNC_ADD || s.beq[1] != GL_FUNC_ADD || constant_factor(s.bsrc) || constant_factor(s.bdst) || constant_factor(s.bsrca) || constant_factor(s.bdsta))) return 1;
    for (int u = 0; u < XU; u++) { if (s.texx[u][0] || s.texx[u][1] || s.texx[u][2]) return 1; } if (!easy_units() || (easy.overlay && !easy_overlay(mode, v, n))) return 1;
    if (s.light && shines()) return 1;
    return mode == GL_POINTS && (s.sprite || s.patt[0] != 1 || s.patt[1] != 0 || s.patt[2] != 0);
}
static void put_reg(__m128* r, const float* v, int n) { for (int i = 0; i < n; i++) r[i] = _mm_set1_ps(v[i]); }
/* gl_ uniforms: the numbers of the state in the order of the declarations in glsl.c. */
static void built_in(const GlslVar* q, __m128* r, int size) {
    float f[256]; const char* n = q->name + 3; int k = 0; memset(f, 0, sizeof(f));
#define GIVE4(v) do { memcpy(f + k, v, 16); k += 4; } while (0)
    const char* m = strstr(n, "Matrix");
    if (m && strcmp(n, "NormalMatrix")) {
        int inv = !strncmp(m + 6, "Inverse", 7), tr = strstr(m, "Transpose") != 0, tex = !strncmp(n, "Texture", 7), proj = !strncmp(n, "Proj", 4), both_ = !strncmp(n, "ModelViewP", 10);
        for (int u = 0; u < (tex ? XU : 1); u++) { Mat a = tex ? tx[u][txi[u]] : proj ? pr[pri] : both_ ? both : mv[mvi]; if (inv) a = inverse(&a); if (tr) a = turned(&a); memcpy(f + k, a.m, 64); k += 16; }
    } else if (m) { for (int c = 0; c < 3; c++) for (int i = 0; i < 3; i++) f[c * 3 + i] = w.inv.m[i * 4 + c]; }
    else if (!strcmp(n, "NormalScale")) { const float* a = w.inv.m; float l = sqrtf(a[2] * a[2] + a[6] * a[6] + a[10] * a[10]); f[0] = l > 0 ? 1 / l : 1; }
    else if (!strcmp(n, "DepthRange")) { f[0] = s.near_; f[1] = s.far_; f[2] = s.far_ - s.near_; }
    else if (!strcmp(n, "Fog")) { GIVE4(s.fogc); f[4] = s.fogd; f[5] = s.fogs; f[6] = s.foge; f[7] = s.foge != s.fogs ? 1 / (s.foge - s.fogs) : 0; }
    else if (!strcmp(n, "LightSource")) for (int i = 0; i < 8; i++) {
        const Light* l = &s.l[i]; float d[3] = {l->pos[0], l->pos[1], l->pos[2]}, len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); GIVE4(l->ambient); GIVE4(l->diffuse); GIVE4(l->specular); GIVE4(l->pos);
        if (len > 0) for (int j = 0; j < 3; j++) d[j] /= len; d[2] += 1; len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (int j = 0; j < 3; j++) f[k + j] = len > 0 ? d[j] / len : 0; f[k + 3] = 1; k += 4;
        memcpy(f + k, l->dir, 12); f[k + 3] = l->exponent; f[k + 4] = l->cutoff; f[k + 5] = l->cutoff == 180 ? -1 : cosf(l->cutoff * 0.017453292519943295f); memcpy(f + k + 6, l->att, 12); k += 9;
    } else if (!strcmp(n, "LightModel")) GIVE4(s.scene);
    else if (strstr(n, "LightModelProduct")) { for (int i = 0; i < 4; i++) f[i] = s.m_emi[i] + s.m_amb[i] * s.scene[i]; f[3] = s.m_dif[3]; }
    else if (strstr(n, "LightProduct")) for (int i = 0; i < 8; i++) { for (int j = 0; j < 4; j++) { f[k + j] = s.l[i].ambient[j] * s.m_amb[j]; f[k + 4 + j] = s.l[i].diffuse[j] * s.m_dif[j]; f[k + 8 + j] = s.l[i].specular[j] * s.m_spec[j]; } k += 12; }
    else if (strstr(n, "Material")) { GIVE4(s.m_emi); GIVE4(s.m_amb); GIVE4(s.m_dif); GIVE4(s.m_spec); f[k] = s.shine; }
    else if (!strcmp(n, "Point")) { f[0] = s.ps; f[1] = s.pmin; f[2] = s.pmax; f[3] = s.pfade; memcpy(f + 4, s.patt, 12); }
    else if (!strcmp(n, "ClipPlane")) memcpy(f, s.clipp, sizeof(s.clipp)); else if (!strcmp(n, "TextureEnvColor")) memcpy(f, s.envc, sizeof(s.envc));
    else if (strstr(n, "Plane")) { int c = n[strlen(n) - 1]; c = c == 'S' ? 0 : c == 'T' ? 1 : c == 'R' ? 2 : 3; for (int u = 0; u < XU; u++) GIVE4(n[0] == 'E' ? s.gen[u][c].eye : s.gen[u][c].obj); }
    put_reg(r + q->reg, f, size < 256 ? size : 256);
}
static void use_slots(int slot, int n) { for (int i = 0; i < n; i++) { int k = 0; while (k < w.n && w.act[k] != slot + i) k++; if (k == w.n) w.act[w.n++] = slot + i; } if (slot + n > w.slots) w.slots = slot + n; }
static int unit_dims(int u) { return s.texx[u][2] && curx[u][2] && LOW(curx[u][2])->px ? 4 : s.texx[u][1] && curx[u][1] && LOW(curx[u][1])->px ? 3 : s.tex2d[u] && cur[u] && LOW(cur[u])->px ? 2 : s.texx[u][0] && curx[u][0] && LOW(curx[u][0])->px ? 1 : 0; }
/* What the program reads, as glsl_units() has it; everything if a part of it is not a shader. */
static void units_read(unsigned by[8]) { int all = !(program && program->code[0] && program->code[1]); memset(by, all ? 0xff : 0, 8 * sizeof(by[0])); if (!all) for (int k = 0; k < 2; k++) glsl_units(program->code[k], program->regs[k], by); }
static void wide_start(void) {
    if (byte_to[255] == 0) for (int i = 0; i < 256; i++) byte_to[i] = (float)i / 255.f;
    w.n = 0; w.slots = V_USER; both = mul(&pr[pri], &mv[mvi]); w.inv = inverse(&mv[mvi]);
    unsigned by[8]; units_read(by);
    for (int u = 0; u < XU; u++) { w.unit[u] = unit_dims(u); Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i]) { all[i]->bias = s.lodbias[u] + all[i]->ownbias; } } fetch_units(by);
    if (program && program->code[1]) { for (int i = 0; i < program->ins; i++) if (program->in[i].slot >= 0) use_slots(program->in[i].slot, program->in[i].n); }
    else { use_slots(V_FC, 4); if (s.colorsum || (s.light && s.sepspec)) use_slots(V_FS, 3); if (s.fog) use_slots(V_FOG, 1); for (int u = 0; u < XU; u++) if (w.unit[u]) use_slots(V_TC + 4 * u, 4); }
    if (program) fill_blocks(program);
    if (program) for (int k = 0; k < 2; k++) if (program->code[k]) for (int i = 0; i < program->code[k]->uniforms; i++) if (program->code[k]->uniform[i].builtin) built_in(&program->code[k]->uniform[i], program->regs[k], glsl_size(program->code[k], program->code[k]->uniform[i].t));
}

/* ---- vertices ------------------------------------------------------------------- */
static void light_vertex(const float* eye, const float* n, const float* col, float* out, float* spec) {
    int cm = s.color_material; GLenum m = s.cm_mode; const float *amb = cm && (m == GL_AMBIENT || m == GL_AMBIENT_AND_DIFFUSE) ? col : s.m_amb, *dif = cm && (m == GL_DIFFUSE || m == GL_AMBIENT_AND_DIFFUSE) ? col : s.m_dif, *spe = cm && m == GL_SPECULAR ? col : s.m_spec, *emi = cm && m == GL_EMISSION ? col : s.m_emi; float r[3], sp[3] = {0};
    for (int k = 0; k < 3; k++) r[k] = emi[k] + amb[k] * s.scene[k];
    for (int i = 0; i < 8; i++) if (s.l[i].on) {
        const Light* l = &s.l[i]; float d[3] = {l->pos[0], l->pos[1], l->pos[2]}, att = 1; if (l->pos[3] != 0) for (int k = 0; k < 3; k++) d[k] = d[k] / l->pos[3] - eye[k];
        float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); if (len > 0) for (int k = 0; k < 3; k++) d[k] /= len;
        if (l->pos[3] != 0) { float q = l->att[0] + l->att[1] * len + l->att[2] * len * len; att = q > 0 ? 1 / q : 1; }
        if (l->cutoff != 180) { float g = sqrtf(l->dir[0] * l->dir[0] + l->dir[1] * l->dir[1] + l->dir[2] * l->dir[2]), c = g > 0 ? -(d[0] * l->dir[0] + d[1] * l->dir[1] + d[2] * l->dir[2]) / g : 0; att *= c >= cosf(l->cutoff * 0.017453292519943295f) ? l->exponent == 0 ? 1 : powf(c > 0 ? c : 0, l->exponent) : 0; }
        float nl = d[0] * n[0] + d[1] * n[1] + d[2] * n[2], sh = 0; if (nl < 0) nl = 0;
        if (nl > 0) { float h[3] = {d[0], d[1], d[2] + 1}; if (s.localviewer) { float e = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]); h[2] -= 1; if (e > 0) for (int k = 0; k < 3; k++) h[k] -= eye[k] / e; } float q = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]), nh = q > 0 ? (h[0] * n[0] + h[1] * n[1] + h[2] * n[2]) / q : 0; sh = s.shine == 0 ? 1 : nh > 0 ? powf(nh, s.shine) : 0; }
        for (int k = 0; k < 3; k++) { r[k] += att * (l->ambient[k] * amb[k] + nl * l->diffuse[k] * dif[k]); sp[k] += att * sh * l->specular[k] * spe[k]; }
    }
    for (int k = 0; k < 3; k++) { if (!s.sepspec) { r[k] += sp[k]; sp[k] = 0; } out[k] = clamp01(r[k]); spec[k] = clamp01(sp[k]); } out[3] = clamp01(dif[3]); spec[3] = 0;
}
static void clip_distances(const float* eye, WV* o) { if (s.clipon) for (int i = 0; i < 6; i++) o->v[V_CLIP + i] = s.clipon >> i & 1 ? eye[0] * s.clipp[i][0] + eye[1] * s.clipp[i][1] + eye[2] * s.clipp[i][2] + eye[3] * s.clipp[i][3] : 0; }
static void fixed_vertex(const Vert* v, const Extra* x, WV* o) {
    float eye[4], n[3], c[4]; Out p; apply(&mv[mvi], v->p, eye); position(v, &p); o->x = p.x; o->y = p.y; o->z = p.z; o->w = p.w; memcpy(c, v->own_color ? v->c : s.color, 16);
    const float* m = w.inv.m; for (int i = 0; i < 3; i++) n[i] = v->n[0] * m[i * 4] + v->n[1] * m[i * 4 + 1] + v->n[2] * m[i * 4 + 2];
    if (s.normalize) { float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (l > 0) { n[0] /= l; n[1] /= l; n[2] /= l; } }
    if (s.light) { light_vertex(eye, n, c, o->v + V_FC, o->v + V_FS); if (s.twoside) { float b[3] = {-n[0], -n[1], -n[2]}; light_vertex(eye, b, c, o->v + V_BC, o->v + V_BS); } }
    else { for (int k = 0; k < 4; k++) { o->v[V_FC + k] = clamp01(c[k]); o->v[V_FS + k] = clamp01(x->sec[k]); } }
    o->v[V_FOG] = s.fogsrc == GL_FOG_COORDINATE ? x->fog : fabsf(eye[2]); clip_distances(eye, o);
    float d = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]), q = s.patt[0] + s.patt[1] * d + s.patt[2] * d * d, size = q > 0 ? s.ps / sqrtf(q) : s.ps; o->v[V_PS] = size < s.pmin ? s.pmin : size > s.pmax ? s.pmax : size;
    for (int u = 0; u < XU; u++) if (w.unit[u] || program) {
        float t[4]; memcpy(t, x->tc[u], 16);
        if (s.genon[u]) { float e[3] = {eye[0], eye[1], eye[2]}, r[3], k; if (d > 0) for (int i = 0; i < 3; i++) e[i] /= d; k = 2 * (e[0] * n[0] + e[1] * n[1] + e[2] * n[2]); for (int i = 0; i < 3; i++) r[i] = e[i] - n[i] * k; float mm = 2 * sqrtf(r[0] * r[0] + r[1] * r[1] + (r[2] + 1) * (r[2] + 1));
            for (int i = 0; i < 4; i++) if (s.genon[u] >> i & 1) { const Gen* g = &s.gen[u][i]; switch (g->mode) { case GL_OBJECT_LINEAR: t[i] = v->p[0] * g->obj[0] + v->p[1] * g->obj[1] + v->p[2] * g->obj[2] + v->p[3] * g->obj[3]; break; case GL_SPHERE_MAP: t[i] = i < 2 && mm > 0 ? r[i] / mm + .5f : 0; break; case GL_NORMAL_MAP: t[i] = i < 3 ? n[i] : 0; break; case GL_REFLECTION_MAP: t[i] = i < 3 ? r[i] : 0; break;
                default: t[i] = eye[0] * g->eye[0] + eye[1] * g->eye[1] + eye[2] * g->eye[2] + eye[3] * g->eye[3]; } } }
        apply(&tx[u][txi[u]], t, o->v + V_TC + 4 * u);
    }
}
static void program_vertices(const Vert* v, const Extra* x, WV* o, int n) {
    const GlslShader* c = program->code[0]; __m128* r = program->regs[0];
#define LANES(e) _mm_setr_ps(ONE(0, e), ONE(1, e), ONE(2, e), ONE(3, e))
#define ONE(l, e) ({ const Vert* V_ = &v[(l) < n ? (l) : 0]; const Extra* X_ = &x[(l) < n ? (l) : 0]; (void)V_; (void)X_; (float)(e); })
    for (int i = 0; i < c->inputs; i++) { const GlslVar* q = &c->input[i]; if (!q->builtin) continue; const char* s_ = q->name + 3; __m128* d = r + q->reg;
        if (!strcmp(s_, "Vertex")) for (int k = 0; k < 4; k++) d[k] = LANES(V_->p[k]); else if (!strcmp(s_, "Normal")) for (int k = 0; k < 3; k++) d[k] = LANES(V_->n[k]); else if (!strcmp(s_, "Color")) for (int k = 0; k < 4; k++) d[k] = LANES((V_->own_color ? V_->c : s.color)[k]);
        else if (!strcmp(s_, "SecondaryColor")) for (int k = 0; k < 4; k++) d[k] = LANES(X_->sec[k]); else if (!strcmp(s_, "FogCoord")) d[0] = LANES(X_->fog); else if (!strcmp(s_, "VertexID")) d[0] = LANES(X_->id); else if (!strcmp(s_, "InstanceID")) d[0] = _mm_set1_ps((float)instance); else { int u = s_[13] - '0'; for (int k = 0; k < 4; k++) d[k] = u < XU ? LANES(X_->tc[u][k]) : _mm_set1_ps(k == 3); } }
    for (int i = 0; i < program->atts; i++) { const Att* a = &program->att[i]; for (int m = 0; m < a->t.cols; m++) for (int k = 0; k < a->t.rows; k++) r[a->reg + m * a->t.rows + k] = LANES(X_->at[a->loc + m][k]); }
    (void)glsl_run(c, r, (1 << (n < 4 ? n : 4)) - 1, shader_texture, 0); float f[4];
#define TAKE_LANES(from, member) do { _mm_storeu_ps(f, from); for (int l = 0; l < 4 && l < n; l++) o[l].member = f[l]; } while (0)
    TAKE_LANES(r[program->position], x); TAKE_LANES(r[program->position + 1], y); TAKE_LANES(r[program->position + 2], z); TAKE_LANES(r[program->position + 3], w);
    for (int l = 0; l < 4 && l < n; l++) { memset(o[l].v, 0, V_USER * 4); o[l].v[V_PS] = s.ps; }
    for (int i = 0; i < program->outs; i++) for (int k = 0; k < program->out[i].n; k++) { __m128 q = r[program->out[i].reg + k]; if (program->out[i].slot < V_FOG) q = _mm_min_ps(_mm_max_ps(q, _mm_setzero_ps()), _mm_set1_ps(1)); TAKE_LANES(q, v[program->out[i].slot + k]); }
    if (s.clipon) for (int l = 0; l < 4 && l < n; l++) { float e[4]; if (program->clipvertex >= 0) for (int k = 0; k < 4; k++) { _mm_storeu_ps(f, r[program->clipvertex + k]); e[k] = f[l]; } else apply(&mv[mvi], v[l].p, e); clip_distances(e, &o[l]); }
    if (!s.psize_on) for (int l = 0; l < 4 && l < n; l++) o[l].v[V_PS] = s.ps;
}

/* ---- pixels ------------------------------------------------------------------------ */
static __m128 clamp_ps(__m128 x) { return _mm_min_ps(_mm_max_ps(x, _mm_setzero_ps()), _mm_set1_ps(1)); }
static __m128 lerp(__m128 a, __m128 b, __m128 k) { return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), k)); }
static void combine(int u, const Tex* t, __m128 tex[XU][4], const __m128* first, __m128* c) {
    const __m128 one = _mm_set1_ps(1), *x = tex[u]; __m128 k[4], p[4]; for (int i = 0; i < 4; i++) { k[i] = _mm_set1_ps(s.envc[u][i]); p[i] = c[i]; }
    if (s.env[u] != GL_COMBINE) {
        GLenum b = t->base; int color = b != GL_ALPHA, alpha = b != GL_RGB && b != GL_LUMINANCE && b != GL_DEPTH_COMPONENT;
        for (int i = 0; i < 3 && color; i++) switch (s.env[u]) { case GL_REPLACE: c[i] = x[i]; break; case GL_DECAL: c[i] = alpha ? lerp(p[i], x[i], x[3]) : x[i]; break; case GL_ADD: c[i] = clamp_ps(_mm_add_ps(p[i], x[i])); break; case GL_BLEND: c[i] = lerp(p[i], k[i], x[i]); break; default: c[i] = _mm_mul_ps(p[i], x[i]); }
        if (alpha) switch (s.env[u]) { case GL_REPLACE: c[3] = x[3]; break; case GL_DECAL: break; case GL_BLEND: if (b == GL_INTENSITY) { c[3] = lerp(p[3], k[3], x[3]); break; } c[3] = _mm_mul_ps(p[3], x[3]); break; case GL_ADD: if (b == GL_INTENSITY) { c[3] = clamp_ps(_mm_add_ps(p[3], x[3])); break; } /* fall through */ default: c[3] = _mm_mul_ps(p[3], x[3]); }
        return;
    }
    const Comb* q = &s.comb[u];
    for (int part = 0; part < 2; part++) {
        __m128 a[3][4], r[4]; int from = part ? 3 : 0, to = part ? 4 : 3; if (part && q->f[0] == GL_DOT3_RGBA) break;
        for (int i = 0; i < 3; i++) { GLenum src = q->src[part][i], op = q->op[part][i]; const __m128* v = src == GL_TEXTURE ? x : src == GL_CONSTANT ? k : src == GL_PRIMARY_COLOR ? first : src >= GL_TEXTURE0 && src < GL_TEXTURE0 + XU ? tex[src - GL_TEXTURE0] : p;
            for (int j = from; j < to; j++) { __m128 z = v[op == GL_SRC_ALPHA || op == GL_ONE_MINUS_SRC_ALPHA ? 3 : j]; a[i][j] = op == GL_ONE_MINUS_SRC_COLOR || op == GL_ONE_MINUS_SRC_ALPHA ? _mm_sub_ps(one, z) : z; } }
        const __m128 half = _mm_set1_ps(.5f), scale = _mm_set1_ps(q->scale[part]);
        if (!part && (q->f[0] == GL_DOT3_RGB || q->f[0] == GL_DOT3_RGBA)) { __m128 d = _mm_setzero_ps(); for (int j = 0; j < 3; j++) d = _mm_add_ps(d, _mm_mul_ps(_mm_sub_ps(a[0][j], half), _mm_sub_ps(a[1][j], half))); d = clamp_ps(_mm_mul_ps(_mm_mul_ps(d, _mm_set1_ps(4)), scale)); c[0] = c[1] = c[2] = d; if (q->f[0] == GL_DOT3_RGBA) c[3] = d; continue; }
        for (int j = from; j < to; j++) { switch (q->f[part]) { case GL_REPLACE: r[j] = a[0][j]; break; case GL_ADD: r[j] = _mm_add_ps(a[0][j], a[1][j]); break; case GL_ADD_SIGNED: r[j] = _mm_sub_ps(_mm_add_ps(a[0][j], a[1][j]), half); break; case GL_INTERPOLATE: r[j] = lerp(a[1][j], a[0][j], a[2][j]); break; case GL_SUBTRACT: r[j] = _mm_sub_ps(a[0][j], a[1][j]); break; default: r[j] = _mm_mul_ps(a[0][j], a[1][j]); } c[j] = clamp_ps(_mm_mul_ps(r[j], scale)); }
    }
}
static __m128 fog_factor(__m128 z) { float f[4]; _mm_storeu_ps(f, z); for (int i = 0; i < 4; i++) f[i] = clamp01(s.fogmode == GL_LINEAR ? s.foge != s.fogs ? (s.foge - f[i]) / (s.foge - s.fogs) : 0 : s.fogmode == GL_EXP ? expf(-s.fogd * f[i]) : expf(-(s.fogd * f[i]) * (s.fogd * f[i]))); return _mm_loadu_ps(f); }
static float factor_of(GLenum f, const float* a, const float* d, int k) {
    switch (f) { case GL_ZERO: return 0; case GL_ONE: return 1; case GL_SRC_COLOR: return a[k]; case GL_ONE_MINUS_SRC_COLOR: return 1 - a[k]; case GL_DST_COLOR: return d[k]; case GL_ONE_MINUS_DST_COLOR: return 1 - d[k]; case GL_SRC_ALPHA: return a[3]; case GL_ONE_MINUS_SRC_ALPHA: return 1 - a[3]; case GL_DST_ALPHA: return d[3]; case GL_ONE_MINUS_DST_ALPHA: return 1 - d[3];
    case GL_CONSTANT_COLOR: return s.bconst[k]; case GL_ONE_MINUS_CONSTANT_COLOR: return 1 - s.bconst[k]; case GL_CONSTANT_ALPHA: return s.bconst[3]; case GL_ONE_MINUS_CONSTANT_ALPHA: return 1 - s.bconst[3]; case GL_SRC_ALPHA_SATURATE: return k == 3 ? 1 : a[3] < 1 - d[3] ? a[3] : 1 - d[3]; } return 1;
}
static uint32_t logic(uint32_t a, uint32_t d) { switch (s.logicop) { case GL_CLEAR: return 0; case GL_AND: return a & d; case GL_AND_REVERSE: return a & ~d; case GL_AND_INVERTED: return ~a & d; case GL_NOOP: return d; case GL_XOR: return a ^ d; case GL_OR: return a | d; case GL_NOR: return ~(a | d); case GL_EQUIV: return ~(a ^ d); case GL_INVERT: return ~d; case GL_OR_REVERSE: return a | ~d; case GL_COPY_INVERTED: return ~a; case GL_OR_INVERTED: return ~a | d; case GL_NAND: return ~(a & d); case GL_SET: return ~0u; } return a; }
static unsigned char stencil_op(GLenum op, unsigned char v, int ref) { switch (op) { case GL_ZERO: return 0; case GL_REPLACE: return (unsigned char)ref; case GL_INCR: return v < 255 ? v + 1 : v; case GL_DECR: return v ? v - 1 : v; case GL_INCR_WRAP: return (unsigned char)(v + 1); case GL_DECR_WRAP: return (unsigned char)(v - 1); case GL_INVERT: return (unsigned char)~v; } return v; }
/* One pixel through all the tests; c: 0 to 1, z: 0 to 1. */
static void pixel(int x, int y, float z, float* c) {
    size_t at_ = (size_t)y * (size_t)W + (size_t)x; for (int k = 0; k < 4; k++) c[k] = clamp01(c[k]);
    if (s.alpha && !compare(s.afunc, (float)(int)(c[3] * 255 + .5f), (float)(int)(s.aref * 255 + .5f))) return;
    int deep = !s.depth || compare(s.dfunc, z, zb[at_]);
    if (s.stencil && sb) {
        const Sten* q = &s.sten[w.back]; unsigned char v = sb[at_]; int ok = compare(q->func, (float)((GLuint)q->ref & q->mask & 255), (float)(v & q->mask & 255)); unsigned char n = stencil_op(!ok ? q->fail : !deep ? q->zfail : q->zpass, v, q->ref);
        sb[at_] = (unsigned char)((n & q->wmask) | (v & ~q->wmask)); if (!ok) return;
    }
    if (!deep) return;
    samples++; if (s.depth && s.dmask) zb[at_] = z; if (s.nodraw) return;
    uint32_t old_ = fb[at_], v = 0, m = 0;
    if (s.blend && !s.logic) {
        float d[4], r[4]; for (int k = 0; k < 4; k++) d[k] = byte_to[old_ >> 8 * k & 255];
        for (int k = 0; k < 4; k++) { GLenum e = s.beq[k == 3]; float a = c[k] * factor_of(k == 3 ? s.bsrca : s.bsrc, c, d, k), b = d[k] * factor_of(k == 3 ? s.bdsta : s.bdst, c, d, k); r[k] = clamp01(e == GL_MIN ? (c[k] < d[k] ? c[k] : d[k]) : e == GL_MAX ? (c[k] > d[k] ? c[k] : d[k]) : e == GL_FUNC_SUBTRACT ? a - b : e == GL_FUNC_REVERSE_SUBTRACT ? b - a : a + b); }
        memcpy(c, r, 16);
    }
    for (int k = 0; k < 4; k++) { v |= (uint32_t)(c[k] * 255 + .5f) << 8 * k; if (writes(k)) m |= 0xffu << 8 * k; }
    if (s.logic) v = logic(v, old_); fb[at_] = (v & m) | (old_ & ~m);
}
static int facing;      /* front: 1 */
/* How the pixels of this draw get into the picture. 0: pixel() does it; 1: as they are; else added to the old ones times
   1 - alpha, and 2: as they are, 3: times their alpha; 4: 3 but the alpha itself as it is; 5: by any other two factors.
   out_mask: the bits of a pixel that change. sten_on: 0 no stencil, or one that lets all pass and changes nothing,
   1 it only decides, 2 it changes too. */
static int out_way, sten_on; static uint32_t out_mask;
static int plain_factor(GLenum f) { return f == GL_ZERO || f == GL_ONE || (f >= GL_SRC_COLOR && f <= GL_ONE_MINUS_DST_COLOR); }      /* 0x300 to 0x307 */
static void ways_out(void) {
    out_way = 0; out_mask = 0; sten_on = 0; for (int k = 0; k < 4; k++) if (writes(k)) out_mask |= 0xffu << 8 * k; if (s.nodraw) out_mask = 0;
    if (s.stencil) for (int i = 0; i < 2; i++) { const Sten* q = &s.sten[i]; int keep = !(q->wmask & 255) || (q->fail == GL_KEEP && q->zfail == GL_KEEP && q->zpass == GL_KEEP), n = !keep ? 2 : q->func != GL_ALWAYS; if (n > sten_on) sten_on = n; }
    if (sdgl_exact) { sten_on = s.stencil ? 2 : 0; return; } if (s.alpha || s.logic) return; if (!s.blend) { out_way = 1; return; }
    if (s.beq[0] != GL_FUNC_ADD || s.beq[1] != GL_FUNC_ADD) return;
    if (s.bdst == GL_ONE_MINUS_SRC_ALPHA && s.bdsta == GL_ONE_MINUS_SRC_ALPHA) out_way = s.bsrc == GL_ONE && s.bsrca == GL_ONE ? 2 : s.bsrc == GL_SRC_ALPHA && s.bsrca == GL_SRC_ALPHA ? 3 : s.bsrc == GL_SRC_ALPHA && s.bsrca == GL_ONE ? 4 : 0;
    if (!out_way && plain_factor(s.bsrc) && plain_factor(s.bdst) && plain_factor(s.bsrca) && plain_factor(s.bdsta)) out_way = 5;
}
/* by_factor: x times the factor f for channel k; c, d: the new and the old colors. */
static __m128 by_factor(__m128 x, GLenum f, const __m128* c, const __m128* d, int k) {
    const __m128 one = _mm_set1_ps(1); __m128 v;
    switch (f) { case GL_ZERO: return _mm_setzero_ps(); case GL_ONE: return x; case GL_SRC_COLOR: case GL_ONE_MINUS_SRC_COLOR: v = c[k]; break; case GL_DST_COLOR: case GL_ONE_MINUS_DST_COLOR: v = d[k]; break; case GL_SRC_ALPHA: case GL_ONE_MINUS_SRC_ALPHA: v = c[3]; break; default: v = d[3]; }
    return _mm_mul_ps(x, f == GL_ONE_MINUS_SRC_COLOR || f == GL_ONE_MINUS_DST_COLOR || f == GL_ONE_MINUS_SRC_ALPHA || f == GL_ONE_MINUS_DST_ALPHA ? _mm_sub_ps(one, v) : v);
}
static int bits_of[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
/* Four pixels at once. c: red, green, blue, alpha of each. */
static void pixels_out(int x, int y, int in, const float* z, const __m128* from) {
    const __m128 nil = _mm_setzero_ps(), one = _mm_set1_ps(1), full = _mm_set1_ps(255), half = _mm_set1_ps(.5f); size_t at_ = (size_t)y * (size_t)W + (size_t)x;
    if (s.depth || sten_on) for (int i = 0; i < 4; i++) if (in >> i & 1) {
        size_t a = at_ + (size_t)(i >> 1) * (size_t)W + (size_t)(i & 1); int deep = !s.depth || compare(s.dfunc, z[i], zb[a]);
        if (sten_on && sb) { const Sten* q = &s.sten[w.back]; unsigned char v = sb[a]; int good = compare(q->func, (float)((GLuint)q->ref & q->mask & 255), (float)(v & q->mask & 255));
            if (sten_on > 1) { unsigned char n = stencil_op(!good ? q->fail : !deep ? q->zfail : q->zpass, v, q->ref); sb[a] = (unsigned char)((n & q->wmask) | (v & ~q->wmask)); } if (!good) deep = 0; }
        if (!deep) in &= ~(1 << i); else if (s.depth && s.dmask) zb[a] = z[i];
    }
    samples += (unsigned)bits_of[in]; if (!in || !out_mask) return;
    __m128 c[4]; for (int k = 0; k < 4; k++) c[k] = _mm_min_ps(_mm_max_ps(from[k], nil), one);
    __m128i old_ = _mm_setzero_si128(); uint32_t* r0 = fb + at_; uint32_t p[4] = {0};
    if (out_way > 1 || out_mask != 0xffffffffu) {
        if (out_way > 1 && out_way < 5) { __m128 any = out_way == 2 ? _mm_or_ps(_mm_or_ps(c[0], c[1]), _mm_or_ps(c[2], c[3])) : c[3]; if (!_mm_movemask_ps(_mm_cmpneq_ps(any, nil))) return; }
        if (in == 15) old_ = _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)r0), _mm_loadl_epi64((const __m128i*)(r0 + W)));
        else { for (int i = 0; i < 4; i++) if (in >> i & 1) p[i] = r0[(size_t)(i >> 1) * (size_t)W + (size_t)(i & 1)]; old_ = _mm_loadu_si128((const __m128i*)p); }
    }
    if (out_way > 1) {
        const __m128i low = _mm_set1_epi32(255); const __m128 a = c[3], rest = _mm_sub_ps(one, a);
        __m128 d[4] = {_mm_cvtepi32_ps(_mm_and_si128(old_, low)), _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(old_, 8), low)), _mm_cvtepi32_ps(_mm_and_si128(_mm_srli_epi32(old_, 16), low)), _mm_cvtepi32_ps(_mm_srli_epi32(old_, 24))};
        const __m128 part_ = _mm_set1_ps(1 / 255.f); for (int k = 0; k < 4; k++) d[k] = _mm_mul_ps(d[k], part_);
        if (out_way < 5) for (int k = 0; k < 4; k++) { __m128 v = out_way == 2 || (out_way == 4 && k == 3) ? c[k] : _mm_mul_ps(c[k], a); c[k] = _mm_min_ps(_mm_add_ps(v, _mm_mul_ps(d[k], rest)), one); }
        else { __m128 n[4]; for (int k = 0; k < 4; k++) n[k] = _mm_min_ps(_mm_add_ps(by_factor(c[k], k == 3 ? s.bsrca : s.bsrc, c, d, k), by_factor(d[k], k == 3 ? s.bdsta : s.bdst, c, d, k)), one); memcpy(c, n, sizeof(n)); }
    }
#define BYTE_OF(k) _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(c[k], full), half))
    __m128i v = _mm_or_si128(_mm_or_si128(BYTE_OF(0), _mm_slli_epi32(BYTE_OF(1), 8)), _mm_or_si128(_mm_slli_epi32(BYTE_OF(2), 16), _mm_slli_epi32(BYTE_OF(3), 24)));
#undef BYTE_OF
    if (out_mask != 0xffffffffu) { __m128i m = _mm_set1_epi32((int)out_mask); v = _mm_or_si128(_mm_and_si128(v, m), _mm_andnot_si128(m, old_)); }
    if (in == 15) { _mm_storel_epi64((__m128i*)r0, v); _mm_storel_epi64((__m128i*)(r0 + W), _mm_unpackhi_epi64(v, v)); return; }
    _mm_storeu_si128((__m128i*)p, v); for (int i = 0; i < 4; i++) if (in >> i & 1) r0[(size_t)(i >> 1) * (size_t)W + (size_t)(i & 1)] = p[i];
}
static void quad(int x, int y, int cover, float* z, __m128 iw, const __m128* V) {
    __m128 c[4]; int in = cover, own = program && program->code[1];
    if (sten_on == 1 && sb) { const Sten* q = &s.sten[w.back]; float ref = (float)((GLuint)q->ref & q->mask & 255); for (int i = 0; i < 4; i++) if (in >> i & 1 && !compare(q->func, ref, (float)(sb[(size_t)(y + (i >> 1)) * (size_t)W + (size_t)(x + (i & 1))] & q->mask & 255))) in &= ~(1 << i); if (!in) return; }
    if (s.depth && !sten_on && !(own && program->fragdepth >= 0)) { for (int i = 0; i < 4; i++) if (in >> i & 1 && !compare(s.dfunc, z[i], zb[(size_t)(y + (i >> 1)) * (size_t)W + (size_t)(x + (i & 1))])) in &= ~(1 << i); if (!in) return; }
    if (own) {
        __m128* r = program->regs[1];
        for (int i = 0; i < program->ins; i++) { __m128* d = r + program->in[i].reg; int slot = program->in[i].slot;
            if (slot >= 0) for (int k = 0; k < program->in[i].n; k++) d[k] = V[slot + k];
            else if (slot == -3) d[0] = _mm_set1_ps((float)facing); else { d[0] = _mm_setr_ps((float)x + .5f, (float)x + 1.5f, (float)x + .5f, (float)x + 1.5f); d[1] = _mm_setr_ps((float)y + .5f, (float)y + .5f, (float)y + 1.5f, (float)y + 1.5f); if (view < 1) { d[0] = _mm_add_ps(d[0], d[0]); d[1] = _mm_add_ps(d[1], d[1]); } d[2] = _mm_loadu_ps(z); d[3] = iw; } }
        in &= glsl_run(program->code[1], r, 15, shader_texture, r); if (!in) return;
        for (int k = 0; k < 4; k++) c[k] = program->color >= 0 ? r[program->color + k] : _mm_setzero_ps(); if (program->fragdepth >= 0) _mm_storeu_ps(z, clamp_ps(r[program->fragdepth]));
    } else {
        __m128 tex[XU][4], first[4]; for (int k = 0; k < 4; k++) first[k] = c[k] = V[V_FC + k];
        for (int u = 0; u < XU; u++) if (w.unit[u]) { const __m128* t = V + V_TC + 4 * u; __m128 at_[3]; for (int k = 0; k < 3; k++) at_[k] = w.unit[u] == 4 ? t[k] : _mm_div_ps(t[k], t[3]); sample_quad(bound_tex(u, w.unit[u]), w.unit[u], at_, 1, 0, tex[u]); } else for (int k = 0; k < 4; k++) tex[u][k] = _mm_set1_ps(k == 3);
        for (int u = 0; u < XU; u++) if (w.unit[u]) combine(u, bound_tex(u, w.unit[u]), tex, first, c);
        if (s.colorsum || (s.light && s.sepspec)) for (int k = 0; k < 3; k++) c[k] = clamp_ps(_mm_add_ps(c[k], V[V_FS + k]));
        if (s.fog) { __m128 f = fog_factor(V[V_FOG]); for (int k = 0; k < 3; k++) c[k] = lerp(_mm_set1_ps(s.fogc[k]), c[k], f); }
    }
    if (out_way) { pixels_out(x, y, in, z, c); return; } float o[4][4]; __m128 a = c[0], b = c[1], g = c[2], d = c[3]; _MM_TRANSPOSE4_PS(a, b, g, d); _mm_storeu_ps(o[0], a); _mm_storeu_ps(o[1], b); _mm_storeu_ps(o[2], g); _mm_storeu_ps(o[3], d);
    for (int i = 0; i < 4; i++) if (in >> i & 1) pixel(x + (i & 1), y + (i >> 1), z[i], o[i]);
}

/* ---- the short way for pictures in two dimensions ----------------------------------
   A triangle seen straight on, whose colours are the same in all corners, and a shader that only multiplies the texel
   (glsl_texel()): backgrounds, sprites, buttons, copies of whole pictures. One pixel after the other, row by row.
   The colours lie at most 1 of 255 beside those of the long way: places between texels are exact to 1/256. */
#define TEXEL(p) _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)(p)), none), none))
typedef struct { const Level* e; int linear, ws, wt, deep, dfunc, dwrite, way; uint32_t mask; float z;      /* way: out_way, or 5: 4 but the old alpha does not count */
    int squares, none, plain; __m128 k, l, m, q; } Texels;      /* plain: the colour is the texel's, 1: where that is opaque, 2: everywhere */
static __m128 texel_out(const Texels* t, __m128 T) {      /* 0 to 255 */
    __m128 c = _mm_add_ps(t->k, _mm_mul_ps(T, t->l)); if (t->squares) c = _mm_add_ps(c, _mm_mul_ps(_mm_shuffle_ps(T, T, 0xff), _mm_add_ps(t->m, _mm_mul_ps(T, t->q)))); return _mm_min_ps(_mm_max_ps(c, _mm_setzero_ps()), _mm_set1_ps(255));
}
static void texel_row(const Texels* t, uint32_t* o, float* depths, int n, int64_t U, int64_t V, int64_t du, int64_t dv) {
    const Level* e = t->e; const uint32_t* px = e->px; const int w1 = e->w - 1, h1 = e->h - 1, ew = e->w, linear = t->linear, way = t->way; const int plain = t->plain; const __m128i none = _mm_setzero_si128(), keep = _mm_set1_epi32((int)~t->mask), bias = _mm_set1_epi32(32768), back = _mm_set1_epi32(32768 * 256);
    const __m128 part_ = _mm_set1_ps(1 / 255.f), one = _mm_set1_ps(1), fine = _mm_set1_ps(1 / 65536.f); uint32_t last = 0, last_px = 0; int known = 0, solid = 0, masked = t->mask != 0xffffffffu; __m128 last_c = _mm_setzero_ps();
    for (int x = 0; x < n; x++, U += du, V += dv) {
        if (t->deep) { float d = depths[x]; if (!(t->dfunc >> (t->z < d ? 0 : t->z == d ? 1 : 2) & 1)) continue; if (t->dwrite) depths[x] = t->z; }
        samples++; int i = (int)(U >> 32), j = (int)(V >> 32); uint32_t p00, p01, p10, p11; __m128 c;
        if (!linear) { if ((unsigned)i > (unsigned)w1) i = wrap(i, ew, (GLenum)t->ws); if ((unsigned)j > (unsigned)h1) j = wrap(j, e->h, (GLenum)t->wt); p00 = p01 = p10 = p11 = px[(size_t)j * (size_t)ew + (size_t)i]; }
        else if ((unsigned)i < (unsigned)w1 && (unsigned)j < (unsigned)h1) { const uint32_t* r = px + (size_t)j * (size_t)ew + i; p00 = r[0]; p01 = r[1]; p10 = r[ew]; p11 = r[ew + 1]; }
        else { const uint32_t *r0 = px + (size_t)wrap(j, e->h, (GLenum)t->wt) * (size_t)ew, *r1 = px + (size_t)wrap(j + 1, e->h, (GLenum)t->wt) * (size_t)ew; int a = wrap(i, ew, (GLenum)t->ws), b = wrap(i + 1, ew, (GLenum)t->ws); p00 = r0[a]; p01 = r0[b]; p10 = r1[a]; p11 = r1[b]; }
        if (!((p00 ^ p01) | (p10 ^ p11) | (p00 ^ p10))) {
            if (!p00 && t->none) continue;      /* nothing to be seen here */
            if (!known || p00 != last) { known = 1; last = p00; last_c = texel_out(t, TEXEL(p00)); __m128i v = _mm_cvtps_epi32(last_c); v = _mm_packs_epi32(v, v); last_px = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(v, v)); solid = way == 1 || last_px >> 24 == 255; }
            if (solid) { o[x] = masked ? (last_px & t->mask) | (o[x] & ~t->mask) : last_px; continue; } c = last_c;
        } else {
            const int fx = (int)((uint32_t)U >> 24), fy = (int)((uint32_t)V >> 24); const __m128i mx = _mm_set1_epi32((256 - fx) | fx << 16), my = _mm_set1_epi32((256 - fy) | fy << 16);
            __m128i a = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p00), _mm_cvtsi32_si128((int)p01)), none), mx), b = _mm_madd_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)p10), _mm_cvtsi32_si128((int)p11)), none), mx);
            a = _mm_sub_epi32(a, bias); b = _mm_sub_epi32(b, bias); a = _mm_packs_epi32(a, a); b = _mm_packs_epi32(b, b); a = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(a, b), my), back);
            if (plain == 2 || (plain && (p00 & p01 & p10 & p11) >> 24 == 255)) { a = _mm_srli_epi32(_mm_add_epi32(a, bias), 16); a = _mm_packs_epi32(a, a); o[x] = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(a, a)); continue; }
            c = texel_out(t, _mm_mul_ps(_mm_cvtepi32_ps(a), fine));
        }
        const __m128i old_ = _mm_cvtsi32_si128((int)o[x]);
        if (way > 1) { __m128 a = _mm_mul_ps(_mm_shuffle_ps(c, c, 0xff), part_), d = _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(way == 5 ? _mm_and_si128(old_, _mm_set1_epi32(0xffffff)) : old_, none), none)); if (way == 3) c = _mm_mul_ps(c, a); else if (way > 3) c = _mm_mul_ps(c, _mm_shuffle_ps(a, _mm_shuffle_ps(a, one, 0), 0x80)); c = _mm_add_ps(c, _mm_mul_ps(d, _mm_sub_ps(one, a))); }
        __m128i v = _mm_cvtps_epi32(c); v = _mm_packs_epi32(v, v); v = _mm_packus_epi16(v, v); if (masked) v = _mm_or_si128(_mm_andnot_si128(keep, v), _mm_and_si128(keep, old_)); o[x] = (uint32_t)_mm_cvtsi128_si32(v);
    }
}
/* A row of one colour, c (0 to 255), four pixels at a time. */
static void texel_fill(const Texels* t, uint32_t* o, float* depths, int n, __m128 c) {
    float v[4]; _mm_storeu_ps(v, c); const float a = v[3] / 255.f; const int way = t->way; const __m128i none = _mm_setzero_si128(), half = _mm_set1_epi16(128), mask = _mm_set1_epi32((int)t->mask), low = _mm_set1_epi32(way == 5 ? 0xffffff : -1); const __m128 Z = _mm_set1_ps(t->z);
    short s_[8]; for (int k = 0; k < 4; k++) { float x = v[k] * (way == 3 || (way > 3 && k < 3) ? a : 1) * 256 + .5f; s_[k] = s_[k + 4] = (short)(unsigned short)(x > 65280 ? 65280 : x); }
    float rest = way == 1 ? 0 : (1 - a) * 65536 + .5f; const __m128i S = _mm_loadu_si128((const __m128i*)s_), K = _mm_set1_epi16((short)(unsigned short)(rest > 65535 ? 65535 : rest));
    for (int x = 0; x < n; x += 4) {
        uint32_t some[4] = {0}; float deep[4] = {0}; uint32_t* p = o + x; float* d = depths + x; int left = n - x, in = 15; if (left < 4) { in = (1 << left) - 1; for (int i = 0; i < left; i++) { some[i] = p[i]; if (t->deep) deep[i] = d[i]; } p = some; d = deep; }
        __m128i M = _mm_set1_epi32(-1), old_ = _mm_loadu_si128((const __m128i*)p), old_c = _mm_and_si128(old_, low);
        if (t->deep) { __m128 D = _mm_loadu_ps(d), m = _mm_setzero_ps(); if (t->dfunc & 1) m = _mm_or_ps(m, _mm_cmplt_ps(Z, D)); if (t->dfunc & 2) m = _mm_or_ps(m, _mm_cmpeq_ps(Z, D)); if (t->dfunc & 4) m = _mm_or_ps(m, _mm_cmpgt_ps(Z, D)); M = _mm_castps_si128(m); if (t->dwrite) _mm_storeu_ps(d, _mm_or_ps(_mm_and_ps(m, Z), _mm_andnot_ps(m, D))); }
        samples += (unsigned)bits_of[_mm_movemask_ps(_mm_castsi128_ps(M)) & in]; M = _mm_and_si128(M, mask);
        __m128i r = _mm_srli_epi16(_mm_adds_epu16(_mm_adds_epu16(S, _mm_mulhi_epu16(_mm_unpacklo_epi8(none, old_c), K)), half), 8), g = _mm_srli_epi16(_mm_adds_epu16(_mm_adds_epu16(S, _mm_mulhi_epu16(_mm_unpackhi_epi8(none, old_c), K)), half), 8);
        _mm_storeu_si128((__m128i*)p, _mm_or_si128(_mm_and_si128(M, _mm_packus_epi16(r, g)), _mm_andnot_si128(M, old_)));
        if (left < 4) for (int i = 0; i < left; i++) { o[x + i] = some[i]; if (t->deep && t->dwrite) depths[x + i] = deep[i]; }
    }
}
/* A small picture that is one colour all over. */
static int one_colour(const Level* e) { int n = e->w * e->h; if (n > 1024) return 0; for (int i = 1; i < n; i++) if (e->px[i] != e->px[0]) return 0; return 1; }
/* All rows of one. u0, v0: the texel at (px, py) of the picture; ux, uy, vx, vy: how that changes. */
static int texel_rows(Texels* a, const int64_t* X, const int64_t* Y, int y0, int y1, double px, double py, double u0, double v0, double ux, double uy, double vx, double vy) {
    const double off = a->linear ? .5 - 1 / 512. : 0, big = 4294967296.; const int64_t du = (int64_t)(ux * big), dv = (int64_t)(vx * big);
    for (int i = 0; i < 4; i++) { double x = (i & 1 ? ras.x1 : ras.x0) - px, y = (i & 2 ? y1 : y0) - py; if (!(fabs(u0 + ux * x + uy * y) < 1e6) || !(fabs(v0 + vx * x + vy * y) < 1e6)) return 0; }
    { __m128 l = a->l, k = a->k, full = _mm_set1_ps(255); if (a->squares) { l = _mm_add_ps(l, _mm_mul_ps(a->q, full)); k = _mm_add_ps(k, _mm_mul_ps(a->m, full)); } const __m128 sign = _mm_set1_ps(-0.f); l = _mm_andnot_ps(sign, _mm_sub_ps(l, _mm_set1_ps(1))); k = _mm_andnot_ps(sign, k);
      a->plain = a->mask == 0xffffffffu && !_mm_movemask_ps(_mm_or_ps(_mm_cmpgt_ps(l, _mm_set1_ps(1e-4f)), _mm_cmpgt_ps(k, _mm_set1_ps(.01f)))) ? a->way == 1 && !a->squares ? 2 : 1 : 0; }
    const __m128i none = _mm_setzero_si128(); int same = y1 - y0 >= 8 && one_colour(a->e); __m128 c = same ? texel_out(a, TEXEL(a->e->px[0])) : _mm_setzero_ps();
    for (int y = y0; y < y1; y++) {
        int64_t left = ras.x0, right = ras.x1 - 1, cy = ((int64_t)y << 8) + 128;
        for (int i = 0; i < 3 && left <= right; i++) {
            int k = i == 2 ? 0 : i + 1; int64_t ax = X[k] - X[i], ay = Y[k] - Y[i], e_ = ax * (cy - Y[i]) + ay * X[i] - (ay < 0 || (!ay && ax < 0) ? 0 : 1);
            if (!ay) { if (e_ < 0) right = left - 1; continue; }
            if (ay > 0) { int64_t m = (down(e_, ay) - 128) >> 8; if (m < right) right = m; } else { int64_t m = -((down(e_, -ay) + 128) >> 8); if (m > left) left = m; }
        }
        if (left > right) continue; double ox = (double)left + .5 - px, oy = (double)y + .5 - py; size_t at_ = (size_t)y * (size_t)W + (size_t)left;
        if (same) { texel_fill(a, fb + at_, zb + at_, (int)(right - left + 1), c); continue; }
        texel_row(a, fb + at_, zb + at_, (int)(right - left + 1), (int64_t)((u0 + ux * ox + uy * oy - off) * big), (int64_t)((v0 + vx * ox + vy * oy - off) * big), du, dv);
    }
    return 1;
}
#undef TEXEL
/* The same for triangle() of gl.c, when it is that simple: one texture, no fog, no alpha test. */
static int flat_triangle(const Scr* p, const int64_t* X, const int64_t* Y, int y0, int y1, const float* dx, const float* dy, float z, int level_z) {
    if (sdgl_exact || !fast || !ras.t[0] || ras.t[1] || s.fog || s.alpha || (s.depth && !level_z)) return 0; for (int k = 0; k <= A_A; k++) if ((k == A_W || k >= A_R) && (dx[k] != 0 || dy[k] != 0)) return 0;
    const Level* e = ras.l[0]; if (!e->px || e->px == fb) return 0; Texels a; memset(&a, 0, sizeof(a)); a.e = e; a.linear = ras.lin[0]; a.ws = (int)(ras.t[0]->ws == GL_REPEAT ? GL_REPEAT : GL_CLAMP); a.wt = (int)(ras.t[0]->wt == GL_REPEAT ? GL_REPEAT : GL_CLAMP);
    a.deep = s.depth; a.dfunc = 3; a.dwrite = s.dmask; a.z = z; a.mask = 0xffffffffu; a.way = !s.blend ? 1 : s.bsrca == GL_SRC_ALPHA ? 3 : 5; a.none = a.way == 3; const float w0 = 1.f / p->a[A_W];
    float c[4]; for (int k = 0; k < 4; k++) { float v = p->a[A_R + k] * w0; v = v < 0 ? 0 : v > 255 ? 255 : v; c[k] = floorf(v + .5f) / 255.f; } a.l = _mm_loadu_ps(c); const double u = (double)w0 * e->w, v = (double)w0 * e->h;
    return texel_rows(&a, X, Y, y0, y1, p->x, p->y, p->a[A_S0] * u, p->a[A_T0] * v, dx[A_S0] * u, dy[A_S0] * u, dx[A_T0] * v, dy[A_T0] * v);
}
/* V: what is the same in all corners; vary: the others, as wide_triangle() has them. 0: not such a triangle, nothing is drawn. */
static int texel_triangle(const WS* p, const int64_t* X, const int64_t* Y, int y0, int y1, const float* dx, const float* dy, float w0, const __m128* V, const int* vary, int many, float z, int level_z) {
    if (sdgl_exact || !out_way || out_way > 4 || sten_on || !out_mask || program->color < 0 || program->fragdepth >= 0) return 0;
    __m128* r = program->regs[1]; int in[64], slot[64], ins = 0;
    for (int i = 0; i < program->ins; i++) for (int k = 0; k < program->in[i].n; k++) {
        int s_ = program->in[i].slot, v = 0; if (s_ < 0) return 0; s_ += k; while (v < many && w.act[vary[v] - 1] != s_) v++;
        if (v == many) r[program->in[i].reg + k] = V[s_]; else { if (ins == 64) return 0; in[ins] = program->in[i].reg + k; slot[ins++] = vary[v]; }
    }
    GlslTexel g; if (!glsl_texel(program->code[1], r, in, ins, program->color, &g)) return 0;
    const Tex* t = bound_tex(g.unit, 2); if (!t || !LOW(t)->px || t->base == GL_DEPTH_COMPONENT || !(t->ws == GL_REPEAT || t->ws == GL_CLAMP_TO_EDGE || t->ws == GL_CLAMP) || !(t->wt == GL_REPEAT || t->wt == GL_CLAMP_TO_EDGE || t->wt == GL_CLAMP)) return 0;
    const Level* e = LOW(t); if (e->srgb || e->px == fb) return 0; Texels a; memset(&a, 0, sizeof(a)); a.linear = t->mag == GL_LINEAR; int ku = slot[g.u], kv = slot[g.v], mip = t->min != GL_NEAREST && t->min != GL_LINEAR;
    if (mip || t->min != t->mag) {
        if (g.mode & 32) { if (g.level > 0 || t->bias != 0 || t->lodmin > 0) return 0; }
        else {
            float a1 = dx[ku] * w0 * (float)e->w, b1 = dx[kv] * w0 * (float)e->h, a2 = dy[ku] * w0 * (float)e->w, b2 = dy[kv] * w0 * (float)e->h, big = a1 * a1 + b1 * b1; if (a2 * a2 + b2 * b2 > big) big = a2 * a2 + b2 * b2; if (!(big < 1e30f)) return 0;
            float lod = (big > 0 ? .5f * log2f(big) : -100) + t->bias; if (lod < t->lodmin) lod = t->lodmin; if (lod > t->lodmax) lod = t->lodmax;
            if (lod > (t->mag == GL_LINEAR && (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR) ? .5f : 0)) {
                a.linear = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR; int last = mip ? last_level(t) : 0; if (lod > (float)last) lod = (float)last;
                if (mip) { int i = (int)(lod + (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_NEAREST ? .5f : 0)); if (i > last) i = last; if ((t->min == GL_NEAREST_MIPMAP_LINEAR || t->min == GL_LINEAR_MIPMAP_LINEAR) && lod != (float)i) return 0; if (e[i].px) e += i; }
            }
        }
    }
    a.e = e; a.ws = (int)t->ws; a.wt = (int)t->wt; a.way = out_way; a.z = z; a.dfunc = (int)(s.dfunc & 7); a.dwrite = s.dmask; a.deep = s.depth && !(s.dfunc == GL_ALWAYS && !s.dmask); if (a.deep && !level_z) return 0;
    a.k = _mm_mul_ps(_mm_loadu_ps(g.k), _mm_set1_ps(255)); a.l = _mm_loadu_ps(g.l); a.m = _mm_loadu_ps(g.m); a.q = _mm_mul_ps(_mm_loadu_ps(g.q), _mm_set1_ps(1 / 255.f)); int zero_k = 1; for (int i = 0; i < 4; i++) { zero_k &= g.k[i] <= 0; a.squares |= g.m[i] != 0 || g.q[i] != 0; } a.none = zero_k && out_way > 1;
    const double u = (double)w0 * e->w, v = (double)w0 * e->h; a.mask = out_mask;
    return texel_rows(&a, X, Y, y0, y1, p->x, p->y, p->a[ku] * u, p->a[kv] * v, dx[ku] * u, dy[ku] * u, dx[kv] * v, dy[kv] * v);
}

/* ---- triangles. The pixels and depths are those of triangle() in gl.c ------------------------ */
static void wide_triangle(const WS* p, const WS* q, const WS* r) {
    float area = (q->x - p->x) * (r->y - p->y) - (r->x - p->x) * (q->y - p->y); if (!(area != 0) || !isfinite(area)) return;
    if (area < 0) { const WS* t = q; q = r; r = t; area = -area; }
    const WS* v[3] = {p, q, r}; int64_t X[3], Y[3]; for (int i = 0; i < 3; i++) { if (!(fabsf(v[i]->x) <= 1e6f) || !(fabsf(v[i]->y) <= 1e6f)) return; X[i] = lrintf(v[i]->x * 256); Y[i] = lrintf(v[i]->y * 256); }
    int64_t lo = Y[0], hi = Y[0]; for (int i = 1; i < 3; i++) { if (Y[i] < lo) lo = Y[i]; if (Y[i] > hi) hi = Y[i]; }
    int y0 = (int)down(lo + 127, 256), y1 = (int)down(hi + 127, 256) + 1; if (y0 < ras.y0) y0 = ras.y0; if (y1 > ras.y1) y1 = ras.y1; if (y0 >= y1) return;
    int n = w.n + 1; float ia = 1.f / area, ex = q->x - p->x, ey = q->y - p->y, fx = r->x - p->x, fy = r->y - p->y, dx[1 + V_ALL], dy[1 + V_ALL];
    for (int k = 0; k < n; k++) { float a = q->a[k] - p->a[k], b = r->a[k] - p->a[k]; dx[k] = (a * fy - b * ey) * ia; dy[k] = (b * ex - a * fx) * ia; }
    float za = q->z - p->z, zq = r->z - p->z, zx = (za * fy - zq * ey) * ia, zy = (zq * ex - za * fx) * ia, zo = 0; if (s.offset_fill) { float m = fabsf(zx) > fabsf(zy) ? fabsf(zx) : fabsf(zy); zo = m * s.factor + s.units * (1.f / 16777216.f); }
    __m128 V[V_ALL], P0[1 + V_ALL], PX[1 + V_ALL], PY[1 + V_ALL], PQ[1 + V_ALL]; int need_z = s.depth || !program || !program->code[1] || sdgl_exact; if (!need_z) for (int k = 0; k < program->ins; k++) if (program->in[k].slot < 0) need_z = 1;
    for (int k = 0; k < n; k++) { P0[k] = _mm_set1_ps(p->a[k]); PX[k] = _mm_set1_ps(dx[k]); PY[k] = _mm_set1_ps(dy[k]); PQ[k] = _mm_setr_ps(0, dx[k], dy[k], dx[k] + dy[k]); }
    /* flat: seen straight on, as everything in two dimensions is; what is the same in all corners is worked out here. */
    int flat = dx[0] == 0 && dy[0] == 0, many = 0, vary[1 + V_ALL]; const __m128 w0 = _mm_div_ps(_mm_set1_ps(1), P0[0]); for (int k = 1; k < n; k++) if (flat && dx[k] == 0 && dy[k] == 0) V[w.act[k - 1]] = _mm_mul_ps(P0[k], w0); else vary[many++] = k;
    if (flat && program && program->code[1] && texel_triangle(p, X, Y, y0, y1, dx, dy, _mm_cvtss_f32(w0), V, vary, many, p->z + zo, zx == 0 && zy == 0)) return;
    for (int y = y0 & ~1; y < y1; y += 2) {
        const __m128 oy = _mm_set1_ps((float)y + .5f - p->y);
        int64_t L[2], R[2]; float zr[2] = {0};
        for (int j = 0; j < 2; j++) {
            int64_t left = ras.x0, right = ras.x1 - 1, cy = ((int64_t)(y + j) << 8) + 128; if (y + j < y0 || y + j >= y1) right = left - 1;
            for (int i = 0; i < 3 && left <= right; i++) {
                int k = i == 2 ? 0 : i + 1; int64_t ax = X[k] - X[i], ay = Y[k] - Y[i], e = ax * (cy - Y[i]) + ay * X[i] - (ay < 0 || (!ay && ax < 0) ? 0 : 1);
                if (!ay) { if (e < 0) right = left - 1; continue; }
                if (ay > 0) { int64_t m = (down(e, ay) - 128) >> 8; if (m < right) right = m; } else { int64_t m = -((down(e, -ay) + 128) >> 8); if (m > left) left = m; }
            }
            L[j] = left; R[j] = right; if (left <= right) zr[j] = p->z + zx * ((float)left + .5f - p->x) + zy * ((float)(y + j) + .5f - p->y) + zo;
        }
        int64_t from = R[0] < L[0] ? L[1] : R[1] < L[1] ? L[0] : L[0] < L[1] ? L[0] : L[1], to_ = R[0] < L[0] ? R[1] : R[1] < L[1] ? R[0] : R[0] > R[1] ? R[0] : R[1]; if ((R[0] < L[0] && R[1] < L[1]) || from > to_) continue;
        for (int x = (int)from & ~1; x <= to_; x += 2) {
            int cover = 0; float z[4]; if (need_z) { for (int i = 0; i < 4; i++) { int j = i >> 1, px = x + (i & 1); if (px >= L[j] && px <= R[j]) { cover |= 1 << i; z[i] = zr[j]; zr[j] += zx; } else z[i] = p->z + zx * ((float)px + .5f - p->x) + zy * ((float)(y + j) + .5f - p->y) + zo; } }
            else { cover = (x >= L[0] && x <= R[0]) | (x + 1 >= L[0] && x + 1 <= R[0]) << 1 | (x >= L[1] && x <= R[1]) << 2 | (x + 1 >= L[1] && x + 1 <= R[1]) << 3; _mm_storeu_ps(z, _mm_setzero_ps()); }
            if (!cover) continue;
            const __m128 ox = _mm_set1_ps((float)x + .5f - p->x);
#define PLANE(k) _mm_add_ps(_mm_add_ps(_mm_add_ps(P0[k], _mm_mul_ps(PX[k], ox)), _mm_mul_ps(PY[k], oy)), PQ[k])
            __m128 iw = flat ? P0[0] : PLANE(0), ww = flat ? w0 : _mm_div_ps(_mm_set1_ps(1), iw); for (int i = 0; i < many; i++) { int k = vary[i]; V[w.act[k - 1]] = _mm_mul_ps(PLANE(k), ww); }
            quad(x, y, cover, z, iw, V);
        }
    }
}
static WS wide_screen(const WV* o) { WS r; float i = 1.f / o->w; r.x = (o->x * i + 1) * .5f * VP(2) + VP(0); r.y = (o->y * i + 1) * .5f * VP(3) + VP(1); r.z = (o->z * i + 1) * .5f * (s.far_ - s.near_) + s.near_; r.a[0] = i; for (int k = 0; k < w.n; k++) r.a[k + 1] = o->v[w.act[k]] * i; return r; }
static float wide_plane(const WV* o, int i) { switch (i) { case 0: return o->w + o->x; case 1: return o->w - o->x; case 2: return o->w + o->y; case 3: return o->w - o->y; case 4: return o->w + o->z; case 5: return o->w - o->z; } return o->v[V_CLIP + i - 6]; }
static void wide_between(const WV* a, const WV* b, float t, WV* r) { float* x = &r->x; const float *p = &a->x, *q = &b->x; for (int i = 0; i < 4 + w.slots; i++) x[i] = p[i] + (q[i] - p[i]) * t; }
#define PLANES 12
static int plane_on(int i) { return i < 6 || s.clipon >> (i - 6) & 1; }
static void strip(WS a, WS b, float width) {
    float x = b.x - a.x, y = b.y - a.y, l = sqrtf(x * x + y * y); if (l < 1e-6f) { x = 1; y = 0; l = 1; }
    float nx = -y / l * width * .5f, ny = x / l * width * .5f; WS c = a, d = b; a.x += nx; a.y += ny; c.x -= nx; c.y -= ny; b.x += nx; b.y += ny; d.x -= nx; d.y -= ny; wide_triangle(&a, &c, &b); wide_triangle(&b, &c, &d);
}
static void wide_line(const WV* a, const WV* b) {
    WV p = *a, q = *b, t; if (s.shade == GL_FLAT) memcpy(p.v, q.v, 64);
    for (int i = 0; i < PLANES; i++) if (plane_on(i)) { float da = wide_plane(&p, i), db = wide_plane(&q, i); if (da < 0 && db < 0) return; if (da < 0) { wide_between(&p, &q, da / (da - db), &t); p = t; } else if (db < 0) { wide_between(&p, &q, da / (da - db), &t); q = t; } }
    if (p.w <= 0 || q.w <= 0) return; strip(wide_screen(&p), wide_screen(&q), s.lw * view < 1 ? 1 : s.lw * view);
}
static void wide_point(const WV* a) {
    for (int i = 0; i < PLANES; i++) if (plane_on(i) && wide_plane(a, i) < 0) return; if (a->w <= 0) return;
    WS c = wide_screen(a), k[4]; float half = (a->v[V_PS] * view < 1 ? 1 : a->v[V_PS] * view) * .5f;
    for (int i = 0; i < 4; i++) { float u = (float)(i & 1), v = (float)(i >> 1), t = s.pcorner == GL_LOWER_LEFT ? v : 1 - v; k[i] = c; k[i].x += (u * 2 - 1) * half; k[i].y += (v * 2 - 1) * half;
        for (int j = 0; j < w.n; j++) { int slot = w.act[j]; float to_; if (slot == V_PC) to_ = u; else if (slot == V_PC + 1) to_ = t; else if (s.sprite && slot >= V_TC && slot < V_USER && s.replace[(slot - V_TC) / 4]) { int m = (slot - V_TC) & 3; to_ = m == 0 ? u : m == 1 ? t : m == 2 ? 0 : 1; } else continue; k[i].a[j + 1] = to_ * c.a[0]; } }
    wide_triangle(&k[0], &k[1], &k[2]); wide_triangle(&k[2], &k[1], &k[3]);
}
static void wide_polygon(const WV* const* v, int n) {
    static WV t[2][24]; WV* c = t[0]; float area = 0; int out = 63;
    for (int i = 0; i < n; i++) { const WV* o = v[i]; out &= (o->x < -o->w) | (o->x > o->w) << 1 | (o->y < -o->w) << 2 | (o->y > o->w) << 3 | (o->z < -o->w) << 4 | (o->z > o->w) << 5; } if (out) return;
    for (int i = 1; i + 1 < n; i++) { const WV *a = v[0], *b = v[i], *d = v[i + 1]; area += a->x * (b->y * d->w - d->y * b->w) - b->x * (a->y * d->w - d->y * a->w) + d->x * (a->y * b->w - b->y * a->w); }
    facing = (area > 0) == (s.front == GL_CCW); if (s.cull && (s.cullface == GL_FRONT_AND_BACK || (s.cullface == GL_FRONT) == facing)) return;
    w.back = !facing; for (int i = 0; i < n; i++) { memcpy(&c[i], v[i], (size_t)(4 + w.slots) * 4); if (s.shade == GL_FLAT) memcpy(c[i].v, v[n - 1]->v, 64); if (program && program->code[1]) for (int k = 0; k < program->ins; k++) if (program->in[k].flat && program->in[k].slot >= 0) memcpy(c[i].v + program->in[k].slot, v[n - 1]->v + program->in[k].slot, (size_t)program->in[k].n * 4); if (!facing && (program && program->code[0] ? s.ptwoside : s.light && s.twoside)) { memcpy(c[i].v + V_FC, c[i].v + V_BC, 16); memcpy(c[i].v + V_FS, c[i].v + V_BS, 16); } }
    if (s.poly == GL_LINE) { for (int i = 0; i < n; i++) wide_line(&c[i], &c[i + 1 == n ? 0 : i + 1]); w.back = 0; return; }
    if (s.poly == GL_POINT) { for (int i = 0; i < n; i++) wide_point(&c[i]); w.back = 0; return; }
    for (int p = 0; p < PLANES; p++) if (plane_on(p)) {
        int any = 0, m = 0; for (int i = 0; i < n; i++) any |= !(wide_plane(&c[i], p) >= 0); if (!any) continue;
        WV* o = c == t[0] ? t[1] : t[0];
        for (int i = 0; i < n && m < 22; i++) { const WV *a = &c[i], *b = &c[i + 1 == n ? 0 : i + 1]; float da = wide_plane(a, p), db = wide_plane(b, p); if (da >= 0) memcpy(&o[m++], a, (size_t)(4 + w.slots) * 4); if ((da >= 0) != (db >= 0)) wide_between(a, b, da / (da - db), &o[m++]); }
        if (m < 3) { w.back = 0; return; } c = o; n = m;
    }
    static WS k[24]; for (int i = 0; i < n; i++) { if (!(c[i].w > 0)) { w.back = 0; return; } k[i] = wide_screen(&c[i]); }
    for (int i = 1; i + 1 < n; i++) wide_triangle(&k[0], &k[i], &k[i + 1]); w.back = 0;
}
static int soft_ready(void) {      /* drawing in memory begins */
    if (!fb) return 0; if (no_target) { fail(GL_INVALID_FRAMEBUFFER_OPERATION); return 0; }
    if ((s.stencil || s.clearst) && !sb) sb = calloc((size_t)W * (size_t)H, 1);
    if (gpu) { gpu_look(1); if (gpu) soft_ahead = 1; } return 1;
}
unsigned sdgl_wide;      /* times that the slow way was taken */
/* A small part of a framebuffer object, such as one moving picture in Minecraft's texture of 2048 x 2048:
   only this part comes from the card and goes back. */
static struct { int on, x0, y0, x1, y1; } part;
static void part_move(uint32_t card, void* mem, int out) {
    if (card >= gpu->size) return;
    int x = part.x0 & ~3, n = (((part.x1 + 3) & ~3) - x) * 4; if (x * 4 + n > W * 4) n = (W - x) * 4;
    for (int y = part.y0; y < part.y1; y++) { size_t o = ((size_t)y * (size_t)W + (size_t)x) * 4; if (out) to_card(card + (uint32_t)o, (char*)mem + o, (size_t)n); else from_card(card + (uint32_t)o, (char*)mem + o, (size_t)n); }
}
/* o: the corners. 1: this draw goes this way, and memory has what it needs. */
static int part_begin(GLenum mode, const WV* o, int n) {
    part.on = 0; if (!gpu || !window.away || soft_ahead || (W & 3) || W * H <= 4096 || s.stencil || s.poly != GL_FILL || mode < GL_TRIANGLES) return 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) { if (!(o[i].w > 1e-6f)) return 0; float x = (o[i].x / o[i].w + 1) * .5f * VP(2) + VP(0), y = (o[i].y / o[i].w + 1) * .5f * VP(3) + VP(1); if (!(fabsf(x) < 1e6f) || !(fabsf(y) < 1e6f)) return 0; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    part.x0 = (int)floorf(x0) - 1; part.y0 = (int)floorf(y0) - 1; part.x1 = (int)ceilf(x1) + 1; part.y1 = (int)ceilf(y1) + 1;
    if (part.x0 < ras.x0) part.x0 = ras.x0; if (part.y0 < ras.y0) part.y0 = ras.y0; if (part.x1 > ras.x1) part.x1 = ras.x1; if (part.y1 > ras.y1) part.y1 = ras.y1; if (part.x0 >= part.x1 || part.y0 >= part.y1) { part.x1 = part.x0; part.y1 = part.y0; }
    if ((int64_t)(part.x1 - part.x0) * (part.y1 - part.y0) * 8 > (int64_t)W * H) return 0;
    if (gpu_flush() || gpu_idle() || !gpu) return 0;
    int was = sdgl_stage(T_READ); (void)was; if (gpu_ahead & 1) part_move(at.color, fb, 0); if (gpu_ahead & 2 && s.depth) part_move(at.depth, zb, 0); (void)sdgl_stage(was);
    return part.on = 1;
}
static void part_end(void) { if (!part.on) return; part.on = 0; if (!gpu) return; int was = sdgl_stage(T_READ); (void)was; part_move(at.color, fb, 1); if (s.depth && s.dmask) part_move(at.depth, zb, 1); (void)sdgl_stage(was); }
#ifdef SDGL_TIMES
#define part_begin(m, o, n) NOTED_INT("part", part_begin(m, o, n))
#define part_end() NOTED("part end", part_end())
/* Per program: how often it goes the slow way in how many cycles, and the length of its shaders, by which one finds them. */
struct SdglSlow { unsigned id, vs, fs, n, w, h, blend, corners; uint64_t t; } sdgl_slows[16]; static void slow_end(uint64_t* t) {
    unsigned id = program ? program->id : 0; int k = 0; while (k < 15 && sdgl_slows[k].n && (sdgl_slows[k].id != id || sdgl_slows[k].w != (unsigned)W)) k++; struct SdglSlow* e = &sdgl_slows[k]; e->id = id; e->n++; e->w = (unsigned)W; e->h = (unsigned)H; e->corners = (unsigned)count; e->t += __builtin_ia32_rdtsc() - *t;
    e->blend = s.blend ? s.bsrc << 16 | s.bdst : 0; e->vs = program && program->part[0] && program->part[0]->text ? (unsigned)strlen(program->part[0]->text) : 0; e->fs = program && program->part[1] && program->part[1]->text ? (unsigned)strlen(program->part[1]->text) : 0; }
#endif
/* What each kind of draw costs, for SDOS_GL_STATS of glx.c. */
static struct Cost { unsigned id, key, w, h, tw, th, filter, draws, corners; uint64_t t, px; } costs[64];
static void cost_add(uint64_t t, uint64_t px, int n, int quick_) {
    const Tex* x = cur[0]; unsigned id = program ? program->id : 0, key = quick_ ? 9 : (unsigned)(out_way | sten_on << 4 | (s.depth ? 256 : 0) | (out_mask == 0xffffffffu ? 0 : 512)), tw = x && LOW(x)->px ? (unsigned)LOW(x)->w : 0; int k = 0;
    while (k < 63 && costs[k].draws && (costs[k].id != id || costs[k].key != key || costs[k].w != (unsigned)W || costs[k].tw != tw)) k++; struct Cost* c = &costs[k]; c->id = id; c->key = key; c->w = (unsigned)W; c->h = (unsigned)H; c->tw = tw; c->th = tw ? (unsigned)LOW(x)->h : 0; c->filter = x ? (unsigned)x->min : 0; c->draws++; c->corners += (unsigned)n; c->t += __builtin_ia32_rdtsc() - t; c->px += px;
}
void sdgl_costs(int pictures) {
    static uint64_t last; uint64_t now = __builtin_ia32_rdtsc(), all = 0; for (int i = 0; i < 64; i++) all += costs[i].t; fprintf(stderr, "GLCOST %d pictures, %.1f M cycles each, drawing %.1f\n", pictures, (double)(now - last) / 1e6 / pictures, (double)all / 1e6 / pictures); last = now;
    for (int r = 0; r < 14; r++) { int b = 0; for (int i = 1; i < 64; i++) if (costs[i].t > costs[b].t) b = i; struct Cost* c = &costs[b]; if (!c->t) break; const Program* p = programs; while (p && p->id != c->id) p = p->next;
        fprintf(stderr, "GLCOST %5.1f%% %6.2f M, %5.1f draws, %6u corners, %8.0f pixels, %5.0f cycles a pixel; program %u (%d) way %u stencil %u%s%s into %ux%d texture %ux%u %x\n", 100. * (double)c->t / (double)(all ? all : 1), (double)c->t / 1e6 / pictures, (double)c->draws / pictures, c->corners / (unsigned)pictures, (double)c->px / pictures, c->px ? (double)c->t / (double)c->px : 0, c->id, p && p->part[1] && p->part[1]->text ? (int)strlen(p->part[1]->text) : 0, c->key & 15, c->key >> 4 & 15, c->key & 256 ? " depth" : "", c->key & 512 ? " mask" : "", c->w, c->h, c->tw, c->th, c->filter); c->t = 0; }
    memset(costs, 0, sizeof(costs));
}
static void wide_draw(GLenum mode, const Vert* v, const Extra* x, int n) {
    sdgl_wide++; uint64_t cost_t = sdgl_costs_on ? __builtin_ia32_rdtsc() : 0, cost_px = samples;
#ifdef SDGL_TIMES
    uint64_t begun_ __attribute__((cleanup(slow_end))) = __builtin_ia32_rdtsc();
#endif
    static WV* o; static Extra* own; static int room_, own_room; if (!fb) return; if (no_target) { fail(GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    if (n > room_) { WV* q = realloc(o, (size_t)n * sizeof(WV)); if (!q) { fail(GL_OUT_OF_MEMORY); return; } o = q; room_ = n; }
    if (!x) { if (n > own_room) { Extra* q = realloc(own, (size_t)n * sizeof(Extra)); if (!q) { fail(GL_OUT_OF_MEMORY); return; } own = q; own_room = n; } for (int i = 0; i < n; i++) { fill_extra(&own[i]); for (int u = 0; u < VU; u++) { own[i].tc[u][0] = v[i].t[u][0]; own[i].tc[u][1] = v[i].t[u][1]; own[i].tc[u][2] = 0; own[i].tc[u][3] = 1; } } x = own; }
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return; wide_start(); w.back = 0; facing = 1; ways_out();
    if (program && program->code[0]) for (int i = 0; i < n; i += 4) program_vertices(v + i, x + i, o + i, n - i); else for (int i = 0; i < n; i++) fixed_vertex(&v[i], &x[i], &o[i]);
    if (!part_begin(mode, o, n) && !soft_ready()) return;
#define P3(a, b, c) do { const WV* q_[] = {&o[a], &o[b], &o[c]}; wide_polygon(q_, 3); } while (0)
#define P4(a, b, c, d) do { const WV* q_[] = {&o[a], &o[b], &o[c], &o[d]}; wide_polygon(q_, 4); } while (0)
    switch (mode) {
    case GL_POINTS: for (int i = 0; i < n; i++) wide_point(&o[i]); break; case GL_LINES: for (int i = 0; i + 1 < n; i += 2) wide_line(&o[i], &o[i + 1]); break;
    case GL_LINE_STRIP: case GL_LINE_LOOP: for (int i = 0; i + 1 < n; i++) wide_line(&o[i], &o[i + 1]); if (mode == GL_LINE_LOOP && n > 2) wide_line(&o[n - 1], &o[0]); break;
    case GL_TRIANGLES: for (int i = 0; i + 2 < n; i += 3) P3(i, i + 1, i + 2); break; case GL_QUADS: for (int i = 0; i + 3 < n; i += 4) P4(i, i + 1, i + 2, i + 3); break;
    case GL_TRIANGLE_STRIP: for (int i = 0; i + 2 < n; i++) { if (i & 1) P3(i + 1, i, i + 2); else P3(i, i + 1, i + 2); } break;
    case GL_TRIANGLE_FAN: case GL_POLYGON: for (int i = 1; i + 1 < n; i++) P3(0, i, i + 1); break; case GL_QUAD_STRIP: for (int i = 0; i + 3 < n; i += 2) P4(i, i + 1, i + 3, i + 2); break;
    default: fail(GL_INVALID_ENUM);
    }
    part_end(); if (sdgl_costs_on) cost_add(cost_t, samples - cost_px, n, 0);
}

/* ---- state that only this way of drawing knows ------------------------------------------- */
API void glStencilFuncSeparate(GLenum face, GLenum f, GLint ref, GLuint mask) { LISTED(glStencilFuncSeparate, (int)face, (int)f, ref, (int)mask); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (face == GL_BACK) == i) { s.sten[i].func = f; s.sten[i].ref = ref < 0 ? 0 : ref > 255 ? 255 : ref; s.sten[i].mask = mask; } }
API void glStencilFunc(GLenum f, GLint ref, GLuint mask) { glStencilFuncSeparate(GL_FRONT_AND_BACK, f, ref, mask); }
API void glStencilOpSeparate(GLenum face, GLenum a, GLenum b, GLenum c) { LISTED(glStencilOpSeparate, (int)face, (int)a, (int)b, (int)c); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (face == GL_BACK) == i) { s.sten[i].fail = a; s.sten[i].zfail = b; s.sten[i].zpass = c; } }
API void glStencilOp(GLenum a, GLenum b, GLenum c) { glStencilOpSeparate(GL_FRONT_AND_BACK, a, b, c); }
API void glStencilMaskSeparate(GLenum face, GLuint m) { LISTED(glStencilMaskSeparate, (int)face, (int)m); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (face == GL_BACK) == i) s.sten[i].wmask = m; }
API void glStencilMask(GLuint m) { glStencilMaskSeparate(GL_FRONT_AND_BACK, m); }
API void glClearStencil(GLint v) { LISTED(glClearStencil, v); s.clearst = v & 255; }
static void clear_stencil(void) { if (!sb && s.clearst) sb = calloc((size_t)W * (size_t)H, 1); if (!sb) return; unsigned m = s.sten[0].wmask & 255; for (int y = ras.y0; y < ras.y1; y++) for (int x = ras.x0; x < ras.x1; x++) { unsigned char* p = &sb[(size_t)y * (size_t)W + (size_t)x]; *p = (unsigned char)(((unsigned)s.clearst & m) | (*p & ~m)); } }
API void glLogicOp(GLenum op) { LISTED(glLogicOp, (int)op); s.logicop = op; }
API void glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { LISTED(glBlendColor, bits(r), bits(g), bits(b), bits(a)); s.bconst[0] = clamp01(r); s.bconst[1] = clamp01(g); s.bconst[2] = clamp01(b); s.bconst[3] = clamp01(a); }
API void glBlendEquationSeparate(GLenum a, GLenum b) { LISTED(glBlendEquationSeparate, (int)a, (int)b); s.beq[0] = a; s.beq[1] = b; }
API void glBlendEquation(GLenum a) { glBlendEquationSeparate(a, a); }
API void glClipPlane(GLenum p, const GLdouble* e) { if (p - GL_CLIP_PLANE0 >= 6) { fail(GL_INVALID_ENUM); return; } LISTED(glClipPlane, (int)p, bits((float)e[0]), bits((float)e[1]), bits((float)e[2]), bits((float)e[3])); Mat i = inverse(&mv[mvi]); for (int k = 0; k < 4; k++) s.clipp[p - GL_CLIP_PLANE0][k] = (float)e[0] * i.m[k * 4] + (float)e[1] * i.m[k * 4 + 1] + (float)e[2] * i.m[k * 4 + 2] + (float)e[3] * i.m[k * 4 + 3]; }
API void glGetClipPlane(GLenum p, GLdouble* e) { if (p - GL_CLIP_PLANE0 < 6) for (int k = 0; k < 4; k++) e[k] = s.clipp[p - GL_CLIP_PLANE0][k]; }
API void glPointParameterfv(GLenum p, const GLfloat* v) { int n = p == GL_POINT_DISTANCE_ATTENUATION; LISTED(glPointParameterfv, (int)p, bits(v[0]), bits(n ? v[1] : 0), bits(n ? v[2] : 0)); switch (p) { case GL_POINT_SIZE_MIN: s.pmin = v[0]; break; case GL_POINT_SIZE_MAX: s.pmax = v[0]; break; case GL_POINT_FADE_THRESHOLD_SIZE: s.pfade = v[0]; break; case GL_POINT_DISTANCE_ATTENUATION: memcpy(s.patt, v, 12); break; case GL_POINT_SPRITE_COORD_ORIGIN: s.pcorner = (GLenum)v[0]; break; default: fail(GL_INVALID_ENUM); } }
API void glPointParameterf(GLenum p, GLfloat v) { float f[3] = {v, 0, 0}; glPointParameterfv(p, f); }
API void glPointParameteri(GLenum p, GLint v) { glPointParameterf(p, (float)v); }
API void glPointParameteriv(GLenum p, const GLint* v) { int n = p == GL_POINT_DISTANCE_ATTENUATION; float f[3] = {(float)v[0], n ? (float)v[1] : 0, n ? (float)v[2] : 0}; glPointParameterfv(p, f); }
API void glDrawBuffer(GLenum b) { LISTED(glDrawBuffer, (int)b); s.nodraw = b == GL_NONE; }
API void glDrawBuffers(GLsizei n, const GLenum* b) { if (n < 0 || n > 1) { fail(GL_INVALID_VALUE); return; } glDrawBuffer(n ? b[0] : GL_NONE); }
API void glReadBuffer(GLenum b) { (void)b; }
API void glSampleCoverage(GLfloat v, GLboolean i) { (void)v; (void)i; }
static void second(float r, float g, float b) { if (rec && !inside) { int v[] = {bits(r), bits(g), bits(b)}; put_call(r_second, 3, v); } if (inside && !extras) start_extra(); s.sec[0] = r; s.sec[1] = g; s.sec[2] = b; }
static void r_second(const int* i) { const float* f = (const float*)i; second(f[0], f[1], f[2]); }
API void glSecondaryColor3f(GLfloat r, GLfloat g, GLfloat b) { second(r, g, b); }
API void glSecondaryColor3d(GLdouble r, GLdouble g, GLdouble b) { second((float)r, (float)g, (float)b); }
API void glSecondaryColor3ub(GLubyte r, GLubyte g, GLubyte b) { second(r / 255.f, g / 255.f, b / 255.f); }
API void glSecondaryColor3b(GLbyte r, GLbyte g, GLbyte b) { second((float)(2 * r + 1) / 255.f, (float)(2 * g + 1) / 255.f, (float)(2 * b + 1) / 255.f); }
static void fog_at(float f) { if (rec && !inside) { int v[] = {bits(f)}; put_call(r_fog_at, 1, v); } if (inside && !extras) start_extra(); s.fogat = f; }
static void r_fog_at(const int* i) { fog_at(*(const float*)i); }
API void glFogCoordf(GLfloat f) { fog_at(f); }
API void glFogCoordd(GLdouble f) { fog_at((float)f); }
API void glSecondaryColorPointer(GLint n, GLenum t, GLsizei st, const void* p) { set(&arr.sec, n, t, st, p); }
API void glFogCoordPointer(GLenum t, GLsizei st, const void* p) { set(&arr.fog, 1, t, st, p); }
API void glTexGenfv(GLenum c, GLenum p, const GLfloat* v) {
    unsigned k = c - GL_S; if (k > 3) { fail(GL_INVALID_ENUM); return; } int n = p != GL_TEXTURE_GEN_MODE; LISTED(glTexGenfv, (int)c, (int)p, bits(v[0]), bits(n ? v[1] : 0), bits(n ? v[2] : 0), bits(n ? v[3] : 0)); Gen* g = &s.gen[s.unit][k];
    if (!n) g->mode = (GLenum)v[0]; else if (p == GL_OBJECT_PLANE) memcpy(g->obj, v, 16); else if (p == GL_EYE_PLANE) { Mat i = inverse(&mv[mvi]); for (int j = 0; j < 4; j++) g->eye[j] = v[0] * i.m[j * 4] + v[1] * i.m[j * 4 + 1] + v[2] * i.m[j * 4 + 2] + v[3] * i.m[j * 4 + 3]; }
}
API void glTexGeni(GLenum c, GLenum p, GLint v) { float f[4] = {(float)v, 0, 0, 0}; if (p == GL_TEXTURE_GEN_MODE) glTexGenfv(c, p, f); else fail(GL_INVALID_ENUM); }
API void glTexGenf(GLenum c, GLenum p, GLfloat v) { glTexGeni(c, p, (GLint)v); }
API void glTexGend(GLenum c, GLenum p, GLdouble v) { glTexGeni(c, p, (GLint)v); }
API void glTexGendv(GLenum c, GLenum p, const GLdouble* v) { float f[4] = {(float)v[0], 0, 0, 0}; if (p != GL_TEXTURE_GEN_MODE) for (int i = 1; i < 4; i++) f[i] = (float)v[i]; glTexGenfv(c, p, f); }
API void glTexGeniv(GLenum c, GLenum p, const GLint* v) { float f[4] = {(float)v[0], 0, 0, 0}; if (p != GL_TEXTURE_GEN_MODE) for (int i = 1; i < 4; i++) f[i] = (float)v[i]; glTexGenfv(c, p, f); }
API void glGetTexGenfv(GLenum c, GLenum p, GLfloat* v) { if (c - GL_S > 3) return; const Gen* g = &s.gen[s.unit][c - GL_S]; if (p == GL_TEXTURE_GEN_MODE) *v = (float)g->mode; else memcpy(v, p == GL_EYE_PLANE ? g->eye : g->obj, 16); }
API void glGetTexGendv(GLenum c, GLenum p, GLdouble* v) { float f[4]; glGetTexGenfv(c, p, f); for (int i = 0; i < (p == GL_TEXTURE_GEN_MODE ? 1 : 4); i++) v[i] = f[i]; }
API void glGetTexGeniv(GLenum c, GLenum p, GLint* v) { float f[4]; glGetTexGenfv(c, p, f); for (int i = 0; i < (p == GL_TEXTURE_GEN_MODE ? 1 : 4); i++) v[i] = (GLint)f[i]; }
/* glTexEnv of a combiner; 0: not one of its names. */
static int combiner(GLenum p, float v) {
    Comb* c = &s.comb[s.unit]; GLenum e = (GLenum)v;
    switch (p) { case GL_COMBINE_RGB: c->f[0] = e; return 1; case GL_COMBINE_ALPHA: c->f[1] = e; return 1; case GL_RGB_SCALE: c->scale[0] = v; return 1; case GL_ALPHA_SCALE: c->scale[1] = v; return 1; }
    if (p >= GL_SRC0_RGB && p <= GL_SRC2_RGB) c->src[0][p - GL_SRC0_RGB] = e; else if (p >= GL_SRC0_ALPHA && p <= GL_SRC2_ALPHA) c->src[1][p - GL_SRC0_ALPHA] = e; else if (p >= GL_OPERAND0_RGB && p <= GL_OPERAND2_RGB) c->op[0][p - GL_OPERAND0_RGB] = e; else if (p >= GL_OPERAND0_ALPHA && p <= GL_OPERAND2_ALPHA) c->op[1][p - GL_OPERAND0_ALPHA] = e; else return 0;
    return 1;
}
API void glGetTexEnvfv(GLenum t, GLenum p, GLfloat* v) {
    const Comb* c = &s.comb[s.unit]; if (t == GL_TEXTURE_FILTER_CONTROL) { *v = s.lodbias[s.unit]; return; } if (t == GL_POINT_SPRITE) { *v = (float)s.replace[s.unit]; return; }
    if (p == GL_TEXTURE_ENV_MODE) *v = (float)s.env[s.unit]; else if (p == GL_TEXTURE_ENV_COLOR) memcpy(v, s.envc[s.unit], 16); else if (p == GL_COMBINE_RGB) *v = (float)c->f[0]; else if (p == GL_COMBINE_ALPHA) *v = (float)c->f[1]; else if (p == GL_RGB_SCALE) *v = c->scale[0]; else if (p == GL_ALPHA_SCALE) *v = c->scale[1];
    else if (p >= GL_SRC0_RGB && p <= GL_SRC2_RGB) *v = (float)c->src[0][p - GL_SRC0_RGB]; else if (p >= GL_SRC0_ALPHA && p <= GL_SRC2_ALPHA) *v = (float)c->src[1][p - GL_SRC0_ALPHA]; else if (p >= GL_OPERAND0_RGB && p <= GL_OPERAND2_RGB) *v = (float)c->op[0][p - GL_OPERAND0_RGB]; else if (p >= GL_OPERAND0_ALPHA && p <= GL_OPERAND2_ALPHA) *v = (float)c->op[1][p - GL_OPERAND0_ALPHA];
}
API void glGetTexEnviv(GLenum t, GLenum p, GLint* v) { float f[4] = {0}; glGetTexEnvfv(t, p, f); if (p == GL_TEXTURE_ENV_COLOR) for (int i = 0; i < 4; i++) v[i] = (GLint)(f[i] * 2147483647.f); else *v = (GLint)f[0]; }

/* ---- textures ------------------------------------------------------------------------------- */
static void image_any(GLenum target, int level, int inner, int width, int h, int d, GLenum f, GLenum t, const void* data, int proxy_) {
    int face, limit = target == GL_TEXTURE_3D || target == GL_PROXY_TEXTURE_3D ? 256 : MAX_TEXTURE, ok = level >= 0 && level < LEVELS && width >= 0 && h >= 0 && d >= 0 && width <= limit && h <= limit && d <= limit; if (proxy_) { proxy.w = ok ? width : 0; proxy.h = ok ? h : 0; proxy.d = ok ? d : 0; return; }
    Tex* x = target_tex(target, &face); if (!ok || !x) { fail(GL_INVALID_VALUE); return; } Level* l = level_of(x, face, level, 1); if (!l) { fail(GL_OUT_OF_MEMORY); return; } int in = fbo_uses(l); if (in) fbo_leave(); l->half = 0;
    size_t n = (size_t)width * (size_t)h * (size_t)d; if (l->w != width || l->h != h || l->d != d || !l->px) { gpu_forget(l); l->from = l->to = 0; free(l->px); l->px = n ? calloc(n, 4) : 0; l->w = l->px ? width : 0; l->h = l->px ? h : 0; l->d = l->px ? d : 0; if (n && !l->px) { fail(GL_OUT_OF_MEMORY); fbo_enter(); return; } }
    l->base = base_of(inner); l->srgb = is_srgb(inner); if (!level && !face) x->base = l->base; if (l->px && l->base == GL_RGB && !data && !unpack_buf) { gpu_changed(l, 0, h); l->stale = 0; fill(l->px, (int)n, 0xff000000u); } up_tex = x; if (l->px) upload_any(l, 0, 0, 0, width, h, d, f, t, unpacked(data)); up_tex = 0; mipmaps(x, face, level); if (in || no_target) fbo_enter();
}
static void sub_any(GLenum target, int level, int x, int y, int z, int width, int h, int d, GLenum f, GLenum t, const void* data) {
    int face; Tex* q = target_tex(target, &face); Level* l = q && level >= 0 && level < LEVELS ? level_of(q, face, level, 0) : 0; if (l) all_there(l);
    if (!l || !l->px || x < 0 || y < 0 || z < 0 || width < 0 || h < 0 || d < 0 || x + width > l->w || y + h > l->h || z + d > (l->d ? l->d : 1)) { fail(GL_INVALID_VALUE); return; } int in = fbo_uses(l); if (in) fbo_leave(); up_tex = q; upload_any(l, x, y, z, width, h, d, f, t, unpacked(data)); up_tex = 0; mipmaps(q, face, level); if (in) fbo_enter();
}
static void copy_any(GLenum target, int level, int dx, int dy, int dz, int x, int y, int width, int h) {
    int face; Tex* q = target_tex(target, &face); Level* l = q && level >= 0 && level < LEVELS ? level_of(q, face, level, 0) : 0; if (!l || !l->px || !fb) return; all_there(l); Fbo* back = fbo_read(); if (no_target) { fbo_to(back); return; } int deep = l->base == GL_DEPTH_COMPONENT; gpu_look(deep); gpu_fetch(l); if (!q->more && !l->slot) l->from = 0; gpu_changed(l, 0, l->h);
    for (int j = 0; j < h; j++) for (int i = 0; i < width; i++) if (x + i >= 0 && x + i < W && y + j >= 0 && y + j < H && dx + i >= 0 && dx + i < l->w && dy + j >= 0 && dy + j < l->h && dz >= 0 && dz < (l->d ? l->d : 1)) { size_t a = (size_t)(y + j) * (size_t)W + (size_t)(x + i); uint32_t v; if (deep) memcpy(&v, &zb[a], 4); else v = to_base(fb[a], l->base); l->px[((size_t)dz * (size_t)l->h + (size_t)(dy + j)) * (size_t)l->w + (size_t)(dx + i)] = v; }
    mipmaps(q, face, level); fbo_to(back);
}
API void glTexImage1D(GLenum t, GLint l, GLint inner, GLsizei width, GLint b, GLenum f, GLenum type, const void* p) { (void)b; image_any(t, l, inner, width, 1, 1, f, type, p, t == GL_PROXY_TEXTURE_1D); }
API void glTexImage3D(GLenum t, GLint l, GLint inner, GLsizei width, GLsizei h, GLsizei d, GLint b, GLenum f, GLenum type, const void* p) { (void)b; image_any(t, l, inner, width, h, d, f, type, p, t == GL_PROXY_TEXTURE_3D); }
API void glTexSubImage1D(GLenum t, GLint l, GLint x, GLsizei width, GLenum f, GLenum type, const void* p) { sub_any(t, l, x, 0, 0, width, 1, 1, f, type, p); }
API void glTexSubImage3D(GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei width, GLsizei h, GLsizei d, GLenum f, GLenum type, const void* p) { sub_any(t, l, x, y, z, width, h, d, f, type, p); }
API void glCopyTexImage1D(GLenum t, GLint l, GLenum inner, GLint x, GLint y, GLsizei width, GLint b) { (void)b; image_any(t, l, (GLint)inner, width, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, 0, 0); copy_any(t, l, 0, 0, 0, x, y, width, 1); }
API void glCopyTexSubImage1D(GLenum t, GLint l, GLint dx, GLint x, GLint y, GLsizei width) { copy_any(t, l, dx, 0, 0, x, y, width, 1); }
API void glCopyTexSubImage3D(GLenum t, GLint l, GLint dx, GLint dy, GLint dz, GLint x, GLint y, GLsizei width, GLsizei h) { copy_any(t, l, dx, dy, dz, x, y, width, h); }
#define NO_FORMAT { fail(GL_INVALID_ENUM); }
API void glCompressedTexImage1D(GLenum a, GLint b, GLenum c, GLsizei d, GLint e, GLsizei f, const void* g) NO_FORMAT
/* Blocks of 4 x 4 pixels: S3TC (DXT1, 3, 5) and RGTC. They are unpacked when they arrive. */
static int block_kind(GLenum f, int* light) {      /* 1: DXT1, 2: DXT1 with alpha, 3: DXT3, 4: DXT5, 5: red, 6: red and green */
    *light = f >= GL_COMPRESSED_SRGB_S3TC_DXT1_EXT && f <= GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT; if (*light) return (int)(f - GL_COMPRESSED_SRGB_S3TC_DXT1_EXT) + 1;
    return f >= GL_COMPRESSED_RGB_S3TC_DXT1_EXT && f <= GL_COMPRESSED_RGBA_S3TC_DXT5_EXT ? (int)(f - GL_COMPRESSED_RGB_S3TC_DXT1_EXT) + 1 : f == GL_COMPRESSED_RED_RGTC1 ? 5 : f == GL_COMPRESSED_RG_RGTC2 ? 6 : 0;
}
static void eight(const unsigned char* p, unsigned char* o) {      /* 16 values between two */
    unsigned a = p[0], b = p[1], v[8] = {a, b}; for (unsigned i = 1; i < 7; i++) v[i + 1] = a > b ? ((7 - i) * a + i * b) / 7 : i < 5 ? ((5 - i) * a + i * b) / 5 : i == 5 ? 0 : 255;
    uint64_t bits_ = 0; memcpy(&bits_, p + 2, 6); for (int i = 0; i < 16; i++) o[i * 4] = (unsigned char)v[bits_ >> 3 * i & 7];
}
static uint32_t* unblocked(int kind, int width, int h, const unsigned char* p) {
    uint32_t* o = malloc((size_t)width * (size_t)h * 4); if (!o) { fail(GL_OUT_OF_MEMORY); return 0; }
    for (int y = 0; y < h; y += 4) for (int x = 0; x < width; x += 4) {
        uint32_t px[16]; unsigned char* b = (unsigned char*)px;
        if (kind > 4) { for (int i = 0; i < 16; i++) px[i] = 0xff000000u; eight(p, b); p += 8; if (kind == 6) { eight(p, b + 1); p += 8; } }
        else {
            const unsigned char* q = p; if (kind > 2) p += 8;
            unsigned c0 = p[0] | (unsigned)p[1] << 8, c1 = p[2] | (unsigned)p[3] << 8, c[4][4]; uint32_t which; memcpy(&which, p + 4, 4); p += 8;
            for (int i = 0; i < 2; i++) { unsigned v = i ? c1 : c0, r = v >> 11, g = v >> 5 & 63, a = v & 31; c[i][0] = r << 3 | r >> 2; c[i][1] = g << 2 | g >> 4; c[i][2] = a << 3 | a >> 2; c[i][3] = 255; }
            for (int k = 0; k < 4; k++) if (c0 > c1 || kind > 2) { c[2][k] = (2 * c[0][k] + c[1][k]) / 3; c[3][k] = (c[0][k] + 2 * c[1][k]) / 3; } else { c[2][k] = (c[0][k] + c[1][k]) / 2; c[3][k] = k == 3 && kind == 1 ? 255 : 0; }
            for (int i = 0; i < 16; i++) { unsigned* v = c[which >> 2 * i & 3]; px[i] = v[0] | v[1] << 8 | v[2] << 16 | v[3] << 24; }
            if (kind == 3) for (int i = 0; i < 16; i++) b[i * 4 + 3] = (unsigned char)((q[i / 2] >> (i & 1) * 4 & 15) * 17); else if (kind == 4) eight(q, b + 3);
        }
        for (int j = 0; j < 4 && y + j < h; j++) memcpy(o + (size_t)(y + j) * (size_t)width + x, px + j * 4, (size_t)(width - x < 4 ? width - x : 4) * 4);
    }
    return o;
}
#ifdef SDGL_COLD
#include "glcold.h"
#endif
/* The numbers of glPixelStore are not for these. */
static void put_blocks(GLenum t, int level, int part, int x, int y, GLenum c, int width, int h, int size, const void* data) {
    int light, kind = block_kind(c, &light); if (!kind) { fail(GL_INVALID_ENUM); return; } if (width < 0 || h < 0 || width > MAX_TEXTURE || h > MAX_TEXTURE || size != (width + 3) / 4 * ((h + 3) / 4) * (kind < 3 || kind == 5 ? 8 : 16) || (part && (x % 4 || y % 4))) { fail(GL_INVALID_VALUE); return; }
    if (unpack_buf && (size_t)data + (size_t)size > unpack_buf->size) { fail(GL_INVALID_OPERATION); return; } const unsigned char* p = unpacked(data);
#ifdef SDGL_COLD
    if (cold_put(t, level, part, x, y, kind, light, width, h, (size_t)size, p)) return;
#endif
    uint32_t* o = p && width && h ? unblocked(kind, width, h, p) : 0;
    int was[] = {up_align, up_row, up_skipr, up_skipp, up_rows, up_images}; Buf* from = unpack_buf; unpack_buf = 0; up_align = 4; up_row = up_skipr = up_skipp = up_rows = up_images = 0;
    if (part) { if (o) sub_any(t, level, x, y, 0, width, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, o); } else image_any(t, level, light ? GL_SRGB8_ALPHA8 : kind == 1 ? GL_RGB8 : GL_RGBA8, width, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, o, 0);
    unpack_buf = from; up_align = was[0]; up_row = was[1]; up_skipr = was[2]; up_skipp = was[3]; up_rows = was[4]; up_images = was[5]; free(o);
}
API void glCompressedTexImage2D(GLenum a, GLint b, GLenum c, GLsizei d, GLsizei e, GLint f, GLsizei g, const void* h) { (void)f; put_blocks(a, b, 0, 0, 0, c, d, e, g, h); }
API void glCompressedTexImage3D(GLenum a, GLint b, GLenum c, GLsizei d, GLsizei e, GLsizei f, GLint g, GLsizei h, const void* i) NO_FORMAT
API void glCompressedTexSubImage1D(GLenum a, GLint b, GLint c, GLsizei d, GLenum e, GLsizei f, const void* g) NO_FORMAT
API void glCompressedTexSubImage2D(GLenum a, GLint b, GLint c, GLint d, GLsizei e, GLsizei f, GLenum g, GLsizei h, const void* i) { put_blocks(a, b, 1, c, d, g, e, f, h, i); }
API void glCompressedTexSubImage3D(GLenum a, GLint b, GLint c, GLint d, GLint e, GLsizei f, GLsizei g, GLsizei h, GLenum i, GLsizei j, const void* k) NO_FORMAT
API void glGetCompressedTexImage(GLenum a, GLint b, void* c) { (void)a; (void)b; (void)c; fail(GL_INVALID_OPERATION); }

/* ---- buffers, queries ------------------------------------------------------------------------- */
static Buf** buffer_place(GLenum t) { switch (t) { case GL_ARRAY_BUFFER: return &array_buf; case GL_ELEMENT_ARRAY_BUFFER: return &index_buf; case GL_PIXEL_PACK_BUFFER: return &pack_buf; case GL_PIXEL_UNPACK_BUFFER: return &unpack_buf; case GL_COPY_READ_BUFFER: return &other_buf[0]; case GL_COPY_WRITE_BUFFER: return &other_buf[1]; case GL_UNIFORM_BUFFER: return &other_buf[2]; case GL_TEXTURE_BUFFER: return &other_buf[3]; case GL_TRANSFORM_FEEDBACK_BUFFER: return &other_buf[4]; case GL_DRAW_INDIRECT_BUFFER: return &other_buf[5]; } fail(GL_INVALID_ENUM); return 0; }
static Buf* buffers; static GLuint next_buffer = 1;
static Buf* buffer(GLuint id) { Buf* b = buffers; while (b && b->id != id) b = b->next; return b; }
static Buf* bound_buffer(GLenum t) { Buf** p = buffer_place(t); if (p && !*p) fail(GL_INVALID_OPERATION); return p ? *p : 0; }
API void glGenBuffers(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) { while (!next_buffer || buffer(next_buffer)) next_buffer++; id[i] = next_buffer++; } }
API void glBindBuffer(GLenum t, GLuint id) { Buf** p = buffer_place(t); if (!p) return; Buf* b = id ? buffer(id) : 0; if (id && !b) { if (!(b = calloc(1, sizeof(*b)))) { fail(GL_OUT_OF_MEMORY); return; } b->id = id; b->usage = GL_STATIC_DRAW; b->next = buffers; buffers = b; } *p = b; }
API GLboolean glIsBuffer(GLuint id) { return id && buffer(id) != 0; }
static void let_go(Array* a, const Buf* b) { if (a->buf == b) { a->buf = 0; a->p = 0; a->on = 0; } }
API void glDeleteBuffers(GLsizei n, const GLuint* id) {
    for (int i = 0; i < n; i++) for (Buf** p = &buffers; *p; p = &(*p)->next) if ((*p)->id == id[i] && id[i]) {
        Buf* b = *p; Buf** all[] = {&array_buf, &index_buf, &pack_buf, &unpack_buf}; for (int k = 0; k < 4; k++) if (*all[k] == b) *all[k] = 0; for (int k = 0; k < 6; k++) if (other_buf[k] == b) other_buf[k] = 0; vao_forget(b);
        for (int k = 0; k < 32; k++) if (block_buf[k].buf == b) block_buf[k].buf = 0; for (int k = 0; k < 256; k++) for (Tex* t = table[k]; t; t = t->next) if (t->buf == b) t->buf = 0;
        let_go(&arr.v, b); let_go(&arr.n, b); let_go(&arr.c, b); let_go(&arr.sec, b); let_go(&arr.fog, b); for (int k = 0; k < XU; k++) let_go(&arr.t[k], b); for (int k = 0; k < 16; k++) { if (attr[k].a.buf == b) { attr[k].a.buf = 0; attr[k].a.p = 0; } if (attr[k].vb == b) { attr[k].vb = 0; attr[k].vo = 0; } }     /* it stays enabled: Minecraft 1.21.5 enables it once and then only gives new buffers */
        for (int j = 0; j < carrs; j++) { let_go(&carr[j].v, b); let_go(&carr[j].n, b); let_go(&carr[j].c, b); let_go(&carr[j].sec, b); let_go(&carr[j].fog, b); for (int k = 0; k < XU; k++) let_go(&carr[j].t[k], b); }
        *p = b->next; buf_new(b); free(b->data); free(b); break;
    }
}
/* Minecraft 26 makes buffers of 64 MiB and fills a few of them: one that is made empty gets its memory as it is written. */
static int hold(Buf* b, size_t end) {
    if (end <= b->size) return 1;
    size_t n = b->size + b->size / 2; if (n < end) n = end; n = (n + 0xfffff) & ~(size_t)0xfffff; if (n > b->full) n = b->full;
    unsigned char* p = realloc(b->data, n); if (!p && n > end) p = realloc(b->data, n = end); if (!p) { fail(GL_OUT_OF_MEMORY); return 0; }
    memset(p + b->size, 0, n - b->size); b->data = p; b->size = n; return 1;
}
API void glBufferData(GLenum t, GLsizeiptr n, const void* data, GLenum usage) { Buf* b = bound_buffer(t); if (!b) return; if (n < 0) { fail(GL_INVALID_VALUE); return; } if ((size_t)n != b->full) buf_new(b); else buf_changed(b); if ((size_t)n != b->full || !b->data) { size_t first = !data && n > 0x100000 ? 0x10000 : (size_t)n; unsigned char* p = malloc(first ? first : 1); if (!p) { fail(GL_OUT_OF_MEMORY); return; } free(b->data); b->data = p; b->size = first; b->full = (size_t)n; } if (data && !hold(b, (size_t)n)) return; if (data) memcpy(b->data, data, (size_t)n); b->usage = usage; b->mapped = 0; }
static int in_buffer(const Buf* b, GLintptr at_, GLsizeiptr n) { if (at_ >= 0 && n >= 0 && (size_t)at_ <= b->full && (size_t)n <= b->full - (size_t)at_) return hold((Buf*)b, (size_t)at_ + (size_t)n); fail(GL_INVALID_VALUE); return 0; }
API void glBufferSubData(GLenum t, GLintptr at_, GLsizeiptr n, const void* data) { Buf* b = bound_buffer(t); if (b && in_buffer(b, at_, n) && n) { buf_wrote(b, (size_t)at_, (size_t)n); memcpy(b->data + at_, data, (size_t)n); } }
API void glGetBufferSubData(GLenum t, GLintptr at_, GLsizeiptr n, void* data) { Buf* b = bound_buffer(t); if (b && in_buffer(b, at_, n) && n) memcpy(data, b->data + at_, (size_t)n); }
API void* glMapBuffer(GLenum t, GLenum access) { Buf* b = bound_buffer(t); if (!b) return 0; if (b->mapped || !b->data) { fail(GL_INVALID_OPERATION); return 0; } if (!hold(b, b->full)) return 0; buf_changed(b); b->mapped = access; return b->data; }
API GLboolean glUnmapBuffer(GLenum t) { Buf* b = bound_buffer(t); if (!b) return 0; if (!b->mapped) { fail(GL_INVALID_OPERATION); return 0; } b->mapped = 0; return 1; }
API void glGetBufferParameteriv(GLenum t, GLenum p, GLint* v) { Buf* b = bound_buffer(t); if (!b) return; switch (p) { case GL_BUFFER_SIZE: *v = (GLint)b->full; break; case GL_BUFFER_USAGE: *v = (GLint)b->usage; break; case GL_BUFFER_ACCESS: *v = (GLint)(b->mapped ? b->mapped : GL_READ_WRITE); break; case GL_BUFFER_MAPPED: *v = b->mapped != 0; break; default: fail(GL_INVALID_ENUM); } }
API void glGetBufferPointerv(GLenum t, GLenum p, void** v) { (void)p; Buf* b = bound_buffer(t); if (b) *v = b->mapped ? b->data : 0; }
typedef struct Query { GLuint id; struct Query* next; uint64_t n; } Query; static Query *queries, *asking, *timing; static GLuint next_query = 1;
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
static Query* make_query(GLuint id);
static Query* query(GLuint id) { Query* q = queries; while (q && q->id != id) q = q->next; return q; }
API void glGenQueries(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) { while (!next_query || query(next_query)) next_query++; id[i] = next_query++; } }
API void glDeleteQueries(GLsizei n, const GLuint* id) { for (int i = 0; i < n; i++) for (Query** p = &queries; *p; p = &(*p)->next) if ((*p)->id == id[i]) { Query* q = *p; if (timing == q) timing = 0; if (asking == q) { asking = 0; samples_on = 0; } *p = q->next; free(q); break; } }
API GLboolean glIsQuery(GLuint id) { return id && query(id) != 0; }
static Query* make_query(GLuint id) { Query* q = query(id); if (!q) { if (!(q = calloc(1, sizeof(*q)))) { fail(GL_OUT_OF_MEMORY); return 0; } q->id = id; q->next = queries; queries = q; } return q; }
API void glBeginQuery(GLenum t, GLuint id) { int time_ = t == GL_TIME_ELAPSED; if (t != GL_SAMPLES_PASSED && !time_) { fail(GL_INVALID_ENUM); return; } if ((time_ ? timing : asking) || !id) { fail(GL_INVALID_OPERATION); return; } Query* q = make_query(id); if (!q) return; if (time_) { timing = q; q->n = now_ns(); return; } asking = q; samples = 0; samples_on = 1; }
API void glEndQuery(GLenum t) { if (t == GL_TIME_ELAPSED && timing) { timing->n = now_ns() - timing->n; timing = 0; return; } if (t != GL_SAMPLES_PASSED) { fail(GL_INVALID_ENUM); return; } if (!asking) { fail(GL_INVALID_OPERATION); return; } asking->n = samples; asking = 0; samples_on = 0; }
API void glGetQueryiv(GLenum t, GLenum p, GLint* v) { (void)t; *v = p == GL_CURRENT_QUERY ? asking ? (GLint)asking->id : 0 : 32; }
API void glGetQueryObjectuiv(GLuint id, GLenum p, GLuint* v) { Query* q = query(id); if (!q || q == asking) { fail(GL_INVALID_OPERATION); return; } *v = p == GL_QUERY_RESULT ? (GLuint)q->n : 1; }
API void glGetQueryObjectiv(GLuint id, GLenum p, GLint* v) { GLuint n = 0; glGetQueryObjectuiv(id, p, &n); *v = n > 0x7fffffff ? 0x7fffffff : (GLint)n; }
API void glDrawRangeElements(GLenum m, GLuint a, GLuint b, GLsizei n, GLenum t, const void* p) { (void)a; (void)b; glDrawElements(m, n, t, p); }
API void glMultiDrawArrays(GLenum m, const GLint* first, const GLsizei* n, GLsizei k) { for (int i = 0; i < k; i++) glDrawArrays(m, first[i], n[i]); }
API void glMultiDrawElements(GLenum m, const GLsizei* n, GLenum t, const void* const* p, GLsizei k) { for (int i = 0; i < k; i++) glDrawElements(m, n[i], t, p[i]); }
API void glInterleavedArrays(GLenum f, GLsizei st, const void* p) {
    static const struct { signed char t, c, n, v, tc, ctype; short oc, on, ov, size; } k[14] = {{0,0,0,2,0,0,0,0,0,8}, {0,0,0,3,0,0,0,0,0,12}, {0,4,0,2,0,1,0,0,4,12}, {0,4,0,3,0,1,0,0,4,16}, {0,3,0,3,0,0,0,0,12,24}, {0,0,1,3,0,0,0,0,12,24}, {0,4,1,3,0,0,0,16,28,40}, {1,0,0,3,2,0,0,0,8,20}, {1,0,0,4,4,0,0,0,16,32}, {1,4,0,3,2,1,8,0,12,24}, {1,3,0,3,2,0,8,0,20,32}, {1,0,1,3,2,0,0,8,20,32}, {1,4,1,3,2,0,8,24,36,48}, {1,4,1,4,4,0,16,32,44,60}};
    if (f < GL_V2F || f > GL_T4F_C4F_N3F_V4F) { fail(GL_INVALID_ENUM); return; } const __typeof__(k[0])* q = &k[f - GL_V2F]; const char* b = p; if (!st) st = q->size;
    client(GL_TEXTURE_COORD_ARRAY, q->t); if (q->t) glTexCoordPointer(q->tc, GL_FLOAT, st, b); client(GL_COLOR_ARRAY, q->c != 0); if (q->c) glColorPointer(q->c, q->ctype ? GL_UNSIGNED_BYTE : GL_FLOAT, st, b + q->oc); client(GL_NORMAL_ARRAY, q->n); if (q->n) glNormalPointer(GL_FLOAT, st, b + q->on); client(GL_VERTEX_ARRAY, 1); glVertexPointer(q->v, GL_FLOAT, st, b + q->ov);
}

/* ---- pictures drawn without triangles ------------------------------------------------------------ */
static float zoom[2] = {1, 1};
static void raster_pos(float x, float y, float z, float q) {
    LISTED(glRasterPos4f, bits(x), bits(y), bits(z), bits(q)); float p[4] = {x, y, z, q}, e[4], c[4]; apply(&mv[mvi], p, e); apply(&pr[pri], e, c); s.rvalid = c[3] > 0 && fabsf(c[0]) <= c[3] && fabsf(c[1]) <= c[3] && fabsf(c[2]) <= c[3]; if (!s.rvalid) return;
    s.rpos[0] = (c[0] / c[3] + 1) * .5f * VP(2) + VP(0); s.rpos[1] = (c[1] / c[3] + 1) * .5f * VP(3) + VP(1); s.rpos[2] = (c[2] / c[3] + 1) * .5f * (s.far_ - s.near_) + s.near_; s.rpos[3] = c[3]; memcpy(s.rcolor, s.color, 16);
}
static void window_pos(float x, float y, float z) { LISTED(glWindowPos3f, bits(x), bits(y), bits(z)); s.rvalid = 1; s.rpos[0] = x; s.rpos[1] = y; s.rpos[2] = s.near_ + clamp01(z) * (s.far_ - s.near_); s.rpos[3] = 1; memcpy(s.rcolor, s.color, 16); }
#define POSITIONS(x, t) API void glRasterPos2##x(t a, t b) { raster_pos((float)a, (float)b, 0, 1); } API void glRasterPos3##x(t a, t b, t c) { raster_pos((float)a, (float)b, (float)c, 1); } API void glRasterPos4##x(t a, t b, t c, t d) { raster_pos((float)a, (float)b, (float)c, (float)d); } API void glWindowPos2##x(t a, t b) { window_pos((float)a, (float)b, 0); } API void glWindowPos3##x(t a, t b, t c) { window_pos((float)a, (float)b, (float)c); }
POSITIONS(f, GLfloat) POSITIONS(d, GLdouble) POSITIONS(i, GLint) POSITIONS(s, GLshort)
API void glPixelZoom(GLfloat x, GLfloat y) { LISTED(glPixelZoom, bits(x), bits(y)); zoom[0] = x; zoom[1] = y; }
static void block_at(int i, int j, float z, const float* c) {
    float a = s.rpos[0] + (float)i * zoom[0], b = a + zoom[0], d = s.rpos[1] + (float)j * zoom[1], e = d + zoom[1]; if (a > b) { float t = a; a = b; b = t; } if (d > e) { float t = d; d = e; e = t; } if (!(a > -1e8f && b < 1e8f && d > -1e8f && e < 1e8f)) return;
    int x0 = (int)ceilf(a - .5f), x1 = (int)ceilf(b - .5f), y0 = (int)ceilf(d - .5f), y1 = (int)ceilf(e - .5f); if (x0 < ras.x0) x0 = ras.x0; if (y0 < ras.y0) y0 = ras.y0; if (x1 > ras.x1) x1 = ras.x1; if (y1 > ras.y1) y1 = ras.y1; for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) { float k[4]; memcpy(k, c, 16); pixel(x, y, z, k); }
}
static int picture_ready(void) { if (!s.rvalid || !soft_ready()) return 0; raster_state(); wide_start(); w.back = 0; return 1; }
API void glDrawPixels(GLsizei width, GLsizei h, GLenum f, GLenum t, const void* data) {
    data = unpacked(data); if (width <= 0 || h <= 0 || !data || !picture_ready() || f == GL_STENCIL_INDEX || f == GL_COLOR_INDEX) return;
    size_t row = row_bytes(width, f, t, up_row, up_align), px = pixel_bytes(f, t); const unsigned char* p = (const unsigned char*)data + (size_t)up_skipr * row + (size_t)up_skipp * px; int deep = f == GL_DEPTH_COMPONENT;
    for (int j = 0; j < h; j++, p += row) for (int i = 0; i < width; i++) { uint32_t v = read_pixel(p + (size_t)i * px, f, t); float c[4], z = s.rpos[2]; if (deep) { memcpy(&z, &v, 4); memcpy(c, s.rcolor, 16); } else for (int k = 0; k < 4; k++) c[k] = byte_to[v >> 8 * k & 255]; block_at(i, j, z, c); }
}
API void glBitmap(GLsizei width, GLsizei h, GLfloat ox, GLfloat oy, GLfloat mx, GLfloat my, const GLubyte* data) {
    if (!s.rvalid) return; data = unpacked(data);
    if (width > 0 && h > 0 && data && picture_ready()) { size_t row = ((size_t)((up_row ? up_row : width) + 7) / 8 + (size_t)up_align - 1) / (size_t)up_align * (size_t)up_align; int x0 = (int)floorf(s.rpos[0] - ox), y0 = (int)floorf(s.rpos[1] - oy);
        for (int j = 0; j < h; j++) for (int i = 0; i < width; i++) { int b = i + up_skipp, x = x0 + i, y = y0 + j; if (data[(size_t)(j + up_skipr) * row + (size_t)(b >> 3)] >> (7 - (b & 7)) & 1 && x >= ras.x0 && x < ras.x1 && y >= ras.y0 && y < ras.y1) { float c[4]; memcpy(c, s.rcolor, 16); pixel(x, y, s.rpos[2], c); } } }
    s.rpos[0] += mx; s.rpos[1] += my;
}
API void glCopyPixels(GLint x, GLint y, GLsizei width, GLsizei h, GLenum what) {
    if (width <= 0 || h <= 0 || what == GL_STENCIL || !picture_ready()) return; uint32_t* t = malloc((size_t)width * (size_t)h * 4); if (!t) { fail(GL_OUT_OF_MEMORY); return; } int deep = what == GL_DEPTH;
    for (int j = 0; j < h; j++) for (int i = 0; i < width; i++) { int in = x + i >= 0 && x + i < W && y + j >= 0 && y + j < H; size_t a = in ? (size_t)(y + j) * (size_t)W + (size_t)(x + i) : 0; uint32_t v = 0; if (in) memcpy(&v, deep ? (void*)&zb[a] : (void*)&fb[a], 4); t[(size_t)j * (size_t)width + (size_t)i] = v; }
    for (int j = 0; j < h; j++) for (int i = 0; i < width; i++) { uint32_t v = t[(size_t)j * (size_t)width + (size_t)i]; float c[4], z = s.rpos[2]; if (deep) { memcpy(&z, &v, 4); memcpy(c, s.rcolor, 16); } else for (int k = 0; k < 4; k++) c[k] = byte_to[v >> 8 * k & 255]; block_at(i, j, z, c); } free(t);
}

/* ---- calls in display lists, and names that came with later versions ------------------------------- */
#define F(k) (((const float*)i)[k])
static void r_glUseProgram(const int* i) { glUseProgram((GLuint)i[0]); }
static void r_glStencilFuncSeparate(const int* i) { glStencilFuncSeparate((GLenum)i[0], (GLenum)i[1], i[2], (GLuint)i[3]); }
static void r_glStencilOpSeparate(const int* i) { glStencilOpSeparate((GLenum)i[0], (GLenum)i[1], (GLenum)i[2], (GLenum)i[3]); }
static void r_glStencilMaskSeparate(const int* i) { glStencilMaskSeparate((GLenum)i[0], (GLuint)i[1]); }
static void r_glClearStencil(const int* i) { glClearStencil(i[0]); }
static void r_glLogicOp(const int* i) { glLogicOp((GLenum)i[0]); }
static void r_glBlendColor(const int* i) { glBlendColor(F(0), F(1), F(2), F(3)); }
static void r_glBlendEquationSeparate(const int* i) { glBlendEquationSeparate((GLenum)i[0], (GLenum)i[1]); }
static void r_glClipPlane(const int* i) { double d[4] = {F(1), F(2), F(3), F(4)}; glClipPlane((GLenum)i[0], d); }
static void r_glPointParameterfv(const int* i) { glPointParameterfv((GLenum)i[0], &F(1)); }
static void r_glDrawBuffer(const int* i) { glDrawBuffer((GLenum)i[0]); }
static void r_glTexGenfv(const int* i) { glTexGenfv((GLenum)i[0], (GLenum)i[1], &F(2)); }
static void r_glRasterPos4f(const int* i) { raster_pos(F(0), F(1), F(2), F(3)); }
static void r_glWindowPos3f(const int* i) { window_pos(F(0), F(1), F(2)); }
static void r_glPixelZoom(const int* i) { glPixelZoom(F(0), F(1)); }
#undef F
#define SAME(name, as) extern __typeof__(as) name __attribute__((alias(#as), visibility("default")));
SAME(glActiveTexture, glActiveTextureARB) SAME(glClientActiveTexture, glClientActiveTextureARB) SAME(glBlendFuncSeparate, glBlendFuncSeparateEXT)
#define SAMES(n) SAME(glMultiTexCoord##n##f, glMultiTexCoord##n##fARB) SAME(glMultiTexCoord##n##d, glMultiTexCoord##n##dARB) SAME(glMultiTexCoord##n##i, glMultiTexCoord##n##iARB) SAME(glMultiTexCoord##n##s, glMultiTexCoord##n##sARB)
SAMES(1) SAMES(2) SAMES(3) SAMES(4)
API void glLoadTransposeMatrixf(const GLfloat* m) { Mat a, b; memcpy(&a, m, 64); b = turned(&a); glLoadMatrixf(b.m); }
API void glLoadTransposeMatrixd(const GLdouble* m) { float f[16]; for (int i = 0; i < 16; i++) f[i] = (float)m[i]; glLoadTransposeMatrixf(f); }
API void glMultTransposeMatrixf(const GLfloat* m) { Mat a, b; memcpy(&a, m, 64); b = turned(&a); glMultMatrixf(b.m); }
API void glMultTransposeMatrixd(const GLdouble* m) { float f[16]; for (int i = 0; i < 16; i++) f[i] = (float)m[i]; glMultTransposeMatrixf(f); }
