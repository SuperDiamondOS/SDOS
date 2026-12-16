#ifndef SDOS_PORT_LIBC_H
#define SDOS_PORT_LIBC_H
/* Entry helper for ported hosted programs (sdos_libc.c): builds argv from
   the command line, runs main_function, and turns exit() into a return. */
struct KernelApi;
extern const struct KernelApi* sdos_api;
int sdos_run_main(const struct KernelApi* api, int (*main_function)(int, char**), const char* program);
void sdos_absolute_path(const char* in, char* out, unsigned long size);
#endif
