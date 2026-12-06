/* Exception unwinding stays in the evaluator; no longjmp across C frames. */
static const struct { const char* name; int parent; } exception_types[] = {
    {"BaseException", -1}, {"Exception", 0}, {"ArithmeticError", 1},
    {"ZeroDivisionError", 2}, {"OverflowError", 2}, {"ValueError", 1},
    {"TypeError", 1}, {"LookupError", 1}, {"IndexError", 7}, {"KeyError", 7},
    {"NameError", 1}, {"UnboundLocalError", 10}, {"RuntimeError", 1},
    {"NotImplementedError", 12}, {"RecursionError", 12}, {"MemoryError", 1},
    {"AttributeError", 1}, {"ImportError", 1}, {"ModuleNotFoundError", 17},
    {"OSError", 1}, {"EOFError", 1}, {"SyntaxError", 1}, {"AssertionError", 1},
    {"KeyboardInterrupt", 0}, {"SystemExit", 0}
};
static int exception_id(const char* name) {
    for (unsigned i = 0; i < sizeof(exception_types)/sizeof(exception_types[0]); i++)
        if (py_equal_text(name, py_length(name), exception_types[i].name, py_length(exception_types[i].name))) return (int)i;
    return 12;
}
static void raise_value(Runtime* r, Value v) {
    if ((v.type == V_EXCEPTION || v.type == V_EXCEPTION_TYPE) && v.number == exception_id("SystemExit")) {
        r->exit_code = v.type == V_EXCEPTION ? v.object->start : 0;
        r->exit_message = v.type == V_EXCEPTION ? v.object->stop : 0;
    }
    if (v.type == V_EXCEPTION || v.type == V_EXCEPTION_TYPE)
        fail(r, exception_types[v.number].name, v.type == V_EXCEPTION ? v.object->text : "");
    else fail(r, "TypeError", "raise requires an exception (bare raise requires an active handler)");
}
static int exception_matches(Runtime* r, Value type, int id) {
    if (type.type == V_TUPLE) {
        for (unsigned i = 0; i < type.object->length; i++)
            if (exception_matches(r, type.object->items[i], id)) return 1;
        return 0;
    }
    if (type.type != V_EXCEPTION_TYPE) { fail(r, "TypeError", "except requires exception types"); return 0; }
    for (int i = id; i >= 0; i = exception_types[i].parent) if (i == type.number) return 1;
    return 0;
}
typedef struct ErrorState {
    int failed, line, column, flow, exit_code, exit_message;
    const char *type, *message, *filename;
    Value returned;
} ErrorState;
static ErrorState save_error(Runtime* r) {
    ErrorState s = {r->failed, r->line, r->column, r->flow, r->exit_code, r->exit_message, r->error_type, r->error, r->error_filename, r->returned};
    return s;
}
static void restore_error(Runtime* r, ErrorState s) {
    r->failed = s.failed; r->line = s.line; r->column = s.column; r->flow = s.flow;
    r->error_type = s.type; r->error = s.message; r->error_filename = s.filename; r->returned = s.returned;
    r->exit_code = s.exit_code; r->exit_message = s.exit_message;
}
static void execute_try(Runtime* r, Env* env, Node* n) {
    execute(r, env, n->a);
    if (r->failed) {
        ErrorState original = save_error(r);
        int handled = 0;
        r->failed = 0; r->flow = FLOW_NORMAL;
        for (Node* h = n->b; h && !r->failed; h = h->next) {
            Value type = h->a ? eval(r, env, h->a) : none;
            if (r->failed) break;
            if (!h->a || exception_matches(r, type, exception_id(original.type))) {
                Value previous = r->active_exception;
                Value exception = string(r, original.message, py_length(original.message));
                if (r->failed) break;
                exception.type = V_EXCEPTION; exception.number = exception_id(original.type);
                exception.object->start = original.exit_code; exception.object->stop = original.exit_message;
                r->active_exception = exception;
                if (h->text) set(r, env, h->text, h->length, exception);
                execute(r, env, h->b);
                if (h->text) { Binding* b = find(env, h->text, h->length); if (b) b->value = (Value){V_UNBOUND, 0, 0, 0}; }
                r->active_exception = previous; handled = 1; break;
            }
        }
        if (!handled && !r->failed) restore_error(r, original);
    } else if (!r->flow && n->c) execute(r, env, n->c);
    if (n->d) {
        ErrorState pending = save_error(r);
        Value previous = r->active_exception;
        r->failed = 0; r->flow = FLOW_NORMAL;
        if (pending.failed) {
            Value exception = string(r, pending.message, py_length(pending.message));
            if (!r->failed) {
                exception.type = V_EXCEPTION; exception.number = exception_id(pending.type);
                exception.object->start = pending.exit_code; exception.object->stop = pending.exit_message;
                r->active_exception = exception;
            }
        }
        execute(r, env, n->d);
        r->active_exception = previous;
        if (!r->failed && !r->flow) restore_error(r, pending);
    }
}
