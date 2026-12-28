/* Parts of OpenGL 4 that a program finds as extensions of 3.3; gl.c includes this file. A 4.0 it is not: that
   wants tessellation, and later versions compute shaders and images that shaders write. */

/* ---- 4.2: the first instance ----------------------------------------------------------------- */
API void glDrawArraysInstancedBaseInstance(GLenum m, GLint first, GLsizei n, GLsizei k, GLuint from) { first_instance = (int)from; glDrawArraysInstanced(m, first, n, k); first_instance = 0; }
API void glDrawElementsInstancedBaseVertexBaseInstance(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei k, GLint base, GLuint from) { first_instance = (int)from; glDrawElementsInstancedBaseVertex(m, n, t, p, k, base); first_instance = 0; }
API void glDrawElementsInstancedBaseInstance(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei k, GLuint from) { glDrawElementsInstancedBaseVertexBaseInstance(m, n, t, p, k, 0, from); }

/* ---- 4.0 and 4.3: draws whose numbers lie in a buffer ----------------------------------------- */
static const unsigned char* order(const void* at_, size_t bytes) { /* without a buffer the 3.3 core profile has none, others take a pointer */
    Buf* b = other_buf[5]; if (!b) { if (!at_) fail(GL_INVALID_OPERATION); return at_; }
    if ((size_t)at_ % 4) { fail(GL_INVALID_VALUE); return 0; } if (!b->data || (size_t)at_ > b->full || b->full - (size_t)at_ < bytes) { fail(GL_INVALID_OPERATION); return 0; }
    return hold(b, (size_t)at_ + bytes) ? b->data + (size_t)at_ : 0;
}
API void glMultiDrawArraysIndirect(GLenum m, const void* at_, GLsizei n, GLsizei step) {
    if (n < 0 || step % 4) { fail(GL_INVALID_VALUE); return; } if (!step) step = 16; const unsigned char* p = n ? order(at_, (size_t)(n - 1) * (size_t)step + 16) : 0;
    for (int i = 0; p && i < n; i++) { GLuint c[4]; memcpy(c, p + (size_t)i * (size_t)step, 16); if (c[0] && c[1]) glDrawArraysInstancedBaseInstance(m, (GLint)c[2], (GLsizei)c[0], (GLsizei)c[1], c[3]); }
}
API void glMultiDrawElementsIndirect(GLenum m, GLenum t, const void* at_, GLsizei n, GLsizei step) {
    if (n < 0 || step % 4) { fail(GL_INVALID_VALUE); return; } if (!index_buf) { fail(GL_INVALID_OPERATION); return; } if (!step) step = 20; const unsigned char* p = n ? order(at_, (size_t)(n - 1) * (size_t)step + 20) : 0;
    for (int i = 0; p && i < n; i++) { GLuint c[5]; memcpy(c, p + (size_t)i * (size_t)step, 20); if (c[0] && c[1]) glDrawElementsInstancedBaseVertexBaseInstance(m, (GLsizei)c[0], t, (const void*)((size_t)c[2] * (size_t)type_size(t)), (GLsizei)c[1], (GLint)c[3], c[4]); }
}
API void glDrawArraysIndirect(GLenum m, const void* at_) { glMultiDrawArraysIndirect(m, at_, 1, 0); }
API void glDrawElementsIndirect(GLenum m, GLenum t, const void* at_) { glMultiDrawElementsIndirect(m, t, at_, 1, 0); }

/* ---- 4.2: textures of a fixed size -------------------------------------------------------------- */
static void storage(GLenum t, int dims, int levels, GLenum f, int w, int h, int d) {
    if (levels < 1 || levels > LEVELS || w < 1 || h < 1 || d < 1) { fail(GL_INVALID_VALUE); return; }
    int deep = f == GL_DEPTH_COMPONENT16 || f == GL_DEPTH_COMPONENT24 || f == GL_DEPTH_COMPONENT32 || f == GL_DEPTH_COMPONENT32F, both = f == GL_DEPTH24_STENCIL8; GLenum form = both ? GL_DEPTH_STENCIL : deep ? GL_DEPTH_COMPONENT : GL_RGBA, type = both ? GL_UNSIGNED_INT_24_8 : deep ? GL_FLOAT : GL_UNSIGNED_BYTE;
    Buf* was = unpack_buf; unpack_buf = 0;
    for (int l = 0; l < levels; l++) {
        if (dims == 1) glTexImage1D(t, l, (GLint)f, w, 0, form, type, 0); else if (dims == 3) glTexImage3D(t, l, (GLint)f, w, h, d, 0, form, type, 0);
        else for (int k = 0; k < (t == GL_TEXTURE_CUBE_MAP ? 6 : 1); k++) glTexImage2D(t == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)k : t, l, (GLint)f, w, h, 0, form, type, 0);
#ifdef SDGL_COLD
        int light; if (dims == 2) for (int k = 0; k < (t == GL_TEXTURE_CUBE_MAP ? 6 : 1); k++) cold_blank(t == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)k : t, l, block_kind(f, &light));
#endif
        w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; d = d > 1 ? d / 2 : 1;
    }
    unpack_buf = was; glTexParameteri(t, GL_TEXTURE_MAX_LEVEL, levels - 1);
}
API void glTexStorage1D(GLenum t, GLsizei levels, GLenum f, GLsizei w) { storage(t, 1, levels, f, w, 1, 1); }
API void glTexStorage2D(GLenum t, GLsizei levels, GLenum f, GLsizei w, GLsizei h) { storage(t, 2, levels, f, w, h, 1); }
API void glTexStorage3D(GLenum t, GLsizei levels, GLenum f, GLsizei w, GLsizei h, GLsizei d) { storage(t, 3, levels, f, w, h, d); }

/* ---- 4.3: how an attribute looks apart from where it lies ----------------------------------------- */
static void join(int n) { /* attribute n out of its look and its place */
    __typeof__(attr[0])*a = &attr[n], *b = &attr[a->place ? a->place - 1 : n]; a->a.buf = b->vb; a->a.p = (const unsigned char*)(b->vo + (size_t)a->rel); a->a.stride = b->vs; a->div = b->vd;
    if (!b->vs) a->div = 0x7fffffff;        /* all vertices share one */
}
static void look_of(GLuint n, GLint size, GLenum t, int unit, GLuint rel) { if (n >= 16 || size < 1 || size > 4 || rel > 2047) { fail(GL_INVALID_VALUE); return; } attr[n].a.size = size; attr[n].a.type = t; attr[n].unit = unit; attr[n].rel = (int)rel; join((int)n); }
API void glVertexAttribFormat(GLuint n, GLint size, GLenum t, GLboolean unit, GLuint rel) { look_of(n, size, t, unit != 0, rel); }
API void glVertexAttribIFormat(GLuint n, GLint size, GLenum t, GLuint rel) { look_of(n, size, t, 0, rel); }
API void glVertexAttribLFormat(GLuint n, GLint size, GLenum t, GLuint rel) { (void)n; (void)size; (void)t; (void)rel; fail(GL_INVALID_OPERATION); }
API void glVertexAttribBinding(GLuint n, GLuint place) { if (n >= 16 || place >= 16) { fail(GL_INVALID_VALUE); return; } attr[n].place = (int)place + 1; join((int)n); }
static void placed(GLuint place) { for (int k = 0; k < 16; k++) if (attr[k].a.type && (attr[k].place ? attr[k].place - 1 : k) == (int)place) join(k); }
API void glBindVertexBuffer(GLuint place, GLuint id, GLintptr at_, GLsizei step) {
    if (place >= 16 || at_ < 0 || step < 0 || step > 2048) { fail(GL_INVALID_VALUE); return; } Buf* b = id ? buffer(id) : 0; if (id && !b) { Buf* was = array_buf; glBindBuffer(GL_ARRAY_BUFFER, id); b = array_buf; array_buf = was; }
    attr[place].vb = b; attr[place].vo = (size_t)at_; attr[place].vs = step; placed(place);
}
API void glVertexBindingDivisor(GLuint place, GLuint d) { if (place >= 16) { fail(GL_INVALID_VALUE); return; } attr[place].vd = (int)d; placed(place); }
