/* Framebuffer objects of gl.c, which includes this file: drawing into a texture or a
   renderbuffer (GL_ARB_framebuffer_object, one colour and one depth, no multisampling).

   A texture has the same layout as the window's picture, in memory and on the card. So fb, zb,
   W, H and the card's addresses simply point to the attached levels while an object is bound,
   and the window's own are kept in "window". Everything else in gl.c does not notice. */
typedef struct Rb { GLuint id; struct Rb* next; Level l; int inner; } Rb;
typedef struct { Tex* t; int face, level; Rb* r; } Attached;
struct Fbo { GLuint id; struct Fbo* next; Attached color, depth; Level spare[2]; unsigned char* sb; int sw, sh, nodraw; };
static Fbo *fbos, *reading, *drawing; static Rb *rbs, *cur_rb; static GLuint next_fbo = 1, next_rb = 1;
extern unsigned sdgl_quick;
static int inside_fbo;                                                        /* fb and the others are those of "drawing" */

static Fbo* find_fbo(GLuint id) { Fbo* f = fbos; while (f && f->id != id) f = f->next; return f; }
static Rb* find_rb(GLuint id) { Rb* r = rbs; while (r && r->id != id) r = r->next; return r; }
static Level* attached(const Attached* a) { return a->r ? &a->r->l : a->t ? level_of(a->t, a->face, a->level, 0) : 0; }
static GLenum fbo_status(const Fbo* f) {
    const Level *c = attached(&f->color), *d = attached(&f->depth);
    if (!c && !d) return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    if ((c && (!c->px || c->base == GL_DEPTH_COMPONENT)) || (d && (!d->px || d->base != GL_DEPTH_COMPONENT))) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
    if (c && c->base != GL_RGBA && c->base != GL_RGB) return GL_FRAMEBUFFER_UNSUPPORTED;
    return c && d && (FULL_W(c) != FULL_W(d) || FULL_H(c) != FULL_H(d)) ? GL_FRAMEBUFFER_UNSUPPORTED : GL_FRAMEBUFFER_COMPLETE;
}
/* With sdgl_half a picture that is exactly twice as wide and high as the window gets a quarter of the pixels: the
   window could not show more of them, and without a card each one costs. The program does not notice: viewport,
   scissor and gl_FragCoord are converted, and before it reads or writes pixels itself they are all there again. */
static int whole_only;
static int may_halve(const Attached* a, const Level* l) { return !l || (l->d <= 1 && !l->blocks && FULL_W(l) == 2 * W && FULL_H(l) == 2 * H && (!a->t || (!a->face && !a->level && !a->t->more && !a->t->make_mips && !a->t->level[1].px))); }
static void halve(Level* l, int half) {
    if (!l || l->half == half) return; int w = l->w, h = l->h, deep = l->base == GL_DEPTH_COMPONENT; uint32_t *p = l->px, *q = 0;
    if (half) { w /= 2; h /= 2; const size_t row = (size_t)w * 2;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const uint32_t* a = p + (size_t)(2 * y) * row + (size_t)(2 * x); uint32_t v = a[0];
            if (!deep && ((v ^ a[1]) | (v ^ a[row]) | (v ^ a[row + 1]))) { uint32_t o = 0; for (int k = 0; k < 32; k += 8) o |= ((v >> k & 255) + (a[1] >> k & 255) + (a[row] >> k & 255) + (a[row + 1] >> k & 255) + 2) / 4 << k; v = o; } p[(size_t)y * (size_t)w + (size_t)x] = v; }
        q = realloc(p, (size_t)w * (size_t)h * 4); if (!q) q = p;
    } else { if (!(q = malloc((size_t)w * (size_t)h * 16))) { fail(GL_OUT_OF_MEMORY); return; } for (int y = 0; y < 2 * h; y++) for (int x = 0; x < 2 * w; x++) q[(size_t)y * (size_t)(2 * w) + (size_t)x] = p[(size_t)(y / 2) * (size_t)w + (size_t)(x / 2)]; free(p); w *= 2; h *= 2; }
    l->px = q; l->w = w; l->h = h; l->half = (unsigned char)half; l->from = 0; l->to = h;
}
/* What is not attached exists all the same, so that nobody has to ask; but not on the card: there it lies
   behind the end of the memory (gpu->size), where the card reads 0 and what it writes is lost. */
static Level* spare(Fbo* f, int depth_, int w, int h) {
    Level* l = &f->spare[depth_]; if (l->px && l->w == w && l->h == h) return l;
    gpu_forget(l); free(l->px); memset(l, 0, sizeof(*l)); if (!(l->px = calloc((size_t)w * (size_t)h, 4))) return 0;
    l->w = w; l->h = h; l->d = 1; l->base = depth_ ? GL_DEPTH_COMPONENT : GL_RGBA; l->to = h;
    if (depth_) for (int i = 0; i < w * h; i++) { float one = 1; memcpy(&l->px[i], &one, 4); }
    return l;
}
static void fbo_leave(void) {
    if (!inside_fbo) return;
    if (gpu) (void)gpu_flush();
    Fbo* f = drawing; Level *c = attached(&f->color), *d = attached(&f->depth); if (!c) c = &f->spare[0]; if (!d) d = &f->spare[1];
    if (gpu) {
        c->used = d->used = epoch - 1; if (gpu_ahead & 1 && at.color < gpu->size) c->stale = 1; if (gpu_ahead & 2 && at.depth < gpu->size) d->stale = 1;
        if (soft_ahead) { gpu_changed(c, 0, c->h); gpu_changed(d, 0, d->h); }
        at.color = window.color; at.depth = window.depth; gpu_ahead = window.ahead; soft_ahead = window.soft; state_known = 0;
    }
    f->sb = sb; f->sw = W; f->sh = H; fb = window.fb; zb = window.zb; sb = window.sb; W = window.w; H = window.h; tiles_x = (W + 7) / 8; tiles_y = (H + 7) / 8; inside_fbo = window.away = opaque = 0; view = 1;
}
static void fbo_enter(void) {
    if (inside_fbo) return;
    no_target = drawing && (!fb || fbo_status(drawing) != GL_FRAMEBUFFER_COMPLETE); if (!drawing || no_target) return;
    Fbo* f = drawing; Level *c = attached(&f->color), *d = attached(&f->depth); 
    if (sdgl_half) { int half = !gpu && !whole_only && W * H >= 100000 && may_halve(&f->color, c) && may_halve(&f->depth, d); halve(c, half); halve(d, half); if (c && d && c->half != d->half) { no_target = 1; return; } }
    int w = c ? c->w : d->w, h = c ? c->h : d->h; view = (c ? c : d)->half ? .5f : 1;
    if (!c) c = spare(f, 0, w, h); if (!d) d = spare(f, 1, w, h); if (!c || !d) { fail(GL_OUT_OF_MEMORY); no_target = 1; return; }
    if (gpu) (void)gpu_flush();
    if (gpu && (uint32_t)w * (uint32_t)h > GPU_LARGEST) gpu_leave();
    TALLY((tally_to(w, h), 0)); if (gpu && (c == &f->spare[0] || !gpu_level(c)) && d != &f->spare[1]) (void)gpu_level(d);
    window.fb = fb; window.zb = zb; window.sb = sb; window.w = W; window.h = H; window.color = at.color; window.depth = at.depth; window.ahead = gpu_ahead; window.soft = soft_ahead;
    if (f->sb && (f->sw != w || f->sh != h)) { free(f->sb); f->sb = 0; }
    fb = c->px; zb = (float*)d->px; sb = f->sb; W = w; H = h; tiles_x = (W + 7) / 8; tiles_y = (H + 7) / 8; inside_fbo = window.away = fbo_used = 1; opaque = c->base == GL_RGB;
    if (gpu) { at.color = c == &f->spare[0] ? gpu->size : c->off; at.depth = d == &f->spare[1] ? gpu->size : d->off; gpu_ahead = (c->stale ? 1 : 0) | (d->stale ? 2 : 0); c->stale = d->stale = 0; soft_ahead = 0; state_known = 0; }
}
/* Around everything that changes or reads levels which may be attached. */
static void fbo_to(Fbo* f) { if (f == drawing) return; fbo_leave(); *(drawing ? &drawing->nodraw : &window.nodraw) = s.nodraw; drawing = f; s.nodraw = f ? f->nodraw : window.nodraw; fbo_enter(); }
/* Pixels are read from "reading": goes there, gives where to go back to. */
static Fbo* fbo_read(void) { Fbo* f = drawing; whole_only = 1; if (view < 1 && f == reading) { fbo_leave(); fbo_enter(); } fbo_to(reading); whole_only = 0; return f; }
static void all_there(Level* l) { if (!l->half) return; fbo_leave(); halve(l, 0); whole_only = 1; fbo_enter(); whole_only = 0; }
static int fbo_uses(const Level* l) { return inside_fbo && l->px && (l->px == fb || l->px == (uint32_t*)zb); }
/* For gpu_evict(): also the pictures of renderbuffers and the spare ones, whose pixels nobody may ask for (keep). */
static void fbo_oldest(Level** l, int* keep) {
#define OLDER_(x, k_) do { Level* x_ = (x); if (x_->slot && x_->used != epoch && !fbo_uses(x_) && (!*l || later((*l)->used, x_->used))) { *l = x_; *keep = k_; } } while (0)
    for (Rb* r = rbs; r; r = r->next) OLDER_(&r->l, 0);
    for (Fbo* f = fbos; f; f = f->next) for (int i = 0; i < 2; i++) OLDER_(&f->spare[i], 1);
}
/* From gpu_leave(): takes over what only the card has, except the present target. */
static void fbo_rescue(void) {
    if (window.away) { size_t n = (size_t)window.w * (size_t)window.h * 4; if (window.ahead & 1) from_card(window.color, window.fb, n); if (window.ahead & 2) from_card(window.depth, window.zb, n); window.ahead = window.soft = 0; }
    for (Rb* r = rbs; r; r = r->next) { if (r->l.stale) from_card(r->l.off, r->l.px, (size_t)r->l.w * (size_t)r->l.h * 4); r->l.stale = 0; r->l.slot = 0; r->l.from = 0; r->l.to = r->l.h; }
    for (Fbo* f = fbos; f; f = f->next) for (int i = 0; i < 2; i++) { Level* l = &f->spare[i]; if (l->stale) from_card(l->off, l->px, (size_t)l->w * (size_t)l->h * 4); l->stale = 0; l->slot = 0; l->from = 0; l->to = l->h; }
}
static void fbo_forget_texture(const Tex* t) { fbo_leave(); for (Fbo* f = fbos; f; f = f->next) { if (f->color.t == t) memset(&f->color, 0, sizeof(f->color)); if (f->depth.t == t) memset(&f->depth, 0, sizeof(f->depth)); } fbo_enter(); }

API GLboolean glIsFramebuffer(GLuint id) { return find_fbo(id) != 0; }
API void glGenFramebuffers(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) id[i] = next_fbo++; }
API void glBindFramebuffer(GLenum target, GLuint id) {
    if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER && target != GL_READ_FRAMEBUFFER) { fail(GL_INVALID_ENUM); return; }
    Fbo* f = id ? find_fbo(id) : 0; if (id && !f) { if (!(f = calloc(1, sizeof(*f)))) { fail(GL_OUT_OF_MEMORY); return; } f->id = id; f->next = fbos; fbos = f; if (id >= next_fbo) next_fbo = id + 1; }
    if (target != GL_DRAW_FRAMEBUFFER) reading = f;
    if (target != GL_READ_FRAMEBUFFER) fbo_to(f);
}
API void glDeleteFramebuffers(GLsizei n, const GLuint* id) {
    for (int i = 0; i < n; i++) for (Fbo** p = &fbos; *p; p = &(*p)->next) if ((*p)->id == id[i] && id[i]) {
        Fbo* f = *p; if (reading == f) reading = 0; if (drawing == f) fbo_to(0);
        *p = f->next; for (int k = 0; k < 2; k++) { gpu_forget(&f->spare[k]); free(f->spare[k].px); } free(f->sb); free(f); break; }
}
static Fbo* bound_fbo(GLenum target) { Fbo* f = target == GL_READ_FRAMEBUFFER ? reading : drawing; if (!f) fail(GL_INVALID_OPERATION); return f; }
API GLenum glCheckFramebufferStatus(GLenum target) { const Fbo* f = target == GL_READ_FRAMEBUFFER ? reading : drawing; return f ? fbo_status(f) : GL_FRAMEBUFFER_COMPLETE; }
static void attach(GLenum target, GLenum where, const Attached* a) {
    Fbo* f = bound_fbo(target); if (!f) return; if (where == GL_STENCIL_ATTACHMENT) return;                  /* every target has a stencil here */
    if (where - GL_COLOR_ATTACHMENT0 < 16 && where != GL_COLOR_ATTACHMENT0) { if (a->t || a->r) fail(GL_INVALID_OPERATION); return; }
    int was = f == drawing; if (was) fbo_leave();
    if (where == GL_COLOR_ATTACHMENT0) f->color = *a; else if (where == GL_DEPTH_ATTACHMENT || where == GL_DEPTH_STENCIL_ATTACHMENT) f->depth = *a; else fail(GL_INVALID_ENUM);
    if (was) fbo_enter();
}
API void glFramebufferTexture2D(GLenum target, GLenum where, GLenum kind, GLuint id, GLint level) { Attached a = {0}; if (id) { a.t = texture(id, 0); a.level = level; if (kind - GL_TEXTURE_CUBE_MAP_POSITIVE_X < 6) a.face = (int)(kind - GL_TEXTURE_CUBE_MAP_POSITIVE_X); if (!a.t || level < 0 || level >= LEVELS) { fail(GL_INVALID_OPERATION); return; } } attach(target, where, &a); }
API void glFramebufferTexture1D(GLenum target, GLenum where, GLenum kind, GLuint id, GLint level) { glFramebufferTexture2D(target, where, kind, id, level); }
API void glFramebufferTexture(GLenum target, GLenum where, GLuint id, GLint level) { glFramebufferTexture2D(target, where, GL_TEXTURE_2D, id, level); }
API void glFramebufferTexture3D(GLenum t, GLenum w, GLenum k, GLuint id, GLint l, GLint z) { (void)t; (void)w; (void)k; (void)id; (void)l; (void)z; fail(GL_INVALID_OPERATION); }
API void glFramebufferTextureLayer(GLenum t, GLenum w, GLuint id, GLint l, GLint z) { glFramebufferTexture3D(t, w, 0, id, l, z); }
API void glFramebufferRenderbuffer(GLenum target, GLenum where, GLenum kind, GLuint id) { (void)kind; Attached a = {0}; if (id && !(a.r = find_rb(id))) { fail(GL_INVALID_OPERATION); return; } attach(target, where, &a); }
API void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum where, GLenum p, GLint* v) {
    const Fbo* f = bound_fbo(target); *v = 0; if (!f) return; const Attached* a = where == GL_COLOR_ATTACHMENT0 ? &f->color : &f->depth;
    if (p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) *v = a->t ? GL_TEXTURE : a->r ? GL_RENDERBUFFER : GL_NONE; else if (p == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME) *v = (GLint)(a->t ? a->t->id : a->r ? a->r->id : 0); else if (p == GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL) *v = a->level;
}

API GLboolean glIsRenderbuffer(GLuint id) { return find_rb(id) != 0; }
API void glGenRenderbuffers(GLsizei n, GLuint* id) { for (int i = 0; i < n; i++) id[i] = next_rb++; }
API void glBindRenderbuffer(GLenum target, GLuint id) {
    if (target != GL_RENDERBUFFER) { fail(GL_INVALID_ENUM); return; }
    Rb* r = id ? find_rb(id) : 0; if (id && !r) { if (!(r = calloc(1, sizeof(*r)))) { fail(GL_OUT_OF_MEMORY); return; } r->id = id; r->next = rbs; rbs = r; if (id >= next_rb) next_rb = id + 1; } cur_rb = r;
}
API void glDeleteRenderbuffers(GLsizei n, const GLuint* id) {
    fbo_leave();
    for (int i = 0; i < n; i++) for (Rb** p = &rbs; *p; p = &(*p)->next) if ((*p)->id == id[i] && id[i]) {
        Rb* r = *p; *p = r->next; if (cur_rb == r) cur_rb = 0;
        for (Fbo* f = fbos; f; f = f->next) { if (f->color.r == r) f->color.r = 0; if (f->depth.r == r) f->depth.r = 0; }
        gpu_forget(&r->l); free(r->l.px); free(r); break; }
    fbo_enter();
}
API void glRenderbufferStorage(GLenum target, GLenum inner, GLsizei w, GLsizei h) {
    (void)target; if (!cur_rb) { fail(GL_INVALID_OPERATION); return; } if (w < 0 || h < 0 || w > MAX_TEXTURE || h > MAX_TEXTURE) { fail(GL_INVALID_VALUE); return; }
    fbo_leave(); Level* l = &cur_rb->l; gpu_forget(l); free(l->px); memset(l, 0, sizeof(*l)); cur_rb->inner = (int)inner;
    if (w && h) { if ((l->px = calloc((size_t)w * (size_t)h, 4))) { l->w = w; l->h = h; l->d = 1; l->base = base_of((int)inner); l->to = h; if (l->base == GL_RGB) fill(l->px, w * h, 0xff000000u); } else fail(GL_OUT_OF_MEMORY); }
    fbo_enter();
}
API void glRenderbufferStorageMultisample(GLenum t, GLsizei n, GLenum inner, GLsizei w, GLsizei h) { if (n > 0) { fail(GL_INVALID_VALUE); return; } glRenderbufferStorage(t, inner, w, h); }
API void glGetRenderbufferParameteriv(GLenum t, GLenum p, GLint* v) {
    (void)t; *v = 0; if (!cur_rb) { fail(GL_INVALID_OPERATION); return; } int depth_ = cur_rb->l.base == GL_DEPTH_COMPONENT;
    switch (p) { case GL_RENDERBUFFER_WIDTH: *v = FULL_W(&cur_rb->l); break; case GL_RENDERBUFFER_HEIGHT: *v = FULL_H(&cur_rb->l); break; case GL_RENDERBUFFER_INTERNAL_FORMAT: *v = cur_rb->inner; break; case GL_RENDERBUFFER_DEPTH_SIZE: *v = depth_ ? 24 : 0; break; case GL_RENDERBUFFER_STENCIL_SIZE: *v = depth_ ? 8 : 0; break;
    case GL_RENDERBUFFER_RED_SIZE: case GL_RENDERBUFFER_GREEN_SIZE: case GL_RENDERBUFFER_BLUE_SIZE: case GL_RENDERBUFFER_ALPHA_SIZE: *v = depth_ ? 0 : 8; break; }
}
API void glGenerateMipmap(GLenum target) {
    int face; Tex* t = target_tex(target, &face); if (!t) { fail(GL_INVALID_ENUM); return; } if (!level_of(t, face, 0, 0)->px) return; all_there(level_of(t, face, 0, 0));
    fbo_leave(); int was = t->make_mips; t->make_mips = 1; for (face = 0; face < (target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) mipmaps(t, face, 0); t->make_mips = was; fbo_enter();
}
/* The colours of a framebuffer object as a rectangle with a texture, so that the card copies them and nobody
   waits. Minecraft puts each finished picture into the window this way. 1: done; 0: not for this way. */
static int blit_card(const int* from, const int* to) {
    if (!gpu || !reading || reading == drawing || no_target || !fb || at.color >= gpu->size) return 0;
    Level* l = attached(&reading->color); if (!l || fbo_status(reading) != GL_FRAMEBUFFER_COMPLETE || fbo_uses(l) || l->srgb) return 0;
    for (int i = 0; i < 4; i++) if (from[i] < 0 || from[i] > (i & 1 ? l->h : l->w) || abs(to[i]) > 8192) return 0;
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 1;
    static Tex plain; plain.ws = plain.wt = GL_CLAMP_TO_EDGE; plain.min = plain.mag = GL_NEAREST; plain.base = GL_RGBA;
    struct { int blend, alpha, fog, depth, offset; GLenum env; } old_ = {s.blend, s.alpha, s.fog, s.depth, s.offset_fill, s.env[0]}; __typeof__(easy) easy_ = easy; __typeof__(s.cmask[0]) mask_[4]; memcpy(mask_, s.cmask, sizeof(mask_));
    memset(&easy, 0, sizeof(easy)); easy.from[1] = 1; s.blend = s.alpha = s.fog = s.depth = s.offset_fill = 0; s.env[0] = GL_MODULATE; for (int k = 0; k < 4; k++) s.cmask[k] = 1;
    ras.t[0] = &plain; ras.t[1] = 0; ras.l[0] = given.l = l; ras.l[1] = 0; ras.lin[0] = given.linear = 0; gpu_state(); Scr c[4]; memset(c, 0, sizeof(c));
    for (int i = 0; i < 4; i++) { int x = i == 1 || i == 2, y = i > 1; float* a = c[i].a; c[i].x = (float)to[x * 2]; c[i].y = (float)to[y * 2 + 1]; a[A_W] = a[A_FOG] = 1; for (int k = 0; k < 4; k++) a[A_R + k] = 255; a[A_S0] = (float)from[x * 2] / (float)l->w; a[A_T0] = (float)from[y * 2 + 1] / (float)l->h; }
    int done = gpu_polygon(c, 4) == 2 && gpu; given.l = 0; ras.t[0] = 0; easy = easy_; memcpy(s.cmask, mask_, sizeof(mask_)); s.blend = old_.blend; s.alpha = old_.alpha; s.fog = old_.fog; s.depth = old_.depth; s.offset_fill = old_.offset; s.env[0] = old_.env; if (done) sdgl_quick++; return done;
}
/* Otherwise through memory: both pictures are read back if the card has them. */
static void blit(GLint x0, GLint y0, GLint x1, GLint y1, GLint u0, GLint v0, GLint u1, GLint v1, GLbitfield mask) {
    int w = abs(x1 - x0), h = abs(y1 - y0), tw = abs(u1 - u0), th = abs(v1 - v0); if (!w || !h || !tw || !th) return;
    int col = (mask & GL_COLOR_BUFFER_BIT) != 0, dep = (mask & GL_DEPTH_BUFFER_BIT) != 0; if (!col && !dep) return;
    if (col && !dep) { int from[4] = {x0, y0, x1, y1}, to[4] = {u0, v0, u1, v1}; if (blit_card(from, to)) return; }
    uint32_t* c = col ? calloc((size_t)w * (size_t)h, 4) : 0; float* d = dep ? calloc((size_t)w * (size_t)h, 4) : 0; Fbo* to_ = drawing; if ((col && !c) || (dep && !d)) { free(c); free(d); fail(GL_OUT_OF_MEMORY); return; }
    int sx = x0 < x1 ? x0 : x1, sy = y0 < y1 ? y0 : y1, dx = u0 < u1 ? u0 : u1, dy = v0 < v1 ? v0 : v1, turn_x = (x1 < x0) != (u1 < u0), turn_y = (y1 < y0) != (v1 < v0);
    fbo_to(reading); if (no_target) { fbo_to(to_); fail(GL_INVALID_FRAMEBUFFER_OPERATION); free(c); free(d); return; } gpu_look(dep);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (sx + x >= 0 && sx + x < W && sy + y >= 0 && sy + y < H) { size_t from = (size_t)(sy + y) * (size_t)W + (size_t)(sx + x), i = (size_t)y * (size_t)w + (size_t)x; if (c) c[i] = fb[from]; if (d) d[i] = zb[from]; }
    fbo_to(to_); if (no_target) { fail(GL_INVALID_FRAMEBUFFER_OPERATION); free(c); free(d); return; } gpu_look(1); raster_state();
    for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) if (dx + x >= ras.x0 && dx + x < ras.x1 && dy + y >= ras.y0 && dy + y < ras.y1) {
        int a = (int)(((int64_t)(2 * x + 1) * w) / (2 * tw)), b = (int)(((int64_t)(2 * y + 1) * h) / (2 * th)); if (turn_x) a = w - 1 - a; if (turn_y) b = h - 1 - b;
        size_t i = (size_t)b * (size_t)w + (size_t)a, o = (size_t)(dy + y) * (size_t)W + (size_t)(dx + x); if (c) fb[o] = opaque ? c[i] | 0xff000000u : c[i]; if (d) zb[o] = d[i]; }
    if (gpu) soft_ahead = 1;
    free(c); free(d);
}
API void glBlitFramebuffer(GLint x0, GLint y0, GLint x1, GLint y1, GLint u0, GLint v0, GLint u1, GLint v1, GLbitfield mask, GLenum filter) {
    (void)filter; whole_only = 1; if (view < 1) { fbo_leave(); fbo_enter(); } blit(x0, y0, x1, y1, u0, v0, u1, v1, mask); whole_only = 0;
}
/* The names of GL_EXT_framebuffer_object. */
#define SAME(type, name, args) API type name##EXT args __attribute__((alias(#name)))
SAME(GLboolean, glIsFramebuffer, (GLuint)); SAME(void, glGenFramebuffers, (GLsizei, GLuint*)); SAME(void, glBindFramebuffer, (GLenum, GLuint)); SAME(void, glDeleteFramebuffers, (GLsizei, const GLuint*)); SAME(GLenum, glCheckFramebufferStatus, (GLenum));
SAME(void, glFramebufferTexture1D, (GLenum, GLenum, GLenum, GLuint, GLint)); SAME(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)); SAME(void, glFramebufferTexture3D, (GLenum, GLenum, GLenum, GLuint, GLint, GLint)); SAME(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint));
SAME(void, glGetFramebufferAttachmentParameteriv, (GLenum, GLenum, GLenum, GLint*)); SAME(GLboolean, glIsRenderbuffer, (GLuint)); SAME(void, glGenRenderbuffers, (GLsizei, GLuint*)); SAME(void, glBindRenderbuffer, (GLenum, GLuint)); SAME(void, glDeleteRenderbuffers, (GLsizei, const GLuint*));
SAME(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)); SAME(void, glGetRenderbufferParameteriv, (GLenum, GLenum, GLint*)); SAME(void, glGenerateMipmap, (GLenum)); SAME(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum));
