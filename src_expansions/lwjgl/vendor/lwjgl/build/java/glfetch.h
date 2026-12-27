/* Scenery whose vertex shader fetches its corners from a buffer texture, as Minecraft 26 has it; glquick.h
   includes this file. glsl_cut() takes such a shader apart: what a corner is by the buffer alone, and
   where the camera sees it. The first half runs once for a section, and the planes of its faces are kept
   (glfaces.h), so that faces turned away or outside cost nothing more. What it made of the corners is kept too, and
   the same for the other outputs of the shader (inner2, outer2), so that nothing is fetched again. All this holds as long as the numbers the shader
   used (its keys) are the same and nobody has written to the 64 KiB pieces of the buffer it has read. */
enum { FETCH_PIECES = 64, FETCH_MOST = 48 << 20, FETCH_LATELY = 8192 };
static const __m128* all_kept;
typedef struct Scene_ Scene_; static void* bake_scene(Program* p, int first, int k, float* c);       /* glscene.h */
static int scene_old(const void* scene);
typedef struct Fetched { struct Fetched* next; const GlslShader* by; const Buf* buf; uint32_t age, time, used; GLenum form; int first, uses, pieces, piece[FETCH_PIECES], more; float key[64]; Faces f; __m128* c; size_t bytes; } Fetched;
static Fetched* fetched[256]; static size_t fetched_bytes; int sdgl_unkept;           /* for tests: nothing is kept */
static void forget_faces(Fetched* e) { _mm_free(e->f.scene); e->f.scene = 0; free(e->f.f); _mm_free(e->c); e->f.f = 0; e->c = 0; fetched_bytes -= e->bytes; e->bytes = 0; }
static void forget_fetched(void) { for (int i = 0; i < 256; i++) while (fetched[i]) { Fetched* e = fetched[i]; fetched[i] = e->next; forget_faces(e); free(e); } fetched_bytes = 0; }
static uint32_t fetch_tick;                                                            /* one for each draw; a picture has some hundreds */
static int fetch_room(size_t more) {                                                  /* sections that were not drawn lately make room */
    if (fetched_bytes + more <= FETCH_MOST) return 1;
    for (int i = 0; i < 256; i++) for (Fetched** at = &fetched[i]; *at;) { Fetched* e = *at; if (fetch_tick - e->used <= FETCH_LATELY) { at = &e->next; continue; } *at = e->next; forget_faces(e); free(e); }
    return fetched_bytes + more <= FETCH_MOST;
}
static struct { const Tex* t; int n, last, piece[FETCH_PIECES]; } note;
static void noting(void* user, int unit, int mode, const __m128* at, __m128* out) {
    (void)user; (void)unit; buffer_texels(note.t, 0, mode & 256, at, out); float x[4]; _mm_storeu_ps(x, at[0]);
    for (int k = 0; k < 4; k++) { size_t p = x[k] >= 0 ? (size_t)x[k] * 16 : ~(size_t)0; if (p >= note.t->buf->full) continue; int i = (int)(p >> 16), j = 0; if (i == note.last) continue; note.last = i; while (j < note.n && j < FETCH_PIECES && note.piece[j] != i) j++; if (j == note.n) { if (j < FETCH_PIECES) note.piece[j] = i; note.n++; } }
}
static Faces* fetched_faces(GLenum mode, int n, GLenum type, const void* index, int base, View* o, int* first) {
    const Program* p = program; __m128* r = p->regs[0]; if (p->flat || n < 24 || sdgl_unkept) return 0; fetch_tick++;
    for (int i = 0; i < p->atts; i++) if (p->place_atts >> i & 1) for (int m = 0; m < p->att[i].t.cols; m++) if (attr_on >> (p->att[i].loc + m) & 1 && !attr[p->att[i].loc + m].div) return 0;
    int k = squares(mode, n, type, index, base, first), id[4] = {*first, *first, *first, *first}; if (k < 4) return 0; load_attributes(p->place_atts, id);
    int unit = (int)_mm_cvtss_f32(r[p->unit_]); const Tex* t = unit >= 0 && unit < XU ? curx[unit][3] : 0; Buf* b = t ? t->buf : 0; int bytes, kind; if (!b || !b->data || b->mapped || buffer_format(t->bufform, &bytes, &kind) != 4 || bytes != 4) return 0;
    if (!b->when) { if (!(b->when = calloc((b->full >> 16) + 1, sizeof(*b->when)))) return 0; b->age = ++buf_clock; }
    int more = p->inner2 && (int)_mm_cvtss_f32(r[p->unit2]) == unit; for (int i = 0; more && i < p->atts; i++) if (p->rest_atts >> i & 1) for (int m = 0; m < p->att[i].t.cols; m++) if (attr_on >> (p->att[i].loc + m) & 1 && !attr[p->att[i].loc + m].div) more = 0;
    if (more) load_attributes(p->rest_atts, id); float key[64] = {0}; uint32_t h = (uint32_t)*first * 31u + (uint32_t)k; for (int i = 0; i < p->keys; i++) { uint32_t x; key[i] = _mm_cvtss_f32(r[p->key[i]]); memcpy(&x, &key[i], 4); h = (h ^ x) * 16777619u; } for (int i = 0; more && i < p->keys2; i++) { uint32_t x; key[32 + i] = _mm_cvtss_f32(r[p->key2[i]]); memcpy(&x, &key[32 + i], 4); h = (h ^ x) * 16777619u; } h ^= h >> 16; h = (h ^ h >> 8) & 255;
    Fetched* e = fetched[h]; while (e && (e->by != p->inner || e->buf != b || e->form != t->bufform || e->first != *first || e->f.n != k || e->more != more || memcmp(e->key, key, sizeof(key)))) e = e->next;
    if (!e) { if (!(e = calloc(1, sizeof(*e)))) return 0; e->by = p->inner; e->buf = b; e->form = t->bufform; e->first = *first; e->f.n = k; e->f.k = 4; e->more = more; memcpy(e->key, key, sizeof(key)); e->next = fetched[h]; fetched[h] = e; }
    e->used = fetch_tick; int good = e->age == b->age; for (int i = 0; good && i < e->pieces; i++) good = b->when[e->piece[i]] <= e->time;
    if (good && e->f.scene && scene_old(e->f.scene)) { forget_faces(e); e->uses = 1; }
    if (!good) { forget_faces(e); e->uses = e->pieces = 0; e->age = b->age; e->time = buf_clock; }
    if (!e->f.f) {
        if (e->uses < 0 || ++e->uses < 2) return 0; int each = 3 + (more ? p->cuts2 : 0); if (!fetch_room((size_t)(k + 7) / 8 * FACE_GROUP * 4 + (size_t)(k * each) * 16)) return 0; float* c = malloc((size_t)k * 48); note.t = t; note.n = 0; note.last = -1; if (c && more) e->f.scene = bake_scene(program, *first, k, c); __m128* all = e->f.scene ? 0 : _mm_malloc((size_t)(k * each) * 16, 16); if (!c || (!all && !e->f.scene)) { free(c); _mm_free(all); return 0; } if (!e->f.scene) { note.n = 0; note.last = -1; }      /* it may be drawn only once */
        if (!e->f.scene) for (int i = 0; i < k; i++) { float at_ = (float)(*first + i * 4), v[3][4]; r[p->id_] = _mm_setr_ps(at_, at_ + 1, at_ + 2, at_ + 3); (void)glsl_run(p->inner, r, 15, noting, 0); memcpy(all + i * each, r + p->points, 48); if (more) { (void)glsl_run(p->inner2, r, 15, noting, 0); memcpy(all + i * each + 3, r + p->points2, (size_t)p->cuts2 * 16); } for (int m = 0; m < 3; m++) _mm_storeu_ps(v[m], r[p->points + m]); for (int j = 0; j < 4; j++) for (int m = 0; m < 3; m++) c[i * 12 + j * 3 + m] = v[m][j]; }
        e->time = buf_clock; if (note.n > FETCH_PIECES) { e->uses = -1; _mm_free(e->f.scene); e->f.scene = 0; free(c); _mm_free(all); return 0; } e->pieces = note.n; memcpy(e->piece, note.piece, sizeof(note.piece)); e->f.f = planes_of((const unsigned char*)c, 12, 4, k); free(c); if (!e->f.f) { _mm_free(all); _mm_free(e->f.scene); e->f.scene = 0; return 0; } e->c = all; e->bytes = (size_t)(k + 7) / 8 * FACE_GROUP * 4 + (size_t)(k * (all ? each : 10)) * 16; fetched_bytes += e->bytes;
    }
    if (!view_of(p->outer, p->points, o)) return 0; all_kept = e->c; kept2 = more; return &e->f;
}
