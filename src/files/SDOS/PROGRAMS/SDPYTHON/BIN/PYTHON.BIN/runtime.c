#include "internal.h"

struct Block { Block* next; unsigned used, capacity; };

unsigned py_length(const char* s) {
    unsigned n = 0;
    while (s && s[n]) n++;
    return n;
}

int py_equal_text(const char* a, unsigned na, const char* b, unsigned nb) {
    if (na != nb) return 0;
    for (unsigned i = 0; i < na; i++) if (a[i] != b[i]) return 0;
    return 1;
}

void py_error(Runtime* r, const char* type, const char* message, int line, int column) {
    if (r->failed) return;
    r->failed = 1;
    r->error_type = type;
    r->error = message;
    r->error_filename = r->filename;
    r->line = line > 0 ? line : 1;
    r->column = column > 0 ? column : 1;
}

void* py_alloc(Runtime* r, unsigned size) {
    if (r->failed) return 0;
    if (size > PY_MEMORY_MAX - 16U) goto exhausted;
    size = (size + 15U) & ~15U;
    if (!size) size = 16U;
    Block* b = r->blocks;
    if (!b || size > b->capacity - b->used) {
        unsigned capacity = size > 4096U ? size : 4096U;
        unsigned total = capacity + sizeof(Block);
        if (total > PY_MEMORY_MAX - r->allocated) goto exhausted;
        b = r->host->allocate(r->host->context, total);
        if (!b) goto exhausted;
        b->next = r->blocks;
        b->used = 0;
        b->capacity = capacity;
        r->blocks = b;
        r->allocated += total;
    }
    unsigned char* result = (unsigned char*)(b + 1) + b->used;
    b->used += size;
    for (unsigned i = 0; i < size; i++) result[i] = 0;
    return result;
exhausted:
    py_error(r, "MemoryError", "interpreter heap exhausted (8 MiB per run)", r->line, r->column);
    return 0;
}

int py_tick(Runtime* r) {
    if (r->failed) return 0;
    if ((++r->ticks & 255U) == 0 && r->host->interrupted &&
        r->host->interrupted(r->host->context)) {
        py_error(r, "KeyboardInterrupt", "execution stopped", r->line, r->column);
    }
    return !r->failed;
}

void py_write(Runtime* r, const char* s) {
    r->host->write(r->host->context, s, py_length(s));
}

void py_write_int(Runtime* r, int value) {
    char digits[12];
    unsigned n = 0, u = value < 0 ? 0U - (unsigned)value : (unsigned)value;
    if (value < 0) py_write(r, "-");
    do { digits[n++] = (char)('0' + u % 10U); u /= 10U; } while (u);
    while (n) r->host->write(r->host->context, &digits[--n], 1);
}

int py_run(const struct PyHost* host, const char* source, unsigned length, const char* filename) {
    Runtime r = {0};
    if (!host || !host->allocate || !host->release || !host->write || !source) return 1;
    r.host = host;
    r.source = source;
    r.source_length = length;
    r.filename = filename ? filename : "<string>";
    r.line = r.column = 1;
    if (length > PY_SOURCE_MAX) {
        py_error(&r, "MemoryError", "source file exceeds 64 KiB", 1, 1);
    }
    Token* tokens = r.failed ? 0 : py_lex(&r);
    Node* program = r.failed ? 0 : py_parse(&r, tokens);
    if (!r.failed) py_execute(&r, program);
    /* Restore the caller's display before reporting errors to its console. */
    py_tk_close(&r);
    py_pg_close(&r);
    int system_exit = r.failed && py_equal_text(r.error_type, py_length(r.error_type), "SystemExit", 10);
    if (system_exit && r.exit_message) { py_write(&r, r.error); py_write(&r, "\n"); }
    if (r.failed && !system_exit) {
        py_write(&r, "  File \"");
        py_write(&r, r.error_filename ? r.error_filename : r.filename);
        py_write(&r, "\", line "); py_write_int(&r, r.line);
        py_write(&r, ", column "); py_write_int(&r, r.column); py_write(&r, "\n");
        unsigned start = 0;
        int line = 1;
        while (start < length && line < r.line) {
            char c = source[start++];
            if (c == '\r') {
                if (start < length && source[start] == '\n') start++;
                line++;
            } else if (c == '\n') line++;
        }
        unsigned end = start;
        while (end < length && source[end] != '\n' && source[end] != '\r' && end - start < 160U) end++;
        if (end > start && r.error_filename == filename) {
            py_write(&r, "    ");
            for (unsigned i = start; i < end; i++) {
                unsigned char c = (unsigned char)source[i];
                char printable = c == '\t' ? ' ' : c >= 32 && c < 127 ? (char)c : '?';
                host->write(host->context, &printable, 1);
            }
            py_write(&r, "\n");
        }
        py_write(&r, r.error_type); py_write(&r, ": "); py_write(&r, r.error); py_write(&r, "\n");
    }
    py_cleanup(&r);
    while (r.blocks) {
        Block* next = r.blocks->next;
        host->release(host->context, r.blocks);
        r.blocks = next;
    }
    return system_exit ? r.exit_code : r.failed ? 1 : 0;
}
