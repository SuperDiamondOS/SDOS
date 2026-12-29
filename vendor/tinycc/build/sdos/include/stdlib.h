#ifndef _SDOS_STDLIB_H
#define _SDOS_STDLIB_H
#include <stddef.h>
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
void* malloc(size_t n);
void* calloc(size_t count, size_t size);
void* realloc(void* p, size_t n);
void free(void* p);
long strtol(const char* s, char** end, int base);
int atoi(const char* s);
char* getenv(const char* name);
int abs(int v);
long labs(long v);
void qsort(void* base, size_t count, size_t size, int (*compare)(const void*, const void*));
void exit(int code) __attribute__((noreturn));
void abort(void) __attribute__((noreturn));
#endif