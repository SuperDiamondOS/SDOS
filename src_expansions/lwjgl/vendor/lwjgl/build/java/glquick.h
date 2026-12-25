/* Shader programs the quick way; gl.c includes this file. The vertex shader runs on the
   processor, the card (or triangle()) draws. What a fragment shader does with one texel is
   worked out at the corners of a polygon, by running it with a texel of 0 and one of 1:

       result = texel * a + b

   a becomes the colour of the corner, b the fog: its colour, as much as the corner has of it.
   "discard" becomes an alpha test. Large polygons are looked at in the middle too and cut in
   four where that does not fit. Programs that do more take the slow way of glwide.h: two
   textures, slopes, gl_FragCoord, depth of their own, loops, a result that is no such sum. */
unsigned sdgl_quick;          /* draws that went this way */
int sdgl_slow;                /* for tests: none does */
static struct { __m128 texel[4], at[2]; int unit, mode, asked; } probe;
static void probe_texture(void* user, int unit, int mode, const __m128* at, __m128* out) { (void)user; probe.unit = unit; probe.mode = mode; probe.at[0] = at[0]; probe.at[1] = at[1]; probe.asked = 1; memcpy(out, probe.texel, 64); }
static void more_regs(Program* p, int k, int n) { int had = p->code[k]->regs + 1; __m128* r = _mm_malloc((size_t)(n + 1) * 16, 16); if (!r) { p->quick = 0; return; } memset(r, 0, (size_t)(n + 1) * 16); memcpy(r, p->regs[k], (size_t)had * 16); _mm_free(p->regs[k]); p->regs[k] = r; }
static void drop_parts(Program* p) { GlslShader** all[] = {&p->place, &p->place1, &p->rest, &p->rest1, &p->paint, &p->paint1, &p->test}; for (int i = 0; i < 7; i++) { glsl_free(*all[i]); *all[i] = 0; } p->quick = 0; }
/* After linking: can this program go the quick way at all? */
static void prepare_quick(Program* p) {
    const GlslShader *v = p->code[0], *f = p->code[1]; p->quick = 0; p->dirty = 1; p->id_ = p->turn = -1; if (!v || !f || p->color < 0 || p->position < 0 || p->fragdepth >= 0 || p->clipvertex >= 0) return;
    int flat = 0, n = 0; for (int i = 0; i < p->ins; i++) { if (p->in[i].slot < V_USER) return; n += p->in[i].n; flat |= p->in[i].flat; } if (n > V_ALL - V_USER) return;
    for (int i = 0; i < v->inputs; i++) { const GlslVar* q = &v->input[i]; if (!q->builtin || !v->used[q->reg]) { int any = 0; for (int k = 0; q->builtin && k < glsl_size(v, q->t); k++) any |= v->used[q->reg + k]; if (!any) continue; } if (!strcmp(q->name, "gl_VertexID")) p->id_ = q->reg; else if (!strcmp(q->name, "gl_InstanceID")) p->turn = q->reg; else return; }
    uint8_t* w = calloc(1, (size_t)(v->statics > f->statics ? v->statics : f->statics) + 1); if (!w) return;
    memset(w + p->position, 1, 4); p->place = glsl_part(v, w, 0, 0, &p->place1); memset(w + p->position, 0, 4);
    for (int i = 0; i < p->outs; i++) if (p->out[i].slot >= V_USER) memset(w + p->out[i].reg, 1, (size_t)p->out[i].n);
    if (p->place) p->rest = glsl_part(v, w, 0, p->place->regs, &p->rest1); memset(w, 0, (size_t)v->statics);
    memset(w + p->color, 1, 4); p->paint = glsl_part(f, w, 0, 0, &p->paint1); if (glsl_count(f, GLSL_DISCARDS)) p->test = glsl_part(f, w, 1, 0, 0); free(w);
    if (!p->place || !p->rest || !p->paint || (glsl_count(f, GLSL_DISCARDS) && !p->test) || glsl_count(p->paint, GLSL_SLOPES) || (p->test && glsl_count(p->test, GLSL_SLOPES))) { drop_parts(p); return; }
    p->textures = glsl_count(p->paint, GLSL_TEXTURES); if (p->textures > 1 || (p->test && glsl_count(p->test, GLSL_TEXTURES) != p->textures)) { drop_parts(p); return; }
    p->quick = 1; p->flat = flat; p->looks = glsl_count(v, GLSL_TEXTURES) != 0; more_regs(p, 0, p->rest->regs); more_regs(p, 1, p->paint->regs);
    p->place_atts = p->rest_atts = 0; for (int i = 0; i < p->atts; i++) { int k = p->att[i].t.rows * p->att[i].t.cols; if (glsl_uses(p->place, p->att[i].reg, k)) p->place_atts |= 1u << i; else if (glsl_uses(p->rest, p->att[i].reg, k)) p->rest_atts |= 1u << i; }
    p->builtins = 0; for (int k = 0; k < 2; k++) for (int i = 0; i < p->code[k]->uniforms; i++) if (p->code[k]->uniform[i].builtin) p->builtins = 1;
}

typedef struct { float a[4][4], b[4][4], s[4], t[4]; } Shade;                         /* four corners */
typedef struct { Out o; float v[V_ALL - V_USER]; } Corner;
static struct { int textured, begun, keep, limit; float fog[3], seen; } quick;
static void aos(const __m128* r, float o[4][4]) { __m128 a = r[0], b = r[1], c = r[2], d = r[3]; _MM_TRANSPOSE4_PS(a, b, c, d); _mm_storeu_ps(o[0], a); _mm_storeu_ps(o[1], b); _mm_storeu_ps(o[2], c); _mm_storeu_ps(o[3], d); }
static void run_paint(float x, float o[4][4]) { for (int k = 0; k < 4; k++) probe.texel[k] = _mm_set1_ps(x); __m128* r = program->regs[1]; (void)glsl_run(program->paint, r, 15, probe_texture, r); aos(r + program->color, o); }
/* The registers of the fragment shader hold what the four corners hand on. */
static void shade_corners(Shade* h) {
    if (!quick.textured) { run_paint(0, h->a); memset(h->b, 0, sizeof(h->b)); return; }
    run_paint(0, h->b); _mm_storeu_ps(h->s, probe.at[0]); _mm_storeu_ps(h->t, probe.at[1]); run_paint(1, h->a); for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) h->a[i][k] -= h->b[i][k];
}
/* Is it a sum for other texels too? */
static int is_sum(const Shade* h, int n) {
    if (!quick.textured) return 1;
    static const float at_[4][4] = {{.8f, .3f, .6f, .9f}, {.2f, .9f, .4f, .6f}, {.5f, .1f, .95f, .75f}, {.35f, .65f, .15f, 1}}; float o[4][4]; for (int k = 0; k < 4; k++) probe.texel[k] = _mm_setr_ps(at_[0][k], at_[1][k], at_[2][k], at_[3][k]);
    __m128* r = program->regs[1]; (void)glsl_run(program->paint, r, 15, probe_texture, r); aos(r + program->color, o);
    for (int i = 0; i < n; i++) for (int k = 0; k < 4; k++) { if (h->a[i][k] < -.002f || h->b[i][k] < -.002f) return 0; if (!(fabsf(o[i][k] - (h->a[i][k] * at_[i][k] + h->b[i][k])) < .006f)) return 0; }
    return 1;
}
/* From which alpha of the texel on are pixels kept? 0 to 255; 256: none is. */
static int kept_from(void) {
    int lo = 0, hi = 256; __m128* r = program->regs[1]; int n = program->ins; __m128 was[V_ALL - V_USER]; int c = 0;
    for (int i = 0; i < n; i++) for (int k = 0; k < program->in[i].n; k++) { __m128* q = r + program->in[i].reg + k; was[c++] = *q; *q = _mm_shuffle_ps(*q, *q, 0); }
    for (int k = 0; k < 3; k++) probe.texel[k] = _mm_set1_ps(1);
    while (lo < hi) { float at_[4]; int step = (hi - lo + 4) / 5, m; if (step < 1) step = 1; for (int i = 0; i < 4; i++) { int x = lo + step * i; at_[i] = (float)(x > 255 ? 255 : x) / 255.f; } probe.texel[3] = _mm_loadu_ps(at_); m = glsl_run(program->test, r, 15, probe_texture, r);
        int first = 0; while (first < 4 && !(m >> first & 1)) first++; if (first < 4) hi = lo + step * first < hi ? lo + step * first : hi; if (first) lo = lo + step * (first - 1) + 1; if (lo >= 256) { lo = 256; break; } if (!first) break; }
    c = 0; for (int i = 0; i < n; i++) for (int k = 0; k < program->in[i].n; k++) r[program->in[i].reg + k] = was[c++]; return hi < lo ? hi : lo;
}
static void quick_state(void) { choose_span(); gpu_state(); }
/* The alpha test that stands for "discard", for a polygon whose corner 0 has this alpha; 1: it changed. */
static int alpha_limit(float a) {
    int k = kept_from(), was = quick.limit; quick.seen = a; if (a > 1) a = 1; int ref = k > 255 ? 255 : (int)((float)k * a + .5f) - 1; if (!k) ref = -1;
    if (was > -2 && abs(ref - was) < 3 && (ref < 0) == (was < 0)) return 0;
    quick.limit = ref; s.alpha = ref >= 0; s.afunc = GL_GREATER; s.aref = ref < 0 ? 0 : (float)ref / 255.f; return 1;
}
/* The first polygon that can be seen decides; 0: not for this way. Its corner 0 is in lane 0. */
static int begin_quick(const Shade* h, int n) {
    if (!is_sum(h, n)) return 0;
    quick.keep = 0; for (int i = 0; i < n; i++) if (h->b[i][3] > .008f) quick.keep = 1;
    if (quick.keep) { if (program->test) return 0; for (int i = 0; i < n; i++) if (h->a[i][3] > .008f) return 0; easy.alpha[0] = 1; }
    if (program->test) { if (quick.textured) { quick.limit = -2; (void)alpha_limit(h->a[0][3]); } else { s.alpha = 1; s.afunc = GL_GREATER; s.aref = 0; } }
    quick_state(); quick.begun = 1; return 1;
}
static void give(Out* q, const Shade* h, int n) {
    float g[4] = {0}, big = 0; int from = 0;
    if (quick.textured) {
        for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) if (h->b[i][k] > big) { big = h->b[i][k]; from = i; }
        if (big > .002f) {
            for (int pass = 0; pass < 2; pass++) {
                float ff = quick.fog[0] * quick.fog[0] + quick.fog[1] * quick.fog[1] + quick.fog[2] * quick.fog[2], off = ff > 0 ? 0 : 1;
                for (int i = 0; i < n && ff > 0; i++) { const float* b = h->b[i]; g[i] = clamp01((b[0] * quick.fog[0] + b[1] * quick.fog[1] + b[2] * quick.fog[2]) / ff); for (int k = 0; k < 3; k++) { float d = fabsf(b[k] - g[i] * quick.fog[k]); if (d > off) off = d; } }
                if (off < .006f || pass) break;
                for (int k = 0; k < 3; k++) quick.fog[k] = h->b[from][k] / big; memcpy(s.fogc, quick.fog, 12); if (!s.fog) { s.fog = 1; quick_state(); } else if (gpu) now_state[RGL_S_FOG] = gpu_color(s.fogc, .5f);
            }
        }
    }
    for (int i = 0; i < n; i++) { float* a = q[i].a, f = 1 - g[i], m = f > .003f ? 255 / f : 0; a[A_W] = 1; a[A_FOG] = f; for (int k = 0; k < 3; k++) { float c = h->a[i][k] * m; a[A_R + k] = c < 0 ? 0 : c > 255 ? 255 : c; } a[A_A] = clamp01(quick.keep ? h->b[i][3] : h->a[i][3]) * 255; a[A_S0] = quick.textured ? h->s[i] : 0; a[A_T0] = quick.textured ? h->t[i] : 0; a[A_S1] = a[A_T1] = 0; }
    polygon(q, n);
}
/* Pixels from side to side; much if a corner is behind the eye. */
static float extent(const Out* q, int n) {
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f; for (int i = 0; i < n; i++) { if (q[i].w < 1e-4f) return 1e9f; float x = q[i].x / q[i].w, y = q[i].y / q[i].w; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    x1 = (x1 - x0) * (float)s.vp[2] * .5f; y1 = (y1 - y0) * (float)s.vp[3] * .5f; return x1 > y1 ? x1 : y1;
}
static void corner_regs(const Corner* const* c, int n) { __m128* r = program->regs[1]; int at_ = 0; for (int i = 0; i < program->ins; i++) for (int k = 0; k < program->in[i].n; k++, at_++) r[program->in[i].reg + k] = _mm_setr_ps(c[0]->v[at_], c[1 % n]->v[at_], c[2 % n]->v[at_], c[3 % n]->v[at_]); }
static void half_way(const Corner* a, const Corner* b, int n, Corner* o) { o->o.x = (a->o.x + b->o.x) * .5f; o->o.y = (a->o.y + b->o.y) * .5f; o->o.z = (a->o.z + b->o.z) * .5f; o->o.w = (a->o.w + b->o.w) * .5f; for (int i = 0; i < n; i++) o->v[i] = (a->v[i] + b->v[i]) * .5f; }
static void piece(const Corner* c, const Shade* h, int vars, int deep) {
    Out q[3] = {c[0].o, c[1].o, c[2].o}; if (hidden(q, 3)) return; if (deep >= 5 || extent(q, 3) < 24) { give(q, h, 3); return; }
    Corner m[4]; for (int i = 0; i < 3; i++) half_way(&c[i], &c[(i + 1) % 3], vars, &m[i]); half_way(&m[0], &c[2], vars, &m[3]); Shade g; const Corner* p[4] = {&m[0], &m[1], &m[2], &m[3]}; corner_regs(p, 4); shade_corners(&g); float off = 0;
#define FAR(x, y, k) do { float d_ = fabsf((x) - (y)) * (k); if (d_ > off) off = d_; } while (0)
    for (int k = 0; k < 4; k++) { for (int i = 0; i < 3; i++) { int j = (i + 1) % 3; FAR(g.a[i][k], (h->a[i][k] + h->a[j][k]) * .5f, 1); FAR(g.b[i][k], (h->b[i][k] + h->b[j][k]) * .5f, 1); } FAR(g.a[3][k], (h->a[0][k] + h->a[1][k]) * .25f + h->a[2][k] * .5f, 1); FAR(g.b[3][k], (h->b[0][k] + h->b[1][k]) * .25f + h->b[2][k] * .5f, 1); }
    if (quick.textured) for (int i = 0; i < 3; i++) { int j = (i + 1) % 3; FAR(g.s[i], (h->s[i] + h->s[j]) * .5f, 8); FAR(g.t[i], (h->t[i] + h->t[j]) * .5f, 8); }
    if (off < .01f) { give(q, h, 3); return; }
#define TAKE_(to, from, i, j) do { memcpy(t.a[to], (from).a[i], 16); memcpy(t.b[to], (from).b[i], 16); t.s[to] = (from).s[i]; t.t[to] = (from).t[i]; } while (0)
    Corner n[3]; Shade t; memset(&t, 0, sizeof(t)); if (!quick.textured) { memset(g.s, 0, 16); memset(g.t, 0, 16); }
    for (int i = 0; i < 3; i++) { int j = (i + 2) % 3; n[0] = c[i]; n[1] = m[i]; n[2] = m[j]; TAKE_(0, *h, i, 0); TAKE_(1, g, i, 0); TAKE_(2, g, j, 0); piece(n, &t, vars, deep + 1); }
    for (int i = 0; i < 3; i++) { n[i] = m[i]; TAKE_(i, g, i, 0); } piece(n, &t, vars, deep + 1);
}
static void load_attributes(unsigned which, const int* id) {
    __m128* r = program->regs[0];
    for (int i = 0; which >> i; i++) if (which >> i & 1) { const Att* a = &program->att[i];
        for (int m = 0; m < a->t.cols; m++) { int loc = a->loc + m; float v[4][4]; if (!(attr_on >> loc & 1)) { for (int k = 0; k < a->t.rows; k++) r[a->reg + m * a->t.rows + k] = _mm_set1_ps(s.at[loc][k]); continue; }
            for (int l = 0; l < 4; l++) { v[l][0] = v[l][1] = v[l][2] = 0; v[l][3] = 1; fetch(&attr[loc].a, attr[loc].div ? instance / attr[loc].div : id[l], v[l], attr[loc].unit); }
            __m128 t[4]; for (int l = 0; l < 4; l++) t[l] = _mm_loadu_ps(v[l]); _MM_TRANSPOSE4_PS(t[0], t[1], t[2], t[3]); memcpy(r + a->reg + m * a->t.rows, t, (size_t)a->t.rows * 16); } }
}
/* 1: drawn; 0: not for this way, nothing has been drawn. */
static int quick_polygon(const int* id_, int n) {
    int id[4] = {id_[0], id_[1], id_[2], n == 4 ? id_[3] : id_[2]}; Program* p = program; __m128 *r = p->regs[0], *f = p->regs[1]; float o[4][4]; Out q[4];
    if (p->id_ >= 0) r[p->id_] = _mm_setr_ps((float)id[0], (float)id[1], (float)id[2], (float)id[3]);
    load_attributes(p->place_atts, id); (void)glsl_run(p->place, r, 15, shader_texture, 0); aos(r + p->position, o); for (int i = 0; i < n; i++) memcpy(&q[i].x, o[i], 16); if (hidden(q, n)) return 1;
    load_attributes(p->rest_atts, id); (void)glsl_run(p->rest, r, 15, shader_texture, 0);
    for (int i = 0; i < p->ins; i++) for (int j = 0; j < p->outs; j++) if (p->out[j].slot == p->in[i].slot) { for (int k = 0; k < p->in[i].n; k++) { __m128 v = r[p->out[j].reg + k]; if (p->in[i].flat) v = n == 4 ? _mm_shuffle_ps(v, v, 0xff) : _mm_shuffle_ps(v, v, 0xaa); f[p->in[i].reg + k] = v; } break; }
    Shade h; shade_corners(&h); if (!quick.begun) { if (!begin_quick(&h, n)) return 0; } else if (p->test && quick.textured && fabsf(h.a[0][3] - quick.seen) > .01f && alpha_limit(h.a[0][3])) quick_state();
    if (extent(q, n) < 48) { give(q, &h, n); return 1; }
    Corner c[4]; int vars = 0; for (int i = 0; i < p->ins; i++) for (int k = 0; k < p->in[i].n; k++, vars++) { float v[4]; _mm_storeu_ps(v, f[p->in[i].reg + k]); for (int l = 0; l < n; l++) c[l].v[vars] = v[l]; } for (int l = 0; l < n; l++) c[l].o = q[l];
    piece(c, &h, vars, 0); if (n == 4) { Corner d[3] = {c[0], c[2], c[3]}; Shade t = h; memcpy(t.a[1], h.a[2], 32); memcpy(t.b[1], h.b[2], 32); t.s[1] = h.s[2]; t.s[2] = h.s[3]; t.t[1] = h.t[2]; t.t[2] = h.t[3]; piece(d, &t, vars, 0); } return 1;
}
static inline int number_at(const void* p, GLenum t, int i) { return !p ? i : t == GL_UNSIGNED_SHORT ? ((const GLushort*)p)[i] : t == GL_UNSIGNED_INT ? (int)((const GLuint*)p)[i] : ((const GLubyte*)p)[i]; }
/* index 0: vertices base, base + 1 ... Otherwise base is added to each number. */
static int quick_draw(GLenum mode, int n, GLenum type, const void* index, int base) {
    Program* p = program;
    if (inside_fbo && W * H <= 4096) return 0;             /* a table such as Minecraft's 16 x 16 light map: each pixel counts, and there are few */
    if (p && !p->quick && p->simple && !sdgl_slow) {        /* the plainer shader, while it does the same */
        for (int i = 0; i < p->zeros; i++) { const __typeof__(block_buf[0])* u = &block_buf[p->block[p->zero[i].block].bind]; size_t at_ = u->at + (size_t)p->zero[i].off; int32_t x = 1; if (u->buf && u->buf->data && at_ + 4 <= u->buf->size) memcpy(&x, u->buf->data + at_, 4); if (x) return 0; }
        for (int i = 0; i < p->blocks; i++) p->simple->block[i].bind = p->block[i].bind; program = p->simple; int done = quick_draw(mode, n, type, index, base); program = p; return done;
    } if (!p || !p->quick || sdgl_slow || !fb || no_target || rec || n < 3 || (mode != GL_TRIANGLES && mode != GL_QUADS && mode != GL_TRIANGLE_STRIP && mode != GL_TRIANGLE_FAN)) return 0;
    if (samples_on || s.stencil || s.logic || s.clipon || s.nodraw || s.poly != GL_FILL || (s.alpha && p->test)) return 0;
    if (s.blend && (s.beq[0] != GL_FUNC_ADD || s.beq[1] != GL_FUNC_ADD || constant_factor(s.bsrc) || constant_factor(s.bdst) || constant_factor(s.bsrca) || constant_factor(s.bdsta))) return 0;
    if (byte_to[255] == 0) for (int i = 0; i < 256; i++) byte_to[i] = (float)i / 255.f;
    int unit = -1; if (p->builtins) { both = mul(&pr[pri], &mv[mvi]); w.inv = inverse(&mv[mvi]); for (int k = 0; k < 2; k++) for (int i = 0; i < p->code[k]->uniforms; i++) if (p->code[k]->uniform[i].builtin) built_in(&p->code[k]->uniform[i], p->regs[k], glsl_size(p->code[k], p->code[k]->uniform[i].t)); p->dirty = 1; }
    fill_blocks(p); if (p->dirty) { (void)glsl_run(p->place1, p->regs[0], 15, shader_texture, 0); (void)glsl_run(p->rest1, p->regs[0], 15, shader_texture, 0); (void)glsl_run(p->paint1, p->regs[1], 15, shader_texture, 0); p->dirty = 0; }
    if (p->looks) for (int u = 0; u < XU; u++) { Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i]) { all[i]->bias = s.lodbias[u] + all[i]->ownbias; for (int l = 0; l < LEVELS; l++) gpu_fetch(&all[i]->level[l]); } }
    Tex* t = 0; if (p->textures) { probe.asked = 0; float o[4][4]; run_paint(0, o); if (!probe.asked || probe.mode != 2) return 0; unit = probe.unit; t = unit >= 0 && unit < XU ? cur[unit] : 0; if (!t || !t->level[0].px || t->ownbias != 0 || !plain_tex(t, GL_MODULATE)) return 0; }
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 1; GLenum min_ = t ? t->min : 0, mag_ = t ? t->mag : 0;
    if (t && p->code[1]->snap) { t->mag = GL_NEAREST; t->min = min_ == GL_LINEAR ? GL_NEAREST : min_ == GL_LINEAR_MIPMAP_NEAREST ? GL_NEAREST_MIPMAP_NEAREST : min_ == GL_LINEAR_MIPMAP_LINEAR ? GL_NEAREST_MIPMAP_LINEAR : min_; }
    int was = sdgl_stage(T_DRAW), done = 1, own = s.alpha; (void)was; COUNT(0, n);
    struct { int alpha, fog; GLenum afunc, env, shade; float aref, fogc[4]; } old_ = {s.alpha, s.fog, s.afunc, s.env[0], s.shade, s.aref, {0}}; memcpy(old_.fogc, s.fogc, 16); __typeof__(easy) easy_ = easy; (void)own;
    memset(&easy, 0, sizeof(easy)); easy.from[1] = 1; ras.t[0] = t; ras.l[0] = t ? &t->level[0] : 0; ras.t[1] = 0; ras.l[1] = 0; s.fog = 0; s.env[0] = GL_MODULATE; s.shade = GL_SMOOTH; quick.textured = t != 0; quick.begun = 0; quick.fog[0] = quick.fog[1] = quick.fog[2] = 0; if (p->turn >= 0) p->regs[0][p->turn] = _mm_set1_ps((float)instance);
#define ID(k) (base + number_at(index, type, k))
    if (mode == GL_QUADS) { for (int i = 0; i + 3 < n && done; i += 4) { int id[4] = {ID(i), ID(i + 1), ID(i + 2), ID(i + 3)}; done = quick_polygon(id, 4); } }
    else if (mode == GL_TRIANGLES) for (int i = 0; i + 2 < n && done;) {
        int id[4] = {ID(i), ID(i + 1), ID(i + 2), 0}; if (index && !p->flat && i + 5 < n && ID(i + 3) == id[2] && ID(i + 5) == id[0]) { id[3] = ID(i + 4); done = quick_polygon(id, 4); i += 6; continue; } /* two triangles that are a rectangle */
        done = quick_polygon(id, 3); i += 3; }
    else for (int i = 0; i + 2 < n && done; i++) { int id[3] = {mode == GL_TRIANGLE_FAN ? ID(0) : i & 1 ? ID(i + 1) : ID(i), mode == GL_TRIANGLE_FAN ? ID(i + 1) : i & 1 ? ID(i) : ID(i + 1), ID(i + 2)}; done = quick_polygon(id, 3); }
    if (t) { t->min = min_; t->mag = mag_; } s.alpha = old_.alpha; s.fog = old_.fog; s.afunc = old_.afunc; s.env[0] = old_.env; s.shade = old_.shade; s.aref = old_.aref; memcpy(s.fogc, old_.fogc, 16); easy = easy_; (void)sdgl_stage(was); if (done) sdgl_quick++; return done;
}