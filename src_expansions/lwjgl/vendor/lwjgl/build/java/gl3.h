/* OpenGL 3.0 to 3.3, without geometry shaders and transform feedback (their functions are there and report an error); gl.c includes this file.
   A program gets it when it asks for it (sdgl_version()), others keep 2.1. */
static int gl_major = 2, gl_minor = 1;
void sdgl_version(int major, int minor) { gl_major = major; gl_minor = minor; }

/* ---- vertex array objects: what is bound now lies in attr, attr_on and index_buf ------------ */
typedef struct Vao { GLuint id; struct Vao* next; __typeof__(attr) at; int on; Buf* index; } Vao;
static Vao nobody, *vaos, *vao = &nobody; static GLuint next_vao = 1;
static Vao* find_vao(GLuint id) { Vao* v = vaos; while (v && v->id != id) v = v->next; return v; }
API void glGenVertexArrays(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) id[i] = next_vao++; }
API void glBindVertexArray(GLuint id) {
    Vao* v = id ? find_vao(id) : &nobody; if (!v) { if (id >= next_vao) { fail(GL_INVALID_OPERATION); return; } if (!(v = calloc(1, sizeof(*v)))) { fail(GL_OUT_OF_MEMORY); return; } v->id = id; v->next = vaos; vaos = v; } if (v == vao) return;
    memcpy(vao->at, attr, sizeof(attr)); vao->on = attr_on; vao->index = index_buf; vao = v; memcpy(attr, v->at, sizeof(attr)); attr_on = v->on; index_buf = v->index;
}
API void glDeleteVertexArrays(GLsizei n, const GLuint* id) { for (int i = 0; i < n; i++) for (Vao** p = &vaos; id[i] && *p; p = &(*p)->next) if ((*p)->id == id[i]) { Vao* v = *p; if (vao == v) glBindVertexArray(0); *p = v->next; free(v); break; } }
API GLboolean glIsVertexArray(GLuint id) { return id && find_vao(id) != 0; }
static void vao_forget(const Buf* b) { for (Vao* v = &nobody; v; v = v == &nobody ? vaos : v->next) { if (v == vao) continue; if (v->index == b) v->index = 0; for (int k = 0; k < 16; k++) { if (v->at[k].a.buf == b) { v->at[k].a.buf = 0; v->at[k].a.p = 0; } if (v->at[k].vb == b) { v->at[k].vb = 0; v->at[k].vo = 0; } } } }

/* ---- whole numbers in attributes and uniforms (here every number is a float) ----------------- */
API void glVertexAttribIPointer(GLuint n, GLint size, GLenum t, GLsizei st, const void* p) { if (n >= 16) { fail(GL_INVALID_VALUE); return; } set(&attr[n].a, size, t, st, p); attr[n].unit = 0; own_place(n); }
API void glVertexAttribDivisor(GLuint n, GLuint d) { if (n >= 16) fail(GL_INVALID_VALUE); else { attr[n].place = 0; attr[n].vd = attr[n].div = (int)d; } }
#define WHOLE_AT(x, t) \
    API void glVertexAttribI1##x(GLuint n, t a) { attribute(n, (float)a, 0, 0, 1); } API void glVertexAttribI2##x(GLuint n, t a, t b) { attribute(n, (float)a, (float)b, 0, 1); } API void glVertexAttribI3##x(GLuint n, t a, t b, t c) { attribute(n, (float)a, (float)b, (float)c, 1); } API void glVertexAttribI4##x(GLuint n, t a, t b, t c, t d) { attribute(n, (float)a, (float)b, (float)c, (float)d); } \
    API void glVertexAttribI1##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], 0, 0, 1); } API void glVertexAttribI2##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], 0, 1); } API void glVertexAttribI3##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], (float)a[2], 1); } WHOLE_AT4(x, t)
#define WHOLE_AT4(x, t) API void glVertexAttribI4##x##v(GLuint n, const t* a) { attribute(n, (float)a[0], (float)a[1], (float)a[2], (float)a[3]); }
WHOLE_AT(i, GLint) WHOLE_AT(ui, GLuint) WHOLE_AT4(b, GLbyte) WHOLE_AT4(s, GLshort) WHOLE_AT4(ub, GLubyte) WHOLE_AT4(us, GLushort)
API void glGetVertexAttribIiv(GLuint n, GLenum p, GLint* v) { glGetVertexAttribiv(n, p, v); }
API void glGetVertexAttribIuiv(GLuint n, GLenum p, GLuint* v) { glGetVertexAttribiv(n, p, (GLint*)v); }
API void glUniform1ui(GLint l, GLuint a) { glUniform1i(l, (GLint)a); } API void glUniform2ui(GLint l, GLuint a, GLuint b) { glUniform2i(l, (GLint)a, (GLint)b); } API void glUniform3ui(GLint l, GLuint a, GLuint b, GLuint c) { glUniform3i(l, (GLint)a, (GLint)b, (GLint)c); } API void glUniform4ui(GLint l, GLuint a, GLuint b, GLuint c, GLuint d) { glUniform4i(l, (GLint)a, (GLint)b, (GLint)c, (GLint)d); }
API void glUniform1uiv(GLint l, GLsizei n, const GLuint* v) { glUniform1iv(l, n, (const GLint*)v); } API void glUniform2uiv(GLint l, GLsizei n, const GLuint* v) { glUniform2iv(l, n, (const GLint*)v); } API void glUniform3uiv(GLint l, GLsizei n, const GLuint* v) { glUniform3iv(l, n, (const GLint*)v); } API void glUniform4uiv(GLint l, GLsizei n, const GLuint* v) { glUniform4iv(l, n, (const GLint*)v); }
API void glGetUniformuiv(GLuint id, GLint loc, GLuint* v) { glGetUniformiv(id, loc, (GLint*)v); }
API void glBindFragDataLocation(GLuint id, GLuint color, const GLchar* name) { (void)name; (void)prog(id); if (color) fail(GL_INVALID_VALUE); }
API GLint glGetFragDataLocation(GLuint id, const GLchar* name) { Program* p = prog(id); if (p && p->linked && p->code[1]) for (int i = 0; i < p->code[1]->outputs; i++) if (!strcmp(p->code[1]->output[i].name, name)) return p->code[1]->output[i].reg == p->color ? 0 : -1; return -1; }

/* ---- buffers ----------------------------------------------------------------------------------- */
API void* glMapBufferRange(GLenum t, GLintptr at_, GLsizeiptr n, GLbitfield how) { Buf* b = bound_buffer(t); if (!b || !in_buffer(b, at_, n)) return 0; if (b->mapped || !b->data) { fail(GL_INVALID_OPERATION); return 0; } if (how & GL_MAP_WRITE_BIT) buf_wrote(b, (size_t)at_, (size_t)n); b->mapped = (how & 3) == GL_MAP_READ_BIT ? GL_READ_ONLY : (how & 3) == GL_MAP_WRITE_BIT ? GL_WRITE_ONLY : GL_READ_WRITE; return b->data + at_; }
API void glFlushMappedBufferRange(GLenum t, GLintptr at_, GLsizeiptr n) { (void)at_; (void)n; Buf* b = bound_buffer(t); if (b && !b->mapped) fail(GL_INVALID_OPERATION); }
API void glCopyBufferSubData(GLenum from, GLenum to_, GLintptr a, GLintptr b, GLsizeiptr n) { Buf *x = bound_buffer(from), *y = bound_buffer(to_); if (x && y && in_buffer(x, a, n) && in_buffer(y, b, n) && n) { buf_wrote(y, (size_t)b, (size_t)n); memmove(y->data + b, x->data + a, (size_t)n); } }
API void glGetBufferParameteri64v(GLenum t, GLenum p, GLint64* v) { GLint i = 0; glGetBufferParameteriv(t, p, &i); *v = i; }
API void glBindBufferRange(GLenum t, GLuint n, GLuint id, GLintptr a, GLsizeiptr b) {
    if (t != GL_UNIFORM_BUFFER) { glBindBuffer(t, id); return; } if (n >= 32 || (id && (a < 0 || b <= 0 || a % 16))) { fail(GL_INVALID_VALUE); return; }
    glBindBuffer(t, id); block_buf[n].buf = other_buf[2]; block_buf[n].at = (size_t)a; block_buf[n].n = (size_t)b;
}
API void glBindBufferBase(GLenum t, GLuint n, GLuint id) { if (t == GL_UNIFORM_BUFFER) glBindBufferRange(t, n, id, 0, 1L << 30); else glBindBuffer(t, id); }
API void glTexBuffer(GLenum t, GLenum f, GLuint id) {
    int a, k; Buf* b = id ? buffer(id) : 0; if (t != GL_TEXTURE_BUFFER || !buffer_format(f, &a, &k)) { fail(GL_INVALID_ENUM); return; } if (id && !b) { fail(GL_INVALID_OPERATION); return; }
    curx[s.unit][3]->buf = b; curx[s.unit][3]->bufform = f;
}
API void glGetUniformIndices(GLuint id, GLsizei n, const GLchar* const* names, GLuint* to_) { Program* p = prog(id); for (int i = 0; i < n; i++) { to_[i] = GL_INVALID_INDEX; for (int k = 0; p && k < p->unis; k++) if (!strcmp(p->uni[k].name, names[i])) to_[i] = (GLuint)k; } }
API void glGetActiveUniformsiv(GLuint id, GLsizei n, const GLuint* which, GLenum what, GLint* v) { Program* p = prog(id); for (int i = 0; p && i < n; i++) { if (which[i] >= (GLuint)p->unis) { fail(GL_INVALID_VALUE); return; } const Uni* u = &p->uni[which[i]]; v[i] = what == GL_UNIFORM_TYPE ? (GLint)type_enum(u->t) : what == GL_UNIFORM_SIZE ? u->count : what == GL_UNIFORM_NAME_LENGTH ? (GLint)strlen(u->name) + 1 + (u->t.array ? 3 : 0) : what == GL_UNIFORM_IS_ROW_MAJOR ? 0 : -1; } }
API void glGetActiveUniformName(GLuint id, GLuint i, GLsizei room_, GLsizei* n, GLchar* to_) { GLint a; GLenum b; glGetActiveUniform(id, i, room_, n, &a, &b, to_); }
API GLuint glGetUniformBlockIndex(GLuint id, const GLchar* name) { Program* p = prog(id); for (int i = 0; p && i < p->blocks; i++) if (!strcmp(p->block[i].name, name)) return (GLuint)i; return GL_INVALID_INDEX; }
API void glGetActiveUniformBlockiv(GLuint id, GLuint i, GLenum p, GLint* v) {
    Program* q = prog(id); if (!q) return; if (i >= (GLuint)q->blocks) { fail(GL_INVALID_VALUE); return; } const Block* b = &q->block[i]; int in[2] = {0, 0}; for (int k = 0; k < 2; k++) if (q->code[k]) for (int j = 0; j < q->code[k]->blocks; j++) in[k] |= !strcmp(q->code[k]->block[j].name, b->name);
    switch (p) { case GL_UNIFORM_BLOCK_BINDING: *v = b->bind; break; case GL_UNIFORM_BLOCK_DATA_SIZE: *v = b->size; break; case GL_UNIFORM_BLOCK_NAME_LENGTH: *v = (GLint)strlen(b->name) + 1; break; case GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS: *v = 0; break;      /* they are not in the list of uniforms */
    case GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER: *v = in[0]; break; case GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER: *v = in[1]; break; case GL_UNIFORM_BLOCK_REFERENCED_BY_GEOMETRY_SHADER: *v = 0; break; default: fail(GL_INVALID_ENUM); }
}
API void glGetActiveUniformBlockName(GLuint id, GLuint i, GLsizei r, GLsizei* n, GLchar* to_) { Program* p = prog(id); if (!p) return; if (i >= (GLuint)p->blocks) { fail(GL_INVALID_VALUE); return; } hand_out(p->block[i].name, r, n, to_); }
API void glUniformBlockBinding(GLuint id, GLuint i, GLuint b) { Program* p = prog(id); if (!p) return; if (i >= (GLuint)p->blocks || b >= 32) { fail(GL_INVALID_VALUE); return; } p->block[i].bind = (int)b; p->block[i].full = 0; }
API void glBeginTransformFeedback(GLenum m) { (void)m; fail(GL_INVALID_OPERATION); }
API void glEndTransformFeedback(void) { fail(GL_INVALID_OPERATION); }
API void glTransformFeedbackVaryings(GLuint id, GLsizei n, const GLchar* const* v, GLenum m) { (void)id; (void)v; (void)m; if (n) fail(GL_INVALID_OPERATION); }
API void glGetTransformFeedbackVarying(GLuint a, GLuint b, GLsizei c, GLsizei* d, GLsizei* e, GLenum* f, GLchar* g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; fail(GL_INVALID_VALUE); }

/* ---- drawing ------------------------------------------------------------------------------------ */
API void glPrimitiveRestartIndex(GLuint i) { restart_at = i; }
API void glDrawElementsBaseVertex(GLenum m, GLsizei n, GLenum t, const void* p, GLint base) { base_vertex = base; glDrawElements(m, n, t, p); base_vertex = 0; }
API void glDrawRangeElementsBaseVertex(GLenum m, GLuint a, GLuint b, GLsizei n, GLenum t, const void* p, GLint base) { (void)a; (void)b; glDrawElementsBaseVertex(m, n, t, p, base); }
API void glMultiDrawElementsBaseVertex(GLenum m, const GLsizei* n, GLenum t, const void* const* p, GLsizei k, const GLint* base) { for (int i = 0; i < k; i++) glDrawElementsBaseVertex(m, n[i], t, p[i], base[i]); }
API void glDrawArraysInstanced(GLenum m, GLint first, GLsizei n, GLsizei k) { for (instance = 0; instance < k; instance++) glDrawArrays(m, first, n); instance = 0; }
API void glDrawElementsInstancedBaseVertex(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei k, GLint base) { for (instance = 0; instance < k; instance++) glDrawElementsBaseVertex(m, n, t, p, base); instance = 0; }
API void glDrawElementsInstanced(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei k) { glDrawElementsInstancedBaseVertex(m, n, t, p, k, 0); }
API void glProvokingVertex(GLenum m) { if (m != GL_LAST_VERTEX_CONVENTION) fail(GL_INVALID_ENUM); }
API void glBeginConditionalRender(GLuint id, GLenum m) { (void)m; if (!query(id)) fail(GL_INVALID_OPERATION); }     /* always draws */
API void glEndConditionalRender(void) {}
API void glClampColor(GLenum t, GLenum c) { (void)t; (void)c; }
API void glClearBufferfv(GLenum b, GLint i, const GLfloat* v) {
    if (i) { fail(GL_INVALID_VALUE); return; }
    if (b == GL_COLOR) { float o[4]; memcpy(o, s.clearc, 16); glClearColor(v[0], v[1], v[2], v[3]); glClear(GL_COLOR_BUFFER_BIT); memcpy(s.clearc, o, 16); } else if (b == GL_DEPTH) { float o = s.cleard; glClearDepth(v[0]); glClear(GL_DEPTH_BUFFER_BIT); s.cleard = o; } else fail(GL_INVALID_ENUM);
}
API void glClearBufferiv(GLenum b, GLint i, const GLint* v) { if (b != GL_STENCIL || i) { fail(b == GL_COLOR ? GL_INVALID_OPERATION : GL_INVALID_ENUM); return; } int o = s.clearst; glClearStencil(*v); glClear(GL_STENCIL_BUFFER_BIT); s.clearst = o; }
API void glClearBufferuiv(GLenum b, GLint i, const GLuint* v) { (void)b; (void)i; (void)v; fail(GL_INVALID_OPERATION); }
API void glClearBufferfi(GLenum b, GLint i, GLfloat d, GLint st) { if (b != GL_DEPTH_STENCIL || i) { fail(GL_INVALID_ENUM); return; } glClearBufferfv(GL_DEPTH, 0, &d); glClearBufferiv(GL_STENCIL, 0, &st); }
/* There is one picture to draw to. */
API void glColorMaski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a) { if (!i) glColorMask(r, g, b, a); }
API void glEnablei(GLenum c, GLuint i) { if (!i) glEnable(c); }
API void glDisablei(GLenum c, GLuint i) { if (!i) glDisable(c); }
API GLboolean glIsEnabledi(GLenum c, GLuint i) { return !i && glIsEnabled(c); }
API void glGetBooleani_v(GLenum p, GLuint i, GLboolean* v) { (void)i; glGetBooleanv(p, v); }
API void glGetIntegeri_v(GLenum p, GLuint i, GLint* v) { if (p == GL_UNIFORM_BUFFER_BINDING || p == GL_UNIFORM_BUFFER_START || p == GL_UNIFORM_BUFFER_SIZE) { if (i >= 32) { fail(GL_INVALID_VALUE); return; } *v = p == GL_UNIFORM_BUFFER_BINDING ? block_buf[i].buf ? (GLint)block_buf[i].buf->id : 0 : p == GL_UNIFORM_BUFFER_START ? (GLint)block_buf[i].at : block_buf[i].n >= 1u << 30 ? 0 : (GLint)block_buf[i].n; return; } glGetIntegerv(p, v); }
API void glGetInteger64i_v(GLenum p, GLuint i, GLint64* v) { GLint x[16] = {0}; (void)i; glGetIntegerv(p, x); *v = x[0]; }
API void glGetInteger64v(GLenum p, GLint64* v) { GLint x[16] = {0}; glGetIntegerv(p, x); *v = x[0]; }
API void glTexParameterIiv(GLenum t, GLenum p, const GLint* v) { glTexParameteriv(t, p, v); }
API void glTexParameterIuiv(GLenum t, GLenum p, const GLuint* v) { glTexParameteriv(t, p, (const GLint*)v); }
API void glGetTexParameterIiv(GLenum t, GLenum p, GLint* v) { glGetTexParameteriv(t, p, v); }
API void glGetTexParameterIuiv(GLenum t, GLenum p, GLuint* v) { glGetTexParameteriv(t, p, (GLint*)v); }
API void glTexImage2DMultisample(GLenum a, GLsizei b, GLenum c, GLsizei d, GLsizei e, GLboolean f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; fail(GL_INVALID_OPERATION); }
API void glTexImage3DMultisample(GLenum a, GLsizei b, GLenum c, GLsizei d, GLsizei e, GLsizei f, GLboolean g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; fail(GL_INVALID_OPERATION); }
API void glGetMultisamplefv(GLenum p, GLuint i, GLfloat* v) { (void)p; (void)i; v[0] = v[1] = .5f; }
API void glSampleMaski(GLuint i, GLbitfield m) { (void)i; (void)m; }

/* ---- 3.3: samplers. While something is drawn, their settings stand in those of the texture. ------- */
typedef struct { GLenum min, mag, ws, wt, wr, cmpfunc; int cmp; float border[4], lodmin, lodmax, bias; } Look;
typedef struct Sampler { GLuint id; struct Sampler* next; Look k; } Sampler;
static Sampler *samplers, *unit_sampler[XU]; static GLuint next_sampler = 1; static int sampling; static struct { Tex* t; Look k; } own_look[XU * 4]; static int own_looks;
/* A texture that two units see through unlike samplers: the second gets a twin with the same pixels for this draw. */
static struct { Tex t; Tex** at; Tex* was; } twin[XU]; static int twins;
static Sampler* sampler(GLuint id) { Sampler* p = samplers; while (p && p->id != id) p = p->next; if (!p) fail(GL_INVALID_OPERATION); return p; }
static void look(Tex* t, Look* give, const Look* put) {
    if (give) { *give = (Look){t->min, t->mag, t->ws, t->wt, t->wr, t->cmpfunc, t->cmp, {0}, t->lodmin, t->lodmax, t->ownbias}; memcpy(give->border, t->border, 16); }
    if (put) { t->min = put->min; t->mag = put->mag; t->ws = put->ws; t->wt = put->wt; t->wr = put->wr; t->cmpfunc = put->cmpfunc; t->cmp = put->cmp; t->lodmin = put->lodmin; t->lodmax = put->lodmax; t->ownbias = put->bias; memcpy(t->border, put->border, 16); }
}
/* Only for units that the program reads: Minecraft leaves its whole picture bound to others, with other
   samplers, and a twin of that would have to come from the card for every draw. */
static int samplers_in(void) {
    int any = 0; if (sampling) return 0; for (int u = 0; u < XU; u++) any |= unit_sampler[u] != 0; if (!any) return 0; sampling = 1; own_looks = 0;
    unsigned units = ~0u; if (program && program->code[0] && program->code[1]) units = glsl_units(program->code[0], program->regs[0]) | glsl_units(program->code[1], program->regs[1]);
    for (int u = 0; u < XU; u++) if (unit_sampler[u] && units >> u & 1) { Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i] && all[i]->level[0].px) {
        int before = 0; for (int k = 0; k < own_looks; k++) before |= own_look[k].t == all[i]; Look now = {0}; if (before) look(all[i], &now, 0);
        if (before && memcmp(&now, &unit_sampler[u]->k, sizeof(now)) && twins < XU) { for (int l = 0; l < LEVELS; l++) gpu_fetch(&all[i]->level[l]); twin[twins].at = i ? &curx[u][i - 1] : &cur[u]; twin[twins].was = all[i]; Tex* t = &twin[twins++].t; *t = *all[i]; for (int l = 0; l < LEVELS; l++) { Level* q = &t->level[l]; q->off = q->used = 0; q->slot = 0; q->from = q->to = q->stale = 0; } look(t, 0, &unit_sampler[u]->k); *twin[twins - 1].at = t; continue; }
        own_look[own_looks].t = all[i]; look(all[i], &own_look[own_looks++].k, &unit_sampler[u]->k); } }
    return 1;
}
static void samplers_out(int* in) { if (!*in) return; while (twins) { twins--; for (int l = 0; l < LEVELS; l++) gpu_forget(&twin[twins].t.level[l]); *twin[twins].at = twin[twins].was; } while (own_looks) { own_looks--; look(own_look[own_looks].t, 0, &own_look[own_looks].k); } sampling = 0; }
API void glGenSamplers(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) { Sampler* p = calloc(1, sizeof(*p)); if (!p) { fail(GL_OUT_OF_MEMORY); id[i] = 0; continue; } p->id = id[i] = next_sampler++; p->k = (Look){GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR, GL_REPEAT, GL_REPEAT, GL_REPEAT, GL_LEQUAL, 0, {0}, -1000, 1000, 0}; p->next = samplers; samplers = p; } }
API void glDeleteSamplers(GLsizei n, const GLuint* id) { for (int i = 0; i < n; i++) for (Sampler** p = &samplers; id[i] && *p; p = &(*p)->next) if ((*p)->id == id[i]) { Sampler* q = *p; for (int u = 0; u < XU; u++) if (unit_sampler[u] == q) unit_sampler[u] = 0; *p = q->next; free(q); break; } }
API GLboolean glIsSampler(GLuint id) { for (Sampler* p = samplers; p; p = p->next) if (p->id == id) return 1; return 0; }
API void glBindSampler(GLuint u, GLuint id) { Sampler* p = id ? sampler(id) : 0; if (id && !p) return; if (u < XU) unit_sampler[u] = p; else if (id) fail(GL_INVALID_VALUE); }
static float* sampler_number(Sampler* q, GLenum p) { return p == GL_TEXTURE_MIN_LOD ? &q->k.lodmin : p == GL_TEXTURE_MAX_LOD ? &q->k.lodmax : p == GL_TEXTURE_LOD_BIAS ? &q->k.bias : p == GL_TEXTURE_BORDER_COLOR ? q->k.border : 0; }
static GLenum* sampler_word(Sampler* q, GLenum p) { return p == GL_TEXTURE_MIN_FILTER ? &q->k.min : p == GL_TEXTURE_MAG_FILTER ? &q->k.mag : p == GL_TEXTURE_WRAP_S ? &q->k.ws : p == GL_TEXTURE_WRAP_T ? &q->k.wt : p == GL_TEXTURE_WRAP_R ? &q->k.wr : p == GL_TEXTURE_COMPARE_FUNC ? &q->k.cmpfunc : 0; }
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
API void glSamplerParameterfv(GLuint id, GLenum p, const GLfloat* v) {
    Sampler* q = sampler(id); if (!q) return; float* f = sampler_number(q, p); GLenum* e = sampler_word(q, p);
    if (f) { for (int i = 0; i < (p == GL_TEXTURE_BORDER_COLOR ? 4 : 1); i++) f[i] = v[i]; } else if (e) *e = (GLenum)v[0]; else if (p == GL_TEXTURE_COMPARE_MODE) q->k.cmp = (GLenum)v[0] == GL_COMPARE_REF_TO_TEXTURE; else if (p != GL_TEXTURE_MAX_ANISOTROPY_EXT) fail(GL_INVALID_ENUM);
}
API void glSamplerParameterf(GLuint id, GLenum p, GLfloat v) { if (p == GL_TEXTURE_BORDER_COLOR) fail(GL_INVALID_ENUM); else glSamplerParameterfv(id, p, &v); }
API void glSamplerParameteri(GLuint id, GLenum p, GLint v) { glSamplerParameterf(id, p, (GLfloat)v); }
API void glSamplerParameteriv(GLuint id, GLenum p, const GLint* v) { float f[4] = {0}; for (int i = 0; i < (p == GL_TEXTURE_BORDER_COLOR ? 4 : 1); i++) f[i] = p == GL_TEXTURE_BORDER_COLOR ? (float)v[i] / 2147483647.f : (float)v[i]; glSamplerParameterfv(id, p, f); }
API void glSamplerParameterIiv(GLuint id, GLenum p, const GLint* v) { glSamplerParameteriv(id, p, v); }
API void glSamplerParameterIuiv(GLuint id, GLenum p, const GLuint* v) { glSamplerParameteriv(id, p, (const GLint*)v); }
API void glGetSamplerParameterfv(GLuint id, GLenum p, GLfloat* v) {
    Sampler* q = sampler(id); if (!q) return; const float* f = sampler_number(q, p); const GLenum* e = sampler_word(q, p);
    if (f) memcpy(v, f, p == GL_TEXTURE_BORDER_COLOR ? 16 : 4); else if (e) *v = (float)*e; else if (p == GL_TEXTURE_COMPARE_MODE) *v = q->k.cmp ? GL_COMPARE_REF_TO_TEXTURE : 0; else fail(GL_INVALID_ENUM);
}
API void glGetSamplerParameteriv(GLuint id, GLenum p, GLint* v) { float f[4] = {0}; glGetSamplerParameterfv(id, p, f); for (int i = 0; i < (p == GL_TEXTURE_BORDER_COLOR ? 4 : 1); i++) v[i] = (GLint)f[i]; }
API void glGetSamplerParameterIiv(GLuint id, GLenum p, GLint* v) { glGetSamplerParameteriv(id, p, v); }
API void glGetSamplerParameterIuiv(GLuint id, GLenum p, GLuint* v) { glGetSamplerParameteriv(id, p, (GLint*)v); }
API void glQueryCounter(GLuint id, GLenum t) { if (t != GL_TIMESTAMP) { fail(GL_INVALID_ENUM); return; } Query* q = id ? make_query(id) : 0; if (q) q->n = now_ns(); }
API void glGetQueryObjectui64v(GLuint id, GLenum p, GLuint64* v) { Query* q = query(id); if (!q || q == asking || q == timing) { fail(GL_INVALID_OPERATION); return; } *v = p == GL_QUERY_RESULT ? q->n : 1; }
API void glGetQueryObjecti64v(GLuint id, GLenum p, GLint64* v) { GLuint64 n = 0; glGetQueryObjectui64v(id, p, &n); *v = (GLint64)n; }
API void glBindFragDataLocationIndexed(GLuint id, GLuint color, GLuint i, const GLchar* name) { if (i) fail(GL_INVALID_VALUE); else glBindFragDataLocation(id, color, name); }
API GLint glGetFragDataIndex(GLuint id, const GLchar* name) { return glGetFragDataLocation(id, name) < 0 ? -1 : 0; }
/* Four numbers of 10, 10, 10 and 2 bits in one. */
static void packed_at(GLuint n, GLenum t, int one, GLuint v, int k) {
    float f[4] = {0, 0, 0, 1}; if (t != GL_INT_2_10_10_10_REV && t != GL_UNSIGNED_INT_2_10_10_10_REV) { fail(GL_INVALID_ENUM); return; }
    for (int i = 0; i < k; i++) { int w_ = i == 3 ? 2 : 10; GLuint u = v >> 10 * i & ((1u << w_) - 1); if (t == GL_UNSIGNED_INT_2_10_10_10_REV) f[i] = one ? (float)u / (float)((1 << w_) - 1) : (float)u; else { int x = (int)(u << (32 - w_)) >> (32 - w_); f[i] = one ? (float)x / (float)((1 << (w_ - 1)) - 1) : (float)x; if (one && f[i] < -1) f[i] = -1; } }
    attribute(n, f[0], f[1], f[2], f[3]);
}
#define PACKED_AT(k) API void glVertexAttribP##k##ui(GLuint n, GLenum t, GLboolean one, GLuint v) { packed_at(n, t, one, v, k); } API void glVertexAttribP##k##uiv(GLuint n, GLenum t, GLboolean one, const GLuint* v) { packed_at(n, t, one, *v, k); }
PACKED_AT(1) PACKED_AT(2) PACKED_AT(3) PACKED_AT(4)

/* ---- waiting: when a call is back, it is done as far as anyone can tell -------------------------- */
static char fences[64]; static unsigned fence;
API GLsync glFenceSync(GLenum c, GLbitfield f) { (void)c; (void)f; return (GLsync)&fences[fence++ & 63]; }
static int is_fence(GLsync f) { const char* p = (const char*)f; return p >= fences && p < fences + 64; }
API GLboolean glIsSync(GLsync f) { return is_fence(f); }
API void glDeleteSync(GLsync f) { if (f && !is_fence(f)) fail(GL_INVALID_VALUE); }
API GLenum glClientWaitSync(GLsync f, GLbitfield a, GLuint64 b) { (void)a; (void)b; if (is_fence(f)) return GL_ALREADY_SIGNALED; fail(GL_INVALID_VALUE); return GL_WAIT_FAILED; }
API void glWaitSync(GLsync f, GLbitfield a, GLuint64 b) { (void)a; (void)b; if (!is_fence(f)) fail(GL_INVALID_VALUE); }
API void glGetSynciv(GLsync f, GLenum p, GLsizei n, GLsizei* len, GLint* v) { if (!is_fence(f)) { fail(GL_INVALID_VALUE); return; } if (n > 0) *v = p == GL_OBJECT_TYPE ? GL_SYNC_FENCE : p == GL_SYNC_STATUS ? GL_SIGNALED : p == GL_SYNC_CONDITION ? GL_SYNC_GPU_COMMANDS_COMPLETE : 0; if (len) *len = n > 0; }
/* The k-th name of the extensions; how many there are when k is -1. */
static int extension(int k, char* to_, size_t room_) { const char* p = (const char*)glGetString(GL_EXTENSIONS); int n = 0; while (*p) { size_t l = strcspn(p, " "); if (n == k && l < room_) { memcpy(to_, p, l); to_[l] = 0; return 1; } if (l) n++; p += l; while (*p == ' ') p++; } return k < 0 ? n : 0; }
API const GLubyte* glGetStringi(GLenum n, GLuint i) { static char name[64][48]; if (n != GL_EXTENSIONS || i >= 64 || !extension((int)i, name[i], 48)) { fail(GL_INVALID_VALUE); return 0; } return (const GLubyte*)name[i]; }