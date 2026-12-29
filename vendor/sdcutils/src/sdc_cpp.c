/* SDC C preprocessor: C99/C11 preprocessing for SDC_C_COMPILER.

   Text in, text out. Supports object- and function-like macros (#, ##,
   __VA_ARGS__, GNU ", ## __VA_ARGS__"), #if/#ifdef/#ifndef/#elif/#else/
   #endif with full integer expressions, defined, __has_include,
   #include "..." and <...> with search folders, #pragma once, #undef,
   #error, #line, __FILE__/__LINE__/__COUNTER__. The output carries
   "# LINE "FILE"" markers so the compiler reports original positions.
   Freestanding headers (stdint.h, stddef.h, stdbool.h, stdarg.h, limits.h,
   stdalign.h, stdnoreturn.h, float.h, iso646.h) are built in. */
#include "sdc.h"

#define CPP_MAX_PARAMS 64
#define CPP_MAX_DEPTH 200

struct CppMacro {
    char* name; char* body;
    int function, variadic, nparams;
    char* params[CPP_MAX_PARAMS];
    struct CppMacro* next;
};
struct CppFile { char* name; int once; struct CppFile* next; };
struct Cpp {
    const struct SdcCppOptions* opt;
    struct SdcBuf* out; struct SdcBuf* errors; int error_count;
    struct CppMacro* table[512];
    struct CppFile* files;          /* every file read (for #pragma once) */
    const char* file; int line;     /* current position for __FILE__/__LINE__/errors */
    int depth, counter;
    const char* disabled[CPP_MAX_DEPTH]; int ndisabled;
};

/* ---- small helpers ----------------------------------------------------- */
static int c_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$'; }
static int c_digit(int c) { return c >= '0' && c <= '9'; }
static int c_ident(int c) { return c_alpha(c) || c_digit(c); }
static int c_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
static char* cpp_dup(const char* s, sdc_size n) {
    char* d = sdc_alloc(n + 1);
    if (!d) return 0;
    sdc_copy(d, s, n); d[n] = 0;
    return d;
}
static unsigned hash_name(const char* s, sdc_size n) { unsigned h = 2166136261u; for (sdc_size i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u; return h & 511; }
static void cpp_error(struct Cpp* p, const char* message, const char* detail, sdc_size n) {
    p->error_count++;
    sdc_buf_fmt(p->errors, "%s:%d: error: %s", p->file ? p->file : "<command line>", p->line, message);
    if (detail) { sdc_buf_str(p->errors, " '"); sdc_buf_put(p->errors, detail, n); sdc_buf_byte(p->errors, '\''); }
    sdc_buf_byte(p->errors, '\n');
}
static struct CppMacro* find(struct Cpp* p, const char* name, sdc_size n) {
    for (struct CppMacro* m = p->table[hash_name(name, n)]; m; m = m->next)
        if (sdc_strlen(m->name) == n && sdc_strneq(m->name, name, n)) return m;
    return 0;
}
static void undefine(struct Cpp* p, const char* name, sdc_size n) {
    struct CppMacro** link = &p->table[hash_name(name, n)];
    while (*link) {
        struct CppMacro* m = *link;
        if (sdc_strlen(m->name) == n && sdc_strneq(m->name, name, n)) {
            *link = m->next;
            for (int i = 0; i < m->nparams; i++) sdc_free(m->params[i]);
            sdc_free(m->name); sdc_free(m->body); sdc_free(m);
            return;
        }
        link = &m->next;
    }
}
/* Skips a string or character literal starting at s[i]; returns the index after it. */
static sdc_size skip_literal(const char* s, sdc_size i, sdc_size n) {
    char q = s[i++];
    while (i < n && s[i] != q && s[i] != '\n') { if (s[i] == '\\' && i + 1 < n) i++; i++; }
    return i < n && s[i] == q ? i + 1 : i;
}
/* Trims spaces at both ends of [*s, *s + *n). */
static void trim_span(const char** s, sdc_size* n) {
    while (*n && (c_space(**s) || **s == '\n')) { (*s)++; (*n)--; }
    while (*n && (c_space((*s)[*n - 1]) || (*s)[*n - 1] == '\n')) (*n)--;
}

/* ---- macro definition --------------------------------------------------- */
/* "NAME", "NAME(params) body" or "NAME body" (text of a #define line). */
static void define_text(struct Cpp* p, const char* s, sdc_size n) {
    sdc_size i = 0;
    while (i < n && c_space(s[i])) i++;
    sdc_size start = i;
    while (i < n && c_ident(s[i])) i++;
    if (i == start || !c_alpha(s[start])) { cpp_error(p, "#define needs a name", 0, 0); return; }
    struct CppMacro* m = sdc_zalloc(sizeof(*m));
    if (!m) return;
    m->name = cpp_dup(s + start, i - start);
    if (i < n && s[i] == '(') {
        m->function = 1; i++;
        for (;;) {
            while (i < n && c_space(s[i])) i++;
            if (i < n && s[i] == ')') { i++; break; }
            if (i + 2 < n && s[i] == '.' && s[i + 1] == '.' && s[i + 2] == '.') {
                m->variadic = 1; i += 3;
                if (m->nparams < CPP_MAX_PARAMS) m->params[m->nparams++] = cpp_dup("__VA_ARGS__", 11);
                while (i < n && c_space(s[i])) i++;
                if (i < n && s[i] == ')') i++; else cpp_error(p, "expected ')' after '...'", 0, 0);
                break;
            }
            sdc_size b = i;
            while (i < n && c_ident(s[i])) i++;
            if (i == b) { cpp_error(p, "bad macro parameter list", s + start, i - start); break; }
            if (m->nparams < CPP_MAX_PARAMS) m->params[m->nparams++] = cpp_dup(s + b, i - b);
            while (i < n && c_space(s[i])) i++;
            if (i + 2 < n && s[i] == '.' && s[i + 1] == '.' && s[i + 2] == '.') {   /* GNU named variadic: args... */
                m->variadic = 2; i += 3; while (i < n && c_space(s[i])) i++;
            }
            if (i < n && s[i] == ',') { i++; continue; }
            if (i < n && s[i] == ')') { i++; break; }
            cpp_error(p, "bad macro parameter list", s + start, i - start); break;
        }
    }
    const char* body = s + i; sdc_size bn = n - i;
    trim_span(&body, &bn);
    m->body = cpp_dup(body, bn);
    undefine(p, m->name, sdc_strlen(m->name));
    unsigned h = hash_name(m->name, sdc_strlen(m->name));
    m->next = p->table[h]; p->table[h] = m;
}

/* ---- expansion ---------------------------------------------------------- */
static void expand(struct Cpp* p, const char* s, sdc_size n, struct SdcBuf* out);
static int is_disabled(struct Cpp* p, const char* name) {
    for (int i = 0; i < p->ndisabled; i++) if (p->disabled[i] == name) return 1;
    return 0;
}
static int param_index(struct CppMacro* m, const char* s, sdc_size n) {
    for (int i = 0; i < m->nparams; i++) if (sdc_strlen(m->params[i]) == n && sdc_strneq(m->params[i], s, n)) return i;
    return -1;
}
static void stringify(struct SdcBuf* out, const char* s, sdc_size n) {
    trim_span(&s, &n);
    sdc_buf_byte(out, '"');
    int space = 0;
    for (sdc_size i = 0; i < n; i++) {
        char c = s[i];
        if (c_space(c) || c == '\n') { space = 1; continue; }
        if (space) { sdc_buf_byte(out, ' '); space = 0; }
        if (c == '"' || c == '\'') {
            sdc_size e = skip_literal(s, i, n);
            for (sdc_size k = i; k < e; k++) { if (s[k] == '"' || s[k] == '\\') sdc_buf_byte(out, '\\'); sdc_buf_byte(out, s[k]); }
            i = e - 1; continue;
        }
        sdc_buf_byte(out, c);
    }
    sdc_buf_byte(out, '"');
}
/* Substitutes arguments into a function-like macro body. */
static void substitute(struct Cpp* p, struct CppMacro* m, const char** args, sdc_size* lens, int nargs, struct SdcBuf* out) {
    const char* b = m->body; sdc_size n = sdc_strlen(b);
    struct SdcBuf expanded[CPP_MAX_PARAMS]; int done[CPP_MAX_PARAMS];
    sdc_fill(expanded, 0, sizeof(expanded)); sdc_fill(done, 0, sizeof(done));
    sdc_size i = 0;
    while (i < n) {
        char c = b[i];
        if (c == '"' || c == '\'') { sdc_size e = skip_literal(b, i, n); sdc_buf_put(out, b + i, e - i); i = e; continue; }
        if (c == '#' && i + 1 < n && b[i + 1] == '#') {
            /* paste: drop trailing spaces in out and leading spaces here */
            while (out->len && c_space(out->data[out->len - 1])) out->len--;
            i += 2; while (i < n && c_space(b[i])) i++;
            /* GNU: ", ## __VA_ARGS__" with empty args removes the comma */
            if (i < n && c_alpha(b[i])) {
                sdc_size s0 = i; while (i < n && c_ident(b[i])) i++;
                int k = param_index(m, b + s0, i - s0);
                if (k >= 0) {
                    const char* a = k < nargs ? args[k] : ""; sdc_size an = k < nargs ? lens[k] : 0;
                    trim_span(&a, &an);
                    if (an == 0 && m->variadic && k == m->nparams - 1 && out->len && out->data[out->len - 1] == ',') out->len--;
                    else sdc_buf_put(out, a, an);
                } else sdc_buf_put(out, b + s0, i - s0);
            }
            continue;
        }
        if (c == '#' && m->function) {
            sdc_size j = i + 1; while (j < n && c_space(b[j])) j++;
            sdc_size s0 = j; while (j < n && c_ident(b[j])) j++;
            int k = j > s0 ? param_index(m, b + s0, j - s0) : -1;
            if (k >= 0) { stringify(out, k < nargs ? args[k] : "", k < nargs ? lens[k] : 0); i = j; continue; }
            sdc_buf_byte(out, c); i++; continue;
        }
        if (c_alpha(c)) {
            sdc_size s0 = i; while (i < n && c_ident(b[i])) i++;
            int k = param_index(m, b + s0, i - s0);
            if (k < 0) { sdc_buf_put(out, b + s0, i - s0); continue; }
            /* a parameter next to ## is used unexpanded */
            sdc_size j = i; while (j < n && c_space(b[j])) j++;
            if (j + 1 < n && b[j] == '#' && b[j + 1] == '#') {
                const char* a = k < nargs ? args[k] : ""; sdc_size an = k < nargs ? lens[k] : 0;
                trim_span(&a, &an); sdc_buf_put(out, a, an); continue;
            }
            if (!done[k]) { done[k] = 1; if (k < nargs) expand(p, args[k], lens[k], &expanded[k]); }
            sdc_buf_byte(out, ' ');
            sdc_buf_put(out, expanded[k].data, expanded[k].len);
            sdc_buf_byte(out, ' ');
            continue;
        }
        sdc_buf_byte(out, c); i++;
    }
    for (int k = 0; k < CPP_MAX_PARAMS; k++) sdc_buf_free(&expanded[k]);
}

/* Expands text s[0..n) into out. Rescanning reads on from the remaining text
   (so a macro that expands to a function-like macro name can take its
   arguments from what follows), by working on one growing buffer. */
static void expand(struct Cpp* p, const char* s, sdc_size n, struct SdcBuf* out) {
    if (++p->depth > CPP_MAX_DEPTH) { cpp_error(p, "macro expansion too deep", 0, 0); p->depth--; return; }
    /* work: the text still to scan; pops: where each disabled name re-enables */
    struct SdcBuf work = {0}; sdc_buf_put(&work, s, n);
    sdc_size pos = 0;
    int base = p->ndisabled;
    sdc_size ends[CPP_MAX_DEPTH]; int nends = 0;
    while (pos < work.len) {
        while (nends && pos >= ends[nends - 1]) { nends--; p->ndisabled--; }
        const char* w = work.data;
        char c = w[pos];
        if (c == '"' || c == '\'') { sdc_size e = skip_literal(w, pos, work.len); sdc_buf_put(out, w + pos, e - pos); pos = e; continue; }
        if (c_digit(c) || (c == '.' && pos + 1 < work.len && c_digit(w[pos + 1]))) {   /* pp-number */
            sdc_size e = pos + 1;
            while (e < work.len && (c_ident(w[e]) || w[e] == '.' || ((w[e] == '+' || w[e] == '-') && (w[e - 1] == 'e' || w[e - 1] == 'E' || w[e - 1] == 'p' || w[e - 1] == 'P')))) e++;
            sdc_buf_put(out, w + pos, e - pos); pos = e; continue;
        }
        if (!c_alpha(c)) { sdc_buf_byte(out, c); pos++; continue; }
        sdc_size e = pos; while (e < work.len && c_ident(w[e])) e++;
        const char* name = w + pos; sdc_size nn = e - pos;
        if (nn == 8 && sdc_strneq(name, "__LINE__", 8)) { sdc_buf_num(out, p->line); pos = e; continue; }
        if (nn == 8 && sdc_strneq(name, "__FILE__", 8)) { sdc_buf_byte(out, '"'); sdc_buf_str(out, p->file ? p->file : ""); sdc_buf_byte(out, '"'); pos = e; continue; }
        if (nn == 11 && sdc_strneq(name, "__COUNTER__", 11)) { sdc_buf_num(out, p->counter++); pos = e; continue; }
        struct CppMacro* m = find(p, name, nn);
        if (!m || is_disabled(p, m->name)) { sdc_buf_put(out, name, nn); pos = e; continue; }
        if (!m->function) {
            /* replace in place: work = before + body + after, then rescan */
            struct SdcBuf next = {0};
            sdc_buf_put(&next, w, pos);
            sdc_buf_put(&next, m->body, sdc_strlen(m->body));
            sdc_size grow = sdc_strlen(m->body);
            sdc_buf_put(&next, w + e, work.len - e);
            for (int k = 0; k < nends; k++) ends[k] = ends[k] - nn + grow;
            sdc_buf_free(&work); work = next;
            if (nends < CPP_MAX_DEPTH && p->ndisabled < CPP_MAX_DEPTH) { ends[nends++] = pos + grow; p->disabled[p->ndisabled++] = m->name; }
            continue;
        }
        /* function-like: needs '(' next (newlines allowed) */
        sdc_size j = e; while (j < work.len && (c_space(w[j]) || w[j] == '\n')) j++;
        if (j >= work.len || w[j] != '(') { sdc_buf_put(out, name, nn); pos = e; continue; }
        const char* args[CPP_MAX_PARAMS + 1]; sdc_size lens[CPP_MAX_PARAMS + 1]; int nargs = 0;
        int depth = 0; sdc_size a = j + 1, k = j + 1;
        int closed = 0;
        while (k < work.len) {
            char ch = w[k];
            if (ch == '"' || ch == '\'') { k = skip_literal(w, k, work.len); continue; }
            if (ch == '(') depth++;
            else if (ch == ')') {
                if (!depth) { if (nargs <= CPP_MAX_PARAMS) { args[nargs] = w + a; lens[nargs] = k - a; nargs++; } closed = 1; break; }
                depth--;
            } else if (ch == ',' && !depth && !(m->variadic && nargs >= m->nparams - 1)) {
                if (nargs <= CPP_MAX_PARAMS) { args[nargs] = w + a; lens[nargs] = k - a; nargs++; }
                a = k + 1;
            }
            k++;
        }
        if (!closed) { cpp_error(p, "unterminated macro call", name, nn); sdc_buf_put(out, name, nn); pos = e; continue; }
        if (nargs == 1 && m->nparams == 0) { const char* t = args[0]; sdc_size tn = lens[0]; trim_span(&t, &tn); if (!tn) nargs = 0; }
        if (nargs != m->nparams && !(m->variadic && nargs == m->nparams - 1) && !(m->nparams == 0 && nargs == 0)) {
            cpp_error(p, "wrong number of macro arguments", name, nn);
        }
        struct SdcBuf body = {0};
        substitute(p, m, args, lens, nargs, &body);
        struct SdcBuf next = {0};
        sdc_buf_put(&next, w, pos);
        sdc_buf_put(&next, body.data, body.len);
        sdc_size removed = k + 1 - pos;
        sdc_buf_put(&next, w + k + 1, work.len - (k + 1));
        for (int q = 0; q < nends; q++) {
            if (ends[q] >= k + 1) ends[q] = ends[q] - removed + body.len;
            else if (ends[q] > pos) ends[q] = pos + body.len;   /* call crossed a boundary */
        }
        sdc_size grow = body.len;
        sdc_buf_free(&body); sdc_buf_free(&work); work = next;
        if (nends < CPP_MAX_DEPTH && p->ndisabled < CPP_MAX_DEPTH) { ends[nends++] = pos + grow; p->disabled[p->ndisabled++] = m->name; }
    }
    p->ndisabled = base;
    sdc_buf_free(&work);
    p->depth--;
}

/* ---- #if expressions ----------------------------------------------------- */
struct Eval { struct Cpp* p; const char* s; int bad; };
static sdc_i64 ev_cond(struct Eval* e);
static void ev_skip(struct Eval* e) { while (c_space(*e->s) || *e->s == '\n') e->s++; }
static sdc_i64 ev_primary(struct Eval* e) {
    ev_skip(e);
    const char* s = e->s;
    if (*s == '(') { e->s++; sdc_i64 v = ev_cond(e); ev_skip(e); if (*e->s == ')') e->s++; else e->bad = 1; return v; }
    if (*s == '!') { e->s++; return !ev_primary(e); }
    if (*s == '~') { e->s++; return ~ev_primary(e); }
    if (*s == '-') { e->s++; return -ev_primary(e); }
    if (*s == '+') { e->s++; return ev_primary(e); }
    if (*s == '\'') {
        s++; sdc_i64 v;
        if (*s == '\\') { s++; v = *s == 'n' ? 10 : *s == 't' ? 9 : *s == '0' ? 0 : *s == 'r' ? 13 : (unsigned char)*s; s++; }
        else v = (unsigned char)*s++;
        if (*s == '\'') s++;
        e->s = s; return v;
    }
    if (c_digit(*s)) {
        sdc_u64 v = 0; int base = 10;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) { base = 2; s += 2; }
        else if (s[0] == '0') base = 8;
        for (;; s++) {
            int d = c_digit(*s) ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : 99;
            if (d >= base) break;
            v = v * (sdc_u64)base + (sdc_u64)d;
        }
        while (*s == 'u' || *s == 'U' || *s == 'l' || *s == 'L') s++;
        e->s = s; return (sdc_i64)v;
    }
    if (*s == 'L' && s[1] == '\'') { e->s = s + 1; return ev_primary(e); }
    if (c_alpha(*s)) { while (c_ident(*s)) s++; e->s = s; return 0; }   /* leftover identifiers are 0 */
    e->bad = 1; return 0;
}
static sdc_i64 ev_bin(struct Eval* e, int level) {
    static const char* const ops[][5] = {
        {"||", 0}, {"&&", 0}, {"|", 0}, {"^", 0}, {"&", 0}, {"==", "!=", 0}, {"<=", ">=", "<", ">", 0},
        {"<<", ">>", 0}, {"+", "-", 0}, {"*", "/", "%", 0}};
    if (level == 10) return ev_primary(e);
    sdc_i64 l = ev_bin(e, level + 1);
    for (;;) {
        ev_skip(e);
        const char* op = 0;
        for (int i = 0; ops[level][i]; i++) {
            sdc_size n = sdc_strlen(ops[level][i]);
            if (!sdc_strneq(e->s, ops[level][i], n)) continue;
            /* do not take "|" from "||", "&" from "&&", "<" from "<<" or "<=" */
            if (n == 1 && (e->s[1] == e->s[0] || ((e->s[0] == '<' || e->s[0] == '>') && e->s[1] == '='))) continue;
            op = ops[level][i]; break;
        }
        if (!op) return l;
        e->s += sdc_strlen(op);
        sdc_i64 r = ev_bin(e, level + 1);
        switch (level) {
        case 0: l = l || r; break; case 1: l = l && r; break; case 2: l |= r; break; case 3: l ^= r; break; case 4: l &= r; break;
        case 5: l = op[0] == '=' ? l == r : l != r; break;
        case 6: l = op[0] == '<' ? (op[1] ? l <= r : l < r) : (op[1] ? l >= r : l > r); break;
        case 7: l = op[0] == '<' ? l << (r & 63) : l >> (r & 63); break;
        case 8: l = op[0] == '+' ? l + r : l - r; break;
        default:
            if (op[0] == '*') l *= r;
            else if (!r) { e->bad = 1; l = 0; }
            else l = op[0] == '/' ? l / r : l % r;
        }
    }
}
static sdc_i64 ev_cond(struct Eval* e) {
    sdc_i64 c = ev_bin(e, 0);
    ev_skip(e);
    if (*e->s != '?') return c;
    e->s++;
    sdc_i64 a = ev_cond(e); ev_skip(e);
    if (*e->s == ':') e->s++; else e->bad = 1;
    sdc_i64 b = ev_cond(e);
    return c ? a : b;
}
static int find_include(struct Cpp* p, const char* name, sdc_size n, int angle, const char* from, char** path, char** text, sdc_size* size);
/* Replaces defined X / defined(X) / __has_include(...) before expansion. */
static int eval_if(struct Cpp* p, const char* s, sdc_size n) {
    struct SdcBuf pre = {0};
    sdc_size i = 0;
    while (i < n) {
        if (s[i] == '"' || s[i] == '\'') { sdc_size e = skip_literal(s, i, n); sdc_buf_put(&pre, s + i, e - i); i = e; continue; }
        if (!c_alpha(s[i])) { sdc_buf_byte(&pre, s[i++]); continue; }
        sdc_size b = i; while (i < n && c_ident(s[i])) i++;
        sdc_size wn = i - b;
        if ((wn == 7 && sdc_strneq(s + b, "defined", 7)) ||
            (wn == 13 && sdc_strneq(s + b, "__has_include", 13)) || (wn == 18 && sdc_strneq(s + b, "__has_include_next", 18))) {
            int is_defined = wn == 7;
            while (i < n && c_space(s[i])) i++;
            int paren = i < n && s[i] == '(';
            if (paren) { i++; while (i < n && c_space(s[i])) i++; }
            int value = 0;
            if (is_defined) {
                sdc_size nb = i; while (i < n && c_ident(s[i])) i++;
                value = find(p, s + nb, i - nb) != 0 || (i - nb == 8 && (sdc_strneq(s + nb, "__LINE__", 8) || sdc_strneq(s + nb, "__FILE__", 8)));
            } else if (i < n && (s[i] == '"' || s[i] == '<')) {
                char close = s[i] == '"' ? '"' : '>'; int angle = s[i] == '<';
                sdc_size nb = ++i; while (i < n && s[i] != close) i++;
                char* path = 0; char* text = 0; sdc_size size = 0;
                value = !find_include(p, s + nb, i - nb, angle, p->file, &path, &text, &size);
                if (path) sdc_free(path);
                if (text) sdc_free(text);
                if (i < n) i++;
            }
            if (paren) { while (i < n && c_space(s[i])) i++; if (i < n && s[i] == ')') i++; }
            sdc_buf_byte(&pre, value ? '1' : '0');
            continue;
        }
        if ((wn == 13 && sdc_strneq(s + b, "__has_builtin", 13)) || (wn == 15 && sdc_strneq(s + b, "__has_attribute", 15)) ||
            (wn == 15 && sdc_strneq(s + b, "__has_extension", 15)) || (wn == 13 && sdc_strneq(s + b, "__has_feature", 13)) ||
            (wn == 21 && sdc_strneq(s + b, "__has_c_attribute", 17))) {
            int depth = 0;
            while (i < n) { if (s[i] == '(') depth++; else if (s[i] == ')' && --depth == 0) { i++; break; } i++; }
            sdc_buf_byte(&pre, '0');
            continue;
        }
        sdc_buf_put(&pre, s + b, wn);
    }
    struct SdcBuf expanded = {0};
    expand(p, pre.data ? pre.data : "", pre.len, &expanded);
    struct Eval e; e.p = p; e.s = sdc_buf_cstr(&expanded); e.bad = 0;
    sdc_i64 v = ev_cond(&e);
    ev_skip(&e);
    if (e.bad || *e.s) cpp_error(p, "bad #if expression", s, n);
    sdc_buf_free(&pre); sdc_buf_free(&expanded);
    return v != 0;
}

/* ---- includes ------------------------------------------------------------ */
static const struct { const char* name; const char* text; } builtin_headers[] = {
    {"stddef.h", "#ifndef __SDC_STDDEF\n#define __SDC_STDDEF\ntypedef unsigned long size_t;\ntypedef long ptrdiff_t;\n"
                 "typedef int wchar_t;\ntypedef long max_align_t;\n#define NULL ((void*)0)\n#define offsetof(t, m) __builtin_offsetof(t, m)\n#endif\n"},
    {"stdint.h", "#ifndef __SDC_STDINT\n#define __SDC_STDINT\n"
                 "typedef signed char int8_t; typedef unsigned char uint8_t; typedef short int16_t; typedef unsigned short uint16_t;\n"
                 "typedef int int32_t; typedef unsigned int uint32_t; typedef long int64_t; typedef unsigned long uint64_t;\n"
                 "typedef long intptr_t; typedef unsigned long uintptr_t; typedef long intmax_t; typedef unsigned long uintmax_t;\n"
                 "typedef int8_t int_least8_t; typedef uint8_t uint_least8_t; typedef int16_t int_least16_t; typedef uint16_t uint_least16_t;\n"
                 "typedef int32_t int_least32_t; typedef uint32_t uint_least32_t; typedef int64_t int_least64_t; typedef uint64_t uint_least64_t;\n"
                 "typedef int8_t int_fast8_t; typedef uint8_t uint_fast8_t; typedef long int_fast16_t; typedef unsigned long uint_fast16_t;\n"
                 "typedef long int_fast32_t; typedef unsigned long uint_fast32_t; typedef int64_t int_fast64_t; typedef uint64_t uint_fast64_t;\n"
                 "#define INT8_MIN (-128)\n#define INT8_MAX 127\n#define UINT8_MAX 255\n#define INT16_MIN (-32768)\n#define INT16_MAX 32767\n"
                 "#define UINT16_MAX 65535\n#define INT32_MIN (-2147483647-1)\n#define INT32_MAX 2147483647\n#define UINT32_MAX 4294967295U\n"
                 "#define INT64_MIN (-9223372036854775807L-1)\n#define INT64_MAX 9223372036854775807L\n#define UINT64_MAX 18446744073709551615UL\n"
                 "#define INTPTR_MIN INT64_MIN\n#define INTPTR_MAX INT64_MAX\n#define UINTPTR_MAX UINT64_MAX\n#define SIZE_MAX UINT64_MAX\n"
                 "#define INTMAX_MIN INT64_MIN\n#define INTMAX_MAX INT64_MAX\n#define UINTMAX_MAX UINT64_MAX\n#define PTRDIFF_MIN INT64_MIN\n#define PTRDIFF_MAX INT64_MAX\n"
                 "#define INT8_C(v) v\n#define INT16_C(v) v\n#define INT32_C(v) v\n#define INT64_C(v) v##L\n"
                 "#define UINT8_C(v) v\n#define UINT16_C(v) v\n#define UINT32_C(v) v##U\n#define UINT64_C(v) v##UL\n#define INTMAX_C(v) v##L\n#define UINTMAX_C(v) v##UL\n#endif\n"},
    {"stdbool.h", "#ifndef __SDC_STDBOOL\n#define __SDC_STDBOOL\n#define bool _Bool\n#define true 1\n#define false 0\n#define __bool_true_false_are_defined 1\n#endif\n"},
    {"stdarg.h", "#ifndef __SDC_STDARG\n#define __SDC_STDARG\ntypedef __builtin_va_list va_list;\ntypedef __builtin_va_list __gnuc_va_list;\n"
                 "#define va_start(ap, last) __builtin_va_start(ap, last)\n#define va_arg(ap, type) __builtin_va_arg(ap, type)\n"
                 "#define va_end(ap) __builtin_va_end(ap)\n#define va_copy(d, s) __builtin_va_copy(d, s)\n#endif\n"},
    {"limits.h", "#ifndef __SDC_LIMITS\n#define __SDC_LIMITS\n#define CHAR_BIT 8\n#define SCHAR_MIN (-128)\n#define SCHAR_MAX 127\n#define UCHAR_MAX 255\n"
                 "#define CHAR_MIN (-128)\n#define CHAR_MAX 127\n#define SHRT_MIN (-32768)\n#define SHRT_MAX 32767\n#define USHRT_MAX 65535\n"
                 "#define INT_MIN (-2147483647-1)\n#define INT_MAX 2147483647\n#define UINT_MAX 4294967295U\n"
                 "#define LONG_MIN (-9223372036854775807L-1)\n#define LONG_MAX 9223372036854775807L\n#define ULONG_MAX 18446744073709551615UL\n"
                 "#define LLONG_MIN LONG_MIN\n#define LLONG_MAX LONG_MAX\n#define ULLONG_MAX ULONG_MAX\n#endif\n"},
    {"stdalign.h", "#define alignas _Alignas\n#define alignof _Alignof\n"},
    {"stdnoreturn.h", "#define noreturn _Noreturn\n"},
    {"iso646.h", "#define and &&\n#define or ||\n#define not !\n#define xor ^\n#define bitand &\n#define bitor |\n#define compl ~\n"},
    {"string.h", "#ifndef __SDC_STRING\n#define __SDC_STRING\n#include <stddef.h>\n"
                 "void* memcpy(void* d, const void* s, size_t n); void* memmove(void* d, const void* s, size_t n);\n"
                 "void* memset(void* d, int c, size_t n); int memcmp(const void* a, const void* b, size_t n);\n"
                 "void* memchr(const void* s, int c, size_t n); size_t strlen(const char* s); size_t strnlen(const char* s, size_t n);\n"
                 "int strcmp(const char* a, const char* b); int strncmp(const char* a, const char* b, size_t n);\n"
                 "int strcasecmp(const char* a, const char* b); int strncasecmp(const char* a, const char* b, size_t n);\n"
                 "char* strcpy(char* d, const char* s); char* strncpy(char* d, const char* s, size_t n);\n"
                 "char* strcat(char* d, const char* s); char* strncat(char* d, const char* s, size_t n);\n"
                 "char* strchr(const char* s, int c); char* strrchr(const char* s, int c); char* strstr(const char* h, const char* n);\n"
                 "char* strdup(const char* s); char* strndup(const char* s, size_t n); size_t strspn(const char* s, const char* a);\n"
                 "size_t strcspn(const char* s, const char* r); char* strpbrk(const char* s, const char* a); char* strtok(char* s, const char* d);\n"
                 "char* strerror(int e);\n#endif\n"},
    {"strings.h", "#include <string.h>\n"},
    {"stdlib.h", "#ifndef __SDC_STDLIB\n#define __SDC_STDLIB\n#include <stddef.h>\n"
                 "void* malloc(size_t n); void* calloc(size_t n, size_t m); void* realloc(void* p, size_t n); void free(void* p);\n"
                 "int abs(int v); long labs(long v); long long llabs(long long v); int atoi(const char* s); long atol(const char* s);\n"
                 "long strtol(const char* s, char** e, int b); unsigned long strtoul(const char* s, char** e, int b);\n"
                 "long long strtoll(const char* s, char** e, int b); unsigned long long strtoull(const char* s, char** e, int b);\n"
                 "void qsort(void* b, size_t n, size_t w, int (*cmp)(const void*, const void*));\n"
                 "void* bsearch(const void* k, const void* b, size_t n, size_t w, int (*cmp)(const void*, const void*));\n"
                 "void exit(int code); void abort(void); char* getenv(const char* name); int rand(void); void srand(unsigned s);\n"
                 "#define EXIT_SUCCESS 0\n#define EXIT_FAILURE 1\n#define RAND_MAX 2147483647\n#endif\n"},
    {"stdio.h", "#ifndef __SDC_STDIO\n#define __SDC_STDIO\n#include <stddef.h>\n#include <stdarg.h>\n"
                "typedef struct __sdc_file FILE; extern FILE* stdin; extern FILE* stdout; extern FILE* stderr;\n"
                "#define EOF (-1)\n#define SEEK_SET 0\n#define SEEK_CUR 1\n#define SEEK_END 2\n#define BUFSIZ 1024\n"
                "int printf(const char* f, ...); int sprintf(char* s, const char* f, ...); int snprintf(char* s, size_t n, const char* f, ...);\n"
                "int vprintf(const char* f, va_list a); int vsprintf(char* s, const char* f, va_list a);\n"
                "int vsnprintf(char* s, size_t n, const char* f, va_list a); int fprintf(FILE* f, const char* fmt, ...);\n"
                "int vfprintf(FILE* f, const char* fmt, va_list a); int puts(const char* s); int putchar(int c); int getchar(void);\n"
                "int fputs(const char* s, FILE* f); int fputc(int c, FILE* f); int fgetc(FILE* f); char* fgets(char* s, int n, FILE* f);\n"
                "FILE* fopen(const char* p, const char* m); int fclose(FILE* f); size_t fread(void* b, size_t s, size_t n, FILE* f);\n"
                "size_t fwrite(const void* b, size_t s, size_t n, FILE* f); int fseek(FILE* f, long o, int w); long ftell(FILE* f);\n"
                "int fflush(FILE* f); int sscanf(const char* s, const char* f, ...);\n#endif\n"},
    {"time.h", "#ifndef __SDC_TIME\n#define __SDC_TIME\n#include <stddef.h>\ntypedef long time_t; typedef long clock_t;\n"
               "struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };\n"
               "struct timespec { time_t tv_sec; long tv_nsec; };\n#define CLOCKS_PER_SEC 1000000L\n"
               "time_t time(time_t* t); clock_t clock(void); struct tm* gmtime(const time_t* t); struct tm* localtime(const time_t* t);\n"
               "time_t mktime(struct tm* t); size_t strftime(char* s, size_t n, const char* f, const struct tm* t);\n#endif\n"},
    {"assert.h","#undef assert\n#define assert(x) ((void)0)\n#define static_assert _Static_assert\n"},
    {"ctype.h", "#ifndef __SDC_CTYPE\n#define __SDC_CTYPE\nint isalnum(int c); int isalpha(int c); int isdigit(int c); int isxdigit(int c);\n"
                "int isspace(int c); int isupper(int c); int islower(int c); int isprint(int c); int ispunct(int c); int iscntrl(int c);\n"
                "int isgraph(int c); int tolower(int c); int toupper(int c);\n#endif\n"},
    {"errno.h", "#ifndef __SDC_ERRNO\n#define __SDC_ERRNO\nextern int errno;\n#define EPERM 1\n#define ENOENT 2\n#define EIO 5\n"
                "#define EBADF 9\n#define ENOMEM 12\n#define EACCES 13\n#define EEXIST 17\n#define EINVAL 22\n#define ENOSPC 28\n#define ERANGE 34\n"
                "#define ENOSYS 38\n#endif\n"},
    {"inttypes.h", "#ifndef __SDC_INTTYPES\n#define __SDC_INTTYPES\n#include <stdint.h>\n#define PRId8 \"d\"\n#define PRId16 \"d\"\n"
                   "#define PRId32 \"d\"\n#define PRId64 \"ld\"\n#define PRIu8 \"u\"\n#define PRIu16 \"u\"\n#define PRIu32 \"u\"\n#define PRIu64 \"lu\"\n"
                   "#define PRIx8 \"x\"\n#define PRIx16 \"x\"\n#define PRIx32 \"x\"\n#define PRIx64 \"lx\"\n#define PRIX32 \"X\"\n#define PRIX64 \"lX\"\n"
                   "#define PRIi32 \"i\"\n#define PRIi64 \"li\"\n#define PRIuPTR \"lu\"\n#define PRIxPTR \"lx\"\n#endif\n"},
    /* 32-bit targets (ILP32); "32/" is tried first for them */
    {"32/stddef.h", "#ifdef __need_wint_t\n#undef __need_wint_t\ntypedef unsigned int wint_t;\n#endif\n#ifndef __SDC_STDDEF\n#define __SDC_STDDEF\ntypedef __SIZE_TYPE__ size_t;\ntypedef __PTRDIFF_TYPE__ ptrdiff_t;\n"
                 "typedef __WCHAR_TYPE__ wchar_t;\ntypedef long long max_align_t;\n#define NULL ((void*)0)\n#define offsetof(t, m) __builtin_offsetof(t, m)\n#endif\n"},
    {"32/stdint.h", "#ifndef __SDC_STDINT\n#define __SDC_STDINT\n"
                 "typedef signed char int8_t; typedef unsigned char uint8_t; typedef short int16_t; typedef unsigned short uint16_t;\n"
                 "typedef int int32_t; typedef unsigned int uint32_t; typedef long long int64_t; typedef unsigned long long uint64_t;\n"
                 "typedef int intptr_t; typedef unsigned int uintptr_t; typedef long long intmax_t; typedef unsigned long long uintmax_t;\n"
                 "typedef int8_t int_least8_t; typedef uint8_t uint_least8_t; typedef int16_t int_least16_t; typedef uint16_t uint_least16_t;\n"
                 "typedef int32_t int_least32_t; typedef uint32_t uint_least32_t; typedef int64_t int_least64_t; typedef uint64_t uint_least64_t;\n"
                 "typedef int8_t int_fast8_t; typedef uint8_t uint_fast8_t; typedef int int_fast16_t; typedef unsigned uint_fast16_t;\n"
                 "typedef int int_fast32_t; typedef unsigned uint_fast32_t; typedef int64_t int_fast64_t; typedef uint64_t uint_fast64_t;\n"
                 "#define INT8_MIN (-128)\n#define INT8_MAX 127\n#define UINT8_MAX 255\n#define INT16_MIN (-32768)\n#define INT16_MAX 32767\n"
                 "#define UINT16_MAX 65535\n#define INT32_MIN (-2147483647-1)\n#define INT32_MAX 2147483647\n#define UINT32_MAX 4294967295U\n"
                 "#define INT64_MIN (-9223372036854775807LL-1)\n#define INT64_MAX 9223372036854775807LL\n#define UINT64_MAX 18446744073709551615ULL\n"
                 "#define INTPTR_MIN INT32_MIN\n#define INTPTR_MAX INT32_MAX\n#define UINTPTR_MAX UINT32_MAX\n#define SIZE_MAX UINT32_MAX\n"
                 "#define INTMAX_MIN INT64_MIN\n#define INTMAX_MAX INT64_MAX\n#define UINTMAX_MAX UINT64_MAX\n#define PTRDIFF_MIN INT32_MIN\n#define PTRDIFF_MAX INT32_MAX\n"
                 "#define INT8_C(v) v\n#define INT16_C(v) v\n#define INT32_C(v) v\n#define INT64_C(v) v##LL\n"
                 "#define UINT8_C(v) v\n#define UINT16_C(v) v\n#define UINT32_C(v) v##U\n#define UINT64_C(v) v##ULL\n#define INTMAX_C(v) v##LL\n#define UINTMAX_C(v) v##ULL\n#endif\n"},
    {"32/limits.h", "#ifndef __SDC_LIMITS\n#define __SDC_LIMITS\n#define CHAR_BIT 8\n#define SCHAR_MIN (-128)\n#define SCHAR_MAX 127\n#define UCHAR_MAX 255\n"
                 "#ifdef __CHAR_UNSIGNED__\n#define CHAR_MIN 0\n#define CHAR_MAX 255\n#else\n#define CHAR_MIN (-128)\n#define CHAR_MAX 127\n#endif\n"
                 "#define SHRT_MIN (-32768)\n#define SHRT_MAX 32767\n#define USHRT_MAX 65535\n"
                 "#define INT_MIN (-2147483647-1)\n#define INT_MAX 2147483647\n#define UINT_MAX 4294967295U\n"
                 "#define LONG_MIN (-2147483647L-1)\n#define LONG_MAX 2147483647L\n#define ULONG_MAX 4294967295UL\n"
                 "#define LLONG_MIN (-9223372036854775807LL-1)\n#define LLONG_MAX 9223372036854775807LL\n#define ULLONG_MAX 18446744073709551615ULL\n#endif\n"},
    {"32/inttypes.h", "#ifndef __SDC_INTTYPES\n#define __SDC_INTTYPES\n#include <stdint.h>\n#define PRId8 \"d\"\n#define PRId16 \"d\"\n"
                   "#define PRId32 \"d\"\n#define PRId64 \"lld\"\n#define PRIu8 \"u\"\n#define PRIu16 \"u\"\n#define PRIu32 \"u\"\n#define PRIu64 \"llu\"\n"
                   "#define PRIx8 \"x\"\n#define PRIx16 \"x\"\n#define PRIx32 \"x\"\n#define PRIx64 \"llx\"\n#define PRIX32 \"X\"\n#define PRIX64 \"llX\"\n"
                   "#define PRIi32 \"i\"\n#define PRIi64 \"lli\"\n#define PRIuPTR \"u\"\n#define PRIxPTR \"x\"\n#endif\n"},
    {"float.h", "#define FLT_MAX 3.402823466e+38F\n#define DBL_MAX 1.7976931348623158e+308\n#define FLT_EPSILON 1.192092896e-07F\n#define DBL_EPSILON 2.2204460492503131e-016\n"},
};
static char* join_path(const char* dir, sdc_size dn, const char* name, sdc_size n) {
    struct SdcBuf b = {0};
    sdc_buf_put(&b, dir, dn);
    if (dn && dir[dn - 1] != '/' && dir[dn - 1] != '\\') sdc_buf_byte(&b, '/');
    sdc_buf_put(&b, name, n);
    char* r = cpp_dup(sdc_buf_cstr(&b), b.len);
    sdc_buf_free(&b);
    return r;
}
static int try_file(const char* path, char** text, sdc_size* size) { return sdc_read_file(path, text, size); }
/* 0 if found: *path (allocated) and *text (allocated, or 0 for a built-in). */
static int find_include(struct Cpp* p, const char* name, sdc_size n, int angle, const char* from, char** path, char** text, sdc_size* size) {
    *path = 0; *text = 0; *size = 0;
    if (n && (name[0] == '/')) {
        *path = cpp_dup(name, n);
        if (!try_file(*path, text, size)) return 0;
        sdc_free(*path); *path = 0; return 1;
    }
    if (!angle && from) {
        sdc_size dn = sdc_strlen(from);
        while (dn && from[dn - 1] != '/' && from[dn - 1] != '\\') dn--;
        *path = join_path(from, dn, name, n);
        if (!try_file(*path, text, size)) return 0;
        sdc_free(*path); *path = 0;
    }
    for (int i = 0; i < p->opt->nincludes; i++) {
        const char* d = p->opt->includes[i];
        *path = join_path(d, sdc_strlen(d), name, n);
        if (!try_file(*path, text, size)) return 0;
        sdc_free(*path); *path = 0;
    }
    for (int narrow = p->opt->target != SDC_X86_64; narrow >= 0; narrow--)
    for (unsigned i = 0; i < sizeof(builtin_headers) / sizeof(builtin_headers[0]); i++) {
        const char* known = builtin_headers[i].name;
        if ((known[0] == '3') != narrow) continue;
        if (narrow) known += 3;
        if (sdc_strlen(known) == n && sdc_strneq(known, name, n)) {
            struct SdcBuf b = {0}; sdc_buf_str(&b, "<built-in>/"); sdc_buf_put(&b, name, n);
            *path = cpp_dup(sdc_buf_cstr(&b), b.len); sdc_buf_free(&b);
            *text = 0; *size = i;   /* index of the built-in */
            return 0;
        }
    }
    return 1;
}
static struct CppFile* file_record(struct Cpp* p, const char* path) {
    for (struct CppFile* f = p->files; f; f = f->next) if (sdc_streq(f->name, path)) return f;
    struct CppFile* f = sdc_zalloc(sizeof(*f));
    if (!f) return 0;
    f->name = cpp_dup(path, sdc_strlen(path));
    f->next = p->files; p->files = f;
    return f;
}

/* ---- the file loop -------------------------------------------------------- */
static void marker(struct Cpp* p, int line, const char* file) {
    struct SdcBuf* o = p->out;
    if (o->len && o->data[o->len - 1] != '\n') sdc_buf_byte(o, '\n');
    sdc_buf_fmt(o, "# %d \"%s\"\n", line, file);
}
/* Copies a logical line (joined continuations, comments to one space) into
   line; returns the position after it and counts physical lines. */
static sdc_size logical_line(const char* s, sdc_size i, sdc_size n, struct SdcBuf* line, int* lines, int* in_comment) {
    *lines = 0; line->len = 0;
    while (i < n) {
        char c = s[i];
        if (*in_comment) {
            if (c == '*' && i + 1 < n && s[i + 1] == '/') { *in_comment = 0; i += 2; sdc_buf_byte(line, ' '); continue; }
            if (c == '\n') { (*lines)++; i++; if (!line->len) continue; return i; }
            i++; continue;
        }
        if (c == '\\' && i + 1 < n && (s[i + 1] == '\n' || (s[i + 1] == '\r' && i + 2 < n && s[i + 2] == '\n'))) {
            i += s[i + 1] == '\r' ? 3 : 2; (*lines)++; continue;
        }
        if (c == '\n') { (*lines)++; return i + 1; }
        if (c == '/' && i + 1 < n && s[i + 1] == '/') { while (i < n && s[i] != '\n') i++; continue; }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') { *in_comment = 1; i += 2; continue; }
        if (c == '"' || c == '\'') {
            sdc_size e = i + 1;
            while (e < n && s[e] != c && s[e] != '\n') { if (s[e] == '\\' && e + 1 < n) e++; e++; }
            if (e < n && s[e] == c) e++;
            sdc_buf_put(line, s + i, e - i); i = e; continue;
        }
        if (c == '\r') { i++; continue; }
        sdc_buf_byte(line, c); i++;
    }
    return i;
}
struct Cond { int active, taken, else_seen; };
static void process(struct Cpp* p, const char* text, sdc_size n, const char* name, int depth);
static void include_file(struct Cpp* p, const char* spec, sdc_size sn, int line) {
    const char* s = spec; sdc_size n = sn; trim_span(&s, &n);
    struct SdcBuf expanded = {0};
    if (n && s[0] != '"' && s[0] != '<') { expand(p, s, n, &expanded); s = sdc_buf_cstr(&expanded); n = expanded.len; trim_span(&s, &n); }
    if (n < 2 || (s[0] != '"' && s[0] != '<')) { cpp_error(p, "#include expects \"FILE\" or <FILE>", spec, sn); sdc_buf_free(&expanded); return; }
    char close = s[0] == '"' ? '"' : '>';
    sdc_size e = 1; while (e < n && s[e] != close) e++;
    char* path = 0; char* data = 0; sdc_size size = 0;
    if (find_include(p, s + 1, e - 1, close == '>', p->file, &path, &data, &size)) {
        cpp_error(p, "include file not found", s + 1, e - 1); sdc_buf_free(&expanded); return;
    }
    sdc_buf_free(&expanded);
    struct CppFile* f = file_record(p, path);
    if (f && f->once) { sdc_free(path); if (data) sdc_free(data); return; }
    const char* saved = p->file;
    if (data) process(p, data, size, f ? f->name : path, 1);
    else process(p, builtin_headers[size].text, sdc_strlen(builtin_headers[size].text), f ? f->name : path, 1);
    p->file = saved; p->line = line;
    marker(p, line + 1, saved);
    sdc_free(path); if (data) sdc_free(data);
}
static void process(struct Cpp* p, const char* text, sdc_size n, const char* name, int depth) {
    if (depth > 64) { cpp_error(p, "#include nested too deeply", 0, 0); return; }
    struct Cond conds[64]; int nconds = 0;
    struct SdcBuf line = {0}, chunk = {0};
    int in_comment = 0, line_no = 1, chunk_line = 1;
    p->file = name; p->line = 1;
    marker(p, 1, name);
    sdc_size i = 0;
#define ACTIVE (nconds == 0 || conds[nconds - 1].active)
#define FLUSH() do { if (chunk.len) { p->line = chunk_line; expand(p, chunk.data, chunk.len, p->out); chunk.len = 0; } } while (0)
    while (i < n) {
        int lines = 0;
        int start_line = line_no;
        i = logical_line(text, i, n, &line, &lines, &in_comment);
        line_no += lines;
        const char* l = sdc_buf_cstr(&line); sdc_size ln = line.len;
        sdc_size k = 0; while (k < ln && c_space(l[k])) k++;
        if (k < ln && l[k] == '#') {
            FLUSH();
            p->file = name; p->line = start_line;
            k++; while (k < ln && c_space(l[k])) k++;
            sdc_size wb = k; while (k < ln && c_ident(l[k])) k++;
            const char* w = l + wb; sdc_size wn = k - wb;
            while (k < ln && c_space(l[k])) k++;
            const char* rest = l + k; sdc_size rn = ln - k;
#define IS(word) (wn == sizeof(word) - 1 && sdc_strneq(w, word, sizeof(word) - 1))
            int parent = nconds == 0 || conds[nconds - 1].active;
            if (IS("if") || IS("ifdef") || IS("ifndef")) {
                if (nconds >= 64) { cpp_error(p, "#if nested too deeply", 0, 0); break; }
                int v = 0;
                if (parent) {
                    if (IS("if")) v = eval_if(p, rest, rn);
                    else { sdc_size e = 0; while (e < rn && c_ident(rest[e])) e++; v = find(p, rest, e) != 0; if (IS("ifndef")) v = !v; }
                }
                conds[nconds].active = parent && v; conds[nconds].taken = v || !parent; conds[nconds].else_seen = 0; nconds++;
            } else if (IS("elif") || IS("elifdef") || IS("elifndef")) {
                if (!nconds) cpp_error(p, "#elif without #if", 0, 0);
                else {
                    struct Cond* c = &conds[nconds - 1];
                    int outer = nconds < 2 || conds[nconds - 2].active;
                    if (c->taken || !outer) c->active = 0;
                    else {
                        int v;
                        if (IS("elif")) v = eval_if(p, rest, rn);
                        else { sdc_size e = 0; while (e < rn && c_ident(rest[e])) e++; v = find(p, rest, e) != 0; if (IS("elifndef")) v = !v; }
                        c->active = v; c->taken = v;
                    }
                }
            } else if (IS("else")) {
                if (!nconds) cpp_error(p, "#else without #if", 0, 0);
                else { struct Cond* c = &conds[nconds - 1]; int outer = nconds < 2 || conds[nconds - 2].active; c->active = outer && !c->taken; c->taken = 1; c->else_seen = 1; }
            } else if (IS("endif")) {
                if (!nconds) cpp_error(p, "#endif without #if", 0, 0); else nconds--;
            } else if (!parent) {
                /* skipped */
            } else if (IS("define")) define_text(p, rest, rn);
            else if (IS("undef")) { sdc_size e = 0; while (e < rn && c_ident(rest[e])) e++; undefine(p, rest, e); }
            else if (IS("include") || IS("include_next") || IS("import")) {
                include_file(p, rest, rn, line_no - 1);   /* ends with a marker for line_no */
                p->file = name;
                chunk_line = line_no;
                continue;
            }
            else if (IS("pragma")) {
                if (rn >= 4 && sdc_strneq(rest, "once", 4)) { struct CppFile* f = file_record(p, name); if (f) f->once = 1; }
            }
            else if (IS("error")) cpp_error(p, "#error", rest, rn);
            else if (IS("warning") || IS("line") || IS("ident") || IS("sccs") || wn == 0) {}
            else if (c_digit(w[0])) {}
            else if (!p->opt->assembler) cpp_error(p, "unknown preprocessor directive", w, wn);
#undef IS
            /* keep output lines aligned with the source */
            for (int q = 0; q < (lines ? lines : 1); q++) sdc_buf_byte(p->out, '\n');
            chunk_line = line_no;
            continue;
        }
        if (!ACTIVE) {
            FLUSH();
            for (int q = 0; q < (lines ? lines : 1); q++) sdc_buf_byte(p->out, '\n');
            chunk_line = line_no;
            continue;
        }
        if (!chunk.len) chunk_line = start_line;
        sdc_buf_put(&chunk, l, ln);
        for (int q = 0; q < (lines ? lines : 1); q++) sdc_buf_byte(&chunk, '\n');
    }
    FLUSH();
    if (nconds) cpp_error(p, "missing #endif", 0, 0);
#undef ACTIVE
#undef FLUSH
    sdc_buf_free(&line); sdc_buf_free(&chunk);
}

int sdc_preprocess(const char* source, sdc_size size, const char* name, const struct SdcCppOptions* options,
                   struct SdcBuf* out, struct SdcBuf* errors) {
    struct Cpp* p = sdc_zalloc(sizeof(struct Cpp));
    if (!p) { sdc_buf_str(errors, "error: out of memory\n"); return 1; }
    struct SdcCppOptions none; sdc_fill(&none, 0, sizeof(none));
    p->opt = options ? options : &none; p->out = out; p->errors = errors;
    static const char* const predefined[] = {
        "__STDC__ 1", "__STDC_VERSION__ 201112L", "__STDC_HOSTED__ 0", "__SDC__ 1", "__x86_64__ 1", "__x86_64 1",
        "__amd64__ 1", "__LP64__ 1", "_LP64 1", "__CHAR_BIT__ 8", "__SIZEOF_POINTER__ 8", "__SIZEOF_LONG__ 8",
        "__SIZEOF_INT__ 4", "__SIZEOF_SHORT__ 2", "__SIZEOF_LONG_LONG__ 8", "__SIZEOF_SIZE_T__ 8",
        "__INT_MAX__ 2147483647", "__LONG_MAX__ 9223372036854775807L", "__ORDER_LITTLE_ENDIAN__ 1234",
        "__ORDER_BIG_ENDIAN__ 4321", "__BYTE_ORDER__ __ORDER_LITTLE_ENDIAN__", "__ELF__ 1",
        "__SIZE_TYPE__ unsigned long", "__PTRDIFF_TYPE__ long", "__WCHAR_TYPE__ int", "__INTPTR_TYPE__ long",
        "__UINTPTR_TYPE__ unsigned long", "__INT64_TYPE__ long", "__UINT64_TYPE__ unsigned long",
        "__INT32_TYPE__ int", "__UINT32_TYPE__ unsigned int", "__UINT8_TYPE__ unsigned char", "__UINT16_TYPE__ unsigned short",
        0};
    static const char* const common32[] = {
        "__STDC__ 1", "__STDC_VERSION__ 201112L", "__STDC_HOSTED__ 0", "__SDC__ 1", "__ILP32__ 1", "_ILP32 1", "__CHAR_BIT__ 8",
        "__SIZEOF_POINTER__ 4", "__SIZEOF_LONG__ 4", "__SIZEOF_INT__ 4", "__SIZEOF_SHORT__ 2", "__SIZEOF_LONG_LONG__ 8", "__SIZEOF_SIZE_T__ 4",
        "__INT_MAX__ 2147483647", "__LONG_MAX__ 2147483647L", "__LONG_LONG_MAX__ 9223372036854775807LL", "__SIZE_MAX__ 4294967295U",
        "__ORDER_LITTLE_ENDIAN__ 1234", "__ORDER_BIG_ENDIAN__ 4321", "__BYTE_ORDER__ __ORDER_LITTLE_ENDIAN__", "__ELF__ 1",
        "__UINTPTR_MAX__ 4294967295U", "__INTPTR_MAX__ 2147483647", "__PTRDIFF_MAX__ 2147483647", 
        "__SIZE_TYPE__ unsigned int", "__PTRDIFF_TYPE__ int", "__INTPTR_TYPE__ int", "__UINTPTR_TYPE__ unsigned int",
        "__INT64_TYPE__ long long int", "__UINT64_TYPE__ long long unsigned int",
        "__INT32_TYPE__ int", "__UINT32_TYPE__ unsigned int", "__UINT8_TYPE__ unsigned char", "__UINT16_TYPE__ unsigned short", 0};
    static const char* const i686[] = {"__i386__ 1", "__i386 1", "__i686__ 1", "__i686 1", "__WCHAR_TYPE__ long int", 0};
    static const char* const arm32[] = {
        "__arm__ 1", "__arm 1", "__ARM_EABI__ 1", "__ARMEL__ 1", "__ARM_32BIT_STATE 1", "__ARM_ARCH_ISA_ARM 1", "__ARM_PCS 1", "__SOFTFP__ 1",
        "__APCS_32__ 1", "__CHAR_UNSIGNED__ 1", "__WCHAR_UNSIGNED__ 1", "__WCHAR_TYPE__ unsigned int", 0};
    static const char* const arm6[] = {"__ARM_ARCH 6", "__ARM_ARCH_6KZ__ 1", 0};
    static const char* const arm7[] = {"__ARM_ARCH 7", "__ARM_ARCH_7A__ 1", "__ARM_ARCH_PROFILE 'A'", 0};
    int target = p->opt->target;
    const char* const* lists[3] = {predefined, 0, 0};
    if (target != SDC_X86_64) { lists[0] = common32; lists[1] = target == SDC_I686 ? i686 : arm32; }
    if (target == SDC_ARM32) lists[2] = p->opt->arm_arch >= 7 ? arm7 : arm6;
    for (int k = 0; k < 3 && lists[k]; k++) for (int i = 0; lists[k][i]; i++) define_text(p, lists[k][i], sdc_strlen(lists[k][i]));
    for (int i = 0; i < p->opt->ndefines; i++) {
        /* -DNAME=VALUE -> "NAME VALUE"; -DNAME -> "NAME 1"; -UNAME starts with '!' */
        const char* d = p->opt->defines[i];
        if (d[0] == '!') { undefine(p, d + 1, sdc_strlen(d + 1)); continue; }
        struct SdcBuf t = {0};
        const char* eq = d; while (*eq && *eq != '=') eq++;
        sdc_buf_put(&t, d, (sdc_size)(eq - d));
        sdc_buf_byte(&t, ' ');
        if (*eq) sdc_buf_str(&t, eq + 1); else sdc_buf_byte(&t, '1');
        define_text(p, sdc_buf_cstr(&t), t.len);
        sdc_buf_free(&t);
    }
    for (int i = 0; i < p->opt->nforced; i++) {
        struct SdcBuf t = {0}; sdc_buf_str(&t, "#include \""); sdc_buf_str(&t, p->opt->forced[i]); sdc_buf_str(&t, "\"\n");
        process(p, t.data, t.len, "<command line>", 0);
        sdc_buf_free(&t);
    }
    struct CppFile* main_file = file_record(p, name);
    process(p, source, size, main_file ? main_file->name : name, 0);
    int count = p->error_count;
    for (int h = 0; h < 512; h++) while (p->table[h]) undefine(p, p->table[h]->name, sdc_strlen(p->table[h]->name));
    /* file names stay referenced by the output markers' consumers via copies */
    while (p->files) { struct CppFile* f = p->files; p->files = f->next; sdc_free(f->name); sdc_free(f); }
    sdc_free(p);
    return count;
}
