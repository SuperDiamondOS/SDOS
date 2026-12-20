/* Linux host layer for the SDC tools: stdio files, malloc. */
#include "sdc.h"
#include <stdio.h>
#include <stdlib.h>

void* sdc_alloc(sdc_size size) { return malloc(size ? size : 1); }
void sdc_free(void* pointer) { free(pointer); }
const char* sdc_host_bin_ext(void) { return ".bin"; }
void sdc_out(const char* text) { fputs(text, stdout); fflush(stdout); }
void sdc_err(const char* text) { fputs(text, stderr); }

int sdc_read_file(const char* path, char** data, sdc_size* size) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return -1; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return -1; }
    char* buffer = malloc((size_t)n + 1);
    if (!buffer) { fclose(f); return -1; }
    if (fread(buffer, 1, (size_t)n, f) != (size_t)n) { free(buffer); fclose(f); return -1; }
    fclose(f);
    buffer[n] = 0;
    *data = buffer; *size = (sdc_size)n;
    return 0;
}
int sdc_write_file(const char* path, const void* data, sdc_size size) {
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok ? 0 : -1;
}
