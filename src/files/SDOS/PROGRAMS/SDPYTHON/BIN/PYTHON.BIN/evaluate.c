#include "internal.h"
#include "native.h"
#include "tk_host.h"
#include "pg_raster.h"

enum { B_PRINT = 1, B_LEN, B_RANGE, B_STR, B_INT, B_BOOL, B_ABS, B_INPUT, B_APPEND, B_FLOAT,
    B_DICT, B_TUPLE, B_BYTES, B_LIST, B_GET, B_KEYS, B_VALUES, B_ITEMS, B_POP,
    B_ENCODE, B_DECODE, B_FIND,
    B_SYS_EXIT = 100, B_GETCWD, B_CHDIR, B_LISTDIR, B_MKDIR, B_RMDIR, B_REMOVE,
    B_RENAME, B_ISDIR, B_ISFILE, B_GETPID, B_TIME, B_SLEEP, B_UNAVAILABLE,
    B_CONNECT, B_SEND, B_RECV, B_CLOSE, B_RESOLVE,
    B_SER_LIST = 130, B_SER_OPEN, B_SER_WRITE, B_SER_READ, B_SER_BAUD, B_SER_CLOSE,
    B_ISINSTANCE = 150, B_ISSUBCLASS, B_GETATTR, B_SETATTR, B_HASATTR, B_SUPER, B_CALLABLE, B_REPR, B_TYPE };
enum { FLOW_NORMAL, FLOW_RETURN, FLOW_BREAK, FLOW_CONTINUE };
static Value eval(Runtime*, Env*, Node*);
static void execute(Runtime*, Env*, Node*);
static Value module_builtin(Runtime*, int, Value*, unsigned);
static void init_modules(Runtime*, Env*);
static Value import_module(Runtime*, const char*, unsigned);
static Value native_call(Runtime*, Value, Value*, unsigned);
static void execute_try(Runtime*, Env*, Node*);
static Value tk_call(Runtime*, Value, Value*, Node**, unsigned);
static Value tk_attr(Runtime*, Value, const char*, unsigned);
static void init_tk(Runtime*);
static void init_pygame(Runtime*);
static Value pg_call(Runtime*, Value, Value*, Node**, unsigned);
static Value pg_attr(Runtime*, Value, const char*, unsigned);
static void pg_setattr(Runtime*, Value, const char*, unsigned, Value);
static int pg_isinstance(Value, Value);
static Value pg_type(Value);
static Value invoke(Runtime*, Value, Value*, Node**, unsigned);
static Value class_attr(Runtime*, Value, const char*, unsigned, int);
static Value class_invoke(Runtime*, Value, Value*, Node**, unsigned);
static Value class_builtin(Runtime*, int, Value*, unsigned);
static Value special(Runtime*, Value, const char*, Value*, unsigned);
static void execute_class(Runtime*, Env*, Node*);
static void init_classes(Runtime*);
#define B_TK_FIRST 200
#define B_PG_FIRST 1000
static const Value none = {V_NONE, 0, 0, 0};

static Value integer(int n) { Value v = {V_INT, n, 0, 0}; return v; }
static Value boolean(int n) { Value v = {V_BOOL, n != 0, 0, 0}; return v; }
static Value floating(PyFloat f) { Value v = {V_FLOAT, 0, 0, f}; return v; }
static int integral(Value v) { return v.type == V_INT || v.type == V_BOOL; }
static int numeric(Value v) { return integral(v) || v.type == V_FLOAT; }
static int text_value(Value v) { return v.type == V_STRING || v.type == V_BYTES; }
static int sequence_value(Value v) { return v.type == V_LIST || v.type == V_TUPLE; }
static PyFloat real(Value v) { return v.type == V_FLOAT ? v.real : pf_int(v.number); }
static void fail(Runtime* r, const char* type, const char* text) {
    py_error(r, type, text, r->line, r->column);
}
static int enter(Runtime* r) {
    if (++r->depth > PY_DEPTH_MAX) { fail(r, "RecursionError", "execution nesting limit exceeded"); r->depth--; return 0; }
    return 1;
}
static Value object(Runtime* r, int type) {
    Value v = {type, 0, 0, 0}; v.object = py_alloc(r, sizeof(Object)); return v.object ? v : none;
}
static Value string(Runtime* r, const char* text, unsigned length) {
    Value v = object(r, V_STRING);
    if (!v.object) return none;
    v.object->text = py_alloc(r, length + 1);
    if (!v.object->text) return none;
    for (unsigned i = 0; i < length; i++) v.object->text[i] = text ? text[i] : 0;
    v.object->length = length;
    return v;
}
static int truth(Value v) {
    if (v.type == V_FLOAT) return !pf_zero(v.real);
    if (integral(v)) return v.number != 0;
    if (v.type == V_NONE || v.type == V_UNBOUND) return 0;
    if (sequence_value(v) || text_value(v) || v.type == V_DICT) return v.object->length != 0;
    if (v.type == V_RANGE) return v.object->step > 0 ? v.object->start < v.object->stop : v.object->start > v.object->stop;
    return 1;
}
static Binding* find(Env* e, const char* name, unsigned length) {
    for (Binding* b = e->bindings; b; b = b->next)
        if (py_equal_text(b->name, b->length, name, length)) return b;
    return 0;
}
static Binding* bind(Runtime* r, Env* e, const char* name, unsigned length) {
    Binding* b = find(e, name, length);
    if (!b) {
        b = py_alloc(r, sizeof(Binding)); if (!b) return 0;
        b->name = name; b->length = length; b->value.type = V_UNBOUND;
        b->next = e->bindings; e->bindings = b;
    }
    return b;
}
static Value lookup(Runtime* r, Env* e, Node* n) {
    for (; e; e = e->parent) {
        Binding* b = find(e, n->text, n->length);
        if (b) {
            if (b->value.type == V_UNBOUND) fail(r, "UnboundLocalError", "local variable read before assignment");
            return b->value;
        }
    }
    fail(r, "NameError", "name is not defined"); return none;
}
static void set(Runtime* r, Env* e, const char* name, unsigned length, Value v) {
    Binding* b = bind(r, e, name, length); if (b) b->value = v;
}

/* Reserve locals before a function starts, so a later assignment cannot silently
 * turn an earlier local read into a read from a global of the same name. */
static void locals(Runtime* r, Env* e, Node* n) {
    for (; n && !r->failed; n = n->next) {
        if (n->kind == N_ASSIGN && n->a->kind == N_NAME) bind(r, e, n->a->text, n->a->length);
        if (n->kind == N_DEF || n->kind == N_CLASS || n->kind == N_FOR) bind(r, e, n->text, n->length);
        if (n->kind == N_IF) { locals(r, e, n->b); locals(r, e, n->c); }
        if (n->kind == N_FOR || n->kind == N_WHILE) locals(r, e, n->b);
        if (n->kind == N_IMPORT || n->kind == N_FROM)
            for (Node* a = n->a; a; a = a->next) { Node* name = a->b ? a->b : a; bind(r, e, name->text, name->length); }
        if (n->kind == N_TRY) {
            locals(r, e, n->a); locals(r, e, n->c); locals(r, e, n->d);
            for (Node* h = n->b; h; h = h->next) {
                if (h->text) bind(r, e, h->text, h->length);
                locals(r, e, h->b);
            }
        }
    }
}
static int append(Runtime* r, Object* list, Value value) {
    if (list->length == list->capacity) {
        unsigned capacity = list->capacity ? list->capacity * 2 : 8;
        if (capacity > 65536U) { fail(r, "MemoryError", "list exceeds 65536 elements"); return 0; }
        Value* items = py_alloc(r, capacity * sizeof(Value)); if (!items) return 0;
        for (unsigned i = 0; i < list->length; i++) items[i] = list->items[i];
        list->items = items; list->capacity = capacity;
    }
    list->items[list->length++] = value; return 1;
}
static Value checked(Runtime* r, long long number) {
    if (number < PY_INT_MIN || number > PY_INT_MAX) {
        fail(r, "OverflowError", "integer result exceeds signed 32-bit range"); return none;
    }
    return integer((int)number);
}
static int range_length(Runtime* r, Object* o) {
    unsigned distance, step;
    if ((o->step > 0 && o->start >= o->stop) || (o->step < 0 && o->start <= o->stop)) return 0;
    if (o->step > 0) { distance = (unsigned)o->stop - (unsigned)o->start; step = (unsigned)o->step; }
    else { distance = (unsigned)o->start - (unsigned)o->stop; step = 0U - (unsigned)o->step; }
    unsigned count = distance / step + (distance % step != 0);
    if (count > (unsigned)PY_INT_MAX) { fail(r, "OverflowError", "range length exceeds signed 32-bit range"); return 0; }
    return (int)count;
}
static int same(Runtime* r, Value a, Value b, int depth) {
    if (depth > PY_DEPTH_MAX) { fail(r, "RecursionError", "recursive list comparison"); return 0; }
    if (integral(a) && integral(b)) return a.number == b.number;
    if (numeric(a) && numeric(b)) return pf_compare(real(a), real(b)) == 0;
    if (a.type != b.type) return 0;
    if (a.type == V_NONE) return 1;
    if (text_value(a)) return py_equal_text(a.object->text, a.object->length, b.object->text, b.object->length);
    if (a.type == V_EXCEPTION_TYPE) return a.number == b.number;
    if (a.type == V_BUILTIN) return a.number == b.number && a.object == b.object;
    if (a.object == b.object) return 1;
    if (sequence_value(a)) {
        if (a.object->length != b.object->length) return 0;
        for (unsigned i = 0; i < a.object->length; i++) {
            if (!py_tick(r) || !same(r, a.object->items[i], b.object->items[i], depth + 1)) return 0;
        }
        return 1;
    }
    if (a.type == V_DICT) {
        if (a.object->length != b.object->length) return 0;
        for (unsigned i = 0; i < a.object->length && !r->failed; i++) {
            unsigned j;
            for (j = 0; j < b.object->length; j++)
                if (same(r, a.object->keys[i], b.object->keys[j], depth + 1)) break;
            if (j == b.object->length || !same(r, a.object->items[i], b.object->items[j], depth + 1)) return 0;
        }
        return !r->failed;
    }
    if (a.type == V_RANGE) {
        int an = range_length(r, a.object), bn = range_length(r, b.object);
        return an == bn && (!an || (a.object->start == b.object->start && (an == 1 || a.object->step == b.object->step)));
    }
    return 0;
}
static int hashable(Runtime* r, Value key, int depth) {
    if (depth > PY_DEPTH_MAX) { fail(r, "RecursionError", "dictionary key nesting too deep"); return 0; }
    if (numeric(key) || text_value(key) || key.type == V_NONE) return 1;
    if (key.type == V_TUPLE) {
        for (unsigned i = 0; i < key.object->length; i++) if (!hashable(r, key.object->items[i], depth + 1)) return 0;
        return 1;
    }
    fail(r, "TypeError", "unhashable dictionary key"); return 0;
}
static int dict_index(Runtime* r, Object* dict, Value key) {
    if (!hashable(r, key, 0)) return -1;
    for (unsigned i = 0; i < dict->length && py_tick(r); i++)
        if (same(r, dict->keys[i], key, 0)) return (int)i;
    return -1;
}
static void dict_set(Runtime* r, Value dict, Value key, Value value) {
    int i = dict_index(r, dict.object, key); if (r->failed) return;
    Object* d = dict.object;
    if (i >= 0) { d->items[i] = value; return; }
    if (d->length == d->capacity) {
        unsigned capacity = d->capacity ? d->capacity * 2 : 8;
        if (capacity > 65536) { fail(r, "MemoryError", "dictionary exceeds 65536 entries"); return; }
        Value* keys = py_alloc(r, capacity * sizeof(Value));
        Value* items = py_alloc(r, capacity * sizeof(Value)); if (r->failed) return;
        for (unsigned j = 0; j < d->length; j++) { keys[j] = d->keys[j]; items[j] = d->items[j]; }
        d->keys = keys; d->items = items; d->capacity = capacity;
    }
    d->keys[d->length] = key; d->items[d->length++] = value;
}
static Value dict_get(Runtime* r, Value dict, Value key, int required) {
    int i = dict_index(r, dict.object, key);
    if (i < 0) { if (required) fail(r, "KeyError", "dictionary key not found"); return none; }
    return dict.object->items[i];
}
static void dict_remove(Runtime* r, Value dict, Value key) {
    int index = dict_index(r, dict.object, key); if (index < 0) return;
    for (unsigned i = (unsigned)index + 1; i < dict.object->length; i++) {
        dict.object->keys[i-1] = dict.object->keys[i]; dict.object->items[i-1] = dict.object->items[i];
    }
    dict.object->length--;
}
static int contains(Runtime* r, Value collection, Value item) {
    if (collection.type == V_DICT) return dict_index(r, collection.object, item) >= 0;
    if (sequence_value(collection)) {
        for (unsigned i = 0; i < collection.object->length; i++) {
            if (!py_tick(r)) return 0;
            if (same(r, collection.object->items[i], item, 0)) return 1;
        }
    } else if (collection.type == V_BYTES && integral(item)) {
        if (item.number < 0 || item.number > 255) { fail(r, "ValueError", "byte must be in range(0, 256)"); return 0; }
        for (unsigned i = 0; i < collection.object->length; i++) if ((unsigned char)collection.object->text[i] == item.number) return 1;
    } else if (text_value(collection) && item.type == collection.type) {
        unsigned total = collection.object->length, size = item.object->length;
        if (size > total) return 0;
        for (unsigned i = 0; i <= total - size; i++) {
            if (!py_tick(r)) return 0;
            if (py_equal_text(collection.object->text + i, size, item.object->text, size)) return 1;
        }
    } else if (collection.type == V_RANGE && numeric(item)) {
        if (item.type == V_FLOAT) {
            int n;
            if (!pf_to_int(item.real, &n) || pf_compare(item.real, pf_int(n)) != 0) return 0;
            item = integer(n);
        }
        Object* o = collection.object;
        if (o->step > 0 && item.number >= o->start && item.number < o->stop)
            return ((unsigned)item.number - (unsigned)o->start) % (unsigned)o->step == 0;
        if (o->step < 0 && item.number <= o->start && item.number > o->stop)
            return ((unsigned)o->start - (unsigned)item.number) % (0U - (unsigned)o->step) == 0;
    } else { fail(r, "TypeError", "unsupported operands for membership test"); }
    return 0;
}
static int compare(Runtime* r, int op, Value a, Value b) {
    if (op == T_EQ || op == T_NE) { int result = same(r, a, b, 0); return op == T_EQ ? result : !result; }
    if (op == T_IN || op == T_NOT) { int result = contains(r, b, a); return op == T_IN ? result : !result; }
    if (op == T_IS || op == -T_IS) {
        if (a.type != b.type) return op == -T_IS;
        if (a.type == V_BUILTIN || a.type == V_EXCEPTION_TYPE) {
            int identical = a.number == b.number && a.object == b.object;
            return op == T_IS ? identical : !identical;
        }
        if ((a.type != V_NONE && a.type != V_BOOL && !a.object) ||
            (b.type != V_NONE && b.type != V_BOOL && !b.object)) {
            fail(r, "TypeError", "is supports None, booleans, lists and functions only"); return 0;
        }
        int result = a.type == b.type && a.number == b.number && a.object == b.object;
        return op == T_IS ? result : !result;
    }
    int order = 0;
    if (integral(a) && integral(b)) order = a.number < b.number ? -1 : a.number > b.number;
    else if (numeric(a) && numeric(b)) {
        order = pf_compare(real(a), real(b));
        if (order == 2) return 0;
    }
    else if (text_value(a) && a.type == b.type) {
        unsigned i = 0;
        while (i < a.object->length && i < b.object->length && a.object->text[i] == b.object->text[i]) i++;
        if (i == a.object->length || i == b.object->length)
            order = a.object->length < b.object->length ? -1 : a.object->length > b.object->length;
        else order = (unsigned char)a.object->text[i] < (unsigned char)b.object->text[i] ? -1 : 1;
    } else { fail(r, "TypeError", "ordering requires two numbers or two strings"); return 0; }
    return op == '<' ? order < 0 : op == '>' ? order > 0 : op == T_LE ? order <= 0 : order >= 0;
}

static Value float_binary(Runtime* r, int op, Value a, Value b) {
    PyFloat x = real(a), y = real(b);
    if (op == '+') return floating(pf_add(x, y));
    if (op == '-') return floating(pf_add(x, y ^ PF_SIGN));
    if (op == '*') return floating(pf_mul(x, y));
    if (op == '/' || op == T_FLOOR || op == '%') {
        if (pf_zero(y)) { fail(r, "ZeroDivisionError", "float division or modulo by zero"); return none; }
        if (op == '/') return floating(pf_div(x, y));
        PyFloat q, rem; pf_divmod(x, y, &q, &rem);
        return floating(op == T_FLOOR ? q : rem);
    }
    if (op == T_POWER) {
        int exponent;
        if (!pf_to_int(y, &exponent) || pf_compare(y, pf_int(exponent)) != 0) {
            fail(r, "NotImplementedError", "float powers currently require an integral exponent in int32 range"); return none;
        }
        if (pf_zero(x) && exponent < 0) { fail(r, "ZeroDivisionError", "zero cannot be raised to a negative power"); return none; }
        PyFloat result = PF_ONE, base = exponent < 0 ? pf_div(PF_ONE, x) : x;
        unsigned power = exponent < 0 ? 0U - (unsigned)exponent : (unsigned)exponent;
        while (power) {
            if (power & 1) result = pf_mul(result, base);
            power >>= 1; if (power) base = pf_mul(base, base);
        }
        if ((result & ~PF_SIGN) == PF_INF && (x & ~PF_SIGN) < PF_INF) {
            fail(r, "OverflowError", "floating-point power overflow"); return none;
        }
        return floating(result);
    }
    fail(r, "TypeError", "unsupported float operator"); return none;
}
static Value binary(Runtime* r, int op, Value a, Value b) {
    if (a.type == V_INSTANCE && op == '+') return special(r, a, "__add__", &b, 1);
    if (r->failed) return none;
    if (numeric(a) && numeric(b) && (a.type == V_FLOAT || b.type == V_FLOAT || op == '/' || (op == T_POWER && b.number < 0)))
        return float_binary(r, op, a, b);
    if (op == '+' && text_value(a) && a.type == b.type) {
        if (a.object->length > PY_MEMORY_MAX - b.object->length) { fail(r, "MemoryError", "string is too large"); return none; }
        Value v = string(r, 0, a.object->length + b.object->length); if (r->failed) return none;
        for (unsigned i = 0; i < a.object->length; i++) v.object->text[i] = a.object->text[i];
        for (unsigned i = 0; i < b.object->length; i++) v.object->text[a.object->length + i] = b.object->text[i];
        v.type = a.type; return v;
    }
    if (op == '+' && sequence_value(a) && a.type == b.type) {
        Value v = object(r, a.type); if (r->failed) return none;
        for (unsigned i = 0; i < a.object->length && !r->failed; i++) append(r, v.object, a.object->items[i]);
        for (unsigned i = 0; i < b.object->length && !r->failed; i++) append(r, v.object, b.object->items[i]);
        return v;
    }
    if (op == '*' && integral(a) && (text_value(b) || sequence_value(b))) { Value tmp = a; a = b; b = tmp; }
    if (op == '*' && (text_value(a) || sequence_value(a)) && integral(b)) {
        unsigned count = b.number > 0 ? (unsigned)b.number : 0;
        unsigned length = a.object->length;
        unsigned limit = text_value(a) ? PY_MEMORY_MAX - 1U : 65536U;
        if (length && count > limit / length) { fail(r, "MemoryError", "repeated sequence is too large"); return none; }
        if (!length) count = 0;
        Value v = text_value(a) ? string(r, 0, length * count) : object(r, a.type);
        v.type = a.type;
        if (r->failed) return none;
        for (unsigned j = 0; j < count && py_tick(r); j++) {
            for (unsigned i = 0; i < length && !r->failed; i++) {
                if (text_value(a)) v.object->text[j * length + i] = a.object->text[i];
                else append(r, v.object, a.object->items[i]);
            }
        }
        return v;
    }
    if (!numeric(a) || !numeric(b)) { fail(r, "TypeError", "unsupported operand types"); return none; }
    if (op == '+') return checked(r, (long long)a.number + b.number);
    if (op == '-') return checked(r, (long long)a.number - b.number);
    if (op == '*') return checked(r, (long long)a.number * b.number);
    if (op == T_FLOOR || op == '%') {
        if (!b.number) { fail(r, "ZeroDivisionError", "integer division or modulo by zero"); return none; }
        if (a.number == PY_INT_MIN && b.number == -1) return op == '%' ? integer(0) : checked(r, 2147483648LL);
        int quotient = a.number / b.number, remainder = a.number % b.number;
        if (remainder && ((remainder < 0) != (b.number < 0))) { quotient--; remainder += b.number; }
        return integer(op == T_FLOOR ? quotient : remainder);
    }
    if (op == T_POWER) {
        Value result = integer(1), base = a;
        unsigned exponent = (unsigned)b.number;
        while (exponent && !r->failed) {
            if (exponent & 1U) result = checked(r, (long long)result.number * base.number);
            exponent >>= 1;
            if (exponent) base = checked(r, (long long)base.number * base.number);
        }
        return result;
    }
    fail(r, "NotImplementedError", "operator not implemented"); return none;
}

typedef struct Writer { Runtime* r; char* data; unsigned used, capacity; } Writer;
static void output(Writer* w, const char* s, unsigned n) {
    if (w->r->failed) return;
    if (!w->data && !w->capacity) { w->r->host->write(w->r->host->context, s, n); return; }
    if (n > PY_MEMORY_MAX - w->used - 1U) { fail(w->r, "MemoryError", "string representation too large"); return; }
    if (w->used + n + 1 > w->capacity) {
        unsigned capacity = w->capacity;
        while (capacity < w->used + n + 1) capacity *= 2;
        char* data = py_alloc(w->r, capacity); if (!data) return;
        for (unsigned i = 0; i < w->used; i++) data[i] = w->data[i];
        w->data = data; w->capacity = capacity;
    }
    for (unsigned i = 0; i < n; i++) w->data[w->used++] = s[i];
    w->data[w->used] = 0;
}
static void out_text(Writer* w, const char* s) { output(w, s, py_length(s)); }
static void out_number(Writer* w, int number) {
    char buffer[12]; unsigned at = sizeof(buffer);
    unsigned u = number < 0 ? 0U - (unsigned)number : (unsigned)number;
    do { buffer[--at] = (char)('0' + u % 10U); u /= 10U; } while (u);
    if (number < 0) buffer[--at] = '-';
    output(w, buffer + at, sizeof(buffer) - at);
}
static void display(Writer* w, Value v, int repr, Object** ancestors, unsigned depth) {
    if (!py_tick(w->r)) return;
    if (v.type == V_INSTANCE) {
        Value method = class_attr(w->r, v, repr ? "__repr__" : "__str__", repr ? 8 : 7, 0);
        if (method.type == V_UNBOUND && !repr) method = class_attr(w->r, v, "__repr__", 8, 0);
        if (method.type != V_UNBOUND) {
            Value text = invoke(w->r, method, 0, 0, 0);
            if (!w->r->failed && text.type != V_STRING) fail(w->r, "TypeError", "__str__/__repr__ must return str");
            if (!w->r->failed) output(w, text.object->text, text.object->length);
        } else { out_text(w, "<"); out_text(w, v.object->klass->text); out_text(w, " object>"); }
        return;
    }
    if (v.type == V_NONE) out_text(w, "None");
    else if (v.type == V_BOOL) out_text(w, v.number ? "True" : "False");
    else if (v.type == V_INT) out_number(w, v.number);
    else if (v.type == V_FLOAT) { char text[32]; unsigned n = pf_format(v.real, text); output(w, text, n); }
    else if (text_value(v) || v.type == V_EXCEPTION) {
        if (v.type == V_EXCEPTION) { out_text(w, v.object->text); return; }
        if (!repr && v.type == V_STRING) { output(w, v.object->text, v.object->length); return; }
        if (v.type == V_BYTES) out_text(w, "b");
        out_text(w, "'");
        const char* hex = "0123456789abcdef";
        for (unsigned i = 0; i < v.object->length; i++) {
            unsigned char c = (unsigned char)v.object->text[i];
            if (c == '\n') out_text(w, "\\n"); else if (c == '\r') out_text(w, "\\r");
            else if (c == '\t') out_text(w, "\\t");
            else if (c == '\\' || c == '\'') { out_text(w, "\\"); output(w, (const char*)&c, 1); }
            else if (c < 32 || c >= 127) { char escape[4] = {'\\', 'x', hex[c >> 4], hex[c & 15]}; output(w, escape, 4); }
            else output(w, (const char*)&c, 1);
        }
        out_text(w, "'");
    } else if (sequence_value(v) || v.type == V_DICT) {
        for (unsigned i = 0; i < depth; i++) if (ancestors[i] == v.object) { out_text(w, "[...]"); return; }
        if (depth == PY_DEPTH_MAX) { fail(w->r, "RecursionError", "list representation nesting limit exceeded"); return; }
        ancestors[depth] = v.object;
        out_text(w, v.type == V_DICT ? "{" : v.type == V_TUPLE ? "(" : "[");
        for (unsigned i = 0; i < v.object->length && !w->r->failed; i++) {
            if (i) out_text(w, ", ");
            if (v.type == V_DICT) { display(w, v.object->keys[i], 1, ancestors, depth + 1); out_text(w, ": "); }
            display(w, v.object->items[i], 1, ancestors, depth + 1);
        }
        if (v.type == V_TUPLE && v.object->length == 1) out_text(w, ",");
        out_text(w, v.type == V_DICT ? "}" : v.type == V_TUPLE ? ")" : "]");
    } else if (v.type == V_RANGE) {
        out_text(w, "range("); out_number(w, v.object->start); out_text(w, ", "); out_number(w, v.object->stop);
        if (v.object->step != 1) { out_text(w, ", "); out_number(w, v.object->step); }
        out_text(w, ")");
    } else if (v.type == V_CLASS) {out_text(w,"<class '");out_text(w,v.object->text);out_text(w,"'>");}
    else out_text(w, v.type == V_FUNCTION ? "<function>" : v.type == V_METHOD ? "<bound method>" : "<built-in function>");
}
static int argc_check(Runtime* r, unsigned count, unsigned min, unsigned max) {
    if (count < min || count > max) { fail(r, "TypeError", "wrong number of arguments"); return 0; }
    return 1;
}
static Value sequence_item(Runtime* r, Value seq, unsigned i) {
    if (sequence_value(seq)) return seq.object->items[i];
    if (seq.type == V_DICT) return seq.object->keys[i];
    if (seq.type == V_BYTES) return integer((unsigned char)seq.object->text[i]);
    if (seq.type == V_STRING) return string(r, seq.object->text + i, 1);
    return checked(r, (long long)seq.object->start + (long long)i * seq.object->step);
}
static int iterable_length(Runtime* r, Value a) {
    if (sequence_value(a) || text_value(a) || a.type == V_DICT) return (int)a.object->length;
    if (a.type == V_RANGE) return range_length(r, a.object);
    fail(r, "TypeError", "object is not iterable"); return 0;
}
static Value builtin(Runtime* r, Value f, Value* args, unsigned count) {
    if (f.number >= B_SYS_EXIT) return module_builtin(r, f.number, args, count);
    if (f.number == B_ENCODE || f.number == B_DECODE) {
        /* Optional encoding/errors arguments are accepted and ignored. */
        if (!argc_check(r, count, 0, 2)) return none;
        Value v = string(r, f.object->text, f.object->length);
        if (!r->failed && f.number == B_ENCODE) v.type = V_BYTES;
        return v;
    }
    if (f.number == B_DICT || f.number == B_TUPLE || f.number == B_LIST || f.number == B_BYTES) {
        if (!argc_check(r, count, 0, 1)) return none;
        int type = f.number == B_DICT ? V_DICT : f.number == B_TUPLE ? V_TUPLE : f.number == B_BYTES ? V_BYTES : V_LIST;
        Value a = count ? args[0] : none;
        if (type == V_BYTES && (!count || integral(a))) {
            int n = count ? a.number : 0;
            if (n < 0) { fail(r, "ValueError", "negative bytes count"); return none; }
            if ((unsigned)n > PY_MEMORY_MAX - 1) { fail(r, "MemoryError", "bytes too large"); return none; }
            Value v = string(r, 0, (unsigned)n); if (!r->failed) v.type = V_BYTES; return v;
        }
        if (type == V_BYTES && a.type == V_STRING) { fail(r, "TypeError", "string encoding is not implemented; use a bytes literal"); return none; }
        int length = count ? iterable_length(r, a) : 0; if (r->failed) return none;
        if (length > 65536) { fail(r, "MemoryError", "sequence exceeds 65536 elements"); return none; }
        Value v = type == V_BYTES ? string(r, 0, (unsigned)length) : object(r, type);
        if (r->failed) return none;
        v.type = type;
        for (int i = 0; i < length && py_tick(r); i++) {
            Value item = sequence_item(r, a, (unsigned)i);
            if (type == V_DICT) {
                if (a.type == V_DICT) dict_set(r, v, item, a.object->items[i]);
                else if (!sequence_value(item) || item.object->length != 2) fail(r, "ValueError", "dict requires key/value pairs");
                else dict_set(r, v, item.object->items[0], item.object->items[1]);
            } else if (type == V_BYTES) {
                if (!integral(item)) fail(r, "TypeError", "bytes requires integers");
                else if (item.number < 0 || item.number > 255) fail(r, "ValueError", "byte must be in range(0, 256)");
                else v.object->text[i] = (char)item.number;
            } else append(r, v.object, item);
        }
        return v;
    }
    if (f.number >= B_GET && f.number <= B_POP) {
        Value d = {V_DICT, 0, f.object, 0};
        if (f.number == B_GET || f.number == B_POP) {
            if (!argc_check(r, count, 1, 2)) return none;
            int i = dict_index(r, d.object, args[0]);
            if (i < 0) {
                if (count == 2) return args[1];
                if (f.number == B_POP) fail(r, "KeyError", "dictionary key not found");
                return none;
            }
            Value value = d.object->items[i];
            if (f.number == B_POP) dict_remove(r, d, args[0]);
            return value;
        }
        if (!argc_check(r, count, 0, 0)) return none;
        Value result = object(r, V_LIST); if (r->failed) return none;
        for (unsigned i = 0; i < d.object->length && py_tick(r); i++) {
            Value v = f.number == B_KEYS ? d.object->keys[i] : d.object->items[i];
            if (f.number == B_ITEMS) {
                v = object(r, V_TUPLE); if (r->failed) break;
                append(r, v.object, d.object->keys[i]); append(r, v.object, d.object->items[i]);
            }
            append(r, result.object, v);
        }
        return result;
    }
    if (f.number == B_PRINT) {
        Writer w = {r, 0, 0, 0}; Object* ancestors[PY_DEPTH_MAX];
        for (unsigned i = 0; i < count && !r->failed; i++) {
            if (i) out_text(&w, " ");
            display(&w, args[i], 0, ancestors, 0);
        }
        out_text(&w, "\n"); return none;
    }
    if (f.number == B_RANGE) {
        if (!argc_check(r, count, 1, 3)) return none;
        for (unsigned i = 0; i < count; i++) if (!integral(args[i])) { fail(r, "TypeError", "range arguments must be integers"); return none; }
        int start = count == 1 ? 0 : args[0].number, stop = count == 1 ? args[0].number : args[1].number;
        int step = count == 3 ? args[2].number : 1;
        if (!step) { fail(r, "ValueError", "range step cannot be zero"); return none; }
        Value v = object(r, V_RANGE);
        if (v.object) { v.object->start = start; v.object->stop = stop; v.object->step = step; }
        return v;
    }
    if (f.number == B_INPUT) {
        if (!argc_check(r, count, 0, 1)) return none;
        if (count) { Writer w = {r, 0, 0, 0}; Object* ancestors[PY_DEPTH_MAX]; display(&w, args[0], 0, ancestors, 0); }
        if (r->failed) return none;
        if (!r->host->read_line) { fail(r, "EOFError", "input is not available"); return none; }
        char line[512];
        int n = r->host->read_line(r->host->context, line, sizeof(line));
        if (n == -2) fail(r, "KeyboardInterrupt", "execution stopped");
        else if (n < 0) fail(r, "EOFError", "end of input");
        else if ((unsigned)n >= sizeof(line)) fail(r, "ValueError", "input line exceeds 511 bytes");
        return r->failed ? none : string(r, line, (unsigned)n);
    }
    if (!argc_check(r, count, f.number == B_STR || f.number == B_INT || f.number == B_BOOL || f.number == B_FLOAT ? 0 : 1, 1)) return none;
    Value a = count ? args[0] : none;
    if (f.number == B_BOOL) return boolean(truth(a));
    if (f.number == B_FLOAT) {
        if (!count) return floating(0);
        if (numeric(a)) return floating(real(a));
        if (a.type != V_STRING) { fail(r, "TypeError", "float requires a string or number"); return none; }
        PyFloat value; int rc = pf_parse(a.object->text, a.object->length, &value);
        if (rc != 1) { fail(r, "ValueError", rc < 0 ? "float coefficient exceeds 1100 significant digits" : "invalid float string"); return none; }
        return floating(value);
    }
    if (f.number == B_STR) {
        if (!count) return string(r, "", 0);
        if (a.type == V_STRING) return a;
        Writer w = {r, 0, 0, 64}; Object* ancestors[PY_DEPTH_MAX];
        w.data = py_alloc(r, w.capacity); if (!w.data) return none;
        display(&w, a, 0, ancestors, 0);
        Value v = object(r, V_STRING); if (v.object) { v.object->text = w.data; v.object->length = w.used; }
        return v;
    }
    if (f.number == B_INT) {
        if (!count) return integer(0);
        if (integral(a)) return integer(a.number);
        if (a.type == V_FLOAT) {
            int value;
            if (pf_nan(a.real)) { fail(r, "ValueError", "cannot convert NaN to int"); return none; }
            if (!pf_to_int(a.real, &value)) { fail(r, "OverflowError", "float does not fit a signed 32-bit integer"); return none; }
            return integer(value);
        }
        if (a.type != V_STRING) { fail(r, "TypeError", "int requires a decimal string or integer"); return none; }
        unsigned i = 0, length = a.object->length; const char* s = a.object->text;
        while (i < length && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
        int negative = i < length && s[i] == '-';
        if (i < length && (s[i] == '+' || s[i] == '-')) i++;
        unsigned start = i, number = 0, limit = negative ? 2147483648U : 2147483647U;
        while (i < length && s[i] >= '0' && s[i] <= '9') {
            unsigned digit = (unsigned)(s[i++] - '0');
            if (number > (limit - digit) / 10U) { fail(r, "OverflowError", "int exceeds signed 32-bit range"); return none; }
            number = number * 10U + digit;
        }
        if (i == start) { fail(r, "ValueError", "invalid decimal integer"); return none; }
        while (i < length && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
        if (i != length) { fail(r, "ValueError", "invalid decimal integer"); return none; }
        return checked(r, negative ? -(long long)number : (long long)number);
    }
    if (f.number == B_LEN) {
        if (a.type == V_INSTANCE) {
            Value length = special(r, a, "__len__", 0, 0);
            if (!r->failed && (!integral(length) || length.number < 0)) fail(r, "TypeError", "__len__ must return a nonnegative integer");
            return length;
        }
        if (sequence_value(a) || text_value(a) || a.type == V_DICT || a.type == V_PG_KEYS) return integer((int)a.object->length);
        if (a.type == V_RANGE) return integer(range_length(r, a.object));
        fail(r, "TypeError", "len requires a list, string or range"); return none;
    }
    if (f.number == B_ABS) {
        if (a.type == V_FLOAT) return floating(a.real & ~PF_SIGN);
        if (!integral(a)) { fail(r, "TypeError", "abs requires a number"); return none; }
        return checked(r, a.number < 0 ? -(long long)a.number : a.number);
    }
    if (f.number == B_APPEND) { append(r, f.object, a); return none; }
    if (f.number == B_FIND) {
        if (!text_value(a)) { fail(r, "TypeError", "find() argument must be str or bytes"); return none; }
        unsigned n = a.object->length, size = f.object->length;
        for (unsigned i = 0; n <= size && i <= size - n; i++)
            if (py_equal_text(f.object->text + i, n, a.object->text, n)) return integer((int)i);
        return integer(-1);
    }
    fail(r, "TypeError", "unknown built-in function"); return none;
}

static int index_of(Runtime* r, Value collection, Value index) {
    if (!sequence_value(collection) && !text_value(collection)) { fail(r, "TypeError", "object cannot be indexed"); return 0; }
    if (!integral(index)) { fail(r, "TypeError", "index must be an integer"); return 0; }
    long long i = index.number;
    if (i < 0) i += collection.object->length;
    if (i < 0 || i >= collection.object->length) { fail(r, "IndexError", "index out of range"); return 0; }
    return (int)i;
}
static Value invoke(Runtime* r, Value function, Value* args, Node** names, unsigned count) {
    if (r->failed) return none;
    if (function.type == V_BUILTIN && function.number >= B_PG_FIRST) return pg_call(r, function, args, names, count);
    if (function.type == V_CLASS || function.type == V_METHOD)
        return class_invoke(r, function, args, names, count);
    if (function.type == V_INSTANCE) {
        if (!enter(r)) return none;
        Value method = class_attr(r, function, "__call__", 8, 1);
        Value result = invoke(r, method, args, names, count);
        r->depth--; return result;
    }
    if (function.type == V_BUILTIN && function.number >= B_TK_FIRST)
        return tk_call(r, function, args, names, count);
    if (function.type != V_FUNCTION) {
        for (unsigned i = 0; i < count; i++) if (names[i]) { fail(r, "TypeError", "native functions do not accept keyword arguments yet"); return none; }
        if (function.type == V_BUILTIN && function.number >= B_ISINSTANCE)
            return class_builtin(r, function.number, args, count);
        if (function.type == V_BUILTIN) return builtin(r, function, args, count);
        if (function.type == V_NATIVE) return native_call(r, function, args, count);
        if (function.type == V_EXCEPTION_TYPE) {
            if (!argc_check(r, count, 0, 1)) return none;
            Value message = count ? builtin(r, (Value){V_BUILTIN, B_STR, 0, 0}, args, 1) : string(r, "", 0);
            if (r->failed) return none;
            message.type = V_EXCEPTION; message.number = function.number;
            message.object->start = !count || args[0].type == V_NONE ? 0 : integral(args[0]) ? args[0].number : 1;
            message.object->stop = count && args[0].type != V_NONE && !integral(args[0]);
            return message;
        }
    }
    if (function.type != V_FUNCTION) { fail(r, "TypeError", "object is not callable"); return none; }
    Node* definition = function.object->function;
    unsigned parameters = 0;
    for (Node* a = definition->a; a; a = a->next) parameters++;
    Value bound[PY_ARGS_MAX]; unsigned char assigned[PY_ARGS_MAX] = {0};
    unsigned positional = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned index = positional;
        if (names[i]) {
            Node* param = definition->a; index = 0;
            while (param && !py_equal_text(param->text, param->length, names[i]->text, names[i]->length)) { param = param->next; index++; }
        } else positional++;
        if (index >= parameters) { fail(r, "TypeError", "unexpected argument"); return none; }
        if (assigned[index]) { fail(r, "TypeError", "multiple values for argument"); return none; }
        bound[index] = args[i]; assigned[index] = 1;
    }
    Node* param = definition->a;
    for (unsigned i = 0; i < parameters; i++, param = param->next) if (!assigned[i]) {
        if (!param->a) { fail(r, "TypeError", "missing required argument"); return none; }
        bound[i] = function.object->defaults[i];
    }
    Env* local = py_alloc(r, sizeof(Env)); if (!local) return none;
    local->parent = function.object->closure;
    locals(r, local, definition->b);
    unsigned i = 0;
    for (Node* a = definition->a; a && !r->failed; a = a->next) set(r, local, a->text, a->length, bound[i++]);
    Object* previous_class = r->method_class; Value previous_self = r->method_self;
    r->method_class = function.object->owner;
    r->method_self = parameters ? bound[0] : none;
    execute(r, local, definition->b);
    r->method_class = previous_class; r->method_self = previous_self;
    Value result = r->flow == FLOW_RETURN ? r->returned : none;
    r->flow = FLOW_NORMAL; r->returned = none;
    return result;
}
static Value call(Runtime* r, Env* e, Node* n) {
    Value function = eval(r, e, n->a), args[PY_ARGS_MAX];
    Node* names[PY_ARGS_MAX];
    unsigned count = 0;
    for (Node* a = n->b; a && !r->failed; a = a->next) {
        if (count == PY_ARGS_MAX) { fail(r, "TypeError", "too many arguments (maximum 16)"); return none; }
        names[count] = a->kind == N_KEYWORD ? a : 0;
        args[count++] = eval(r, e, a->kind == N_KEYWORD ? a->a : a);
    }
    r->line = n->line; r->column = n->column;
    return invoke(r, function, args, names, count);
}
static Value eval_inner(Runtime* r, Env* e, Node* n) {
    if (n->kind == N_INT) return checked(r, n->number);
    if (n->kind == N_FLOAT) return floating(n->real);
    if (n->kind == N_BOOL) return boolean((int)n->number);
    if (n->kind == N_NONE) return none;
    if (n->kind == N_STRING || n->kind == N_BYTES) {
        Value v = object(r, n->kind == N_BYTES ? V_BYTES : V_STRING);
        if (v.object) { v.object->text = (char*)n->text; v.object->length = n->length; }
        return v;
    }
    if (n->kind == N_NAME) return lookup(r, e, n);
    if (n->kind == N_DICT) {
        Value v = object(r, V_DICT);
        for (Node* pair = n->a; pair && !r->failed; pair = pair->next) {
            Value key = eval(r, e, pair->a), value = eval(r, e, pair->b);
            if (!r->failed) dict_set(r, v, key, value);
        }
        return v;
    }
    if (n->kind == N_LIST || n->kind == N_TUPLE) {
        Value v = object(r, n->kind == N_TUPLE ? V_TUPLE : V_LIST);
        for (Node* item = n->a; item && !r->failed; item = item->next) {
            Value value = eval(r, e, item); if (!r->failed) append(r, v.object, value);
        }
        return v;
    }
    if (n->kind == N_UNARY) {
        if (n->op == '-' && n->a->kind == N_INT) return checked(r, -n->a->number);
        Value v = eval(r, e, n->a); if (r->failed) return none;
        if (n->op == T_NOT) return boolean(!truth(v));
        if (v.type == V_FLOAT) return floating(n->op == '-' ? v.real ^ PF_SIGN : v.real);
        if (!integral(v)) { fail(r, "TypeError", "unary +/- requires a number"); return none; }
        return checked(r, n->op == '-' ? -(long long)v.number : v.number);
    }
    if (n->kind == N_BINARY) {
        Value a = eval(r, e, n->a); if (r->failed) return none;
        if (n->op == T_AND && !truth(a)) return a;
        if (n->op == T_OR && truth(a)) return a;
        Value b = eval(r, e, n->b);
        r->line = n->line; r->column = n->column;
        if (n->op == T_AND || n->op == T_OR) return b;
        return binary(r, n->op, a, b);
    }
    if (n->kind == N_COMPARE) {
        Value left = eval(r, e, n->a);
        for (Node* link = n->b; link && !r->failed; link = link->next) {
            Value right = eval(r, e, link->a);
            if (r->failed || !compare(r, link->op, left, right)) return boolean(0);
            left = right;
        }
        return boolean(1);
    }
    if (n->kind == N_CALL) return call(r, e, n);
    if (n->kind == N_INDEX) {
        Value a = eval(r, e, n->a);
        if (r->failed) return none;
        if(a.type==V_PG_KEYS) {
            Value key=eval(r,e,n->b);
            if(!integral(key)){fail(r,"TypeError","pressed keys require an integer keycode");return none;}
            int scan=sd_key_scancode(key.number);
            if(!scan){fail(r,"IndexError","invalid pygame keycode");return none;}
            return boolean(((const unsigned char*)a.object->native)[scan]!=0);
        }
        if (n->b->kind == N_SLICE) {
            if (!sequence_value(a) && !text_value(a)) { fail(r, "TypeError", "object cannot be sliced"); return none; }
            Node* s = n->b; Value parts[3] = {none, none, none}; Node* nodes[3] = {s->a, s->b, s->c};
            for (int i = 0; i < 3; i++) {
                if (nodes[i]) parts[i] = eval(r, e, nodes[i]);
                if (parts[i].type != V_NONE && !integral(parts[i])) fail(r, "TypeError", "slice indices must be integers or None");
            }
            if (r->failed) return none;
            int step = parts[2].type == V_NONE ? 1 : parts[2].number;
            if (!step) { fail(r, "ValueError", "slice step cannot be zero"); return none; }
            long long len = a.object->length, start = step > 0 ? 0 : len - 1, stop = step > 0 ? len : -1;
            long long* limits[2] = {&start, &stop};
            for (int i = 0; i < 2; i++) if (parts[i].type != V_NONE) {
                long long v = parts[i].number; if (v < 0) v += len;
                long long low = step > 0 ? 0 : -1, high = step > 0 ? len : len - 1;
                if (v < low) v = low;
                if (v > high) v = high;
                *limits[i] = v;
            }
            unsigned count = 0;
            for (long long i = start; step > 0 ? i < stop : i > stop; i += step) count++;
            Value result = text_value(a) ? string(r, 0, count) : object(r, a.type);
            if (r->failed) return none;
            result.type = a.type; unsigned at = 0;
            for (long long i = start; (step > 0 ? i < stop : i > stop) && py_tick(r); i += step) {
                if (text_value(a)) result.object->text[at++] = a.object->text[(unsigned)i];
                else append(r, result.object, a.object->items[(unsigned)i]);
            }
            return result;
        }
        Value b = eval(r, e, n->b);
        if (r->failed) return none;
        if (a.type == V_INSTANCE) return special(r, a, "__getitem__", &b, 1);
        if (a.type == V_DICT) return dict_get(r, a, b, 1);
        int i = index_of(r, a, b); if (r->failed) return none;
        return sequence_item(r, a, (unsigned)i);
    }
    if (n->kind == N_ATTR) {
        Value a = eval(r, e, n->a);
        if (r->failed) return none;
        if (a.type == V_WIDGET) return tk_attr(r, a, n->text, n->length);
        if (a.type >= V_PG_RECT) return pg_attr(r, a, n->text, n->length);
        if (a.type == V_CLASS || a.type == V_INSTANCE || a.type == V_SUPER)
            return class_attr(r, a, n->text, n->length, 1);
        if (a.type == V_MODULE) {
            Binding* b = find(a.object->closure, n->text, n->length);
            if (b && b->value.type != V_UNBOUND) return b->value;
            fail(r, "AttributeError", "module attribute not found"); return none;
        }
        if (a.type == V_DICT) {
            static const char* names[] = {"get", "keys", "values", "items", "pop"};
            for (int i = 0; i < 5; i++) if (py_equal_text(n->text, n->length, names[i], py_length(names[i])))
                return (Value){V_BUILTIN, B_GET + i, a.object, 0};
        }
        if (a.type == V_LIST && py_equal_text(n->text, n->length, "append", 6)) {
            Value v = {V_BUILTIN, B_APPEND, a.object, 0}; return v;
        }
        /* str.encode / bytes.decode copy bytes unchanged (SDOS text is 8-bit). */
        if ((a.type == V_STRING && py_equal_text(n->text, n->length, "encode", 6)) ||
            (a.type == V_BYTES && py_equal_text(n->text, n->length, "decode", 6)))
            return (Value){V_BUILTIN, a.type == V_STRING ? B_ENCODE : B_DECODE, a.object, 0};
        if (text_value(a) && py_equal_text(n->text, n->length, "find", 4))
            return (Value){V_BUILTIN, B_FIND, a.object, 0};
        fail(r, "AttributeError", "object attribute not supported"); return none;
    }
    fail(r, "RuntimeError", "invalid expression"); return none;
}
static Value eval(Runtime* r, Env* e, Node* n) {
    if (!n || r->failed) return none;
    r->line = n->line; r->column = n->column;
    r->filename = n->filename;
    if (!py_tick(r) || !enter(r)) return none;
    Value v = eval_inner(r, e, n);
    r->depth--; return v;
}
static int augmented(int op) {
    return op == T_ADD_EQ ? '+' : op == T_SUB_EQ ? '-' : op == T_MUL_EQ ? '*' : op == T_FLOOR_EQ ? T_FLOOR : op == T_DIV_EQ ? '/' : '%';
}
static void assign(Runtime* r, Env* e, Node* n) {
    Value result = none, target = none, subscript = none;
    int index = 0;
    if (n->op == '=') result = eval(r, e, n->b);
    if (n->a->kind == N_ATTR) {
        target = eval(r, e, n->a->a);
        if (r->failed) return;
        if (target.type != V_MODULE && target.type != V_INSTANCE && target.type != V_CLASS && target.type != V_PG_RECT) { fail(r, "TypeError", "object has no writable attributes"); return; }
        if (target.type == V_INSTANCE && py_equal_text(n->a->text, n->a->length, "__class__", 9)) { fail(r, "NotImplementedError", "changing __class__ is not supported"); return; }
    } else if (n->a->kind == N_INDEX) {
        target = eval(r, e, n->a->a); subscript = eval(r, e, n->a->b);
        if (r->failed) return;
        if (target.type != V_LIST && target.type != V_DICT && target.type != V_INSTANCE) { fail(r, "TypeError", "object does not support indexed assignment"); return; }
        if (target.type == V_LIST) index = index_of(r, target, subscript);
        if (r->failed) return;
    }
    if (n->op != '=') {
        Value left = n->a->kind == N_NAME || n->a->kind == N_ATTR ? eval(r, e, n->a) :
            target.type == V_INSTANCE ? special(r, target, "__getitem__", &subscript, 1) :
            target.type == V_DICT ? dict_get(r, target, subscript, 1) : target.object->items[index];
        Value right = eval(r, e, n->b);
        if (r->failed) return;
        if (n->op == T_ADD_EQ && left.type == V_LIST && right.type == V_LIST) {
            unsigned size = right.object->length;
            for (unsigned i = 0; i < size && !r->failed; i++) append(r, left.object, right.object->items[i]);
            result = left;
        } else if (n->op == T_MUL_EQ && left.type == V_LIST && integral(right)) {
            unsigned length = left.object->length;
            unsigned count = right.number > 0 ? (unsigned)right.number : 0;
            if (length && count > 65536U / length) { fail(r, "MemoryError", "repeated list is too large"); return; }
            if (!count) left.object->length = 0;
            if (!length) count = 0;
            for (unsigned j = 1; j < count && py_tick(r); j++)
                for (unsigned i = 0; i < length && !r->failed; i++) append(r, left.object, left.object->items[i]);
            result = left;
        } else result = binary(r, augmented(n->op), left, right);
    }
    if (r->failed) return;
    if (n->a->kind == N_NAME) set(r, e, n->a->text, n->a->length, result);
    else if (n->a->kind == N_ATTR && target.type == V_PG_RECT) pg_setattr(r, target, n->a->text, n->a->length, result);
    else if (n->a->kind == N_ATTR) set(r, target.object->closure, n->a->text, n->a->length, result);
    else if (target.type == V_INSTANCE) { Value args[2] = {subscript, result}; special(r, target, "__setitem__", args, 2); }
    else if (target.type == V_DICT) dict_set(r, target, subscript, result);
    else target.object->items[index] = result;
}
#include "exceptions.inc"
#include "modules.inc"
#include "tkinter.inc"
#include "pygame.inc"
#include "classes.inc"
static void execute(Runtime* r, Env* e, Node* first) {
    if (r->failed || !enter(r)) return;
    for (Node* n = first; n && !r->failed && !r->flow; n = n->next) {
        r->line = n->line; r->column = n->column;
        r->filename = n->filename;
        if (!py_tick(r)) break;
        if (n->kind == N_EXPR) eval(r, e, n->a);
        else if (n->kind == N_ASSIGN) assign(r, e, n);
        else if (n->kind == N_IF) { Value condition = eval(r, e, n->a); if (!r->failed) execute(r, e, truth(condition) ? n->b : n->c); }
        else if (n->kind == N_WHILE) {
            while (!r->failed && py_tick(r)) {
                Value condition = eval(r, e, n->a); if (r->failed || !truth(condition)) break;
                execute(r, e, n->b);
                if (r->flow == FLOW_BREAK) { r->flow = FLOW_NORMAL; break; }
                if (r->flow == FLOW_RETURN) break;
                r->flow = FLOW_NORMAL;
            }
        } else if (n->kind == N_FOR) {
            Value sequence = eval(r, e, n->a);
            if (r->failed) break;
            if (!sequence_value(sequence) && !text_value(sequence) && sequence.type != V_DICT && sequence.type != V_RANGE) {
                fail(r, "TypeError", "for requires a list, string or range"); break;
            }
            Object* o = sequence.object;
            long long current = sequence.type == V_RANGE ? o->start : 0;
            while (!r->failed && py_tick(r)) {
                Value item;
                if (sequence.type == V_RANGE) {
                    if (o->step > 0 ? current >= o->stop : current <= o->stop) break;
                    item = integer((int)current); current += o->step;
                } else {
                    if (current >= o->length) break;
                    item = sequence_item(r, sequence, (unsigned)current);
                    current++;
                }
                set(r, e, n->text, n->length, item); execute(r, e, n->b);
                if (r->flow == FLOW_BREAK) { r->flow = FLOW_NORMAL; break; }
                if (r->flow == FLOW_RETURN) break;
                r->flow = FLOW_NORMAL;
            }
        } else if (n->kind == N_CLASS) execute_class(r, e, n);
        else if (n->kind == N_DEF) {
            Value f = object(r, V_FUNCTION);
            if (f.object) {
                f.object->function = n;
                f.object->closure = e->class_owner ? e->parent : e;
                f.object->owner = e->class_owner;
                f.object->defaults = py_alloc(r, PY_ARGS_MAX * sizeof(Value));
                unsigned i = 0;
                for (Node* p = n->a; p && !r->failed; p = p->next, i++)
                    if (p->a) f.object->defaults[i] = eval(r, e, p->a);
                if (!r->failed) set(r, e, n->text, n->length, f);
            }
        } else if (n->kind == N_IMPORT || n->kind == N_FROM) {
            Value module = n->kind == N_FROM ? import_module(r, n->text, n->length) : none;
            for (Node* a = n->a; a && !r->failed; a = a->next) {
                Value v;
                if (n->kind == N_IMPORT) v = import_module(r, a->text, a->length);
                else {
                    Binding* b = find(module.object->closure, a->text, a->length);
                    if ((!b || b->value.type == V_UNBOUND) && n->length + a->length < 127) {
                        /* "from package import submodule" imports package.submodule. */
                        char dotted[128]; unsigned at = 0;
                        for (unsigned i = 0; i < n->length; i++) dotted[at++] = n->text[i];
                        dotted[at++] = '.';
                        for (unsigned i = 0; i < a->length; i++) dotted[at++] = a->text[i];
                        Value full = string(r, dotted, at); if (r->failed) break;
                        Value sub = import_module(r, full.object->text, at);
                        if (r->failed) {
                            if (!py_equal_text(r->error_type, py_length(r->error_type), "ModuleNotFoundError", 19)) break;
                            r->failed = 0;
                        } else { v = sub; goto bind; }
                    }
                    if (!b || b->value.type == V_UNBOUND) { fail(r, "ImportError", "module does not export requested name"); break; }
                    v = b->value;
                }
            bind:;
                Node* name = a->b ? a->b : a;
                unsigned bind_length = name->length;
                if (n->kind == N_IMPORT && !a->b) {
                    /* "import a.b.c" binds the top package "a". */
                    for (unsigned i = 0; i < a->length; i++) if (a->text[i] == '.') { bind_length = i; break; }
                    if (bind_length != a->length && !r->failed) v = import_module(r, a->text, bind_length);
                }
                if (!r->failed) set(r, e, name->text, bind_length, v);
            }
        } else if (n->kind == N_TRY) execute_try(r, e, n);
        else if (n->kind == N_RAISE) {
            Value v = n->a ? eval(r, e, n->a) : r->active_exception;
            if (!r->failed) raise_value(r, v);
        } else if (n->kind == N_ASSERT) {
            Value condition = eval(r, e, n->a);
            if (!r->failed && !truth(condition)) {
                Value message = n->b ? eval(r, e, n->b) : string(r, "", 0);
                if (!r->failed) {
                    message = builtin(r, (Value){V_BUILTIN, B_STR, 0, 0}, &message, 1);
                    if (!r->failed) fail(r, "AssertionError", message.object->text);
                }
            }
        } else if (n->kind == N_RETURN) { r->returned = eval(r, e, n->a); r->flow = FLOW_RETURN; }
        else if (n->kind == N_BREAK) r->flow = FLOW_BREAK;
        else if (n->kind == N_CONTINUE) r->flow = FLOW_CONTINUE;
    }
    r->depth--;
}
void py_execute(Runtime* r, Node* program) {
    static const struct { const char* name; int id; } builtins[] = {
        {"print", B_PRINT}, {"len", B_LEN}, {"range", B_RANGE}, {"str", B_STR},
        {"int", B_INT}, {"bool", B_BOOL}, {"abs", B_ABS}, {"input", B_INPUT}, {"float", B_FLOAT},
        {"dict", B_DICT}, {"tuple", B_TUPLE}, {"bytes", B_BYTES}, {"list", B_LIST},
        {"isinstance", B_ISINSTANCE}, {"issubclass", B_ISSUBCLASS}, {"getattr", B_GETATTR},
        {"setattr", B_SETATTR}, {"hasattr", B_HASATTR}, {"super", B_SUPER}, {"callable", B_CALLABLE}, {"repr", B_REPR}, {"type", B_TYPE}
    };
    Env *base = py_alloc(r, sizeof(Env)), *global = py_alloc(r, sizeof(Env));
    if (r->failed) return;
    global->parent = base;
    r->builtins = base;
    for (unsigned i = 0; i < sizeof(builtins)/sizeof(builtins[0]); i++) {
        Value v = {V_BUILTIN, builtins[i].id, 0, 0};
        set(r, base, builtins[i].name, py_length(builtins[i].name), v);
    }
    set(r, global, "__name__", 8, string(r, "__main__", 8));
    for (unsigned i = 0; i < sizeof(exception_types)/sizeof(exception_types[0]); i++)
        set(r, base, exception_types[i].name, py_length(exception_types[i].name), (Value){V_EXCEPTION_TYPE, (int)i, 0, 0});
    init_classes(r);
    init_modules(r, global);
    execute(r, global, program);
}
