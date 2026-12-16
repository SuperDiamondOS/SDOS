#ifndef SDOS_PYTHON_INTERNAL_H
#define SDOS_PYTHON_INTERNAL_H
#include "python.h"
#include "py_float.h"

#define PY_DEPTH_MAX 32
#define PY_ARGS_MAX 16
#define PY_INT_MAX 2147483647
#define PY_INT_MIN (-2147483647 - 1)

enum TokenKind {
    T_EOF = 256, T_NEWLINE, T_INDENT, T_DEDENT, T_NAME, T_NUMBER, T_STRING,
    T_EQ, T_NE, T_LE, T_GE, T_FLOOR, T_POWER, T_ADD_EQ, T_SUB_EQ, T_MUL_EQ,
    T_FLOOR_EQ, T_MOD_EQ,
    T_IF, T_ELIF, T_ELSE, T_WHILE, T_FOR, T_IN, T_DEF, T_RETURN,
    T_BREAK, T_CONTINUE, T_PASS, T_AND, T_OR, T_NOT, T_IS, T_TRUE, T_FALSE, T_NONE,
    T_UNSUPPORTED, T_FLOAT, T_DIV_EQ, T_BYTES, T_IMPORT, T_FROM, T_AS,
    T_TRY, T_EXCEPT, T_FINALLY, T_RAISE, T_ASSERT, T_CLASS
};
typedef struct Token Token;
struct Token {
    int kind, line, column;
    const char* text;
    unsigned length;
    long long number;
    PyFloat real;
    Token* next;
};

enum NodeKind {
    N_INT, N_STRING, N_BOOL, N_NONE, N_NAME, N_LIST, N_UNARY, N_BINARY,
    N_COMPARE, N_CALL, N_INDEX, N_ATTR, N_EXPR, N_ASSIGN, N_IF, N_WHILE,
    N_FOR, N_DEF, N_RETURN, N_BREAK, N_CONTINUE, N_PASS, N_FLOAT,
    N_TUPLE, N_DICT, N_BYTES, N_SLICE, N_IMPORT, N_FROM, N_TRY, N_EXCEPT,
    N_RAISE, N_ASSERT, N_KEYWORD, N_CLASS
};
typedef struct Node Node;
struct Node {
    int kind, op, line, column;
    const char* text;
    unsigned length;
    long long number;
    PyFloat real;
    Node *a, *b, *c, *d, *next;
    const char* filename;
};

typedef struct Block Block;
typedef struct Env Env;
typedef struct Object Object;
enum ValueType { V_NONE, V_INT, V_BOOL, V_STRING, V_LIST, V_RANGE, V_FUNCTION, V_BUILTIN, V_UNBOUND, V_FLOAT,
    V_TUPLE, V_DICT, V_BYTES, V_MODULE, V_EXCEPTION_TYPE, V_EXCEPTION, V_NATIVE, V_WIDGET,
    V_CLASS, V_INSTANCE, V_METHOD, V_SUPER,
    V_PG_RECT, V_PG_SURFACE, V_PG_CLOCK, V_PG_FONT, V_PG_EVENT, V_PG_KEYS };
typedef struct Value {
    int type, number;
    Object* object;
    PyFloat real;
} Value;
struct Object {
    char* text;
    unsigned length, capacity;
    Value* items;
    Value* keys;
    int start, stop, step;
    Node* function;
    Env* closure;
    Value* defaults;
    const void* native;
    Object *klass, *base, *owner;
};
typedef struct Binding Binding;
struct Binding { const char* name; unsigned length; Value value; Binding* next; };
struct Env { Binding* bindings; Env* parent; Object* class_owner; };

typedef struct Runtime {
    const struct PyHost* host;
    const char* source;
    unsigned source_length, allocated, ticks;
    Block* blocks;
    int failed, line, column, depth, flow;
    const char *error_type, *error;
    Value returned;
    Env* builtins;
    Value modules, path, active_exception;
    const char *filename, *error_filename;
    char cwd[512];
    int handles[32], handle_count, socket_open;
    int serial_handles[8], serial_count;
    int exit_code, exit_message;
    struct TkState* tk;
    struct PgState* pg;
    Object *object_class, *method_class;
    Value method_self;
} Runtime;

void* py_alloc(Runtime* r, unsigned size);
void py_error(Runtime* r, const char* type, const char* message, int line, int column);
int py_equal_text(const char* a, unsigned na, const char* b, unsigned nb);
unsigned py_length(const char* text);
int py_tick(Runtime* r);
Token* py_lex(Runtime* r);
Node* py_parse(Runtime* r, Token* tokens);
void py_execute(Runtime* r, Node* program);
void py_write(Runtime* r, const char* text);
void py_write_int(Runtime* r, int value);
void py_cleanup(Runtime* r);
void py_tk_close(Runtime* r);
void py_pg_close(Runtime* r);
void py_pg_cleanup(Runtime* r);
#endif
