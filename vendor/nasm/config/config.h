/* NASM configuration for SDOS (x86_64 ring 3 app), written by hand instead
   of running ./configure. Only ISO C headers and GCC builtins are claimed;
   NASM's own fallbacks cover strcasecmp, strlcpy, file sizes, etc. The libc
   it calls is provided by NASM.BIN (shared with TCC.BIN: sdos_libc.c). */
#define STDC_HEADERS 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STDNORETURN_H 1
#define HAVE_SNPRINTF 1
#define HAVE_VSNPRINTF 1
#define HAVE_UINTPTR_T 1
#define HAVE__BOOL 1
#define HAVE_VARIADIC_MACROS 1
#define HAVE_STDC_INLINE 1
#define HAVE_TYPEOF 1
#define WORDS_LITTLEENDIAN 1
#define HAVE___BUILTIN_EXPECT 1
#define HAVE___BUILTIN_CONSTANT_P 1
#define HAVE___BUILTIN_CHOOSE_EXPR 1
#define HAVE___BUILTIN_CLZ 1
#define HAVE___BUILTIN_CLZL 1
#define HAVE___BUILTIN_CLZLL 1
#define HAVE___BUILTIN_BSWAP16 1
#define HAVE___BUILTIN_BSWAP32 1
#define HAVE___BUILTIN_BSWAP64 1
#define HAVE_FUNC_ATTRIBUTE_COLD 1
#define HAVE_FUNC_ATTRIBUTE_CONST 1
#define HAVE_FUNC_ATTRIBUTE_MALLOC 1
#define HAVE_FUNC_ATTRIBUTE_NORETURN 1
#define HAVE_FUNC_ATTRIBUTE_PURE 1
#define HAVE_FUNC_ATTRIBUTE_RETURNS_NONNULL 1
#define HAVE_FUNC_ATTRIBUTE_SENTINEL 1
#define HAVE_FUNC_ATTRIBUTE_UNUSED 1
#define HAVE_FUNC_ATTRIBUTE1_ALLOC_SIZE 1
#define HAVE_FUNC_ATTRIBUTE2_ALLOC_SIZE 1
#define HAVE_FUNC_ATTRIBUTE3_FORMAT 1
#define HAVE_FUNC_ATTRIBUTE_ERROR 1
/* glibc declares mempcpy; NASM.BIN's libc implements it. */
#define HAVE_MEMPCPY 1
/* Attribute and helper macros (malloc_func, ...) from the HAVE_* above. */
#include "config/unconfig.h"
