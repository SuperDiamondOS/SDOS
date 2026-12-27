/* Shader programs the quick way; gl.c includes this file. The vertex shader runs on the
   processor, the card (or triangle()) draws. What a fragment shader does with one texel is
   worked out at the corners of a polygon, by running it with a texel of 0 and one of 1:

       result = texel * a + b

   a becomes the colour of the corner, b the fog: its colour, as much as the corner has of it.
   "discard" becomes an alpha test; gl_FrontFacing is the same for a whole polygon. Large polygons are looked at in the middle too and cut in
   four where that does not fit. Programs that do more take the slow way of glwide.h: two
   textures, slopes, gl_FragCoord, depth of their own, loops, a result that is no such sum.
   Programs that take texels of a given level (textureLod) from one or two textures, and nothing
   else, are drawn by level_draw(): the second texture is added to the first.
   A cube map is drawn when each triangle lies on one side of the cube, as Minecraft's panorama does:
   there it is an ordinary texture.
   A shader that takes the mean of several places of one texture, in a loop or not, as a blur does, is
   drawn by mean_draw(): one layer for each place, each blended over those before. */
unsigned sdgl_quick;          /* draws that went this way */
int sdgl_slow;                /* for tests: none does */
static struct { __m128 texel[4], at[3]; int unit, mode, asked; } probe;
typedef struct { float a[4][4], b[4][4], s[4], t[4]; } Shade;                         /* four corners */
static struct { int on; Shade h; Out q[4]; } last_;          /* on 1: quick_polygon() leaves here what the shaders made of a face, and 2 in on */
enum { FACING = -3 };      /* the slot of gl_FrontFacing (glwide.h) */
static void probe_texture(void* user, int unit, int mode, const __m128* at, __m128* out) { (void)user; probe.unit = unit; probe.mode = mode; probe.at[0] = at[0]; probe.at[1] = at[1]; probe.at[2] = at[2]; probe.asked++; memcpy(out, probe.texel, 64); }
static void more_regs(Program* p, int k, int n) { int had = p->code[k]->regs + 1; __m128* r = _mm_malloc((size_t)(n + 1) * 16, 16); if (!r) { p->quick = 0; return; } memset(r, 0, (size_t)(n + 1) * 16); memcpy(r, p->regs[k], (size_t)had * 16); _mm_free(p->regs[k]); p->regs[k] = r; }
static void forget_fetched(void);
static void drop_parts(Program* p) { p->scened = 0; if (p->inner) forget_fetched(); GlslShader** all[] = {&p->place, &p->place1, &p->rest, &p->rest1, &p->paint, &p->paint1, &p->test, &p->inner, &p->outer, &p->inner2, &p->outer2}; for (int i = 0; i < 11; i++) { glsl_free(*all[i]); *all[i] = 0; } p->quick = 0; }
/* After linking: can this program go the quick way at all? */
static void prepare_quick(Program* p) {
    const GlslShader *v = p->code[0], *f = p->code[1]; p->quick = 0; p->dirty = 1; p->id_ = p->turn = p->place_at = -1; if (!v || !f || p->color < 0 || p->position < 0 || p->fragdepth >= 0 || p->clipvertex >= 0) return;
    int flat = 0, n = 0; for (int i = 0; i < p->ins; i++) { if (p->in[i].slot < V_USER && p->in[i].slot != FACING) return; n += p->in[i].n; flat |= p->in[i].flat; } if (n > V_ALL - V_USER) return;
    for (int i = 0; i < v->inputs; i++) { const GlslVar* q = &v->input[i]; if (!q->builtin || !v->used[q->reg]) { int any = 0; for (int k = 0; q->builtin && k < glsl_size(v, q->t); k++) any |= v->used[q->reg + k]; if (!any) continue; } if (!strcmp(q->name, "gl_VertexID")) p->id_ = q->reg; else if (!strcmp(q->name, "gl_InstanceID")) p->turn = q->reg; else return; }
    uint8_t* w = calloc(1, (size_t)(v->statics > f->statics ? v->statics : f->statics) + 1); if (!w) return;
    memset(w + p->position, 1, 4); p->place = glsl_part(v, w, 0, 0, &p->place1); memset(w + p->position, 0, 4);
    for (int i = 0; i < p->outs; i++) if (p->out[i].slot >= V_USER) memset(w + p->out[i].reg, 1, (size_t)p->out[i].n);
    if (p->place) p->rest = glsl_part(v, w, 0, p->place->regs, &p->rest1); memset(w, 0, (size_t)v->statics);
    memset(w + p->color, 1, 4); p->paint = glsl_part(f, w, 0, 0, &p->paint1); if (glsl_count(f, GLSL_DISCARDS)) p->test = glsl_part(f, w, 1, 0, 0); free(w);
    if (p->place && p->rest && !glsl_count(f, GLSL_DISCARDS) && !glsl_count(f, GLSL_SLOPES) && glsl_count(f, GLSL_TEXTURES) && (!p->paint || glsl_count(p->paint, GLSL_TEXTURES) > 2)) {
        glsl_free(p->paint); glsl_free(p->paint1); p->paint = p->paint1 = 0; p->quick = 3; p->flat = flat; p->looks = glsl_count(v, GLSL_TEXTURES) != 0; more_regs(p, 0, p->rest->regs); if (!p->quick) { drop_parts(p); return; } }
    else if (!p->place || !p->rest || !p->paint || (glsl_count(f, GLSL_DISCARDS) && !p->test) || glsl_count(p->paint, GLSL_SLOPES) || (p->test && glsl_count(p->test, GLSL_SLOPES))) { drop_parts(p); return; }
    if (p->quick != 3) {
    p->textures = glsl_count(p->paint, GLSL_TEXTURES); if (p->textures > 2 || (p->textures == 2 && p->test) || (p->test && glsl_count(p->test, GLSL_TEXTURES) != p->textures)) { drop_parts(p); return; }
    p->quick = p->textures == 2 ? 2 : 1; p->flat = flat; p->looks = glsl_count(v, GLSL_TEXTURES) != 0; more_regs(p, 0, p->rest->regs); more_regs(p, 1, p->paint->regs);
    }
    p->place_atts = p->rest_atts = 0; for (int i = 0; i < p->atts; i++) { int k = p->att[i].t.rows * p->att[i].t.cols; if (glsl_uses(p->place, p->att[i].reg, k)) p->place_atts |= 1u << i; else if (glsl_uses(p->rest, p->att[i].reg, k)) p->rest_atts |= 1u << i; }
    for (int i = 0; i < p->atts; i++) if (p->place_atts == 1u << i && p->att[i].t.base == GB_FLOAT && p->att[i].t.rows == 3 && p->att[i].t.cols == 1 && (p->id_ < 0 || !glsl_uses(p->place, p->id_, 1)) && glsl_linear(p->place, p->att[i].reg, p->position)) p->place_at = i;
    if (p->place_at < 0 && p->id_ >= 0 && glsl_count(p->place, GLSL_TEXTURES)) { p->points = p->place->regs > p->rest->regs ? p->place->regs : p->rest->regs; int out[128], n_ = 4, made; for (int i = 0; i < 4; i++) out[i] = p->position + i; p->keys = glsl_cut(p->place, p->place1, p->id_, out, n_, 1, p->points, &p->inner, &p->outer, &p->unit_, p->key, &made);
        if (p->inner) { n_ = 0; for (int i = 0; i < p->outs; i++) if (p->out[i].slot >= V_USER) for (int k = 0; k < p->out[i].n && n_ < 128; k++) out[n_++] = p->out[i].reg + k; p->points2 = p->points + 3; p->keys2 = glsl_cut(p->rest, p->rest1, p->id_, out, n_, 0, p->points2, &p->inner2, &p->outer2, &p->unit2, p->key2, &p->cuts2); more_regs(p, 0, p->points2 + GLSL_CUTS); } }
    p->builtins = 0; for (int k = 0; k < 2; k++) for (int i = 0; i < p->code[k]->uniforms; i++) if (p->code[k]->uniform[i].builtin) p->builtins = 1;
}

typedef struct { Out o; float v[V_ALL - V_USER]; } Corner;
static struct { int textured, begun, keep, limit, side; float fog[3], seen; } quick;      /* side: 1 to 6, of a cube */
static void aos(const __m128* r, float o[4][4]) { __m128 a = r[0], b = r[1], c = r[2], d = r[3]; _MM_TRANSPOSE4_PS(a, b, c, d); _mm_storeu_ps(o[0], a); _mm_storeu_ps(o[1], b); _mm_storeu_ps(o[2], c); _mm_storeu_ps(o[3], d); }
static void run_paint(float x, float o[4][4]) { for (int k = 0; k < 4; k++) probe.texel[k] = _mm_set1_ps(x); __m128* r = program->regs[1]; (void)glsl_run(program->paint, r, 15, probe_texture, r); aos(r + program->color, o); }
/* The directions of the four corners as places on this side of the cube. */
static void on_side(int side, float* s_, float* t_) { float d[3][4]; for (int i = 0; i < 3; i++) _mm_storeu_ps(d[i], probe.at[i]); for (int k = 0; k < 4; k++) { float r[3] = {d[0][k], d[1][k], d[2][k]}, q[2]; cube_at(side - 1, r, q); s_[k] = q[0]; t_[k] = q[1]; } }
/* The side that the corners lie on (the directions are in probe); 0: they are not all on one, or not on a plane along it. */
static int side_of(void) {
    float d[3][4], sum[3] = {0}, big; for (int i = 0; i < 3; i++) { _mm_storeu_ps(d[i], probe.at[i]); for (int k = 0; k < 4; k++) sum[i] += d[i][k]; }
    int f = cube_face(sum), a = f >> 1; big = fabsf(d[a][0]); if (!(big > 1e-6f && big < 1e6f)) return 0;
    for (int k = 0; k < 4; k++) { if (!(fabsf(d[a][k] - d[a][0]) <= big * 1e-4f)) return 0; for (int i = 0; i < 3; i++) if (!(fabsf(d[i][k]) <= big * 1.0001f)) return 0; } return f + 1;
}
/* The registers of the fragment shader hold what the four corners hand on. */
static void shade_corners_(Shade* h) {
    if (!quick.textured) { run_paint(0, h->a); memset(h->b, 0, sizeof(h->b)); return; }
    run_paint(0, h->b); if (quick.side) on_side(quick.side, h->s, h->t); else { _mm_storeu_ps(h->s, probe.at[0]); _mm_storeu_ps(h->t, probe.at[1]); } run_paint(1, h->a); for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) h->a[i][k] -= h->b[i][k];
}
#define shade_corners(h) (PART(P_PAINT), shade_corners_(h), PART(P_OTHER))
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
    PART(P_GIVE); for (int i = 0; i < n; i++) { float* a = q[i].a, f = 1 - g[i], m = f > .003f ? 255 / f : 0; a[A_W] = 1; a[A_FOG] = f; for (int k = 0; k < 3; k++) { float c = h->a[i][k] * m; a[A_R + k] = c < 0 ? 0 : c > 255 ? 255 : c; } a[A_A] = clamp01(quick.keep ? h->b[i][3] : h->a[i][3]) * 255; a[A_S0] = quick.textured ? h->s[i] : 0; a[A_T0] = quick.textured ? h->t[i] : 0; a[A_S1] = a[A_T1] = 0; }
    PART(P_CARD); polygon(q, n); PART(P_OTHER);
}
/* Pixels from side to side; much if a corner is behind the eye. */
static float extent(const Out* q, int n) {
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f; for (int i = 0; i < n; i++) { if (q[i].w < 1e-4f) return 1e9f; float x = q[i].x / q[i].w, y = q[i].y / q[i].w; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
    x1 = (x1 - x0) * (float)s.vp[2] * .5f; y1 = (y1 - y0) * (float)s.vp[3] * .5f; return x1 > y1 ? x1 : y1;
}
static void corner_regs(const Corner* const* c, int n) { __m128* r = program->regs[1]; int at_ = 0; for (int i = 0; i < program->ins; i++) for (int k = 0; k < program->in[i].n; k++, at_++) r[program->in[i].reg + k] = _mm_setr_ps(c[0]->v[at_], c[1 % n]->v[at_], c[2 % n]->v[at_], c[3 % n]->v[at_]); }
static void half_way(const Corner* a, const Corner* b, int n, Corner* o) { o->o.x = (a->o.x + b->o.x) * .5f; o->o.y = (a->o.y + b->o.y) * .5f; o->o.z = (a->o.z + b->o.z) * .5f; o->o.w = (a->o.w + b->o.w) * .5f; for (int i = 0; i < n; i++) o->v[i] = (a->v[i] + b->v[i]) * .5f; }
static void piece(const Corner* c, const Shade* h, int vars, int deep) {
    PARTS_COUNT(N_PIECES, 1); PART(P_SPLIT);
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
/* Where the usual attributes lie: float, 4 x byte, 2 x short; of all others n is 0, and fetch() reads them. */
static struct { const unsigned char* p; int step, kind, size; unsigned n; } src[16];
static void find_sources(const Program* p) {
    for (int i = 0; i < p->atts; i++) for (int loc = p->att[i].loc; loc < p->att[i].loc + p->att[i].t.cols; loc++) {
        const Array* a = &attr[loc].a; src[loc].n = 0; if (!(attr_on >> loc & 1) || attr[loc].div || !a->buf || !a->buf->data) continue;
        size_t bytes = (size_t)(a->size * type_size(a->type)), at_ = (size_t)a->p, size = a->buf->size, need = a->type == GL_FLOAT ? 16 : 4, step = a->stride ? (size_t)a->stride : bytes;
        src[loc].kind = a->type == GL_FLOAT ? 0 : a->type == GL_UNSIGNED_BYTE && a->size == 4 ? 1 + !attr[loc].unit : a->type == GL_SHORT && a->size == 2 && !attr[loc].unit ? 3 : -1; if (src[loc].kind < 0 || at_ > size || size - at_ < need) continue;
        size_t n = (size - at_ - need) / step + 1; src[loc].p = a->buf->data + at_; src[loc].step = (int)step; src[loc].size = a->size; src[loc].n = n > 0x7fffffff ? 0x7fffffff : (unsigned)n;
    }
}
static inline __m128 read_source(int loc, int i) {
    static const uint32_t keep[5][4] __attribute__((aligned(16))) = {{0}, {~0u}, {~0u, ~0u}, {~0u, ~0u, ~0u}, {~0u, ~0u, ~0u, ~0u}}; static const float rest_[5][4] __attribute__((aligned(16))) = {{0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0}};
    if ((unsigned)i >= src[loc].n) { float v[4] = {0, 0, 0, 1}; fetch(&attr[loc].a, ELEMENT(loc, i), v, attr[loc].unit); return _mm_loadu_ps(v); }
    const unsigned char* p = src[loc].p + (ptrdiff_t)i * src[loc].step; const __m128i none = _mm_setzero_si128(); int k = src[loc].kind;
    if (!k) return _mm_or_ps(_mm_and_ps(_mm_loadu_ps((const float*)p), _mm_load_ps((const float*)keep[src[loc].size])), _mm_load_ps(rest_[src[loc].size]));
    int32_t x; memcpy(&x, p, 4); __m128i v = _mm_cvtsi32_si128(x);
    if (k == 3) return _mm_add_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(none, v), 16)), _mm_setr_ps(0, 0, 0, 1));
    __m128 f = _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(v, none), none)); return k == 1 ? _mm_div_ps(f, _mm_set1_ps(255)) : f;
}
static void load_attributes(unsigned which, const int* id) {
    __m128* r = program->regs[0];
    for (int i = 0; which >> i; i++) if (which >> i & 1) { const Att* a = &program->att[i];
        for (int m = 0; m < a->t.cols; m++) { int loc = a->loc + m; if (!(attr_on >> loc & 1)) { for (int k = 0; k < a->t.rows; k++) r[a->reg + m * a->t.rows + k] = _mm_set1_ps(s.at[loc][k]); continue; }
            __m128 t[4]; for (int l = 0; l < 4; l++) t[l] = read_source(loc, id[l]); _MM_TRANSPOSE4_PS(t[0], t[1], t[2], t[3]); memcpy(r + a->reg + m * a->t.rows, t, (size_t)a->t.rows * 16); } }
}
/* What is kept of a face (glfetch.h): the numbers for outer, then those for outer2. */
static const __m128* kept; static int kept2;
/* Runs the vertex shader; the registers of the fragment shader get what it hands on. 0: nothing of the polygon can be seen. */
static int run_corners(const int* id_, int n, Out* q) {
    int id[4] = {id_[0], id_[1], id_[2], n == 4 ? id_[3] : id_[2]}; Program* p = program; __m128 *r = p->regs[0], *f = p->regs[1]; float o[4][4];
    if (p->id_ >= 0) r[p->id_] = _mm_setr_ps((float)id[0], (float)id[1], (float)id[2], (float)id[3]);
    PARTS_COUNT(N_FACES, 1); PART(P_PLACE); if (kept) { memcpy(r + p->points, kept, 48); (void)glsl_run(p->outer, r, 15, shader_texture, 0); } else { load_attributes(p->place_atts, id); (void)glsl_run(p->place, r, 15, shader_texture, 0); } aos(r + p->position, o); for (int i = 0; i < n; i++) memcpy(&q[i].x, o[i], 16); if (hidden(q, n)) { PART(P_OTHER); return 0; }
    PARTS_COUNT(N_SEEN, 1); PART(P_REST);
    if (kept && kept2) { memcpy(r + p->points2, kept + 3, (size_t)p->cuts2 * 16); (void)glsl_run(p->outer2, r, 15, shader_texture, 0); } else { load_attributes(p->rest_atts, id); (void)glsl_run(p->rest, r, 15, shader_texture, 0); }
    for (int i = 0; i < p->ins; i++) if (p->in[i].slot == FACING) f[p->in[i].reg] = _mm_set1_ps((float)is_front(q, n)); else for (int j = 0; j < p->outs; j++) if (p->out[j].slot == p->in[i].slot) { for (int k = 0; k < p->in[i].n; k++) { __m128 v = r[p->out[j].reg + k]; if (p->in[i].flat) v = n == 4 ? _mm_shuffle_ps(v, v, 0xff) : _mm_shuffle_ps(v, v, 0xaa); f[p->in[i].reg + k] = v; } break; }
    PART(P_OTHER); return 1;
}
static const Level* side_level(const Tex* t, int side) { return side == 1 ? LOW(t) : &t->more[(side - 2) * LEVELS + t->low]; }
/* 1: drawn; 0: not for this way, nothing has been drawn. */
static int quick_polygon(const int* id, int n) {
    Program* p = program; __m128* f = p->regs[1]; Out q[4]; if (!run_corners(id, n, q)) return 1;
    if (quick.side) { float o[4][4]; run_paint(0, o); quick.side = side_of(); ras.l[0] = given.l = side_level(ras.t[0], quick.side); } Shade h; shade_corners(&h); if (last_.on) { last_.on = 2; last_.h = h; memcpy(last_.q, q, sizeof(q)); } if (!quick.begun) { if (!begin_quick(&h, n)) return 0; } else if (p->test && quick.textured && fabsf(h.a[0][3] - quick.seen) > .01f && alpha_limit(h.a[0][3])) quick_state();
    if (extent(q, n) < 48) { give(q, &h, n); return 1; }
    Corner c[4]; int vars = 0; for (int i = 0; i < p->ins; i++) for (int k = 0; k < p->in[i].n; k++, vars++) { float v[4]; _mm_storeu_ps(v, f[p->in[i].reg + k]); for (int l = 0; l < n; l++) c[l].v[vars] = v[l]; } for (int l = 0; l < n; l++) c[l].o = q[l];
    piece(c, &h, vars, 0); if (n == 4) { Corner d[3] = {c[0], c[2], c[3]}; Shade t = h; memcpy(t.a[1], h.a[2], 32); memcpy(t.b[1], h.b[2], 32); t.s[1] = h.s[2]; t.s[2] = h.s[3]; t.t[1] = h.t[2]; t.t[2] = h.t[3]; piece(d, &t, vars, 0); } return 1;
}
static inline int number_at(const void* p, GLenum t, int i) { return !p ? i : t == GL_UNSIGNED_SHORT ? ((const GLushort*)p)[i] : t == GL_UNSIGNED_INT ? (int)((const GLuint*)p)[i] : ((const GLubyte*)p)[i]; }
/* Looks the texture the same from near and far (one level, one filter)? */
static int one_look(const Tex* t) { int near_ = t->min == GL_NEAREST || t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR; return near_ == (t->mag == GL_NEAREST) && (t->min == GL_NEAREST || t->min == GL_LINEAR || !last_level(t)); }
/* Does each triangle of the draw lie on one side of the cube, and are its pixels there? */
static int sides_fit(const Tex* t, GLenum mode, int n, GLenum type, const void* index, int base) {
    if (mode != GL_TRIANGLES || n > 288 || !t || !t->more || !LOW(t)->px || t->base == GL_ALPHA || t->base == GL_DEPTH_COMPONENT || t->ownbias != 0 || program->code[1]->snap || !one_look(t)) return 0;
    for (int i = 0; i + 2 < n; i += 3) { int id[3] = {base + number_at(index, type, i), base + number_at(index, type, i + 1), base + number_at(index, type, i + 2)}; Out q[4]; float o[4][4]; if (!run_corners(id, 3, q)) continue; run_paint(0, o); int f = side_of(); if (!f || !side_level(t, f)->px) return 0; } return 1;
}
/* One or two textures, a given level of each, times something: for triangles without blending, depth and tests. */
static struct { __m128 texel[2], at[2][4]; int unit[2], mode[2], n; } pair;
static void pair_texture(void* user, int unit, int mode, const __m128* at, __m128* out) { (void)user; int i = pair.n > 1 ? 1 : pair.n; pair.n++; pair.unit[i] = unit; pair.mode[i] = mode; memcpy(pair.at[i], at, 64); for (int k = 0; k < 4; k++) out[k] = pair.texel[i]; }
static void paint_pair(float a, float b, float o[4][4]) { pair.texel[0] = _mm_set1_ps(a); pair.texel[1] = _mm_set1_ps(b); pair.n = 0; __m128* r = program->regs[1]; (void)glsl_run(program->paint, r, 15, pair_texture, r); aos(r + program->color, o); }
/* As sample_quad() finds it, where that is one level; 0: it is not. */
static const Level* level_at(int unit, const __m128* at, int* linear) {
    if (unit < 0 || unit >= XU) return 0; const Tex* t = cur[unit]; if (!t || !LOW(t)->px || t->ownbias != 0 || s.lodbias[unit] != 0 || !plain_tex(t, GL_MODULATE)) return 0;
    float l[4]; _mm_storeu_ps(l, at[3]); float lod = l[0]; if (!(l[0] == l[1] && l[0] == l[2]) || !isfinite(lod)) return 0; if (lod < t->lodmin) lod = t->lodmin; if (lod > t->lodmax) lod = t->lodmax;
    if (lod <= (t->mag == GL_LINEAR && (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_NEAREST_MIPMAP_LINEAR) ? .5f : 0)) { *linear = t->mag == GL_LINEAR; return LOW(t); }
    *linear = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR; if (t->min == GL_NEAREST || t->min == GL_LINEAR) return LOW(t);
    int last = last_level(t); if (lod > (float)last) lod = (float)last; if (t->min == GL_NEAREST_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_NEAREST) return LOW(t) + (int)(lod + .5f); return lod == floorf(lod) ? LOW(t) + (int)lod : 0;
}
static int level_draw(GLenum mode, int n, GLenum type, const void* index, int base) {
    if (mode != GL_TRIANGLES || (n != 3 && n != 6) || s.blend || s.depth || s.alpha || program->test) return 0;
    static struct { Out q[3]; float a[2][4][4], at[2][2][4]; const Level* l[2]; int linear[2], unit[2], n; } k[2]; raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 1;
    for (int i = 0; i < n / 3; i++) {
        __typeof__(k[0])* e = &k[i]; int id[3] = {base + number_at(index, type, i * 3), base + number_at(index, type, i * 3 + 1), base + number_at(index, type, i * 3 + 2)}; e->n = 0; if (!run_corners(id, 3, e->q)) continue;
        float none[4][4], some[4][4]; paint_pair(0, 0, none); e->n = pair.n; if (e->n < 1 || e->n > 2) return 0; paint_pair(1, 0, e->a[0]); paint_pair(0, 1, e->a[1]); paint_pair(.8f, .3f, some);
        for (int c = 0; c < 3; c++) for (int j = 0; j < 4; j++) { float a = e->a[0][c][j], b = e->a[1][c][j]; if (!(fabsf(none[c][j]) < .002f) || !(a > -.002f && a < 1.002f) || !(b > -.002f && b < 1.002f) || !(fabsf(some[c][j] - (a * .8f + b * .3f)) < .003f)) return 0; }
        for (int t = 0; t < e->n; t++) { if (pair.mode[t] != (2 | 32) || !(e->l[t] = level_at(pair.unit[t], pair.at[t], &e->linear[t])) || !e->l[t]->px || e->l[t]->px == fb) return 0; e->unit[t] = pair.unit[t]; for (int j = 0; j < 2; j++) _mm_storeu_ps(e->at[t][j], pair.at[t][j]); }
    }
    int was = sdgl_stage(T_DRAW); (void)was; COUNT(0, n); struct { int fog, blend; GLenum env, shade, f[4]; } old_ = {s.fog, s.blend, s.env[0], s.shade, {s.bsrc, s.bdst, s.bsrca, s.bdsta}}; __typeof__(easy) easy_ = easy;
    memset(&easy, 0, sizeof(easy)); easy.from[1] = 1; ras.t[1] = 0; ras.l[1] = 0; s.fog = 0; s.env[0] = GL_MODULATE; s.shade = GL_SMOOTH;
    for (int i = 0; i < n / 3; i++) for (int t = 0; t < k[i].n; t++) {
        __typeof__(k[0])* e = &k[i]; ras.t[0] = cur[e->unit[t]]; ras.l[0] = given.l = e->l[t]; given.linear = e->linear[t]; s.blend = t; if (t) s.bsrc = s.bdst = s.bsrca = s.bdsta = GL_ONE; quick_state();
        for (int c = 0; c < 3; c++) { float* a = e->q[c].a; memset(a, 0, sizeof(e->q[c].a)); a[A_W] = a[A_FOG] = 1; for (int j = 0; j < 4; j++) a[A_R + j] = clamp01(e->a[t][c][j]) * 255; a[A_S0] = e->at[t][0][c]; a[A_T0] = e->at[t][1][c]; } polygon(e->q, 3);
    }
    given.l = 0; s.fog = old_.fog; s.blend = old_.blend; s.env[0] = old_.env; s.shade = old_.shade; s.bsrc = old_.f[0]; s.bdst = old_.f[1]; s.bsrca = old_.f[2]; s.bdsta = old_.f[3]; easy = easy_; (void)sdgl_stage(was); sdgl_quick++; return 1;
}
/* The mean of up to MEANS places of a texture, each with a weight that is the same everywhere. Every layer is
   blended so that the picture is the mean of the layers so far: a surface of one colour stays exactly as it is.
   The alpha is that of the first place. */
enum { MEANS = 16 }; static struct { __m128 texel[MEANS], chan[4], at[MEANS][2]; int unit, n, bad; } mean;
static void mean_texture(void* user, int unit, int mode, const __m128* at, __m128* out) { (void)user; int i = mean.n++; if (i >= MEANS || mode != 2 || (i && unit != mean.unit)) { mean.bad = 1; i = 0; } mean.unit = unit; mean.at[i][0] = at[0]; mean.at[i][1] = at[1]; for (int k = 0; k < 4; k++) out[k] = _mm_mul_ps(mean.texel[i], mean.chan[k]); }
static int run_mean(float o[4][4]) { mean.n = mean.bad = 0; __m128* r = program->regs[1]; (void)glsl_run(program->code[1], r, 15, mean_texture, r); aos(r + program->color, o); return mean.bad ? 0 : mean.n; }
static const float part_[2][3][4] = {{{1, 0, 0, 1 / 3.f}, {0, 1, 0, 1 / 3.f}, {0, 0, 1, 1 / 3.f}}, {{.6f, .1f, .25f, .5f}, {.3f, .7f, .15f, 0}, {.1f, .2f, .6f, .5f}}};
/* Were the places that the shader has just asked for those between the corners' (at_)? */
static int same_places(float at_[MEANS][2][4], int m, int turn_, const Tex* tex) { for (int j = 0; j < m; j++) for (int l = 0; l < 2; l++) { float x[4]; _mm_storeu_ps(x, mean.at[j][l]); const float* a = at_[j][l]; float size = (float)(l ? LOW(tex)->h : LOW(tex)->w); for (int g = 0; g < 4; g++) if (!(fabsf(x[g] - (a[0] * part_[turn_][0][g] + a[1] * part_[turn_][1][g] + a[2] * part_[turn_][2][g])) * size < .02f)) return 0; } return 1; }
static int mean_draw(GLenum mode, int n, GLenum type, const void* index, int base) {
    if (mode != GL_TRIANGLES || (n != 3 && n != 6) || s.blend || s.depth || s.alpha || !writes(0) || !writes(1) || !writes(2)) return 0;
    static struct { Out q[3]; float a[MEANS], at[MEANS][2][4]; int n; } k[2]; const Program* p = program; Tex* tex = 0; raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 1;
    for (int i = 0; i < n / 3; i++) {
        __typeof__(k[0])* e = &k[i]; int id[3] = {base + number_at(index, type, i * 3), base + number_at(index, type, i * 3 + 1), base + number_at(index, type, i * 3 + 2)}, m = 0; e->n = 0; if (!run_corners(id, 3, e->q)) continue;
        __m128 v[V_ALL - V_USER][3]; float o[4][4]; int c = 0; for (int j = 0; j < p->ins; j++) for (int l = 0; l < p->in[j].n; l++, c++) { __m128 x = p->regs[1][p->in[j].reg + l]; v[c][0] = _mm_shuffle_ps(x, x, 0); v[c][1] = _mm_shuffle_ps(x, x, 0x55); v[c][2] = _mm_shuffle_ps(x, x, 0xaa); }
        for (int turn_ = 0; turn_ < 2; turn_++) {              /* the corners and the middle, then four places in between */
            __m128 part[3]; for (int j = 0; j < 3; j++) part[j] = _mm_loadu_ps(part_[turn_][j]); c = 0;
            for (int j = 0; j < p->ins; j++) for (int l = 0; l < p->in[j].n; l++, c++) p->regs[1][p->in[j].reg + l] = p->in[j].flat || p->in[j].slot == FACING ? v[c][0] : _mm_add_ps(_mm_add_ps(_mm_mul_ps(v[c][0], part[0]), _mm_mul_ps(v[c][1], part[1])), _mm_mul_ps(v[c][2], part[2]));
            for (int j = 0; j < MEANS; j++) mean.texel[j] = _mm_setzero_ps(); for (int j = 0; j < 4; j++) mean.chan[j] = _mm_set1_ps(1);
            int got = run_mean(o); if (!got || (turn_ && got != m)) return 0; m = got; for (int j = 0; j < 16; j++) if (!(fabsf(((float*)o)[j]) < .002f)) return 0;
            if (!turn_) {
                Tex* t = mean.unit >= 0 && mean.unit < XU ? cur[mean.unit] : 0; if (!t || (tex && t != tex) || !LOW(t)->px || LOW(t)->px == fb || t->ownbias != 0 || s.lodbias[mean.unit] != 0 || !plain_tex(t, GL_MODULATE) || !one_look(t)) return 0; tex = t;
                for (int j = 0; j < m; j++) for (int l = 0; l < 2; l++) _mm_storeu_ps(e->at[j][l], mean.at[j][l]);
                float sum = 0; for (int j = 0; j < m; j++) { mean.texel[j] = _mm_set1_ps(1); if (run_mean(o) != m) return 0; mean.texel[j] = _mm_setzero_ps(); float a = e->a[j] = o[0][0]; sum += a; if (!(a >= 0 && a < 1.01f)) return 0; for (int l = 1; l < 16; l++) if (!(fabsf(((float*)o)[l] - a) < .001f)) return 0; } if (!(fabsf(sum - 1) < .004f) || !(e->a[0] > .001f)) return 0;
            }
            if (!same_places(e->at, m, turn_, tex)) return 0;
            float want[4][4] = {{0}}; for (int l = 0; l < 4; l++) mean.chan[l] = _mm_set1_ps(1 - .2f * (float)l);
            for (int j = 0; j < m; j++) { float x[4]; for (int g = 0; g < 4; g++) { x[g] = (float)((j * 7 + g * 5 + 3) % 11) / 11; for (int l = 0; l < 4; l++) want[g][l] += x[g] * e->a[j] * (1 - .2f * (float)l); } mean.texel[j] = _mm_loadu_ps(x); }
            if (run_mean(o) != m || !same_places(e->at, m, turn_, tex)) return 0; for (int j = 0; j < 16; j++) if (!(fabsf(((float*)o)[j] - ((float*)want)[j]) < .004f)) return 0;
        } e->n = m;
    }
    int was = sdgl_stage(T_DRAW); (void)was; COUNT(0, n); struct { int fog, blend; GLenum env, shade, f[4]; } old_ = {s.fog, s.blend, s.env[0], s.shade, {s.bsrc, s.bdst, s.bsrca, s.bdsta}}; __typeof__(easy) easy_ = easy; __typeof__(s.cmask[3]) alpha_ = s.cmask[3];
    memset(&easy, 0, sizeof(easy)); easy.from[1] = 1; ras.t[0] = tex; ras.t[1] = 0; ras.l[1] = 0; s.fog = 0; s.env[0] = GL_MODULATE; s.shade = GL_SMOOTH; if (tex) { given.l = ras.l[0] = LOW(tex); given.linear = tex->mag == GL_LINEAR; }
    s.bsrc = s.bsrca = GL_SRC_ALPHA; s.bdst = s.bdsta = GL_ONE_MINUS_SRC_ALPHA;
    for (int i = 0; i < n / 3; i++) { float sum = 0; for (int j = 0; j < k[i].n; j++) {
        __typeof__(k[0])* e = &k[i]; sum += e->a[j]; float a_ = e->a[j] / sum; if (a_ < .001f) continue; s.blend = easy.alpha[0] = j > 0; s.cmask[3] = j ? 0 : alpha_; quick_state();
        for (int c = 0; c < 3; c++) { float* a = e->q[c].a; memset(a, 0, sizeof(e->q[c].a)); a[A_W] = a[A_FOG] = 1; a[A_R] = a[A_R + 1] = a[A_R + 2] = 255; a[A_A] = j ? a_ * 255 : 255; a[A_S0] = e->at[j][0][c]; a[A_T0] = e->at[j][1][c]; } polygon(e->q, 3);
    } }
    given.l = 0; s.cmask[3] = alpha_; s.fog = old_.fog; s.blend = old_.blend; s.env[0] = old_.env; s.shade = old_.shade; s.bsrc = old_.f[0]; s.bdst = old_.f[1]; s.bsrca = old_.f[2]; s.bdsta = old_.f[3]; easy = easy_; (void)sdgl_stage(was); sdgl_quick++; return 1;
}
/* Are these squares, in the order of their corners? How many, and the number of their first corner. */
static int squares(GLenum mode, int n, GLenum type, const void* index, int base, int* first) {
    if (mode == GL_QUADS && !index) { *first = base; return n / 4; } if (mode != GL_TRIANGLES || !index || !index_buf || n % 6) return 0;
    size_t at_ = (size_t)((const unsigned char*)index - index_buf->data), size = (size_t)type_size(type); if (at_ % (size * 6) || !in_row(index_buf, type, at_ / size + (size_t)n)) return 0; size_t f = at_ / size / 6 * 4 + (size_t)base; if (base < 0 || f > 0x7ffffff) return 0; *first = (int)f; return n / 6;
}
/* both and o for faces whose corners are in the three registers from at on when s runs. */
static int view_of(const GlslShader* sh, int at_, View* o) {
    __m128* r = program->regs[0]; const float size = 16; r[at_] = _mm_setr_ps(0, size, 0, 0); r[at_ + 1] = _mm_setr_ps(0, 0, size, 0); r[at_ + 2] = _mm_setr_ps(0, 0, 0, size); (void)glsl_run(sh, r, 15, shader_texture, 0);
    for (int i = 0; i < 4; i++) { float v[4]; _mm_storeu_ps(v, r[program->position + i]); both.m[12 + i] = v[0]; for (int c = 0; c < 3; c++) both.m[c * 4 + i] = (v[c + 1] - v[0]) / size; } for (int i = 0; i < 16; i++) if (!isfinite(both.m[i])) return 0;
    look_from(o); return 1;
}
#include "glfetch.h"
/* The faces of a draw, if they are squares in a buffer that stays as it is and gl_Position is linear; both and o are made for them. */
static Faces* quick_faces(GLenum mode, int n, GLenum type, const void* index, int base, View* o, int* first) {
    const Program* p = program; if (p->place_at < 0 || p->flat || n < 192) return 0; const Att* t = &p->att[p->place_at]; const Array* a = &attr[t->loc].a; int k;
    if (!(attr_on >> t->loc & 1) || attr[t->loc].div || a->type != GL_FLOAT || a->size != 3 || !a->buf || !a->buf->data || a->buf->mapped) return 0;
    if (!(k = squares(mode, n, type, index, base, first)) || !covers(a, *first, k * 4)) return 0; int step; const unsigned char* q = array_at(a, *first, &step); Faces* e = faces_of(a->buf, q, step, 4, k); if (!e) return 0;
    if (e->scene && scene_old(e->scene)) { _mm_free(e->scene); e->scene = 0; } if (!e->scene && e->baked < 8) { e->baked++; e->scene = bake_scene(program, *first, k, 0); }
    return view_of(p->place, t->reg, o) ? e : 0;
}
#include "glscene.h"
/* index 0: vertices base, base + 1 ... Otherwise base is added to each number. */
static int quick_draw(GLenum mode, int n, GLenum type, const void* index, int base) {
    Program* p = program;
    if (inside_fbo && W * H <= 4096) return 0;             /* a table such as Minecraft's 16 x 16 light map: each pixel counts, and there are few */
    if (p && p->quick != 1 && p->simple && !sdgl_slow) {        /* the plainer shader, while it does the same */
        for (int i = 0; i < p->zeros; i++) { const __typeof__(block_buf[0])* u = &block_buf[p->block[p->zero[i].block].bind]; size_t at_ = u->at + (size_t)p->zero[i].off; int32_t x = 1; if (u->buf && u->buf->data && at_ + 4 <= u->buf->size) memcpy(&x, u->buf->data + at_, 4); if (x) return 0; }
        for (int i = 0; i < p->blocks; i++) p->simple->block[i].bind = p->block[i].bind; program = p->simple; int done = quick_draw(mode, n, type, index, base); program = p; return done;
    } if (!p || !p->quick || sdgl_slow || !fb || no_target || rec || n < 3 || (mode != GL_TRIANGLES && mode != GL_QUADS && mode != GL_TRIANGLE_STRIP && mode != GL_TRIANGLE_FAN)) return 0;
    if (samples_on || s.stencil || s.logic || s.clipon || s.nodraw || s.poly != GL_FILL || (s.alpha && p->test)) return 0;
    if (s.blend && (s.beq[0] != GL_FUNC_ADD || s.beq[1] != GL_FUNC_ADD || constant_factor(s.bsrc) || constant_factor(s.bdst) || constant_factor(s.bsrca) || constant_factor(s.bdsta))) return 0;
    if (byte_to[255] == 0) for (int i = 0; i < 256; i++) byte_to[i] = (float)i / 255.f;
    int unit = -1; if (p->builtins) { both = mul(&pr[pri], &mv[mvi]); w.inv = inverse(&mv[mvi]); for (int k = 0; k < 2; k++) for (int i = 0; i < p->code[k]->uniforms; i++) if (p->code[k]->uniform[i].builtin) built_in(&p->code[k]->uniform[i], p->regs[k], glsl_size(p->code[k], p->code[k]->uniform[i].t)); p->dirty = 1; }
    fill_blocks(p); if (p->dirty) { (void)glsl_run(p->place1, p->regs[0], 15, shader_texture, 0); (void)glsl_run(p->rest1, p->regs[0], 15, shader_texture, 0); if (p->paint1) (void)glsl_run(p->paint1, p->regs[1], 15, shader_texture, 0); p->dirty = 0; }
    if (p->looks) { unsigned by[8] = {0}; glsl_units(p->code[0], p->regs[0], by); for (int u = 0; u < XU; u++) { Tex* all[4] = {cur[u], curx[u][0], curx[u][1], curx[u][2]}; for (int i = 0; i < 4; i++) if (all[i] && by[kind_dims[i]] >> u & 1) all[i]->bias = s.lodbias[u] + all[i]->ownbias; } fetch_units(by); }
    find_sources(p); if (p->turn >= 0) p->regs[0][p->turn] = _mm_set1_ps((float)instance); if (p->quick == 2 && level_draw(mode, n, type, index, base)) return 1; if (p->quick >= 2) return mean_draw(mode, n, type, index, base);
    Tex* t = 0; quick.side = 0; if (p->textures) { probe.asked = 0; float o[4][4]; run_paint(0, o); if (probe.asked > 1) return mean_draw(mode, n, type, index, base); if (probe.asked && probe.mode == (2 | 32)) return level_draw(mode, n, type, index, base); if (!probe.asked || (probe.mode != 2 && probe.mode != 4)) return 0; unit = probe.unit; if (probe.mode == 4) { t = bound_tex(unit, 4); if (!sides_fit(t, mode, n, type, index, base)) return 0; quick.side = 1; } else t = unit >= 0 && unit < XU ? cur[unit] : 0; if (quick.side) ; else if (!t || !LOW(t)->px || t->ownbias != 0 || !plain_tex(t, GL_MODULATE)) return 0; }
    raster_state(); if (ras.x0 >= ras.x1 || ras.y0 >= ras.y1) return 1; GLenum min_ = t ? t->min : 0, mag_ = t ? t->mag : 0, ws_ = t ? t->ws : 0, wt_ = t ? t->wt : 0; if (quick.side) { t->ws = t->wt = GL_CLAMP_TO_EDGE; given.linear = mag_ == GL_LINEAR; }
    if (t && p->code[1]->snap) { t->mag = GL_NEAREST; t->min = min_ == GL_LINEAR ? GL_NEAREST : min_ == GL_LINEAR_MIPMAP_NEAREST ? GL_NEAREST_MIPMAP_NEAREST : min_ == GL_LINEAR_MIPMAP_LINEAR ? GL_NEAREST_MIPMAP_LINEAR : min_; }
    int was = sdgl_stage(T_DRAW), done = 1, own = s.alpha; (void)was; COUNT(0, n);
    struct { int alpha, fog; GLenum afunc, env, shade; float aref, fogc[4]; } old_ = {s.alpha, s.fog, s.afunc, s.env[0], s.shade, s.aref, {0}}; memcpy(old_.fogc, s.fogc, 16); __typeof__(easy) easy_ = easy; (void)own;
    memset(&easy, 0, sizeof(easy)); easy.from[1] = 1; ras.t[0] = t; ras.l[0] = t ? LOW(t) : 0; ras.t[1] = 0; ras.l[1] = 0; s.fog = 0; s.env[0] = GL_MODULATE; s.shade = GL_SMOOTH; quick.textured = t != 0; quick.begun = 0; quick.fog[0] = quick.fog[1] = quick.fog[2] = 0; View view; int first; Mat both_ = both; all_kept = 0; Faces* faces = quick.side ? 0 : p->inner ? fetched_faces(mode, n, type, index, base, &view, &first) : quick_faces(mode, n, type, index, base, &view, &first); both = both_; PARTS_BEGIN(); if (faces) PARTS_COUNT(N_KEPT, n / 6); else PARTS_COUNT(N_LOOSE, n / 6);
#define ID(k) (base + number_at(index, type, k))
    if (faces && faces->scene && gpu && program->scened > 0 && !s.offset_fill && !sdgl_unscened) done = scene_draw(faces, faces->scene, first, &view);
    else if (faces) { int k = n / (mode == GL_QUADS ? 4 : 6); for (int f = 0; f < k && done; f += 8) { PART(P_SIGHT); int seen = in_sight(faces, f >> 3, &view); PART(P_OTHER); for (int j = f; seen && j < k && done; j++, seen >>= 1) if (seen & 1) { int id[4] = {first + j * 4, first + j * 4 + 1, first + j * 4 + 2, first + j * 4 + 3}; if (all_kept) kept = all_kept + (size_t)j * (size_t)(3 + (kept2 ? p->cuts2 : 0)); done = quick_polygon(id, 4); } } kept = 0; }
    else if (mode == GL_QUADS) { for (int i = 0; i + 3 < n && done; i += 4) { int id[4] = {ID(i), ID(i + 1), ID(i + 2), ID(i + 3)}; done = quick_polygon(id, 4); } }
    else if (mode == GL_TRIANGLES) for (int i = 0; i + 2 < n && done;) {
        int id[4] = {ID(i), ID(i + 1), ID(i + 2), 0}; if (index && !p->flat && !quick.side && i + 5 < n && ID(i + 3) == id[2] && ID(i + 5) == id[0]) { id[3] = ID(i + 4); done = quick_polygon(id, 4); i += 6; continue; } /* two triangles that are a rectangle */
        done = quick_polygon(id, 3); i += 3; }
    else for (int i = 0; i + 2 < n && done; i++) { int id[3] = {mode == GL_TRIANGLE_FAN ? ID(0) : i & 1 ? ID(i + 1) : ID(i), mode == GL_TRIANGLE_FAN ? ID(i + 1) : i & 1 ? ID(i) : ID(i + 1), ID(i + 2)}; done = quick_polygon(id, 3); }
    if (t) { t->min = min_; t->mag = mag_; t->ws = ws_; t->wt = wt_; } given.l = 0; s.alpha = old_.alpha; s.fog = old_.fog; s.afunc = old_.afunc; s.env[0] = old_.env; s.shade = old_.shade; s.aref = old_.aref; memcpy(s.fogc, old_.fogc, 16); easy = easy_; (void)sdgl_stage(was); if (done) sdgl_quick++; return done;
}