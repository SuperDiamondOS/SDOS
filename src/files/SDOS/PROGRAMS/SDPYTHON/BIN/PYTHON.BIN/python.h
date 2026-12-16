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
    /* USB serial ports (SDOS SERIAL.LIB); optional. op values: PY_SERIAL_*.
       Returns a count, handle or byte count >= 0, or a negative error code
       that serial_error() turns into text. */
    int (*serial)(void*, int op, int handle, unsigned a, unsigned b, void* data, unsigned size);
    const char* (*serial_error)(void*, int error);
};

/* serial(): LIST data=PySerialPort[size] -> count. OPEN a=host b=port size=baud
   -> handle. WRITE data,size -> bytes. READ data,size, a=timeout ms -> bytes.
   BAUD a=baud. CLOSE. */
enum { PY_SERIAL_LIST, PY_SERIAL_OPEN, PY_SERIAL_WRITE, PY_SERIAL_READ, PY_SERIAL_BAUD, PY_SERIAL_CLOSE };
struct PySerialPort {
    unsigned host, port, vendor, product, speed, serial;   /* serial: nonzero if a serial adapter */
    char chip[24];                                         /* "FTDI", "CP210x", "CDC-ACM", ... */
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
