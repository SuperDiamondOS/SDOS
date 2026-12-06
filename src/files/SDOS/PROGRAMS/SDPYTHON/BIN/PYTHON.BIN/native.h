#ifndef SDPYTHON_NATIVE_H
#define SDPYTHON_NATIVE_H
/* SDPython ABI 1, not the CPython C API. Returned data is copied before the
 * next call. Libraries remain loaded for the lifetime of an interpreter run. */
#define SDPY_NATIVE_MAGIC 0x59504453U
enum { SDPY_NONE, SDPY_INT, SDPY_BOOL, SDPY_FLOAT, SDPY_STRING, SDPY_BYTES };
struct SdpyValue {
    unsigned type;
    int integer;
    unsigned long long floating;
    const char* data;
    unsigned size;
};
typedef int (*SdpyCall)(unsigned count, const struct SdpyValue* args,
                       struct SdpyValue* result, const char** error);
struct SdpyExport { const char* name; SdpyCall call; };
struct SdpyModule { unsigned magic, abi, size, count; const struct SdpyExport* exports; };
/* Export: const struct SdpyModule* sdpython_module(void); */
#endif
