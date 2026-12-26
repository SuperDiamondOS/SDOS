/* What vulkan.c needs of gl.c beyond OpenGL; gl.c includes this file last. */
#include "sdvk.h"
/* The buffer id is this memory from now on, which stays the caller's; data 0: nothing, before it is
   deleted. shared: the program may change it at any time, so nothing about it is remembered. */
int sdgl_buffer_at(GLuint id, void* data, size_t size, int shared) {
    Buf* b = buffer(id); if (!b) { Buf* was = array_buf; glBindBuffer(GL_ARRAY_BUFFER, id); array_buf = was; if (!(b = buffer(id))) return 0; }
    if (data && b->data) return 0; buf_new(b); b->data = data; b->size = b->full = data ? size : 0; b->mapped = data && shared ? GL_READ_WRITE : 0; b->usage = GL_DYNAMIC_DRAW; return 1;
}
void sdgl_buffer_changed(GLuint id) { Buf* b = buffer(id); if (b) buf_changed(b); }
void sdgl_buffer_wrote(GLuint id, size_t at_, size_t n) { Buf* b = buffer(id); if (b && at_ < b->full) buf_wrote(b, at_, n < b->full - at_ ? n : b->full - at_); }          /* only these bytes */
/* The pixels of a level, taken back from the card; change: they will be written, rows y to y + h. No framebuffer object may be bound. */
uint32_t* sdgl_texels(GLuint id, int face, int level, int change, int y, int h) {
    Tex* t = texture(id, 0); Level* l = t && level >= 0 && level < LEVELS ? level_of(t, face, level, 0) : 0; if (!l || !l->px) return 0;
    gpu_fetch(l); if (change) gpu_changed(l, y, h); return l->px;
}
/* A draw with all that Vulkan's have. type 0: without indices, "at" is the first vertex, else a distance in the index buffer. */
void sdgl_draw(GLenum mode, int n, GLenum type, size_t at, int base, int first_instance, int instances) {
    for (instance = first_instance; instance < first_instance + instances; instance++) { if (type) glDrawElementsBaseVertex(mode, n, type, (const void*)at, base); else glDrawArrays(mode, (GLint)at, n); }
    instance = 0;
}
int sdgl_units(void) { return XU; }
int sdgl_largest(void) { return MAX_TEXTURE; }
