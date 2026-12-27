/* For draw_direct() in gl.c, which includes this file: scenery in buffers that stay as they are.
   The planes of the faces are kept with a buffer, and a box around every eight of them, so that
   those that face away or lie outside are left out four at a time, without reading them.
   in_sight() is careful: what is close to the limit goes on to hidden(), so the picture is the
   same as without it. load_corner() is read_element() and attributes() for the usual arrays. */
typedef struct Faces { const unsigned char* at; int step, k, n, uses; float* f; void* scene; int baked; } Faces;     /* for eight faces: x, y, z, d of the planes, 2 x 4 each; middle and half size of the box */
enum { FACE_GROUP = 40 };
static uint32_t buf_clock;
static void drop_faces(Buf* b) { b->row = 0; if (b->faces) { _mm_free(b->faces->scene); free(b->faces->f); free(b->faces); b->faces = 0; } }
static void buf_wrote(Buf* b, size_t at_, size_t n) { drop_faces(b); if (b->when && n) { buf_clock++; for (size_t i = at_ >> 16; i <= (at_ + n - 1) >> 16 && i <= b->full >> 16; i++) b->when[i] = buf_clock; } }
static void buf_changed(Buf* b) { buf_wrote(b, 0, b->full); }
static void buf_new(Buf* b) { drop_faces(b); free(b->when); b->when = 0; }          /* it goes, or gets another size */
static double det3(const double* a, const double* b, const double* c, int i, int j, int k) { return a[i] * (b[j] * c[k] - c[j] * b[k]) - b[i] * (a[j] * c[k] - c[j] * a[k]) + c[i] * (a[j] * b[k] - b[j] * a[k]); }
static float* planes_of(const unsigned char* p, int step, int k, int n) {
    int groups = (n + 7) / 8; float *all = calloc((size_t)groups, FACE_GROUP * 4), *f = all; if (!f) return 0;
    for (int g = 0; g < groups; g++, f += FACE_GROUP) {
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY}; int odd = 0;
        for (int i = 0; i < 8 && g * 8 + i < n; i++) {
            double v[4][4]; for (int j = 0; j < k; j++) { float t[3]; memcpy(t, p + (ptrdiff_t)((g * 8 + i) * k + j) * step, 12); for (int m = 0; m < 3; m++) { if (!isfinite(t[m])) odd = 1; v[j][m] = t[m]; if (t[m] < lo[m]) lo[m] = t[m]; if (t[m] > hi[m]) hi[m] = t[m]; } v[j][3] = 1; }
            double e[4] = {0}; for (int j = 1; j + 1 < k; j++) { e[0] += det3(v[0], v[j], v[j + 1], 1, 2, 3); e[1] += det3(v[0], v[j], v[j + 1], 0, 2, 3); e[2] += det3(v[0], v[j], v[j + 1], 0, 1, 3); e[3] += det3(v[0], v[j], v[j + 1], 0, 1, 2); }
            for (int m = 0; m < 4; m++) f[(i >> 2) * 16 + m * 4 + (i & 3)] = (float)e[m];
        }
        for (int m = 0; m < 3; m++) { f[32 + m] = (lo[m] + hi[m]) * .5f; f[36 + m] = (hi[m] - lo[m]) * .5f * 1.00001f; }
        if (odd) { memset(f, 0, 128); for (int m = 0; m < 3; m++) { f[32 + m] = 0; f[36 + m] = INFINITY; } }
    }
    return all;
}
static Faces* faces_of(Buf* b, const unsigned char* p, int step, int k, int n) {
    Faces* q = b->faces; if (n < 32) return 0;
    if (!q || q->at != p || q->step != step || q->k != k || q->n != n) { drop_faces(b); if (!(q = b->faces = calloc(1, sizeof(*q)))) return 0; q->at = p; q->step = step; q->k = k; q->n = n; return 0; }
    if (q->f) return q; if (++q->uses < 2) return 0;                  /* it may be drawn only once */
    return (q->f = planes_of(p, step, k, n)) ? q : 0;
}
/* Are the first n numbers in a buffer those of squares, one after the other, as two triangles each? n: a multiple of 6. */
static int in_row(Buf* b, GLenum type, size_t n) {
    if (b->mapped || !b->data || (type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT)) return 0; if (b->row && b->rowtype != type) return 0; if (b->row < 0 || n > 0x7ffffff0) return 0; b->rowtype = type;
    static const unsigned char k[6] = {0, 1, 2, 2, 3, 0}; for (size_t i = (size_t)b->row; i < n; i++) { size_t want = i / 6 * 4 + k[i % 6]; if ((type == GL_UNSIGNED_SHORT ? ((const GLushort*)b->data)[i] : ((const GLuint*)b->data)[i]) != want) { b->row = -1; return 0; } }
    if ((size_t)b->row < n) b->row = (int)n; return 1;
}
typedef struct { float side[6][4], row[3][4]; __m128 eye[4]; int turn; } View;      /* turn: 1 faces with a positive value are left out, -1 negative ones, 0 none, 2 all */
static void look_from(View* o) {
    const float* m = both.m; double r[4][3];                          /* the columns of the rows x, y and w */
    for (int i = 0; i < 6; i++) for (int c = 0; c < 4; c++) o->side[i][c] = m[c * 4 + 3] + (i & 1 ? -m[c * 4 + i / 2] : m[c * 4 + i / 2]);
    for (int c = 0; c < 4; c++) { r[c][0] = m[c * 4]; r[c][1] = m[c * 4 + 1]; r[c][2] = m[c * 4 + 3]; }
    for (int c = 0; c < 4; c++) for (int i = 0; i < 3; i++) o->row[i][c] = fabsf((float)r[c][i]);
    static const int but[4][3] = {{1, 2, 3}, {0, 2, 3}, {0, 1, 3}, {0, 1, 2}}; for (int i = 0; i < 4; i++) o->eye[i] = _mm_set1_ps((float)det3(r[but[i][0]], r[but[i][1]], r[but[i][2]], 0, 1, 2));
    o->turn = !s.cull ? 0 : s.cullface == GL_FRONT_AND_BACK ? 2 : (s.cullface == GL_FRONT) == (s.front == GL_CCW) ? 1 : -1;
}
/* Which of eight faces may be seen. hidden() multiplies x, y and w of corners, and what it rounds off grows with them:
   faces seen so nearly from the side that this matters are left to it. */
static int in_sight(const Faces* q, int group, const View* o) {
    const float *f = q->f + group * FACE_GROUP, *c = f + 32, *h = f + 36; if (o->turn == 2) return 0;
    for (int i = 0; i < 6; i++) { const float* l = o->side[i]; float far_ = l[0] * c[0] + l[1] * c[1] + l[2] * c[2] + l[3], size = fabsf(l[0]) * h[0] + fabsf(l[1]) * h[1] + fabsf(l[2]) * h[2], all = fabsf(l[0] * c[0]) + fabsf(l[1] * c[1]) + fabsf(l[2] * c[2]) + fabsf(l[3]) + size; if (far_ + size < -1e-5f * all) return 0; }
    if (!o->turn) return 255;
    float most = 2e-6f; for (int i = 0; i < 3; i++) { const float* l = o->row[i]; most *= l[0] * (fabsf(c[0]) + h[0]) + l[1] * (fabsf(c[1]) + h[1]) + l[2] * (fabsf(c[2]) + h[2]) + l[3]; }
    int away = 0; const __m128 sign = _mm_set1_ps(-0.f), small = _mm_set1_ps(2e-5f), least = _mm_set1_ps(most);
    for (int i = 0; i < 2; i++, f += 16) {
        __m128 a = _mm_mul_ps(_mm_loadu_ps(f), o->eye[0]), b = _mm_mul_ps(_mm_loadu_ps(f + 4), o->eye[1]), d = _mm_mul_ps(_mm_loadu_ps(f + 8), o->eye[2]), e = _mm_mul_ps(_mm_loadu_ps(f + 12), o->eye[3]);
        __m128 sum = _mm_add_ps(_mm_add_ps(a, b), _mm_add_ps(d, e)), all = _mm_add_ps(least, _mm_mul_ps(small, _mm_add_ps(_mm_add_ps(_mm_andnot_ps(sign, a), _mm_andnot_ps(sign, b)), _mm_add_ps(_mm_andnot_ps(sign, d), _mm_andnot_ps(sign, e)))));
        away |= _mm_movemask_ps(o->turn > 0 ? _mm_cmpgt_ps(sum, all) : _mm_cmplt_ps(sum, _mm_xor_ps(all, sign))) << 4 * i;
    }
    return ~away & 255;
}

typedef struct { const unsigned char *c, *t[UNITS]; int cstep, tstep[UNITS], shorts[UNITS], plain[UNITS]; float color[4], tc[UNITS][2]; const float* m[UNITS]; } Loader;
static float whole[256];
static const unsigned char* array_at(const Array* a, int first, int* step) { *step = a->stride ? a->stride : a->size * type_size(a->type); return (a->buf ? a->buf->data + (size_t)a->p : a->p) + (ptrdiff_t)first * *step; }
/* After prepare(); 0: something is not as load_corner() expects it. */
static int loader(Loader* l, int first) {
    if (s.light) return 0; if (!whole[255]) for (int i = 0; i < 256; i++) whole[i] = clamp01((float)i / 255.f) * 255;
    l->c = 0; if (arr.c.on) { if (arr.c.type != GL_UNSIGNED_BYTE || arr.c.size != 4) return 0; l->c = array_at(&arr.c, first, &l->cstep); } for (int k = 0; k < 4; k++) l->color[k] = clamp01(s.color[k]) * 255;
    for (int u = 0; u < UNITS; u++) {
        l->t[u] = 0; l->tc[u][0] = l->tc[u][1] = 0; if (!ras.t[u]) continue; int f = easy.from[u]; if (f >= VU) return 0; const Array* a = &arr.t[f]; l->plain[u] = plain_tx[u]; const float* m = l->m[u] = tx[f][txi[f]].m; if (m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1) return 0;
        if (a->on) { if (a->size != 2 || (a->type != GL_FLOAT && a->type != GL_SHORT)) return 0; l->shorts[u] = a->type == GL_SHORT; l->t[u] = array_at(a, first, &l->tstep[u]); continue; }
        const float* t = s.tc[f]; if (t[3] != 1) return 0; float v[4] = {t[0], t[1], 0, 1}, c[4]; if (l->plain[u]) memcpy(c, v, 8); else apply(&tx[f][txi[f]], v, c); l->tc[u][0] = c[0]; l->tc[u][1] = c[1];
    }
    return 1;
}
static inline void load_corner(const Loader* l, int i, const unsigned char* place, Out* o) {
    float* a = o->a; a[A_W] = 1; a[A_FOG] = 1;
    if (l->c) { const unsigned char* c = l->c + (ptrdiff_t)i * l->cstep; for (int k = 0; k < 4; k++) a[A_R + k] = whole[c[k]]; } else memcpy(a + A_R, l->color, 16);
    if (s.fog) { const float* m = mv[mvi].m; float p[3]; memcpy(p, place, 12); float z = fabsf(m[2]*p[0] + m[6]*p[1] + m[10]*p[2] + m[14]*1.f), f = s.fogmode == GL_LINEAR ? (s.foge - z) / (s.foge - s.fogs) : s.fogmode == GL_EXP ? expf(-s.fogd * z) : expf(-(s.fogd * z) * (s.fogd * z)); a[A_FOG] = clamp01(f); }
    for (int u = 0; u < UNITS; u++) {
        float x, y; if (!l->t[u]) { a[A_S0 + 2*u] = l->tc[u][0]; a[A_T0 + 2*u] = l->tc[u][1]; continue; }
        const unsigned char* p = l->t[u] + (ptrdiff_t)i * l->tstep[u]; if (l->shorts[u]) { short t[2]; memcpy(t, p, 4); x = t[0]; y = t[1]; } else { float t[2]; memcpy(t, p, 8); x = t[0]; y = t[1]; }
        const float* m = l->m[u]; if (l->plain[u]) { a[A_S0 + 2*u] = x; a[A_T0 + 2*u] = y; } else { a[A_S0 + 2*u] = m[0]*x + m[4]*y + m[8]*0.f + m[12]*1.f; a[A_T0 + 2*u] = m[1]*x + m[5]*y + m[9]*0.f + m[13]*1.f; }
    }
}