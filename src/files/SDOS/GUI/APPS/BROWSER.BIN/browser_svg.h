#ifndef SDOS_BROWSER_SVG_H
#define SDOS_BROWSER_SVG_H
/* SVG rasterizer for inline <svg> and external .svg images.

   Shapes: path (M L H V C S Q T A Z, absolute and relative), rect (rx/ry),
   circle, ellipse, line, polyline, polygon. Structure: g, a, switch, nested
   svg (x/y/viewBox), use (#id). Paint: fill/stroke/stroke-width from CSS rules
   (inline SVG), the style attribute and presentation attributes, inherited in
   that priority; currentColor; url(#gradient) uses the gradient's first stop;
   fill-rule; display/visibility/opacity 0; a zero-length first dash (spinner
   lines revealed by animation) draws nothing. Transforms: transform attribute
   and CSS transform (matrix/translate/scale/rotate/skewX/skewY). viewBox with
   preserveAspectRatio meet/none. Not drawn: text, images, masks, clip paths,
   filters, markers. Pixels are palette colours; edges use 4x4 coverage
   sampling against the compositor's alpha threshold.

   Include after dom_style()/css_color()/css_property() (main.c). */

#define SVG_EDGE_LIMIT 16384U
#define SVG_POINT_LIMIT 8192U
#define SVG_SUBPATH_LIMIT 1024U
#define SVG_CROSS_LIMIT 1024U
#define SVG_DEPTH_LIMIT 24

#ifdef SDOS_WEB_DIAGNOSTICS
static unsigned svg_diag_calls;
static unsigned long svg_diag_pixels;
static struct { const struct BrowserDomNode* node; int w, h, css_w, css_h; } svg_diag_sizes[32];
static unsigned svg_diag_size_count;
#endif
struct SvgMatrix { float a, b, c, d, e, f; };
struct SvgEdge { float x0, y0, x1, y1; int dir; };
struct SvgPaint {
    int fill_none, stroke_none, evenodd;
    u8 fill, stroke;
    float stroke_width;
    u8 current;            /* currentColor */
};
struct SvgRaster {
    struct BrowserBitmap* bitmap;
    const struct KernelApi* api;
    const struct BrowserDomNode* root;   /* document root for use/url(#) */
    int use_css, drawn;
    struct SvgEdge* edges; unsigned edge_count;
    float* px; float* py; unsigned point_count;
    unsigned* sub_start; u8* sub_closed; unsigned sub_count;
    float* cross_x; int* cross_dir;
    u8* coverage;
};

/* ---- freestanding math ---- */
#define SVG_PI 3.14159265f
static float svg_abs(float v) { return v < 0 ? -v : v; }
static float svg_sqrt(float v) {
    if (v <= 0) return 0;
    float g = v > 1 ? v * 0.5f : 1.0f;
    for (int i = 0; i < 16; i++) g = 0.5f * (g + v / g);
    return g;
}
static int svg_floor(float v) { int i = (int)v; return (float)i > v ? i - 1 : i; }
static float svg_sin(float x) {
    x -= 2 * SVG_PI * (float)svg_floor((x + SVG_PI) / (2 * SVG_PI));   /* [-pi, pi) */
    if (x > SVG_PI / 2) x = SVG_PI - x; else if (x < -SVG_PI / 2) x = -SVG_PI - x;
    float x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72))));
}
static float svg_cos(float x) { return svg_sin(x + SVG_PI / 2); }
static float svg_atan01(float z) {   /* |z| <= 1 */
    float z2 = z * z;
    return z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f + z2 * (-0.0851330f + z2 * 0.0208351f))));
}
static float svg_atan2(float y, float x) {
    if (x == 0 && y == 0) return 0;
    float a = svg_abs(x) >= svg_abs(y) ? svg_atan01(y / x) : (y > 0 ? 1 : -1) * SVG_PI / 2 - svg_atan01(x / y);
    if (svg_abs(x) >= svg_abs(y) && x < 0) a += y >= 0 ? SVG_PI : -SVG_PI;
    return a;
}

/* ---- parsing ---- */
static int svg_number(const char** text, float* out) {
    const char* p = *text;
    while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    float sign = 1, value = 0, scale = 1;
    int digits = 0;
    if (*p == '-' || *p == '+') { if (*p == '-') sign = -1; p++; }
    while (*p >= '0' && *p <= '9') { value = value * 10 + (float)(*p++ - '0'); digits = 1; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { scale /= 10; value += (float)(*p++ - '0') * scale; digits = 1; }
    }
    if (!digits) return 0;
    if ((*p == 'e' || *p == 'E') && (p[1] == '-' || p[1] == '+' || (p[1] >= '0' && p[1] <= '9'))) {
        p++;
        int esign = 1, e = 0;
        if (*p == '-' || *p == '+') { if (*p == '-') esign = -1; p++; }
        while (*p >= '0' && *p <= '9') { if (e < 40) e = e * 10 + (*p - '0'); p++; }
        while (e--) value = esign > 0 ? value * 10 : value / 10;
    }
    *out = sign * value; *text = p;
    return 1;
}
static float svg_attr_number(const struct BrowserDomNode* node, const char* name, float fallback) {
    const char* text = browser_dom_attr(node, name);
    float value;
    return text && svg_number(&text, &value) ? value : fallback;
}
/* Length attribute; percentages resolve against reference. */
static float svg_attr_length(const struct BrowserDomNode* node, const char* name, float fallback, float reference) {
    const char* text = browser_dom_attr(node, name);
    float value;
    if (!text || !svg_number(&text, &value)) return fallback;
    if (*text == '%') return value * reference / 100;
    if ((text[0] == 'e' || text[0] == 'E') && (text[1] == 'm' || text[1] == 'M')) return value * 16;
    return value;
}

/* ---- matrices ---- */
static struct SvgMatrix svg_mul(const struct SvgMatrix* m, const struct SvgMatrix* n) {
    struct SvgMatrix r = {
        m->a * n->a + m->c * n->b, m->b * n->a + m->d * n->b,
        m->a * n->c + m->c * n->d, m->b * n->c + m->d * n->d,
        m->a * n->e + m->c * n->f + m->e, m->b * n->e + m->d * n->f + m->f };
    return r;
}
static void svg_apply(const struct SvgMatrix* m, float x, float y, float* ox, float* oy) {
    *ox = m->a * x + m->c * y + m->e;
    *oy = m->b * x + m->d * y + m->f;
}
static float svg_angle(const char** p, float value) {
    /* After the number: deg (default), rad, turn, grad. */
    const char* q = *p;
    if (q[0] == 'r' && q[1] == 'a' && q[2] == 'd') { *p = q + 3; return value; }
    if (q[0] == 't' && q[1] == 'u' && q[2] == 'r' && q[3] == 'n') { *p = q + 4; return value * 2 * SVG_PI; }
    if (q[0] == 'g' && q[1] == 'r' && q[2] == 'a' && q[3] == 'd') { *p = q + 4; return value * SVG_PI / 200; }
    if (q[0] == 'd' && q[1] == 'e' && q[2] == 'g') *p = q + 3;
    return value * SVG_PI / 180;
}
/* SVG transform attribute or CSS transform value. Units (px/deg) accepted. */
static void svg_transform(struct SvgMatrix* m, const char* text) {
    const char* p = text;
    while (p && *p) {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n') p++;
        const char* name = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '3') p++;
        usize length = (usize)(p - name);
        while (*p == ' ') p++;
        if (!length || *p != '(') return;
        p++;
        float v[6] = {0, 0, 0, 0, 0, 0};
        int n = 0;
        int angles = (length == 6 && ci_starts(name, "rotate")) || (length == 5 && ci_starts(name, "skew"));
        while (n < 6) {
            if (!svg_number(&p, &v[n])) break;
            /* rotate(a, cx, cy): only the first argument is an angle. */
            if (angles && n == 0) v[n] = svg_angle(&p, v[n]);
            else while ((*p >= 'a' && *p <= 'z') || *p == '%') p++;    /* px, em, % */
            n++;
        }
        while (*p && *p != ')') p++;
        if (*p == ')') p++;
        struct SvgMatrix t = {1, 0, 0, 1, 0, 0};
        if (length == 6 && ci_starts(name, "matrix") && n == 6) { t.a = v[0]; t.b = v[1]; t.c = v[2]; t.d = v[3]; t.e = v[4]; t.f = v[5]; }
        else if (length == 9 && ci_starts(name, "translate")) { t.e = v[0]; t.f = n > 1 ? v[1] : 0; }
        else if (length == 10 && ci_starts(name, "translateX")) t.e = v[0];
        else if (length == 10 && ci_starts(name, "translateY")) t.f = v[0];
        else if (length == 5 && ci_starts(name, "scale")) { t.a = v[0]; t.d = n > 1 ? v[1] : v[0]; }
        else if (length == 6 && ci_starts(name, "scaleX")) t.a = v[0];
        else if (length == 6 && ci_starts(name, "scaleY")) t.d = v[0];
        else if (length == 6 && ci_starts(name, "rotate")) {
            /* SVG rotate(a cx cy) takes degrees; CSS converted units above. */
            float c = svg_cos(v[0]), s = svg_sin(v[0]);
            t.a = c; t.b = s; t.c = -s; t.d = c;
            if (n == 3) { t.e = v[1] - c * v[1] + s * v[2]; t.f = v[2] - s * v[1] - c * v[2]; }
        } else if (length == 5 && ci_starts(name, "skewX")) { float c = svg_cos(v[0]); if (c) t.c = svg_sin(v[0]) / c; }
        else if (length == 5 && ci_starts(name, "skewY")) { float c = svg_cos(v[0]); if (c) t.b = svg_sin(v[0]) / c; }
        *m = svg_mul(m, &t);
    }
}

/* ---- geometry accumulation (device coordinates) ---- */
static void svg_shape_begin(struct SvgRaster* r) { r->point_count = r->sub_count = 0; }
static void svg_move(struct SvgRaster* r, float x, float y) {
    if (r->sub_count >= SVG_SUBPATH_LIMIT || r->point_count >= SVG_POINT_LIMIT) return;
    r->sub_start[r->sub_count] = r->point_count; r->sub_closed[r->sub_count++] = 0;
    r->px[r->point_count] = x; r->py[r->point_count++] = y;
}
static void svg_line_to(struct SvgRaster* r, float x, float y) {
    if (!r->sub_count) { svg_move(r, x, y); return; }
    if (r->point_count >= SVG_POINT_LIMIT) return;
    unsigned last = r->point_count - 1;
    if (r->point_count > r->sub_start[r->sub_count - 1] && r->px[last] == x && r->py[last] == y) return;
    r->px[r->point_count] = x; r->py[r->point_count++] = y;
}
static void svg_close(struct SvgRaster* r) { if (r->sub_count) r->sub_closed[r->sub_count - 1] = 1; }

static void svg_edge(struct SvgRaster* r, float x0, float y0, float x1, float y1) {
    if (y0 == y1 || r->edge_count >= SVG_EDGE_LIMIT) return;
    struct SvgEdge* e = &r->edges[r->edge_count++];
    if (y0 < y1) { e->x0 = x0; e->y0 = y0; e->x1 = x1; e->y1 = y1; e->dir = 1; }
    else { e->x0 = x1; e->y0 = y1; e->x1 = x0; e->y1 = y0; e->dir = -1; }
}
/* Scan-convert the edge list into the bitmap: 4 sub-rows x 4 sub-columns. */
static void svg_scan(struct SvgRaster* r, u8 color, int evenodd) {
    struct BrowserBitmap* b = r->bitmap;
    if (!r->edge_count) return;
    float top = r->edges[0].y0, bottom = r->edges[0].y1;
    for (unsigned i = 1; i < r->edge_count; i++) {
        if (r->edges[i].y0 < top) top = r->edges[i].y0;
        if (r->edges[i].y1 > bottom) bottom = r->edges[i].y1;
    }
    int y_start = svg_floor(top), y_end = svg_floor(bottom) + 1;
    if (y_start < 0) y_start = 0;
    if (y_end > (int)b->height) y_end = (int)b->height;
    int width = (int)b->width;
    for (int y = y_start; y < y_end; y++) {
        int touched = 0, min_x = width, max_x = -1;
        for (int sub = 0; sub < 4; sub++) {
            float sy = (float)y + ((float)sub + 0.5f) / 4;
            unsigned n = 0;
            for (unsigned i = 0; i < r->edge_count && n < SVG_CROSS_LIMIT; i++) {
                const struct SvgEdge* e = &r->edges[i];
                if (sy < e->y0 || sy >= e->y1) continue;
                float x = e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                unsigned j = n++;
                while (j && r->cross_x[j - 1] > x) { r->cross_x[j] = r->cross_x[j - 1]; r->cross_dir[j] = r->cross_dir[j - 1]; j--; }
                r->cross_x[j] = x; r->cross_dir[j] = e->dir;
            }
            int winding = 0;
            for (unsigned i = 0; i + 1 < n; i++) {
                winding += r->cross_dir[i];
                int inside = evenodd ? ((i + 1) & 1) : winding != 0;
                if (!inside) continue;
                float x0 = r->cross_x[i], x1 = r->cross_x[i + 1];
                int first = svg_floor(x0), last = svg_floor(x1);
                if (first < 0) first = 0;
                if (last >= width) last = width - 1;
                for (int x = first; x <= last; x++) {
                    for (int s = 0; s < 4; s++) {
                        float sx = (float)x + ((float)s + 0.5f) / 4;
                        if (sx >= x0 && sx < x1) {
                            if (r->coverage[x] < 255) r->coverage[x]++;
                            touched = 1;
                            if (x < min_x) min_x = x;
                            if (x > max_x) max_x = x;
                        }
                    }
                }
            }
        }
        if (!touched) continue;
        for (int x = min_x; x <= max_x; x++) {
            /* 6/16 coverage ~ the compositor's alpha >= 96 threshold. */
            if (r->coverage[x] >= 6) {
                usize at = (usize)y * b->width + (usize)x;
                b->pixels[at] = color; b->alpha[at] = 255U;
                r->drawn = 1;
            }
            r->coverage[x] = 0;
        }
    }
}
static void svg_fill_shape(struct SvgRaster* r, u8 color, int evenodd) {
    r->edge_count = 0;
    for (unsigned s = 0; s < r->sub_count; s++) {
        unsigned start = r->sub_start[s], end = s + 1 < r->sub_count ? r->sub_start[s + 1] : r->point_count;
        if (end - start < 2) continue;
        for (unsigned i = start; i + 1 < end; i++) svg_edge(r, r->px[i], r->py[i], r->px[i + 1], r->py[i + 1]);
        svg_edge(r, r->px[end - 1], r->py[end - 1], r->px[start], r->py[start]);
    }
    svg_scan(r, color, evenodd);
}
static void svg_polygon_edges(struct SvgRaster* r, const float* x, const float* y, unsigned n) {
    for (unsigned i = 0; i < n; i++) svg_edge(r, x[i], y[i], x[(i + 1) % n], y[(i + 1) % n]);
}
/* Stroke = union (nonzero) of one quad per segment and an octagon per vertex
   (round joins and caps). Quads/octagons are all wound the same way. */
static void svg_stroke_shape(struct SvgRaster* r, u8 color, float width) {
    float h = width / 2;
    if (h < 0.5f) h = 0.5f;
    r->edge_count = 0;
    for (unsigned s = 0; s < r->sub_count; s++) {
        unsigned start = r->sub_start[s], end = s + 1 < r->sub_count ? r->sub_start[s + 1] : r->point_count;
        unsigned count = end - start;
        if (!count) continue;
        unsigned segments = r->sub_closed[s] && count > 2 ? count : count - 1;
        for (unsigned i = 0; i < segments; i++) {
            unsigned a = start + i, c = start + (i + 1) % count;
            float dx = r->px[c] - r->px[a], dy = r->py[c] - r->py[a], len = svg_sqrt(dx * dx + dy * dy);
            if (len <= 0) continue;
            float nx = -dy / len * h, ny = dx / len * h;
            float qx[4] = {r->px[a] + nx, r->px[c] + nx, r->px[c] - nx, r->px[a] - nx};
            float qy[4] = {r->py[a] + ny, r->py[c] + ny, r->py[c] - ny, r->py[a] - ny};
            /* Keep a consistent winding so overlaps never cancel. */
            if ((qx[1] - qx[0]) * (qy[2] - qy[0]) - (qy[1] - qy[0]) * (qx[2] - qx[0]) < 0) {
                float t = qx[1]; qx[1] = qx[3]; qx[3] = t; t = qy[1]; qy[1] = qy[3]; qy[3] = t;
            }
            svg_polygon_edges(r, qx, qy, 4);
        }
        for (unsigned i = start; i < end; i++) {
            float ox[8], oy[8];
            for (int k = 0; k < 8; k++) {
                float angle = (float)k * SVG_PI / 4;
                ox[k] = r->px[i] + h * svg_cos(angle); oy[k] = r->py[i] + h * svg_sin(angle);
            }
            svg_polygon_edges(r, ox, oy, 8);
        }
    }
    svg_scan(r, color, 0);
}

/* ---- path data ---- */
static unsigned svg_steps(const struct SvgMatrix* m, float length) {
    float scale = svg_sqrt(svg_abs(m->a * m->d - m->b * m->c));
    unsigned n = (unsigned)(length * scale / 3);
    return n < 4 ? 4 : n > 48 ? 48 : n;
}
static void svg_point(struct SvgRaster* r, const struct SvgMatrix* m, float x, float y, int move) {
    float dx, dy;
    svg_apply(m, x, y, &dx, &dy);
    if (move) svg_move(r, dx, dy); else svg_line_to(r, dx, dy);
}
static void svg_cubic(struct SvgRaster* r, const struct SvgMatrix* m, float x0, float y0,
                      float x1, float y1, float x2, float y2, float x3, float y3) {
    float length = svg_abs(x1 - x0) + svg_abs(y1 - y0) + svg_abs(x2 - x1) + svg_abs(y2 - y1) + svg_abs(x3 - x2) + svg_abs(y3 - y2);
    unsigned n = svg_steps(m, length);
    for (unsigned i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
        float y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
        svg_point(r, m, x, y, 0);
    }
}
static void svg_quad(struct SvgRaster* r, const struct SvgMatrix* m, float x0, float y0,
                     float x1, float y1, float x2, float y2) {
    float length = svg_abs(x1 - x0) + svg_abs(y1 - y0) + svg_abs(x2 - x1) + svg_abs(y2 - y1);
    unsigned n = svg_steps(m, length);
    for (unsigned i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        svg_point(r, m, u * u * x0 + 2 * u * t * x1 + t * t * x2, u * u * y0 + 2 * u * t * y1 + t * t * y2, 0);
    }
}
/* Endpoint arc (SVG implementation notes F.6.5/F.6.6). */
static void svg_arc(struct SvgRaster* r, const struct SvgMatrix* m, float x1, float y1,
                    float rx, float ry, float rotation, int large, int sweep, float x2, float y2) {
    if (x1 == x2 && y1 == y2) return;
    rx = svg_abs(rx); ry = svg_abs(ry);
    if (rx == 0 || ry == 0) { svg_point(r, m, x2, y2, 0); return; }
    float phi = rotation * SVG_PI / 180, cp = svg_cos(phi), sp = svg_sin(phi);
    float dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
    float xp = cp * dx + sp * dy, yp = -sp * dx + cp * dy;
    float lambda = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (lambda > 1) { float s = svg_sqrt(lambda); rx *= s; ry *= s; }
    float num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp;
    float den = rx * rx * yp * yp + ry * ry * xp * xp;
    float coef = den > 0 && num > 0 ? svg_sqrt(num / den) : 0;
    if (large == sweep) coef = -coef;
    float cxp = coef * rx * yp / ry, cyp = -coef * ry * xp / rx;
    float cx = cp * cxp - sp * cyp + (x1 + x2) / 2, cy = sp * cxp + cp * cyp + (y1 + y2) / 2;
    float start = svg_atan2((yp - cyp) / ry, (xp - cxp) / rx);
    float end = svg_atan2((-yp - cyp) / ry, (-xp - cxp) / rx);
    float delta = end - start;
    if (sweep && delta < 0) delta += 2 * SVG_PI;
    if (!sweep && delta > 0) delta -= 2 * SVG_PI;
    unsigned n = svg_steps(m, svg_abs(delta) * (rx > ry ? rx : ry));
    for (unsigned i = 1; i <= n; i++) {
        float a = start + delta * (float)i / (float)n;
        float ex = rx * svg_cos(a), ey = ry * svg_sin(a);
        svg_point(r, m, cp * ex - sp * ey + cx, sp * ex + cp * ey + cy, 0);
    }
}
static void svg_ellipse(struct SvgRaster* r, const struct SvgMatrix* m, float cx, float cy, float rx, float ry) {
    if (rx <= 0 || ry <= 0) return;
    unsigned n = svg_steps(m, 2 * SVG_PI * (rx > ry ? rx : ry));
    if (n < 12) n = 12;
    for (unsigned i = 0; i < n; i++) {
        float a = 2 * SVG_PI * (float)i / (float)n;
        svg_point(r, m, cx + rx * svg_cos(a), cy + ry * svg_sin(a), i == 0);
    }
    svg_close(r);
}
static void svg_path_data(struct SvgRaster* r, const struct SvgMatrix* m, const char* d) {
    float x = 0, y = 0, sx = 0, sy = 0, cx = 0, cy = 0;
    char command = 0, previous = 0;
    const char* p = d;
    while (p && *p) {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) command = *p++;
        else if (!command) return;
        char upper = command >= 'a' ? (char)(command - 32) : command;
        int relative = command >= 'a';
        float ox = relative ? x : 0, oy = relative ? y : 0, v[7];
        int need = upper == 'M' || upper == 'L' || upper == 'T' ? 2 : upper == 'H' || upper == 'V' ? 1 :
                   upper == 'C' ? 6 : upper == 'S' || upper == 'Q' ? 4 : upper == 'A' ? 7 : 0;
        if (upper == 'Z') {
            svg_close(r); x = sx; y = sy;
            if (r->sub_count && r->sub_start[r->sub_count - 1] < r->point_count) {
                /* A following command without M starts at the closed start. */
            }
            previous = 'Z'; command = 0;
            continue;
        }
        if (!need) return;
        int got = 0;
        for (; got < need; got++) {
            if (upper == 'A' && (got == 3 || got == 4)) {
                while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') p++;
                if (*p != '0' && *p != '1') break;
                v[got] = (float)(*p++ - '0');
                continue;
            }
            if (!svg_number(&p, &v[got])) break;
        }
        if (got < need) return;
        switch (upper) {
        case 'M':
            x = ox + v[0]; y = oy + v[1]; sx = x; sy = y;
            svg_point(r, m, x, y, 1);
            command = relative ? 'l' : 'L';   /* Implicit lineto pairs. */
            break;
        case 'L': x = ox + v[0]; y = oy + v[1]; svg_point(r, m, x, y, 0); break;
        case 'H': x = (relative ? x : 0) + v[0]; svg_point(r, m, x, y, 0); break;
        case 'V': y = (relative ? y : 0) + v[0]; svg_point(r, m, x, y, 0); break;
        case 'C':
            svg_cubic(r, m, x, y, ox + v[0], oy + v[1], ox + v[2], oy + v[3], ox + v[4], oy + v[5]);
            cx = ox + v[2]; cy = oy + v[3]; x = ox + v[4]; y = oy + v[5];
            break;
        case 'S': {
            float c1x = previous == 'C' || previous == 'S' ? 2 * x - cx : x;
            float c1y = previous == 'C' || previous == 'S' ? 2 * y - cy : y;
            svg_cubic(r, m, x, y, c1x, c1y, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
            cx = ox + v[0]; cy = oy + v[1]; x = ox + v[2]; y = oy + v[3];
            break;
        }
        case 'Q':
            svg_quad(r, m, x, y, ox + v[0], oy + v[1], ox + v[2], oy + v[3]);
            cx = ox + v[0]; cy = oy + v[1]; x = ox + v[2]; y = oy + v[3];
            break;
        case 'T': {
            float qx = previous == 'Q' || previous == 'T' ? 2 * x - cx : x;
            float qy = previous == 'Q' || previous == 'T' ? 2 * y - cy : y;
            svg_quad(r, m, x, y, qx, qy, ox + v[0], oy + v[1]);
            cx = qx; cy = qy; x = ox + v[0]; y = oy + v[1];
            break;
        }
        case 'A':
            svg_arc(r, m, x, y, v[0], v[1], v[2], v[3] != 0, v[4] != 0, ox + v[5], oy + v[6]);
            x = ox + v[5]; y = oy + v[6];
            break;
        }
        previous = upper;
    }
}
static void svg_points(struct SvgRaster* r, const struct SvgMatrix* m, const char* text, int close) {
    const char* p = text;
    float x, y;
    int first = 1;
    while (p && svg_number(&p, &x) && svg_number(&p, &y)) { svg_point(r, m, x, y, first); first = 0; }
    if (close) svg_close(r);
}

/* ---- paint ---- */
static int svg_same(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static const struct BrowserDomNode* svg_find_id(const struct BrowserDomNode* node, const char* id, int depth) {
    for (; node && depth < 64; node = node->next_sibling) {
        if (node->type == BROWSER_DOM_ELEMENT) {
            const char* own = browser_dom_attr(node, "id");
            if (own && svg_same(own, id)) return node;
            const struct BrowserDomNode* found = svg_find_id(node->first_child, id, depth + 1);
            if (found) return found;
        }
    }
    return 0;
}
static const struct BrowserDomNode* svg_reference(const struct SvgRaster* r, const char* text) {
    char id[96];
    usize n = 0;
    while (*text == ' ') text++;
    if (ci_starts(text, "url(")) { text += 4; while (*text == ' ' || *text == '"' || *text == '\'') text++; }
    if (*text != '#') return 0;
    text++;
    while (*text && *text != ')' && *text != '"' && *text != '\'' && *text != ' ' && n + 1 < sizeof(id)) id[n++] = *text++;
    id[n] = 0;
    return n ? svg_find_id(r->root, id, 0) : 0;
}
/* Parse one paint value; returns 0 = keep inherited, 1 = colour, 2 = none. */
static int svg_paint_value(const struct SvgRaster* r, const char* text, u8 current, u8* out) {
    if (!text) return 0;
    while (*text == ' ') text++;
    if (!*text || ci_starts(text, "inherit")) return 0;
    if (ci_starts(text, "none") || ci_starts(text, "transparent")) return 2;
    if (ci_starts(text, "currentcolor")) { *out = current; return 1; }
    if (ci_starts(text, "url(")) {
        /* Gradients/patterns: first stop colour, else the fallback after ')'. */
        const struct BrowserDomNode* g = svg_reference(r, text);
        for (const struct BrowserDomNode* s = g ? g->first_child : 0; s; s = s->next_sibling) {
            if (s->type != BROWSER_DOM_ELEMENT || !browser_dom_is(s, "stop")) continue;
            const char* color = browser_dom_attr(s, "stop-color");
            const char* style = browser_dom_attr(s, "style");
            const char* in_style = style ? ci_find(style, "stop-color:") : 0;
            if (in_style) color = in_style + 11;
            if (color) { *out = css_color(color, *out); return 1; }
        }
        const char* fallback = text;
        while (*fallback && *fallback != ')') fallback++;
        if (*fallback == ')' && fallback[1]) return svg_paint_value(r, fallback + 1, current, out);
        return 0;
    }
    *out = css_color(text, *out);
    return 1;
}
/* "name: value" from a style attribute (external SVG, no cascade). */
static const char* svg_style_value(const struct BrowserDomNode* node, const char* name, char* out, usize capacity) {
    const char* style = browser_dom_attr(node, "style");
    usize length = str_len(name);
    for (const char* p = style; p && *p; ) {
        while (*p == ' ' || *p == ';') p++;
        if (ci_starts(p, name) && (p[length] == ':' || p[length] == ' ')) {
            p += length;
            while (*p == ' ' || *p == ':') p++;
            usize n = 0;
            while (*p && *p != ';' && *p != '!' && n + 1 < capacity) out[n++] = *p++;
            while (n && out[n - 1] == ' ') n--;
            out[n] = 0;
            return out;
        }
        while (*p && *p != ';') p++;
    }
    return 0;
}
/* Priority: own CSS (rules + style attribute) > presentation attribute > inherited. */
static const char* svg_property(const struct SvgRaster* r, const struct BrowserDomNode* node,
                                const struct BrowserStyle* style, const struct BrowserStyle* parent,
                                int property, const char* name, char* buffer, usize capacity) {
    if (r->use_css) {
        const char* own = css_property(style, property);
        if (own && own != css_property(parent, property)) {
            usize n = 0;
            while (own[n] && own[n] != '!' && n + 1 < capacity) { buffer[n] = own[n]; n++; }
            while (n && buffer[n - 1] == ' ') n--;
            buffer[n] = 0;
            return buffer;
        }
    } else {
        const char* inline_value = svg_style_value(node, name, buffer, capacity);
        if (inline_value) return inline_value;
    }
    return browser_dom_attr(node, name);
}
static int svg_dash_hidden(const char* text) {
    /* stroke-dasharray "0, 100, 0": a zero first dash draws nothing. */
    float first, second;
    const char* p = text;
    return text && svg_number(&p, &first) && first == 0 && svg_number(&p, &second) && second > 0;
}
static void svg_paint(const struct SvgRaster* r, const struct BrowserDomNode* node,
                      const struct BrowserStyle* style, const struct BrowserStyle* parent, struct SvgPaint* paint) {
    char buffer[160];
    if (r->use_css && style->has_foreground) paint->current = style->foreground;
    const char* color = browser_dom_attr(node, "color");
    if (color) paint->current = css_color(color, paint->current);
    int kind = svg_paint_value(r, svg_property(r, node, style, parent, CP_FILL, "fill", buffer, sizeof(buffer)), paint->current, &paint->fill);
    if (kind) paint->fill_none = kind == 2;
    kind = svg_paint_value(r, svg_property(r, node, style, parent, CP_STROKE, "stroke", buffer, sizeof(buffer)), paint->current, &paint->stroke);
    if (kind) paint->stroke_none = kind == 2;
    const char* width = svg_property(r, node, style, parent, CP_STROKE_WIDTH, "stroke-width", buffer, sizeof(buffer));
    float value;
    if (width && svg_number(&width, &value) && value >= 0) paint->stroke_width = value;
    const char* dash = svg_property(r, node, style, parent, CP_STROKE_DASHARRAY, "stroke-dasharray", buffer, sizeof(buffer));
    if (svg_dash_hidden(dash)) paint->stroke_none = 1;
    const char* rule = browser_dom_attr(node, "fill-rule");
    if (!rule) rule = svg_style_value(node, "fill-rule", buffer, sizeof(buffer));
    if (rule) paint->evenodd = ci_starts(rule, "evenodd");
}
static int svg_invisible(const struct BrowserDomNode* node) {
    const char* display = browser_dom_attr(node, "display");
    const char* visibility = browser_dom_attr(node, "visibility");
    const char* opacity = browser_dom_attr(node, "opacity");
    char buffer[32];
    if (!display) display = svg_style_value(node, "display", buffer, sizeof(buffer));
    if (display && ci_starts(display, "none")) return 1;
    if (visibility && (ci_starts(visibility, "hidden") || ci_starts(visibility, "collapse"))) return 1;
    float value;
    return opacity && svg_number(&opacity, &value) && value <= 0;
}

/* ---- tree walk ---- */
static void svg_draw_shape(struct SvgRaster* r, const struct SvgPaint* paint, const struct SvgMatrix* m, int fillable) {
    if (!r->sub_count) return;
    if (fillable && !paint->fill_none) svg_fill_shape(r, paint->fill, paint->evenodd);
    if (!paint->stroke_none && paint->stroke_width > 0) {
        float scale = svg_sqrt(svg_abs(m->a * m->d - m->b * m->c));
        svg_stroke_shape(r, paint->stroke, paint->stroke_width * scale);
    }
}
static void svg_node(struct SvgRaster* r, const struct BrowserDomNode* node, const struct SvgMatrix* parent_matrix,
                     const struct BrowserStyle* parent_style, const struct SvgPaint* parent_paint, int depth);
static void svg_children(struct SvgRaster* r, const struct BrowserDomNode* node, const struct SvgMatrix* m,
                         const struct BrowserStyle* style, const struct SvgPaint* paint, int depth) {
    for (const struct BrowserDomNode* child = node->first_child; child; child = child->next_sibling)
        if (child->type == BROWSER_DOM_ELEMENT) svg_node(r, child, m, style, paint, depth + 1);
}
static void svg_node(struct SvgRaster* r, const struct BrowserDomNode* node, const struct SvgMatrix* parent_matrix,
                     const struct BrowserStyle* parent_style, const struct SvgPaint* parent_paint, int depth) {
    if (depth > SVG_DEPTH_LIMIT || svg_invisible(node)) return;
    if (browser_dom_is(node, "defs") || browser_dom_is(node, "symbol") || browser_dom_is(node, "clippath") ||
        browser_dom_is(node, "mask") || browser_dom_is(node, "lineargradient") || browser_dom_is(node, "radialgradient") ||
        browser_dom_is(node, "pattern") || browser_dom_is(node, "marker") || browser_dom_is(node, "filter") ||
        browser_dom_is(node, "title") || browser_dom_is(node, "desc") || browser_dom_is(node, "style") ||
        browser_dom_is(node, "script") || browser_dom_is(node, "text") || browser_dom_is(node, "foreignobject") ||
        browser_dom_is(node, "image") || browser_dom_is(node, "metadata")) return;
    struct BrowserStyle style = *parent_style;
    if (r->use_css) {
        dom_style(node, parent_style, &style);
        if (style.hidden || style.invisible) return;
    }
    struct SvgPaint paint = *parent_paint;
    svg_paint(r, node, &style, parent_style, &paint);
    struct SvgMatrix m = *parent_matrix;
    const char* transform = browser_dom_attr(node, "transform");
    const char* css_transform = r->use_css ? css_property(&style, CP_TRANSFORM) : 0;
    if (css_transform && css_transform == css_property(parent_style, CP_TRANSFORM)) css_transform = 0;
    if (css_transform && !ci_starts(css_transform, "none")) transform = css_transform;
    if (transform) svg_transform(&m, transform);

    svg_shape_begin(r);
    if (browser_dom_is(node, "path")) {
        svg_path_data(r, &m, browser_dom_attr(node, "d"));
        svg_draw_shape(r, &paint, &m, 1);
    } else if (browser_dom_is(node, "rect")) {
        float x = svg_attr_number(node, "x", 0), y = svg_attr_number(node, "y", 0);
        float w = svg_attr_number(node, "width", 0), h = svg_attr_number(node, "height", 0);
        float rx = svg_attr_number(node, "rx", -1), ry = svg_attr_number(node, "ry", -1);
        if (rx < 0) rx = ry < 0 ? 0 : ry;
        if (ry < 0) ry = rx;
        if (rx > w / 2) rx = w / 2;
        if (ry > h / 2) ry = h / 2;
        if (w > 0 && h > 0) {
            if (rx > 0 && ry > 0) {
                svg_point(r, &m, x + rx, y, 1);
                svg_point(r, &m, x + w - rx, y, 0);
                svg_arc(r, &m, x + w - rx, y, rx, ry, 0, 0, 1, x + w, y + ry);
                svg_point(r, &m, x + w, y + h - ry, 0);
                svg_arc(r, &m, x + w, y + h - ry, rx, ry, 0, 0, 1, x + w - rx, y + h);
                svg_point(r, &m, x + rx, y + h, 0);
                svg_arc(r, &m, x + rx, y + h, rx, ry, 0, 0, 1, x, y + h - ry);
                svg_point(r, &m, x, y + ry, 0);
                svg_arc(r, &m, x, y + ry, rx, ry, 0, 0, 1, x + rx, y);
            } else {
                svg_point(r, &m, x, y, 1); svg_point(r, &m, x + w, y, 0);
                svg_point(r, &m, x + w, y + h, 0); svg_point(r, &m, x, y + h, 0);
            }
            svg_close(r);
            svg_draw_shape(r, &paint, &m, 1);
        }
    } else if (browser_dom_is(node, "circle")) {
        float radius = svg_attr_number(node, "r", 0);
        svg_ellipse(r, &m, svg_attr_number(node, "cx", 0), svg_attr_number(node, "cy", 0), radius, radius);
        svg_draw_shape(r, &paint, &m, 1);
    } else if (browser_dom_is(node, "ellipse")) {
        svg_ellipse(r, &m, svg_attr_number(node, "cx", 0), svg_attr_number(node, "cy", 0),
                    svg_attr_number(node, "rx", 0), svg_attr_number(node, "ry", 0));
        svg_draw_shape(r, &paint, &m, 1);
    } else if (browser_dom_is(node, "line")) {
        float x1 = svg_attr_number(node, "x1", 0), y1 = svg_attr_number(node, "y1", 0);
        float x2 = svg_attr_number(node, "x2", 0), y2 = svg_attr_number(node, "y2", 0);
        if (x1 != x2 || y1 != y2) {
            svg_point(r, &m, x1, y1, 1); svg_point(r, &m, x2, y2, 0);
            svg_draw_shape(r, &paint, &m, 0);
        }
    } else if (browser_dom_is(node, "polyline") || browser_dom_is(node, "polygon")) {
        int polygon = browser_dom_is(node, "polygon");
        svg_points(r, &m, browser_dom_attr(node, "points"), polygon);
        svg_draw_shape(r, &paint, &m, 1);
    } else if (browser_dom_is(node, "use")) {
        const char* href = browser_dom_attr(node, "href");
        if (!href) href = browser_dom_attr(node, "xlink:href");
        const struct BrowserDomNode* target = href ? svg_reference(r, href) : 0;
        if (target && target != node && depth < SVG_DEPTH_LIMIT) {
            struct SvgMatrix t = {1, 0, 0, 1, svg_attr_number(node, "x", 0), svg_attr_number(node, "y", 0)};
            struct SvgMatrix used = svg_mul(&m, &t);
            if (browser_dom_is(target, "symbol")) svg_children(r, target, &used, &style, &paint, depth + 1);
            else svg_node(r, target, &used, &style, &paint, depth + 1);
        }
    } else if (browser_dom_is(node, "svg")) {
        /* Nested viewport: x/y offset plus its own viewBox. */
        float w = svg_attr_number(node, "width", 0), h = svg_attr_number(node, "height", 0);
        struct SvgMatrix t = {1, 0, 0, 1, svg_attr_number(node, "x", 0), svg_attr_number(node, "y", 0)};
        const char* box = browser_dom_attr(node, "viewbox");
        float v[4];
        if (box && w > 0 && h > 0 && svg_number(&box, &v[0]) && svg_number(&box, &v[1]) &&
            svg_number(&box, &v[2]) && svg_number(&box, &v[3]) && v[2] > 0 && v[3] > 0) {
            float s = w / v[2] < h / v[3] ? w / v[2] : h / v[3];
            t.a = t.d = s; t.e += (w - v[2] * s) / 2 - v[0] * s; t.f += (h - v[3] * s) / 2 - v[1] * s;
        }
        struct SvgMatrix inner = svg_mul(&m, &t);
        svg_children(r, node, &inner, &style, &paint, depth);
    } else {
        /* g, a, switch and unknown containers. */
        svg_children(r, node, &m, &style, &paint, depth);
    }
}

/* Rasterize root into bitmap (already cleared). viewBox maps with
   preserveAspectRatio meet (xMidYMid) or none. Returns 1 if anything drew. */
static int svg_rasterize(const struct KernelApi* api, const struct BrowserDomNode* root,
                         const struct BrowserDomNode* document_root, struct BrowserBitmap* bitmap,
                         const struct BrowserStyle* style, int use_css, float view_x, float view_y,
                         float view_w, float view_h) {
    if (!api || !root || !bitmap || !bitmap->width || !bitmap->height || view_w <= 0 || view_h <= 0) return 0;
#ifdef SDOS_WEB_DIAGNOSTICS
    svg_diag_calls++; svg_diag_pixels += (unsigned long)bitmap->width * bitmap->height;
#endif
    struct SvgRaster r = {0};
    r.bitmap = bitmap; r.api = api; r.root = document_root ? document_root : root; r.use_css = use_css;
    r.edges = api->mem_alloc(sizeof(*r.edges) * SVG_EDGE_LIMIT);
    r.px = api->mem_alloc(sizeof(float) * SVG_POINT_LIMIT);
    r.py = api->mem_alloc(sizeof(float) * SVG_POINT_LIMIT);
    r.sub_start = api->mem_alloc(sizeof(unsigned) * SVG_SUBPATH_LIMIT);
    r.sub_closed = api->mem_alloc(SVG_SUBPATH_LIMIT);
    r.cross_x = api->mem_alloc(sizeof(float) * SVG_CROSS_LIMIT);
    r.cross_dir = api->mem_alloc(sizeof(int) * SVG_CROSS_LIMIT);
    r.coverage = api->mem_alloc(bitmap->width);
    if (r.edges && r.px && r.py && r.sub_start && r.sub_closed && r.cross_x && r.cross_dir && r.coverage) {
        for (u32 i = 0; i < bitmap->width; i++) r.coverage[i] = 0;
        float sx = (float)bitmap->width / view_w, sy = (float)bitmap->height / view_h;
        const char* aspect = browser_dom_attr(root, "preserveaspectratio");
        struct SvgMatrix m = {sx, 0, 0, sy, -view_x * sx, -view_y * sy};
        if (!aspect || !ci_starts(aspect, "none")) {
            float s = sx < sy ? sx : sy;
            m.a = m.d = s;
            m.e = ((float)bitmap->width - view_w * s) / 2 - view_x * s;
            m.f = ((float)bitmap->height - view_h * s) / 2 - view_y * s;
        }
        struct SvgPaint paint = {0, 1, 0, css_color("black", 0), css_color("black", 0), 1.0f, style ? style->foreground : 0};
        struct BrowserStyle base;
        if (style) base = *style; else { for (usize i = 0; i < sizeof(base); i++) ((u8*)&base)[i] = 0; }
        /* The root's own fill/stroke/transform: style already includes its CSS. */
        svg_paint(&r, root, &base, &base, &paint);
        if (!use_css) {
            const char* transform = browser_dom_attr(root, "transform");
            if (transform) svg_transform(&m, transform);
        }
        svg_children(&r, root, &m, &base, &paint, 0);
    }
    if (r.edges) api->mem_free(r.edges);
    if (r.px) api->mem_free(r.px);
    if (r.py) api->mem_free(r.py);
    if (r.sub_start) api->mem_free(r.sub_start);
    if (r.sub_closed) api->mem_free(r.sub_closed);
    if (r.cross_x) api->mem_free(r.cross_x);
    if (r.cross_dir) api->mem_free(r.cross_dir);
    if (r.coverage) api->mem_free(r.coverage);
    return r.drawn;
}
/* viewBox="x y w h" (commas or spaces). */
static int svg_view_box(const struct BrowserDomNode* node, float* x, float* y, float* w, float* h) {
    const char* p = browser_dom_attr(node, "viewbox");
    float v[4];
    if (!p || !svg_number(&p, &v[0]) || !svg_number(&p, &v[1]) || !svg_number(&p, &v[2]) || !svg_number(&p, &v[3]) ||
        v[2] <= 0 || v[3] <= 0) return 0;
    *x = v[0]; *y = v[1]; *w = v[2]; *h = v[3];
    return 1;
}
#endif
