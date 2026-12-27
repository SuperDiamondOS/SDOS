/* The scenery of Minecraft 1.21.6 and later without running its shaders for every face; glquick.h includes
   this file. Its vertex shader makes the same few things of a corner: a place that only the camera
   moves, a texture place, a colour times a texel of the 16 x 16 light map, and a distance for the fog.
   bake() works out once for a section what never changes, by running the shaders themselves with the
   fog far away and a white light map. scene_draw() then needs one matrix, one formula and a table of light for each face, four
   corners at a time, and writes the records for the card itself (as polygon() and gpu_polygon() would).

   Which programs? Those with uniforms of the names below. And the first visible face of every draw still goes through the
   shaders: if they say something else than this file, the program never comes here again. Faces
   that touch the edge of the picture, and large ones in fog, go the way of all others too. */
enum { SCENE_CHUNK, SCENE_BLOCK, SCENE_EYE, SCENE_PROJ, SCENE_VIEW, SCENE_FOGC, SCENE_FOG, SCENE_SHOWN = SCENE_FOG + 4, SCENE_SHOWN2, SCENE_LATE, SCENE_ALL };
_Static_assert(SCENE_ALL <= 16, "Program.scene");
typedef struct { __m128 x, y, z, s, t, c[4]; uint16_t light[8]; } SceneFace;
typedef struct Scene { uint32_t lamps; GLuint by; const GlslShader* rest; size_t from; int n, lit; SceneFace f[] __attribute__((aligned(16))); } Scene;
int sdgl_unscened; unsigned sdgl_scenes, sdgl_unlike;           /* for tests: none is drawn like this; how many were; programs that turned out to be different */

static int uniform_reg(const GlslShader* c, const char* name) {
    for (int i = 0; i < c->uniforms; i++) { const GlslVar* q = &c->uniform[i]; if (!q->block) continue;
        if (q->t.base == GB_STRUCT) { const GlslStruct* st = &c->st[q->t.st]; for (int k = 0; !q->t.array && k < st->n; k++) if (!strcmp(st->f[k].name, name)) return q->reg + st->f[k].off; }
        else if (!strcmp(q->name, name)) return q->reg; }
    return -1;
}
static int scene_program(Program* p) {
    if (p->scened) return p->scened > 0;
    static const char* const name[SCENE_ALL] = {"ChunkPosition", "CameraBlockPos", "CameraOffset", "ProjMat", "ModelViewMat", "FogColor", "FogEnvironmentalStart", "FogEnvironmentalEnd", "FogRenderDistanceStart", "FogRenderDistanceEnd", "ChunkVisibility", "ChunkVisibility", "BufferStartOffsets"};
    p->scened = p->quick == 1 && !p->flat && p->textures == 1 && p->looks && p->turn < 0 ? 1 : -1;
    for (int i = 0; i < SCENE_ALL; i++) p->scene[i] = uniform_reg(p->code[(i >= SCENE_FOGC && i < SCENE_SHOWN) || i == SCENE_SHOWN2], name[i]);
    if (p->scene[SCENE_CHUNK] < 0) for (int i = 0; i < p->atts; i++) { const Att* a = &p->att[i]; if (a->t.cols != 1 || a->t.array) continue;      /* sections as instances: their numbers are attributes without a name */
        if (a->t.base == GB_INT && a->t.rows == 3) p->scene[SCENE_CHUNK] = a->reg; else if (a->t.base == GB_INT && a->t.rows == 2) p->scene[SCENE_LATE] = a->reg; else if (a->t.base == GB_FLOAT && a->t.rows == 1) p->scene[SCENE_SHOWN] = a->reg; }
    for (int i = 0; i < SCENE_SHOWN; i++) if (p->scene[i] < 0) p->scened = -1;
    if (p->scene[SCENE_SHOWN] < 0 && p->scene[SCENE_SHOWN2] < 0) p->scened = -1;
    return p->scened > 0;
}
static float scene_shown(const Program* p) { return p->scene[SCENE_SHOWN] >= 0 ? _mm_cvtss_f32(p->regs[0][p->scene[SCENE_SHOWN]]) : _mm_cvtss_f32(p->regs[1][p->scene[SCENE_SHOWN2]]); }

/* ---- the light map: every place in it that a corner has asked for ---- */
enum { LAMPS = 8192 };
static struct { uint32_t turn; int unit, mode, n, done, w, h; const Tex* t; GLenum min, mag, ws, wt; __m128 level; uint32_t had[256]; float u[LAMPS + 4], v[LAMPS + 4]; uint16_t find[LAMPS * 2]; __m128 rgb[LAMPS + 4]; } lamp = {.turn = 1};
static void lamps_out(void) { lamp.turn++; lamp.n = lamp.done = 0; memset(lamp.find, 0, sizeof(lamp.find)); }
static int lamp_at(float u, float v) {
    uint32_t a, b; memcpy(&a, &u, 4); memcpy(&b, &v, 4); uint32_t h = (a * 2654435761u) ^ (b * 0x9e3779b1u >> 7); h = (h ^ h >> 15) * 2246822519u; h = h >> 18;
    for (;; h = (h + 1) & (LAMPS * 2 - 1)) { int i = lamp.find[h]; if (!i) break; if (lamp.u[i - 1] == u && lamp.v[i - 1] == v) return i - 1; }
    if (lamp.n == LAMPS) return -1; lamp.u[lamp.n] = u; lamp.v[lamp.n] = v; lamp.find[h] = (uint16_t)++lamp.n; return lamp.n - 1;
}
/* The table is as the light map is now; 0: it cannot be used. */
static int lamps_lit(void) {
    const Tex* t = lamp.unit >= 0 && lamp.unit < XU ? cur[lamp.unit] : 0; const Level* l = t ? LOW(t) : 0; if (!l || !l->px || l->w * l->h > 256) return 0; size_t n = (size_t)(l->w * l->h) * 4;
    if (lamp.t != t || lamp.w != l->w || lamp.h != l->h || lamp.min != t->min || lamp.mag != t->mag || lamp.ws != t->ws || lamp.wt != t->wt || memcmp(lamp.had, l->px, n)) { lamp.t = t; lamp.w = l->w; lamp.h = l->h; lamp.min = t->min; lamp.mag = t->mag; lamp.ws = t->ws; lamp.wt = t->wt; memcpy(lamp.had, l->px, n); lamp.done = 0; }
    for (int i = lamp.done & ~3; i < lamp.n; i += 4) { __m128 at[4] = {_mm_loadu_ps(lamp.u + i), _mm_loadu_ps(lamp.v + i), _mm_setzero_ps(), lamp.level}, o[4]; shader_texture(0, lamp.unit, lamp.mode, at, o); o[3] = _mm_set1_ps(1); _MM_TRANSPOSE4_PS(o[0], o[1], o[2], o[3]); memcpy(&lamp.rgb[i], o, 64); }
    lamp.done = lamp.n; return 1;
}

/* ---- a section, once ---- */
static struct { int asked, bad, unit, mode; __m128 u, v, level; } white;
static void white_light(void* user, int unit, int mode, const __m128* at, __m128* out) {
    if ((mode & 7) == 5) { noting(user, unit, mode, at, out); return; }
    if (white.asked++ || (mode != 2 && mode != (2 | 32))) white.bad = 1; white.unit = unit; white.mode = mode; white.u = at[0]; white.v = at[1]; white.level = mode & 32 ? at[3] : _mm_setzero_ps(); for (int k = 0; k < 4; k++) out[k] = _mm_set1_ps(1);
}
static void scene_once(Program* p) { (void)glsl_run(p->rest1, p->regs[0], 15, shader_texture, 0); if (p->paint1) (void)glsl_run(p->paint1, p->regs[1], 15, shader_texture, 0); }
static size_t scene_source(const Program* p) { size_t h = 0; for (int i = 0; i < p->atts; i++) if ((p->rest_atts | p->place_atts) >> i & 1) { const Array* a = &attr[p->att[i].loc].a; h = h * 31 + ((size_t)a->buf >> 4) + (size_t)a->p * 7 + (size_t)a->stride + (size_t)(a->type * 64 + (GLenum)a->size) + (size_t)(attr_on >> p->att[i].loc & 1); } return h; }
/* c: the places of the corners, if the caller wants them. 0: it is not such a section. */
static Scene* bake(Program* p, int first, int k, float* c) {
    if (sdgl_unscened || !gpu || !quick.textured || quick.side || !scene_program(p)) return 0; Scene* o = _mm_malloc(sizeof(Scene) + (size_t)k * sizeof(SceneFace), 16); if (!o) return 0;
    __m128 *r = p->regs[0], *f = p->regs[1], had[6]; const int* at_ = p->scene; int ok = 1; o->by = p->id; o->rest = p->rest; o->from = scene_source(p); o->n = k; o->lamps = lamp.turn; o->lit = 0;
    for (int i = 0; i < 4; i++) { had[i] = f[at_[SCENE_FOG + i]]; f[at_[SCENE_FOG + i]] = _mm_set1_ps(i & 1 ? 2e30f : 1e30f); } if (at_[SCENE_SHOWN] >= 0) { had[4] = r[at_[SCENE_SHOWN]]; r[at_[SCENE_SHOWN]] = _mm_set1_ps(1); } if (at_[SCENE_SHOWN2] >= 0) { had[5] = f[at_[SCENE_SHOWN2]]; f[at_[SCENE_SHOWN2]] = _mm_set1_ps(1); } scene_once(p);
    for (int i = 0; i < k && ok; i++) {
        SceneFace* q = &o->f[i]; int id[4] = {first + i * 4, first + i * 4 + 1, first + i * 4 + 2, first + i * 4 + 3}, at = p->points; if (p->id_ >= 0) r[p->id_] = _mm_setr_ps((float)id[0], (float)id[1], (float)id[2], (float)id[3]);
        load_attributes(p->place_atts, id); if (p->inner) (void)glsl_run(p->inner, r, 15, noting, 0); else at = p->att[p->place_at].reg; q->x = r[at]; q->y = r[at + 1]; q->z = r[at + 2];
        if (c) for (int m = 0; m < 3; m++) { float v[4]; _mm_storeu_ps(v, r[at + m]); for (int j = 0; j < 4; j++) c[i * 12 + j * 3 + m] = v[j]; }
        { __m128 odd = _mm_sub_ps(_mm_add_ps(q->x, _mm_add_ps(q->y, q->z)), _mm_add_ps(q->x, _mm_add_ps(q->y, q->z))); if (_mm_movemask_ps(_mm_cmpeq_ps(odd, odd)) != 15) { memset(q, 0, sizeof(*q)); q->x = odd; continue; } }      /* no place at all: scene_draw() leaves it to the others */
        (void)glsl_run(p->place, r, 15, white_light, 0); load_attributes(p->rest_atts, id); if (at_[SCENE_SHOWN] >= 0) r[at_[SCENE_SHOWN]] = _mm_set1_ps(1); white.asked = white.bad = 0; (void)glsl_run(p->rest, r, 15, white_light, 0); if (white.bad || white.asked != 1) { ok = 0; p->scened = -1; break; }
        for (int a = 0; a < p->ins; a++) if (p->in[a].slot == FACING) f[p->in[a].reg] = _mm_set1_ps(1); else for (int j = 0; j < p->outs; j++) if (p->out[j].slot == p->in[a].slot) { memcpy(&f[p->in[a].reg], &r[p->out[j].reg], (size_t)p->in[a].n * 16); break; }
        Shade h; shade_corners_(&h); float u[4], v[4]; _mm_storeu_ps(u, white.u); _mm_storeu_ps(v, white.v); q->s = _mm_loadu_ps(h.s); q->t = _mm_loadu_ps(h.t);
        for (int j = 0; j < 4 && ok; j++) {
            for (int m = 0; m < 4; m++) if (!(fabsf(h.b[j][m]) < .002f) || !(h.a[j][m] > -.002f)) ok = 0; if (!(fabsf(h.a[j][3] - 1) < .002f)) ok = 0; if (!ok) { p->scened = -1; break; }
            q->c[j] = _mm_mul_ps(_mm_setr_ps(h.a[j][0], h.a[j][1], h.a[j][2], 1), _mm_set1_ps(255));
            if (white.unit != lamp.unit || white.mode != lamp.mode || memcmp(&white.level, &lamp.level, 16)) { lamps_out(); lamp.unit = white.unit; lamp.mode = white.mode; lamp.level = white.level; if (o->lit) { ok = 0; break; } o->lamps = lamp.turn; }
            int l = lamp_at(u[j], v[j]); if (l < 0) { lamps_out(); ok = 0; break; } q->light[j] = (uint16_t)l; o->lit = 1;
        }
    }
    for (int i = 0; i < 4; i++) f[at_[SCENE_FOG + i]] = had[i]; if (at_[SCENE_SHOWN] >= 0) r[at_[SCENE_SHOWN]] = had[4]; if (at_[SCENE_SHOWN2] >= 0) f[at_[SCENE_SHOWN2]] = had[5]; scene_once(p);
    if (!ok) { _mm_free(o); return 0; } return o;
}
static void* bake_scene(Program* p, int first, int k, float* c) { return bake(p, first, k, c); }
/* Was it made for another program, other arrays or a table of light that is gone? */
static int scene_old(const void* scene) { const Scene* o = scene; return program->scened < 0 || o->lamps != lamp.turn || o->by != program->id || o->rest != program->rest || (!program->inner && o->from != scene_source(program)); }

/* ---- every picture ---- */
typedef struct { __m128 m[16], move[3], eye[3], fogs[4], fogr[2], fogm, near2, shown, view[6]; int fades; } SceneLook;      /* the numbers of a draw, each in four lanes */
static void scene_look(const Program* p, SceneLook* o) {
    const __m128 *r = p->regs[0], *f = p->regs[1], *a = r + p->scene[SCENE_PROJ], *b = r + p->scene[SCENE_VIEW]; const int* at_ = p->scene;
    for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) { __m128 t = _mm_mul_ps(a[k], b[c * 4]); for (int i = 1; i < 4; i++) t = _mm_add_ps(_mm_mul_ps(a[i * 4 + k], b[c * 4 + i]), t); o->m[c * 4 + k] = t; }
    for (int i = 0; i < 3; i++) { o->move[i] = _mm_sub_ps(r[at_[SCENE_CHUNK] + i], r[at_[SCENE_BLOCK] + i]); o->eye[i] = r[at_[SCENE_EYE] + i]; }
    for (int i = 0; i < 4; i++) o->fogs[i] = f[at_[SCENE_FOG + i]]; for (int i = 0; i < 2; i++) o->fogr[i] = _mm_sub_ps(o->fogs[2 * i + 1], o->fogs[2 * i]);
    int late = at_[SCENE_LATE] >= 0; o->fogm = late ? _mm_set1_ps(1) : f[at_[SCENE_FOGC] + 3]; o->shown = _mm_set1_ps(scene_shown(p)); o->fades = scene_shown(p) != 1 ? 1 + late : 0;
    float s0 = _mm_cvtss_f32(o->fogs[0]), s1 = _mm_cvtss_f32(o->fogs[2]); if (s1 < s0) s0 = s1; o->near2 = _mm_set1_ps(s0 > 0 && !o->fades ? s0 * s0 * .9999f : -1);
    float v[6] = {(float)s.vp[2], (float)s.vp[0], (float)s.vp[3], (float)s.vp[1], s.far_ - s.near_, s.near_}; for (int i = 0; i < 6; i++) o->view[i] = _mm_set1_ps(v[i]);
}
static inline __m128 fog_part(__m128 d, __m128 from, __m128 to, __m128 range) { const __m128 one = _mm_set1_ps(1), full = _mm_cmpge_ps(d, to); __m128 v = _mm_div_ps(_mm_sub_ps(d, from), range); v = _mm_or_ps(_mm_and_ps(full, one), _mm_andnot_ps(full, v)); return _mm_and_ps(_mm_cmpgt_ps(d, from), v); }
/* How much of a corner's colour the fog leaves. */
static inline __m128 scene_fog(const SceneLook* o, __m128 x, __m128 y, __m128 z) {
    const __m128 one = _mm_set1_ps(1), sign = _mm_set1_ps(-0.f); __m128 xz = _mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(z, z)), d = _mm_sqrt_ps(_mm_add_ps(xz, _mm_mul_ps(y, y))), c = _mm_max_ps(_mm_sqrt_ps(xz), _mm_andnot_ps(sign, y));
    __m128 g = _mm_sub_ps(one, _mm_mul_ps(_mm_max_ps(fog_part(d, o->fogs[0], o->fogs[1], o->fogr[0]), fog_part(c, o->fogs[2], o->fogs[3], o->fogr[1])), o->fogm)); if (!o->fades) return g;
    if (o->fades == 1) return _mm_mul_ps(g, o->shown); __m128 far_ = _mm_min_ps(_mm_max_ps(_mm_mul_ps(_mm_sub_ps(d, _mm_set1_ps(16)), _mm_set1_ps(.0625f)), _mm_setzero_ps()), one); return _mm_mul_ps(g, _mm_sub_ps(one, _mm_mul_ps(_mm_sub_ps(one, o->shown), far_)));
}
static inline __m128 scene_sum(const __m128* m, __m128 x, __m128 y, __m128 z) { return _mm_add_ps(m[12], _mm_add_ps(_mm_mul_ps(m[8], z), _mm_add_ps(_mm_mul_ps(m[4], y), _mm_mul_ps(m[0], x)))); }
/* Does the first face look like the shaders made it (last_: quick_polygon())? */
static int scene_alike(const SceneLook* o, const SceneFace* q) {
    __m128 x = _mm_add_ps(_mm_add_ps(q->x, o->move[0]), o->eye[0]), y = _mm_add_ps(_mm_add_ps(q->y, o->move[1]), o->eye[1]), z = _mm_add_ps(_mm_add_ps(q->z, o->move[2]), o->eye[2]), g = scene_fog(o, x, y, z);
    float at[4][4], f[4], st[2][4], fc[3]; for (int i = 0; i < 4; i++) _mm_storeu_ps(at[i], scene_sum(o->m + i, x, y, z)); _mm_storeu_ps(f, g); _mm_storeu_ps(st[0], q->s); _mm_storeu_ps(st[1], q->t); for (int k = 0; k < 3; k++) fc[k] = _mm_cvtss_f32(program->regs[1][program->scene[SCENE_FOGC] + k]);
    for (int j = 0; j < 4; j++) {
        const Out* e = &last_.q[j]; float c[4], size = fabsf(e->w) + 1; if (!(fabsf(at[0][j] - e->x) + fabsf(at[1][j] - e->y) + fabsf(at[2][j] - e->z) + fabsf(at[3][j] - e->w) < 1e-4f * size) || !(fabsf(st[0][j] - last_.h.s[j]) + fabsf(st[1][j] - last_.h.t[j]) < 1e-5f)) return 0;
        _mm_storeu_ps(c, _mm_mul_ps(q->c[j], lamp.rgb[q->light[j]])); for (int k = 0; k < 3; k++) if (!(fabsf(c[k] / 255 * f[j] - last_.h.a[j][k]) < .006f) || !(fabsf((1 - f[j]) * fc[k] - last_.h.b[j][k]) < .006f)) return 0;
    }
    return 1;
}
static inline __m128i three(__m128i v, int k) { return k == 0 ? _mm_shuffle_epi32(v, _MM_SHUFFLE(3, 2, 1, 0)) : k == 1 ? _mm_shuffle_epi32(v, _MM_SHUFFLE(3, 1, 2, 0)) : k == 2 ? _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 3, 2, 0)) : _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 2, 3, 0)); }
#define OLD_FOG (s.fog && !memcmp(s.fogc, fogc, 12))       /* the other way finds the colour of the fog by itself */
/* All faces of a section; as the loop in quick_draw(). 0: not for the quick way at all, and nothing was drawn. */
static int scene_draw(const Faces* faces, const Scene* sc, int first, const View* view) {
    SceneLook o; scene_look(program, &o); if (!lamps_lit()) sc = 0; int checked = 0, foggy = 0, done = 1; float fogc[3]; for (int k = 0; k < 3; k++) fogc[k] = _mm_cvtss_f32(program->regs[1][program->scene[SCENE_FOGC] + k]); const int last = ras.t[0] ? last_level(ras.t[0]) : 0; Tex* t = ras.t[0]; const __m128 one = _mm_set1_ps(1), half = _mm_set1_ps(.5f), sign = _mm_set1_ps(-0.f), fine = _mm_set1_ps(256);
    const int lin_far = t->min == GL_LINEAR || t->min == GL_LINEAR_MIPMAP_NEAREST || t->min == GL_LINEAR_MIPMAP_LINEAR, lin_near = t->mag == GL_LINEAR, mips = t->min != GL_NEAREST && t->min != GL_LINEAR, both_sides = !s.cull, away = (s.cullface == GL_FRONT) == (s.front == GL_CCW); const float tw = (float)LOW(t)->w, th = (float)LOW(t)->h;
    const __m128i zero = _mm_setzero_si128(); const int px0 = ras.x0, px1 = ras.x1 - 1, py0 = ras.y0, py1 = ras.y1 - 1; if (sc) sdgl_scenes++;
    for (int g = 0; g < faces->n && done; g += 8) {
        PART(P_SIGHT); int seen = in_sight(faces, g >> 3, view); PART(P_OTHER);
        for (int n = g; seen && done && n < faces->n; n++, seen >>= 1) {
            if (!(seen & 1)) continue; const int id[4] = {first + n * 4, first + n * 4 + 1, first + n * 4 + 2, first + n * 4 + 3};
            if (!sc || !gpu || !checked) {
                last_.on = sc && gpu && !_mm_movemask_ps(_mm_cmpunord_ps(sc->f[n].x, sc->f[n].x)); done = quick_polygon(id, 4); if (last_.on == 2) { if (scene_alike(&o, &sc->f[n])) checked = 1; else { sc = 0; program->scened = -1; sdgl_unlike++; } foggy = OLD_FOG; } last_.on = 0; continue; }
            const SceneFace* q = &sc->f[n]; PART(P_PLACE);
            __m128 x = _mm_add_ps(_mm_add_ps(q->x, o.move[0]), o.eye[0]), y = _mm_add_ps(_mm_add_ps(q->y, o.move[1]), o.eye[1]), z = _mm_add_ps(_mm_add_ps(q->z, o.move[2]), o.eye[2]);
            __m128 X = scene_sum(o.m, x, y, z), Y = scene_sum(o.m + 1, x, y, z), Z = scene_sum(o.m + 2, x, y, z), W_ = scene_sum(o.m + 3, x, y, z), N = _mm_xor_ps(W_, sign);
            int a0 = _mm_movemask_ps(_mm_cmplt_ps(X, N)), a1 = _mm_movemask_ps(_mm_cmpgt_ps(X, W_)), a2 = _mm_movemask_ps(_mm_cmplt_ps(Y, N)), a3 = _mm_movemask_ps(_mm_cmpgt_ps(Y, W_)), a4 = _mm_movemask_ps(_mm_cmplt_ps(Z, N)), a5 = _mm_movemask_ps(_mm_cmpgt_ps(Z, W_));
            if (a0 | a1 | a2 | a3 | a4 | a5) { if (a0 == 15 || a1 == 15 || a2 == 15 || a3 == 15 || a4 == 15 || a5 == 15) { PART(P_OTHER); continue; } PART(P_OTHER); done = quick_polygon(id, 4); foggy = OLD_FOG; continue; }
            if (_mm_movemask_ps(_mm_cmpngt_ps(W_, _mm_setzero_ps())) || _mm_movemask_ps(_mm_cmpunord_ps(X, Y))) { PART(P_OTHER); done = quick_polygon(id, 4); foggy = OLD_FOG; continue; }
#define TWO(v, i, j) _mm_shuffle_ps(v, v, _MM_SHUFFLE(j, i, j, i))
            if (!both_sides) {          /* is_front() for both triangles */
                __m128 ax = TWO(X, 0, 0), ay = TWO(Y, 0, 0), aw = TWO(W_, 0, 0), bx = TWO(X, 1, 2), by = TWO(Y, 1, 2), bw = TWO(W_, 1, 2), dx = TWO(X, 2, 3), dy = TWO(Y, 2, 3), dw = TWO(W_, 2, 3);
                __m128 e = _mm_add_ps(_mm_sub_ps(_mm_mul_ps(ax, _mm_sub_ps(_mm_mul_ps(by, dw), _mm_mul_ps(dy, bw))), _mm_mul_ps(bx, _mm_sub_ps(_mm_mul_ps(ay, dw), _mm_mul_ps(dy, aw)))), _mm_mul_ps(dx, _mm_sub_ps(_mm_mul_ps(ay, bw), _mm_mul_ps(by, aw))));
                float area = _mm_cvtss_f32(_mm_add_ss(e, _mm_shuffle_ps(e, e, 1))); if ((area > 0) == away) { PART(P_OTHER); continue; } }
            __m128 i = _mm_div_ps(one, W_), w = _mm_div_ps(one, i), sx = _mm_add_ps(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(X, i), one), half), o.view[0]), o.view[1]), sy = _mm_add_ps(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(Y, i), one), half), o.view[2]), o.view[3]);
            __m128i Xi = _mm_cvtps_epi32(_mm_mul_ps(sx, fine)), Yi = _mm_cvtps_epi32(_mm_mul_ps(sy, fine)); int xi[4] __attribute__((aligned(16))), yi[4] __attribute__((aligned(16))); _mm_store_si128((__m128i*)xi, Xi); _mm_store_si128((__m128i*)yi, Yi);
#define LEAST(a, b) ((a) < (b) ? (a) : (b))
#define MOST(a, b) ((a) > (b) ? (a) : (b))
            int xl = LEAST(xi[0], xi[2]), xh = MOST(xi[0], xi[2]), yl = LEAST(yi[0], yi[2]), yh = MOST(yi[0], yi[2]);      /* the diagonal belongs to both */
            __m128 fog = one, r2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z));
            if (_mm_movemask_ps(_mm_cmpgt_ps(r2, o.near2))) {
                fog = scene_fog(&o, x, y, z); int any = _mm_movemask_ps(_mm_cmplt_ps(fog, one));
                if (any && (MOST(xh, MOST(xi[1], xi[3])) - LEAST(xl, LEAST(xi[1], xi[3])) >= 48 * 256 || MOST(yh, MOST(yi[1], yi[3])) - LEAST(yl, LEAST(yi[1], yi[3])) >= 48 * 256)) { PART(P_OTHER); done = quick_polygon(id, 4); foggy = OLD_FOG; continue; }
                if (any && !foggy) { foggy = 1; memcpy(quick.fog, fogc, 12); memcpy(s.fogc, fogc, 12); s.fog = 1; quick_state(); } }
            PART(P_CARD); __m128 light[4]; for (int j = 0; j < 4; j++) light[j] = _mm_mul_ps(q->c[j], lamp.rgb[q->light[j]]);
#define BYTES(j, k) _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_mul_ps(light[j], _mm_shuffle_ps(i, i, k * 0x55)), _mm_shuffle_ps(w, w, k * 0x55)), half))
            __m128i colour = _mm_packus_epi16(_mm_packs_epi32(BYTES(0, 0), BYTES(1, 1)), _mm_packs_epi32(BYTES(2, 2), BYTES(3, 3)));
            __m128 S_ = _mm_mul_ps(_mm_mul_ps(q->s, i), w), T_ = _mm_mul_ps(_mm_mul_ps(q->t, i), w), depth = _mm_add_ps(_mm_mul_ps(_mm_mul_ps(_mm_add_ps(_mm_mul_ps(Z, i), one), half), o.view[4]), o.view[5]); fog = _mm_mul_ps(_mm_mul_ps(fog, i), w);
            __m128 ex = _mm_sub_ps(TWO(sx, 1, 2), TWO(sx, 0, 0)), ey = _mm_sub_ps(TWO(sy, 1, 2), TWO(sy, 0, 0)), fx = _mm_sub_ps(TWO(sx, 2, 3), TWO(sx, 0, 0)), fy = _mm_sub_ps(TWO(sy, 2, 3), TWO(sy, 0, 0)), size = _mm_sub_ps(_mm_mul_ps(ex, fy), _mm_mul_ps(fx, ey));
            __m128 es = _mm_sub_ps(TWO(S_, 1, 2), TWO(S_, 0, 0)), et = _mm_sub_ps(TWO(T_, 1, 2), TWO(T_, 0, 0)), fs = _mm_sub_ps(TWO(S_, 2, 3), TWO(S_, 0, 0)), ft = _mm_sub_ps(TWO(T_, 2, 3), TWO(T_, 0, 0)), tex = _mm_andnot_ps(sign, _mm_sub_ps(_mm_mul_ps(es, ft), _mm_mul_ps(fs, et)));
            float area[4], some[4]; _mm_storeu_ps(area, size); _mm_storeu_ps(some, _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(tex, _mm_set1_ps(tw)), _mm_set1_ps(th)), _mm_div_ps(one, _mm_andnot_ps(sign, size))));
            for (int k = 0; k < 2; k++) {
                int m = 2 * k + 1, x0 = LEAST(xl, xi[m]), x1 = MOST(xh, xi[m]), y0 = LEAST(yl, yi[m]), y1 = MOST(yh, yi[m]); if (!(area[k] != 0) || !isfinite(area[k])) continue;
                x0 = (x0 + 127) >> 8; x1 = (x1 - 128) >> 8; y0 = (y0 + 127) >> 8; y1 = (y1 - 128) >> 8;      /* the middles of pixels in the rectangle around it: many small triangles have none */
                if (x0 < px0) x0 = px0; if (y0 < py0) y0 = py0; if (x1 > px1) x1 = px1; if (y1 > py1) y1 = py1; if (x0 > x1 || y0 > y1) continue;
                Level* l = LOW(t); int lin = lin_near; if (some[k] > 1) { lin = lin_far; if (mips) { float a = some[k]; int d = 0; while (a > 2 && d < last) { a /= 4; d++; } l += d; } }
                if ((!l->slot || l->from < l->to || l->used != epoch) && gpu_level(l)) break;
                x0 >>= 3; x1 >>= 3; y0 >>= 3; y1 >>= 3; uint32_t many = (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1)); if (gpu_room(many)) break; l->used = epoch;
                char* to_ = (char*)(uintptr_t)(gpu->memory + pools[pool].tris + (used.tris + tris) * RGL_TRIANGLE_BYTES); int turn_ = 2 * k + (area[k] < 0);
#define PUT3(word, v) _mm_storeu_si128((__m128i*)(to_ + 4 * (word)), three(v, turn_))
                _mm_storeu_si128((__m128i*)to_, _mm_setr_epi32((int)((states - 1) | (uint32_t)(lin != 0) << RGL_T_LINEAR_SHIFT), l->slot, 0, 0)); PUT3(2, Xi); PUT3(5, Yi); PUT3(8, _mm_castps_si128(depth)); PUT3(11, _mm_castps_si128(i)); PUT3(14, _mm_castps_si128(fog)); PUT3(17, colour); PUT3(20, _mm_castps_si128(S_)); PUT3(23, _mm_castps_si128(T_));
                _mm_storeu_si128((__m128i*)(to_ + 104), zero); _mm_storeu_si128((__m128i*)(to_ + 112), zero);
                double e[3][3]; if (many > 4) { int v[3] = {0, area[k] < 0 ? k + 2 : k + 1, area[k] < 0 ? k + 1 : k + 2}; for (int a = 0; a < 3; a++) { int b = v[a == 2 ? 0 : a + 1], c = v[a]; double Xa = xi[c], Ya = yi[c], dx = xi[b] - Xa, dy = yi[b] - Ya; e[a][0] = -dy * 256; e[a][1] = dx * 256; e[a][2] = dy * Xa - dx * Ya; } }
                for (int v = y0; v <= y1; v++) for (int u = x0; u <= x1; u++) {
                    if (many > 4) { int out = 0; for (int a = 0; a < 3; a++) out |= e[a][0] * (u * 8 + (e[a][0] > 0 ? 8 : 0)) + e[a][1] * (v * 8 + (e[a][1] > 0 ? 8 : 0)) + e[a][2] < 0; if (out) continue; }
                    uint32_t c = (uint32_t)(v * tiles_x + u); bin[bins][0] = c; bin[bins++][1] = tris; tile_count[c]++; }
                tris++; gpu_ahead = 3;
            }
            PART(P_OTHER);
        }
    }
    return done;
}
