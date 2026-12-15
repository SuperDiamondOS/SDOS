#ifndef SDOS_LIBC_H
#define SDOS_LIBC_H
/* SDOS shared C library (/SDOS/LIBS/LIBC.LIB). Built SDOS_RING=3, so it runs
   in the importer's ring and ring 3 apps and libraries can always import it.

   int h = api->lib_open(SDOS_LIBC_PATH);
   struct SdosLibc c;
   if (h > 0 && !sdos_libc_bind(api, h, &c)) c.printf("%d\n", 42);

   malloc/printf use the KernelApi given to libc_init (done by the binder). */
#include <stdarg.h>
#include "user_api.h"

#define SDOS_LIBC_PATH "/SDOS/LIBS/LIBC.LIB"
#define SDOS_LIBC_ABI 1

struct SdosLibc {
    void* (*memcpy)(void*, const void*, usize);
    void* (*memmove)(void*, const void*, usize);
    void* (*memset)(void*, int, usize);
    int (*memcmp)(const void*, const void*, usize);
    usize (*strlen)(const char*);
    int (*strcmp)(const char*, const char*);
    int (*strncmp)(const char*, const char*, usize);
    char* (*strcpy)(char*, const char*);
    char* (*strchr)(const char*, int);
    char* (*strstr)(const char*, const char*);
    long (*strtol)(const char*, char**, int);
    void* (*malloc)(usize);
    void (*free)(void*);
    void* (*realloc)(void*, usize);
    int (*snprintf)(char*, usize, const char*, ...);
    int (*vsnprintf)(char*, usize, const char*, va_list);
    int (*printf)(const char*, ...);
    void (*qsort)(void*, usize, usize, int (*)(const void*, const void*));
};

#ifndef SDOS_LIBC_IMPLEMENTATION
static inline int sdos_libc_bind(const struct KernelApi* api, int handle, struct SdosLibc* out) {
    if (!api || handle <= 0 || !out || !api->lib_get_export) return -1;
    int (*abi)(void) = (int (*)(void))api->lib_get_export(handle, "libc_abi");
    int (*init)(const struct KernelApi*) = (int (*)(const struct KernelApi*))api->lib_get_export(handle, "libc_init");
    if (!abi || abi() != SDOS_LIBC_ABI || !init || init(api)) return -1;
#define SDOS_LIBC_GET(name) if (!(*(void**)&out->name = api->lib_get_export(handle, #name))) return -1
    SDOS_LIBC_GET(memcpy); SDOS_LIBC_GET(memmove); SDOS_LIBC_GET(memset); SDOS_LIBC_GET(memcmp);
    SDOS_LIBC_GET(strlen); SDOS_LIBC_GET(strcmp); SDOS_LIBC_GET(strncmp); SDOS_LIBC_GET(strcpy);
    SDOS_LIBC_GET(strchr); SDOS_LIBC_GET(strstr); SDOS_LIBC_GET(strtol); SDOS_LIBC_GET(malloc);
    SDOS_LIBC_GET(free); SDOS_LIBC_GET(realloc); SDOS_LIBC_GET(snprintf); SDOS_LIBC_GET(vsnprintf);
    SDOS_LIBC_GET(printf); SDOS_LIBC_GET(qsort);
#undef SDOS_LIBC_GET
    return 0;
}
#endif
#endif
