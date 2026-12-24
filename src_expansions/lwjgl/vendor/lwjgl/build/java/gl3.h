/* OpenGL 3.0 to 3.2, without geometry shaders, transform feedback, uniform blocks and buffer
   textures (their functions are there and report an error); gl.c includes this file.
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
static void vao_forget(const Buf* b) { for (Vao* v = &nobody; v; v = v == &nobody ? vaos : v->next) { if (v == vao) continue; if (v->index == b) v->index = 0; for (int k = 0; k < 16; k++) if (v->at[k].a.buf == b) { v->at[k].a.buf = 0; v->at[k].a.p = 0; v->on &= ~(1 << k); } } }

/* ---- whole numbers in attributes and uniforms (here every number is a float) ----------------- */
API void glVertexAttribIPointer(GLuint n, GLint size, GLenum t, GLsizei st, const void* p) { if (n >= 16) { fail(GL_INVALID_VALUE); return; } set(&attr[n].a, size, t, st, p); attr[n].unit = 0; }
API void glVertexAttribDivisor(GLuint n, GLuint d) { if (n >= 16) fail(GL_INVALID_VALUE); else attr[n].div = (int)d; }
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
API void* glMapBufferRange(GLenum t, GLintptr at_, GLsizeiptr n, GLbitfield how) { Buf* b = bound_buffer(t); if (!b || !in_buffer(b, at_, n)) return 0; if (b->mapped || !b->data) { fail(GL_INVALID_OPERATION); return 0; } buf_changed(b); b->mapped = (how & 3) == GL_MAP_READ_BIT ? GL_READ_ONLY : (how & 3) == GL_MAP_WRITE_BIT ? GL_WRITE_ONLY : GL_READ_WRITE; return b->data + at_; }
API void glFlushMappedBufferRange(GLenum t, GLintptr at_, GLsizeiptr n) { (void)at_; (void)n; Buf* b = bound_buffer(t); if (b && !b->mapped) fail(GL_INVALID_OPERATION); }
API void glCopyBufferSubData(GLenum from, GLenum to_, GLintptr a, GLintptr b, GLsizeiptr n) { Buf *x = bound_buffer(from), *y = bound_buffer(to_); if (x && y && in_buffer(x, a, n) && in_buffer(y, b, n) && n) { buf_changed(y); memmove(y->data + b, x->data + a, (size_t)n); } }
API void glGetBufferParameteri64v(GLenum t, GLenum p, GLint64* v) { GLint i = 0; glGetBufferParameteriv(t, p, &i); *v = i; }
API void glBindBufferRange(GLenum t, GLuint n, GLuint id, GLintptr a, GLsizeiptr b) { (void)n; (void)a; (void)b; glBindBuffer(t, id); }
API void glBindBufferBase(GLenum t, GLuint n, GLuint id) { (void)n; glBindBuffer(t, id); }
API void glTexBuffer(GLenum t, GLenum f, GLuint id) { (void)t; (void)f; (void)id; fail(GL_INVALID_OPERATION); }
API void glGetUniformIndices(GLuint id, GLsizei n, const GLchar* const* names, GLuint* to_) { Program* p = prog(id); for (int i = 0; i < n; i++) { to_[i] = GL_INVALID_INDEX; for (int k = 0; p && k < p->unis; k++) if (!strcmp(p->uni[k].name, names[i])) to_[i] = (GLuint)k; } }
API void glGetActiveUniformsiv(GLuint id, GLsizei n, const GLuint* which, GLenum what, GLint* v) { Program* p = prog(id); for (int i = 0; p && i < n; i++) { if (which[i] >= (GLuint)p->unis) { fail(GL_INVALID_VALUE); return; } const Uni* u = &p->uni[which[i]]; v[i] = what == GL_UNIFORM_TYPE ? (GLint)type_enum(u->t) : what == GL_UNIFORM_SIZE ? u->count : what == GL_UNIFORM_NAME_LENGTH ? (GLint)strlen(u->name) + 1 + (u->t.array ? 3 : 0) : what == GL_UNIFORM_IS_ROW_MAJOR ? 0 : -1; } }
API void glGetActiveUniformName(GLuint id, GLuint i, GLsizei room_, GLsizei* n, GLchar* to_) { GLint a; GLenum b; glGetActiveUniform(id, i, room_, n, &a, &b, to_); }
API GLuint glGetUniformBlockIndex(GLuint id, const GLchar* name) { (void)name; (void)prog(id); return GL_INVALID_INDEX; }
API void glGetActiveUniformBlockiv(GLuint id, GLuint i, GLenum p, GLint* v) { (void)id; (void)i; (void)p; (void)v; fail(GL_INVALID_VALUE); }
API void glGetActiveUniformBlockName(GLuint id, GLuint i, GLsizei r, GLsizei* n, GLchar* to_) { (void)id; (void)i; hand_out("", r, n, to_); fail(GL_INVALID_VALUE); }
API void glUniformBlockBinding(GLuint id, GLuint i, GLuint b) { (void)id; (void)i; (void)b; fail(GL_INVALID_VALUE); }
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
API void glGetIntegeri_v(GLenum p, GLuint i, GLint* v) { (void)i; glGetIntegerv(p, v); }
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