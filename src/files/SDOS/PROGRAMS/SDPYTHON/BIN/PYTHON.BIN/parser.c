#include "internal.h"

typedef struct Parser { Runtime* r; Token* t; int depth, loops, functions; } Parser;
static Node* expression(Parser* p, int minimum);
/* Extends a module name node over ".name" parts written without spaces
   ("serial.tools.list_ports"), so the importer sees one dotted name. */
static void dotted_name(Parser* p, Node* name) {
    /* Operator tokens carry no text, so adjacency is checked by position. */
    while (name && !p->r->failed && p->t->kind == '.' && p->t->next && p->t->next->kind == T_NAME &&
           p->t->line == name->line && p->t->column == name->column + (int)name->length &&
           p->t->next->line == p->t->line && p->t->next->column == p->t->column + 1 &&
           p->t->next->text == name->text + name->length + 1) {
        name->length = (unsigned)(p->t->next->text + p->t->next->length - name->text);
        p->t = p->t->next->next;
    }
}
static Node* statement(Parser* p);

static void error(Parser* p, const char* message) {
    py_error(p->r, "SyntaxError", message, p->t->line, p->t->column);
}
static int accept(Parser* p, int kind) {
    if (!p->r->failed && p->t->kind == kind) { p->t = p->t->next; return 1; }
    return 0;
}
static int expect(Parser* p, int kind, const char* message) {
    if (accept(p, kind)) return 1;
    error(p, message); return 0;
}
static Node* node(Parser* p, int kind, Token* t) {
    Node* n = py_alloc(p->r, sizeof(Node));
    if (n) {
        n->kind = kind; n->line = t->line; n->column = t->column;
        n->text = t->text; n->length = t->length; n->number = t->number;
        n->real = t->real;
        n->filename = p->r->filename;
    }
    return n;
}
static int enter(Parser* p) {
    if (++p->depth > PY_DEPTH_MAX) { error(p, "syntax nesting limit exceeded"); return 0; }
    return 1;
}
static int precedence(int kind) {
    if (kind == T_OR) return 1;
    if (kind == T_AND) return 2;
    if (kind == T_EQ || kind == T_NE || kind == '<' || kind == '>' || kind == T_LE ||
        kind == T_GE || kind == T_IN || kind == T_NOT || kind == T_IS) return 3;
    if (kind == '+' || kind == '-') return 4;
    if (kind == '*' || kind == '/' || kind == T_FLOOR || kind == '%') return 5;
    if (kind == T_POWER) return 7;
    return 0;
}
static Node* sequence(Parser* p, int closing) {
    Node *first = 0, **tail = &first;
    while (!p->r->failed && p->t->kind != closing) {
        Node* n = expression(p, 1);
        if (!n) break;
        *tail = n; tail = &n->next;
        if (!accept(p, ',')) break;
    }
    expect(p, closing, "expected closing bracket or comma");
    return first;
}
static Node* arguments(Parser* p) {
    Node *first = 0, **tail = &first;
    int keyword = 0;
    while (!p->r->failed && p->t->kind != ')') {
        Node* a;
        if (p->t->kind == T_NAME && p->t->next->kind == '=') {
            a = node(p, N_KEYWORD, p->t); p->t = p->t->next->next;
            if (a) a->a = expression(p, 1);
            keyword = 1;
        } else {
            if (keyword) error(p, "positional argument follows keyword argument");
            a = expression(p, 1);
        }
        if (!a) break;
        *tail = a; tail = &a->next;
        if (!accept(p, ',')) break;
    }
    expect(p, ')', "expected ')' after arguments");
    return first;
}
static Node* primary(Parser* p) {
    Token* t = p->t;
    Node* n = 0;
    if (accept(p, T_NUMBER)) n = node(p, N_INT, t);
    else if (accept(p, T_FLOAT)) n = node(p, N_FLOAT, t);
    else if (accept(p, T_STRING)) n = node(p, N_STRING, t);
    else if (accept(p, T_BYTES)) n = node(p, N_BYTES, t);
    else if (accept(p, T_TRUE) || accept(p, T_FALSE)) {
        n = node(p, N_BOOL, t); if (n) n->number = t->kind == T_TRUE;
    } else if (accept(p, T_NONE)) n = node(p, N_NONE, t);
    else if (accept(p, T_NAME)) n = node(p, N_NAME, t);
    else if (accept(p, '[')) { n = node(p, N_LIST, t); if (n) n->a = sequence(p, ']'); }
    else if (accept(p, '{')) {
        n = node(p, N_DICT, t);
        Node** tail = n ? &n->a : 0;
        while (!p->r->failed && p->t->kind != '}') {
            Node* pair = node(p, N_DICT, p->t); if (!pair) break;
            pair->a = expression(p, 1); expect(p, ':', "expected ':' in dictionary");
            pair->b = expression(p, 1); *tail = pair; tail = &pair->next;
            if (!accept(p, ',')) break;
        }
        expect(p, '}', "expected '}'");
    } else if (accept(p, '(')) {
        if (accept(p, ')')) n = node(p, N_TUPLE, t);
        else {
            n = expression(p, 1);
            if (accept(p, ',')) {
                Node* tuple = node(p, N_TUPLE, t);
                if (tuple && n) {
                    tuple->a = n; Node** tail = &n->next;
                    while (!p->r->failed && p->t->kind != ')') {
                        Node* item = expression(p, 1); if (!item) break;
                        *tail = item; tail = &item->next;
                        if (!accept(p, ',')) break;
                    }
                }
                n = tuple;
            }
            expect(p, ')', "expected ')'");
        }
    } else if (accept(p, '+') || accept(p, '-') || accept(p, T_NOT)) {
        n = node(p, N_UNARY, t);
        if (n) { n->op = t->kind; n->a = expression(p, t->kind == T_NOT ? 3 : 6); }
    } else error(p, "expected expression (this interpreter supports a limited Python subset)");
    while (n && !p->r->failed) {
        Token* postfix = p->t;
        if (accept(p, '(')) {
            Node* call = node(p, N_CALL, postfix); if (!call) break;
            call->a = n; call->b = arguments(p); n = call;
        } else if (accept(p, '[')) {
            Node* index = node(p, N_INDEX, postfix); if (!index) break;
            index->a = n;
            Node* start = p->t->kind == ':' ? 0 : expression(p, 1);
            if (accept(p, ':')) {
                Node* slice = node(p, N_SLICE, postfix);
                if (slice) {
                    slice->a = start;
                    if (p->t->kind != ']' && p->t->kind != ':') slice->b = expression(p, 1);
                    if (accept(p, ':') && p->t->kind != ']') slice->c = expression(p, 1);
                }
                index->b = slice;
            } else index->b = start;
            expect(p, ']', "expected ']'"); n = index;
        } else if (accept(p, '.')) {
            Node* attr = node(p, N_ATTR, p->t); if (!attr) break;
            expect(p, T_NAME, "expected attribute name"); attr->a = n; n = attr;
        } else break;
    }
    return n;
}
static Node* expression(Parser* p, int minimum) {
    if (p->r->failed || !enter(p)) return 0;
    if (minimum > 3 && p->t->kind == T_NOT) {
        error(p, "'not' must begin a logical expression");
        p->depth--; return 0;
    }
    Node* left = primary(p);
    while (!p->r->failed && left) {
        Token* t = p->t;
        int prec = precedence(t->kind);
        if (prec < minimum || !prec) break;
        p->t = p->t->next;
        if (prec == 3) {
            Node* cmp = node(p, N_COMPARE, t); if (!cmp) break;
            cmp->a = left;
            Node** tail = &cmp->b;
            do {
                Node* link = node(p, N_COMPARE, t); if (!link) break;
                link->op = t->kind;
                if (t->kind == T_NOT) expect(p, T_IN, "expected 'in' after 'not'");
                if (t->kind == T_IS && accept(p, T_NOT)) link->op = -T_IS;
                link->a = expression(p, 4);
                *tail = link; tail = &link->next;
                t = p->t;
                if (precedence(t->kind) != 3) break;
                p->t = p->t->next;
            } while (!p->r->failed);
            left = cmp;
        } else {
            Node* binary = node(p, N_BINARY, t); if (!binary) break;
            binary->op = t->kind; binary->a = left;
            binary->b = expression(p, t->kind == T_POWER ? 6 : prec + 1); left = binary;
        }
    }
    p->depth--;
    return left;
}
static Node* suite(Parser* p) {
    if (!expect(p, ':', "expected ':'") || !expect(p, T_NEWLINE, "put the indented body on the next line") ||
        !expect(p, T_INDENT, "expected an indented body")) return 0;
    Node *first = 0, **tail = &first;
    while (!p->r->failed && p->t->kind != T_DEDENT && p->t->kind != T_EOF) {
        Node* s = statement(p); if (!s) break;
        *tail = s; tail = &s->next;
    }
    expect(p, T_DEDENT, "expected end of indented body");
    return first;
}
static Node* condition(Parser* p, Token* t) {
    if (!enter(p)) return 0;
    Node* n = node(p, N_IF, t);
    if (n) {
        n->a = expression(p, 1); n->b = suite(p);
        Token* next = p->t;
        if (accept(p, T_ELIF)) n->c = condition(p, next);
        else if (accept(p, T_ELSE)) n->c = suite(p);
    }
    p->depth--; return n;
}
static Node* statement(Parser* p) {
    if (p->r->failed || !enter(p)) return 0;
    Token* t = p->t;
    Node* n = 0;
    int compound = 1;
    if (accept(p, T_IF)) n = condition(p, t);
    else if (accept(p, T_WHILE)) {
        n = node(p, N_WHILE, t);
        if (n) { n->a = expression(p, 1); p->loops++; n->b = suite(p); p->loops--; }
    } else if (accept(p, T_FOR)) {
        n = node(p, N_FOR, p->t);
        if (n) {
            expect(p, T_NAME, "for requires a variable name"); expect(p, T_IN, "expected 'in'");
            n->a = expression(p, 1); p->loops++; n->b = suite(p); p->loops--;
        }
    } else if (accept(p, T_CLASS)) {
        n = node(p, N_CLASS, p->t);
        expect(p, T_NAME, "expected class name");
        if (n) {
            if (accept(p, '(')) {
                if (p->t->kind != ')') n->a = expression(p, 1);
                expect(p, ')', "only single inheritance is supported");
            }
            int loops = p->loops, functions = p->functions;
            p->loops = p->functions = 0;
            n->b = suite(p);
            p->loops = loops; p->functions = functions;
        }
    } else if (accept(p, T_DEF)) {
        n = node(p, N_DEF, p->t);
        if (n) {
            expect(p, T_NAME, "expected function name"); expect(p, '(', "expected '('");
            Node** tail = &n->a;
            unsigned count = 0;
            int default_seen = 0;
            while (!p->r->failed && p->t->kind != ')') {
                Token* param = p->t;
                expect(p, T_NAME, "expected parameter name");
                for (Node* a = n->a; a; a = a->next)
                    if (py_equal_text(a->text, a->length, param->text, param->length)) error(p, "duplicate parameter");
                if (++count > PY_ARGS_MAX) error(p, "too many parameters (maximum 16)");
                Node* a = node(p, N_NAME, param); if (!a) break;
                if (accept(p, '=')) { a->a = expression(p, 1); default_seen = 1; }
                else if (default_seen) error(p, "required parameter follows default parameter");
                *tail = a; tail = &a->next;
                if (!accept(p, ',')) break;
            }
            expect(p, ')', "expected ')'");
            int loops = p->loops; p->loops = 0; p->functions++;
            n->b = suite(p);
            p->loops = loops; p->functions--;
        }
    } else if (accept(p, T_TRY)) {
        n = node(p, N_TRY, t);
        if (n) {
            n->a = suite(p); Node** tail = &n->b; int bare = 0;
            while (accept(p, T_EXCEPT)) {
                if (bare) error(p, "bare except must be last");
                Node* handler = node(p, N_EXCEPT, p->t); if (!handler) break;
                handler->text = 0; handler->length = 0;
                if (p->t->kind != ':') handler->a = expression(p, 1); else bare = 1;
                if (accept(p, T_AS)) {
                    handler->text = p->t->text; handler->length = p->t->length;
                    expect(p, T_NAME, "expected exception target");
                }
                handler->b = suite(p); *tail = handler; tail = &handler->next;
            }
            if (accept(p, T_ELSE)) { if (!n->b) error(p, "try else requires except"); n->c = suite(p); }
            if (accept(p, T_FINALLY)) n->d = suite(p);
            if (!n->b && !n->d) error(p, "try requires except or finally");
        }
    } else {
        compound = 0;
        if (accept(p, T_IMPORT) || accept(p, T_FROM)) {
            int from = t->kind == T_FROM;
            n = node(p, from ? N_FROM : N_IMPORT, from ? p->t : t);
            if (from) { expect(p, T_NAME, "expected module name"); dotted_name(p, n); expect(p, T_IMPORT, "expected import"); }
            Node** tail = n ? &n->a : 0;
            while (!p->r->failed) {
                Node* name = node(p, N_NAME, p->t); if (!name) break;
                expect(p, T_NAME, "expected import name");
                if (!from) dotted_name(p, name);
                if (accept(p, T_AS)) { name->b = node(p, N_NAME, p->t); expect(p, T_NAME, "expected alias"); }
                *tail = name; tail = &name->next;
                if (!accept(p, ',')) break;
            }
        } else if (accept(p, T_RAISE)) {
            n = node(p, N_RAISE, t);
            if (n && p->t->kind != T_NEWLINE) n->a = expression(p, 1);
        } else if (accept(p, T_ASSERT)) {
            n = node(p, N_ASSERT, t);
            if (n) { n->a = expression(p, 1); if (accept(p, ',')) n->b = expression(p, 1); }
        } else if (accept(p, T_RETURN)) {
            n = node(p, N_RETURN, t);
            if (!p->functions) error(p, "return outside a function");
            if (n && p->t->kind != T_NEWLINE) n->a = expression(p, 1);
        } else if (accept(p, T_BREAK) || accept(p, T_CONTINUE)) {
            n = node(p, t->kind == T_BREAK ? N_BREAK : N_CONTINUE, t);
            if (!p->loops) error(p, "break/continue outside a loop");
        } else if (accept(p, T_PASS)) n = node(p, N_PASS, t);
        else {
            Node* value = expression(p, 1);
            Token* op = p->t;
            if (accept(p, '=') || accept(p, T_ADD_EQ) || accept(p, T_SUB_EQ) || accept(p, T_MUL_EQ) ||
                accept(p, T_FLOOR_EQ) || accept(p, T_MOD_EQ) || accept(p, T_DIV_EQ)) {
                n = node(p, N_ASSIGN, op);
                if (n) {
                    if (!value || (value->kind != N_NAME && value->kind != N_INDEX && value->kind != N_ATTR)) error(p, "invalid assignment target");
                    if (value && value->kind == N_INDEX && value->b && value->b->kind == N_SLICE) error(p, "slice assignment is not implemented");
                    n->op = op->kind; n->a = value; n->b = expression(p, 1);
                }
            } else { n = node(p, N_EXPR, t); if (n) n->a = value; }
        }
    }
    if (!compound) expect(p, T_NEWLINE, "unexpected syntax or unsupported Python feature");
    p->depth--; return n;
}

Node* py_parse(Runtime* r, Token* tokens) {
    Parser p = {0}; p.r = r; p.t = tokens;
    Node *first = 0, **tail = &first;
    while (!r->failed && p.t->kind != T_EOF) {
        Node* n = statement(&p); if (!n) break;
        *tail = n; tail = &n->next;
    }
    return first;
}
