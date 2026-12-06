#include "secure_random.h"

int sdfs_secure_random(void* context, void* out, size_t length) {
    (void)context;
    unsigned char* bytes = out;
    if (!out && length) return -1;
    if (!length) return 0;
#if defined(__i386__) || defined(__x86_64__)
    unsigned a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(c & (1U << 30))) {
        volatile unsigned char* wipe = out;
        for (size_t i = 0; i < length; i++) wipe[i] = 0;
        return -1;
    }
    size_t at = 0;
    while (at < length) {
        unsigned value = 0;
        unsigned char valid = 0;
        for (unsigned retry = 0; retry < 10 && !valid; retry++)
            __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(valid) : : "cc");
        if (!valid) {
            volatile unsigned char* wipe = out;
            for (size_t i = 0; i < length; i++) wipe[i] = 0;
            return -1;
        }
        for (unsigned i = 0; i < sizeof(value) && at < length; i++, at++) {
            bytes[at] = (unsigned char)value;
            value >>= 8;
        }
    }
    return 0;
#else
    /* ARM boards need a separately verified hardware RNG provider. */
    for (size_t i = 0; i < length; i++) bytes[i] = 0;
    return length ? -1 : 0;
#endif
}
