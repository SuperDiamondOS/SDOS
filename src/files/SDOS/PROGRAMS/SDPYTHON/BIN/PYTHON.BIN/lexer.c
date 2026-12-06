#include "internal.h"

typedef struct Lexer {
    Runtime* r;
    unsigned pos;
    int line, column, at_start, levels, brackets, last;
    int indents[PY_DEPTH_MAX], closing[PY_DEPTH_MAX];
    Token *head, *tail;
} Lexer;

static int peek(Lexer* l, unsigned offset) {
    return l->pos + offset < l->r->source_length ? (unsigned char)l->r->source[l->pos + offset] : -1;
}

static void advance(Lexer* l) { l->pos++; l->column++; }

static Token* emit(Lexer* l, int kind, int line, int column) {
    Token* t = py_alloc(l->r, sizeof(Token));
    if (!t) return 0;
    t->kind = kind; t->line = line; t->column = column;
    if (l->tail) l->tail->next = t; else l->head = t;
    l->tail = t; l->last = kind;
    return t;
}

static void error(Lexer* l, const char* s) {
    py_error(l->r, "SyntaxError", s, l->line, l->column);
}

static int alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int digit(int c) { return c >= '0' && c <= '9'; }

static int keyword(const char* text, unsigned length) {
    static const struct { const char* name; int kind; } words[] = {
        {"if", T_IF}, {"elif", T_ELIF}, {"else", T_ELSE}, {"while", T_WHILE},
        {"for", T_FOR}, {"in", T_IN}, {"def", T_DEF}, {"return", T_RETURN},
        {"break", T_BREAK}, {"continue", T_CONTINUE}, {"pass", T_PASS},
        {"and", T_AND}, {"or", T_OR}, {"not", T_NOT}, {"is", T_IS},
        {"True", T_TRUE}, {"False", T_FALSE}, {"None", T_NONE},
        {"import", T_IMPORT}, {"from", T_FROM}, {"as", T_AS},
        {"async", T_UNSUPPORTED}, {"await", T_UNSUPPORTED}, {"assert", T_ASSERT},
        {"class", T_CLASS}, {"del", T_UNSUPPORTED}, {"except", T_EXCEPT},
        {"finally", T_FINALLY}, {"global", T_UNSUPPORTED}, {"lambda", T_UNSUPPORTED},
        {"nonlocal", T_UNSUPPORTED}, {"raise", T_RAISE}, {"try", T_TRY},
        {"with", T_UNSUPPORTED}, {"yield", T_UNSUPPORTED}
    };
    for (unsigned i = 0; i < sizeof(words)/sizeof(words[0]); i++)
        if (py_equal_text(text, length, words[i].name, py_length(words[i].name))) return words[i].kind;
    return T_NAME;
}

static int hex(int c) {
    if (digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void string(Lexer* l) {
    int quote = peek(l, 0), line = l->line, column = l->column;
    advance(l);
    unsigned start = l->pos, end = start;
    while (end < l->r->source_length) {
        int c = (unsigned char)l->r->source[end];
        if (c == quote || c == '\r' || c == '\n') break;
        if (c == '\\' && end + 1 < l->r->source_length) end++;
        end++;
    }
    char* buffer = py_alloc(l->r, end - start + 1);
    if (!buffer) return;
    unsigned length = 0;
    while (!l->r->failed && peek(l, 0) != quote) {
        int c = peek(l, 0);
        if (c < 0 || c == '\n' || c == '\r') { error(l, "unterminated string literal"); return; }
        if (!c) { error(l, "source code cannot contain NUL bytes"); return; }
        advance(l);
        if (c == '\\') {
            c = peek(l, 0);
            if (c < 0) { error(l, "unterminated escape"); return; }
            advance(l);
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'x') {
                int a = hex(peek(l, 0)), b = hex(peek(l, 1));
                if (a < 0 || b < 0) { error(l, "expected two hex digits after \\x"); return; }
                c = a * 16 + b; advance(l); advance(l);
            } else if (c != '\\' && c != '\'' && c != '"') {
                error(l, "unsupported string escape (use \\n, \\r, \\t, \\xHH or escaped quotes)"); return;
            }
        }
        if (length >= end - start) { error(l, "invalid string literal"); return; }
        buffer[length++] = (char)c;
    }
    advance(l);
    Token* t = emit(l, T_STRING, line, column);
    if (t) { t->text = buffer; t->length = length; }
}

Token* py_lex(Runtime* r) {
    Lexer l = {0};
    l.r = r; l.line = l.column = 1; l.at_start = 1;
    while (l.pos < r->source_length && !r->failed) {
        r->line = l.line; r->column = l.column;
        if (!py_tick(r)) break;
        if (l.at_start && !l.brackets) {
            int spaces = 0;
            while (peek(&l, 0) == ' ') { advance(&l); spaces++; }
            if (peek(&l, 0) == '\t') { error(&l, "indentation must use spaces, not tabs"); break; }
            int c = peek(&l, 0);
            if (c != '#' && c != '\r' && c != '\n' && c != -1) {
                if (spaces > l.indents[l.levels]) {
                    if (l.levels + 1 >= PY_DEPTH_MAX) { error(&l, "indentation nesting limit exceeded"); break; }
                    l.indents[++l.levels] = spaces;
                    emit(&l, T_INDENT, l.line, l.column);
                } else {
                    while (spaces < l.indents[l.levels]) { l.levels--; emit(&l, T_DEDENT, l.line, l.column); }
                    if (spaces != l.indents[l.levels]) { error(&l, "inconsistent indentation"); break; }
                }
            }
            l.at_start = 0;
        }
        int c = peek(&l, 0), line = l.line, column = l.column;
        if (c == -1) break;
        if (c == ' ' || c == '\t') { advance(&l); continue; }
        if (c == '#') { while (peek(&l, 0) >= 0 && peek(&l, 0) != '\n' && peek(&l, 0) != '\r') advance(&l); continue; }
        if (c == '\n' || c == '\r') {
            advance(&l);
            if (c == '\r' && peek(&l, 0) == '\n') advance(&l);
            if (!l.brackets && l.last && l.last != T_NEWLINE && l.last != T_DEDENT && l.last != T_INDENT)
                emit(&l, T_NEWLINE, line, column);
            l.line++; l.column = 1; l.at_start = 1; continue;
        }
        l.at_start = 0;
        if ((c == 'b' || c == 'B') && (peek(&l, 1) == '\'' || peek(&l, 1) == '"')) {
            advance(&l); string(&l);
            if (!r->failed && l.tail) l.tail->kind = T_BYTES;
            continue;
        }
        if (alpha(c)) {
            unsigned start = l.pos;
            while (alpha(peek(&l, 0)) || digit(peek(&l, 0))) advance(&l);
            const char* text = r->source + start;
            Token* t = emit(&l, keyword(text, l.pos - start), line, column);
            if (t) { t->text = text; t->length = l.pos - start; }
            continue;
        }
        if (digit(c) || (c == '.' && digit(peek(&l, 1)))) {
            unsigned start = l.pos;
            int floating = 0;
            while (digit(peek(&l, 0))) advance(&l);
            if (peek(&l, 0) == '.') {
                floating = 1; advance(&l);
                while (digit(peek(&l, 0))) advance(&l);
            }
            if (peek(&l, 0) == 'e' || peek(&l, 0) == 'E') {
                floating = 1; advance(&l);
                if (peek(&l, 0) == '+' || peek(&l, 0) == '-') advance(&l);
                if (!digit(peek(&l, 0))) { error(&l, "expected digits in float exponent"); break; }
                while (digit(peek(&l, 0))) advance(&l);
            }
            if (alpha(peek(&l, 0))) { error(&l, "invalid numeric literal"); break; }
            if (floating) {
                PyFloat value;
                int rc = pf_parse(r->source + start, l.pos - start, &value);
                if (rc != 1) { error(&l, rc < 0 ? "float literal exceeds 1100 significant digits" : "invalid float literal"); break; }
                Token* t = emit(&l, T_FLOAT, line, column); if (t) t->real = value;
            } else {
                long long number = 0;
                for (unsigned i = start; i < l.pos; i++) {
                    number = number * 10 + r->source[i] - '0';
                    if (number > 2147483648LL) { error(&l, "integer literal exceeds signed 32-bit range"); break; }
                }
                if (l.pos - start > 1 && c == '0' && number != 0) error(&l, "leading zeros are not supported");
                Token* t = emit(&l, T_NUMBER, line, column); if (t) t->number = number;
            }
            continue;
        }
        if (c == '\'' || c == '"') { string(&l); continue; }
        advance(&l);
        int kind = c, next = peek(&l, 0);
        if ((c == '=' || c == '!' || c == '<' || c == '>' || c == '+' || c == '-' || c == '*' || c == '%' || c == '/') && next == '=') {
            advance(&l);
            kind = c == '=' ? T_EQ : c == '!' ? T_NE : c == '<' ? T_LE : c == '>' ? T_GE :
                   c == '+' ? T_ADD_EQ : c == '-' ? T_SUB_EQ : c == '*' ? T_MUL_EQ : c == '/' ? T_DIV_EQ : T_MOD_EQ;
        } else if (c == '/' && next == '/') {
            advance(&l); kind = T_FLOOR;
            if (peek(&l, 0) == '=') { advance(&l); kind = T_FLOOR_EQ; }
        } else if (c == '*' && next == '*') { advance(&l); kind = T_POWER; }
        else if (c != '+' && c != '-' && c != '*' && c != '/' && c != '%' && c != '=' &&
                 c != '<' && c != '>' && c != '(' && c != ')' && c != '[' && c != ']' &&
                 c != ':' && c != ',' && c != '.' && c != '{' && c != '}') { error(&l, "unsupported character or operator"); break; }
        if (c == '(' || c == '[' || c == '{') {
            if (l.brackets == PY_DEPTH_MAX) { error(&l, "bracket nesting limit exceeded"); break; }
            l.closing[l.brackets++] = c == '(' ? ')' : c == '[' ? ']' : '}';
        } else if (c == ')' || c == ']' || c == '}') {
            if (!l.brackets || l.closing[--l.brackets] != c) { error(&l, "mismatched closing bracket"); break; }
        }
        emit(&l, kind, line, column);
    }
    if (l.brackets) error(&l, "unclosed bracket");
    if (!r->failed) {
        if (l.last && l.last != T_NEWLINE) emit(&l, T_NEWLINE, l.line, l.column);
        while (l.levels--) emit(&l, T_DEDENT, l.line, l.column);
        emit(&l, T_EOF, l.line, l.column);
    }
    return l.head;
}
