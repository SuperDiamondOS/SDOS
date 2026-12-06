#ifndef SDOS_PYTHON_H
#define SDOS_PYTHON_H

#define PY_SOURCE_MAX 65536U
#define PY_MEMORY_MAX (8U * 1024U * 1024U)

struct PyGuiHost;
struct PyServices {
    /* read_file: 0 success, -1 absent/I/O error, -2 exceeds capacity. */
    int (*read_file)(void*, const char*, char*, unsigned, unsigned*);
    int (*list_dir)(void*, const char*, unsigned, char*, unsigned);
    /* mkdir, rmdir, remove, rename, isdir, isfile, getpid. */
    int (*os_call)(void*, int, const char*, const char*);
    unsigned (*clock_seconds)(void*);
    void (*poll)(void*);
    int (*lib_open)(void*, const char*);
    void* (*lib_export)(void*, int, const char*);
    void (*lib_close)(void*, int);
    /* connect/send/recv/close/resolve. out is bytes received or sent. */
    int (*tcp)(void*, int, const char*, unsigned, void*, unsigned, unsigned*, unsigned);
    const struct PyGuiHost* gui;
};

struct PyHost {
    void* context;
    void* (*allocate)(void*, unsigned);
    void (*release)(void*, void*);
    void (*write)(void*, const char*, unsigned);
    /* Read a line without its newline; -1 = EOF, -2 = interrupted. */
    int (*read_line)(void*, char*, unsigned);
    int (*interrupted)(void*);
    const struct PyServices* services;
};

/* Independent runtime per invocation. Returns zero on success, one on error. */
int py_run(const struct PyHost* host, const char* source, unsigned length,
           const char* filename);

#endif
