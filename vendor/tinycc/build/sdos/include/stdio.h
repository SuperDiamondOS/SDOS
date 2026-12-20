#ifndef _SDOS_STDIO_H
#define _SDOS_STDIO_H
/* SDOS TCC runtime (lib/sdcrt.c). FILE reads a whole file on fopen and
   writes it on fclose; paths without a leading / (and ~/...) are in the home folder. */
#include <stddef.h>
#include <stdarg.h>
typedef struct SdFile FILE;
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
int printf(const char* format, ...);
int vprintf(const char* format, va_list ap);
int sprintf(char* buffer, const char* format, ...);
int snprintf(char* buffer, size_t size, const char* format, ...);
int vsnprintf(char* buffer, size_t size, const char* format, va_list ap);
int puts(const char* s);
int putchar(int c);
int getchar(void);
FILE* fopen(const char* path, const char* mode);
int fclose(FILE* f);
size_t fread(void* p, size_t size, size_t count, FILE* f);
size_t fwrite(const void* p, size_t size, size_t count, FILE* f);
int fgetc(FILE* f);
int fputc(int c, FILE* f);
int fputs(const char* s, FILE* f);
char* fgets(char* s, int n, FILE* f);
int fprintf(FILE* f, const char* format, ...);
int feof(FILE* f);
int fseek(FILE* f, long offset, int whence);
long ftell(FILE* f);
int remove(const char* path);
#define getc fgetc
#define putc fputc
#endif