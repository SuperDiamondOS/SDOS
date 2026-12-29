#ifndef SDOS_KERNEL_RANDOM_H
#define SDOS_KERNEL_RANDOM_H
/* The random numbers of /dev/urandom: keys of programs (TLS, tokens) depend on them.
   ChaCha20 with a 256-bit key. The key takes in the CPU's RDRAND (x86 since 2012) and the
   timing of slow port reads and of every request; after each request it is replaced, so that
   memory read later does not give the numbers of before. Without RDRAND only timing is left:
   good against a listener, weaker than hardware. */
#include "types.h"
#include "task.h"
static u32 random_key[8], random_block_number;
static int random_ready;
static void random_chacha(const u32 key[8], u32 number, u32 out[16]) {
    static const u8 order[8][4] = {{0,4,8,12},{1,5,9,13},{2,6,10,14},{3,7,11,15},{0,5,10,15},{1,6,11,12},{2,7,8,13},{3,4,9,14}};
    u32 in[16] = {0x61707865U, 0x3320646eU, 0x79622d32U, 0x6b206574U};
    for (unsigned i = 0; i < 8U; i++) in[4 + i] = key[i];
    in[12] = number; in[13] = in[14] = in[15] = 0;
    for (unsigned i = 0; i < 16U; i++) out[i] = in[i];
    for (unsigned round = 0; round < 10U; round++) for (unsigned q = 0; q < 8U; q++) {
        u32 *a = out + order[q][0], *b = out + order[q][1], *c = out + order[q][2], *d = out + order[q][3];
        *a += *b; *d ^= *a; *d = *d << 16 | *d >> 16;
        *c += *d; *b ^= *c; *b = *b << 12 | *b >> 20;
        *a += *b; *d ^= *a; *d = *d << 8 | *d >> 24;
        *c += *d; *b ^= *c; *b = *b << 7 | *b >> 25;
    }
    for (unsigned i = 0; i < 16U; i++) out[i] += in[i];
}
static void random_absorb(const u32* data, unsigned words) {
    u32 block[16];
    for (unsigned at = 0; at < words; at += 8U) {
        for (unsigned i = 0; i < 8U && at + i < words; i++) random_key[i] ^= data[at + i];
        random_chacha(random_key, ++random_block_number, block);
        for (unsigned i = 0; i < 8U; i++) random_key[i] = block[i];
    }
}
static u32 random_cycles(void) {
#if defined(__i386__) || defined(__x86_64__)
    u32 low, high; __asm__ volatile("rdtsc" : "=a"(low), "=d"(high)); return low ^ (high << 20);
#elif defined(SDOS_RPI1)
    return *(volatile u32*)0x20003004U;                /* the system timer, 1 MHz */
#else
    u32 low, high; __asm__ volatile("mrrc p15,0,%0,%1,c14" : "=r"(low), "=r"(high)); return low ^ (high << 20);
#endif
}
static void random_wait(void) {
#if defined(__i386__) || defined(__x86_64__)
    u8 value; __asm__ volatile("inb $0x61,%0" : "=a"(value)); (void)value;
#else
    for (volatile unsigned i = 0; i < 40U; i++) {}
#endif
}
static u32 random_hardware(void) {
#if defined(__i386__) || defined(__x86_64__)
    static int support = -1;
    if (support < 0) { u32 a = 1, b, c = 0, d; __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); (void)b; (void)d; support = (c & (1U << 30)) != 0; }
    for (unsigned retry = 0; support && retry < 10U; retry++) {
        u32 value; u8 ok; __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ok) :: "cc");
        if (ok) return value;
    }
#endif
    return 0;
}
static void random_bytes(u8* out, usize size) {
    u32 fresh[16];
    if (!random_ready) for (unsigned round = 0; round < 64U; round++) {
        for (unsigned i = 0; i < 8U; i++) { random_wait(); fresh[i] = random_cycles(); fresh[8 + i] = random_hardware(); }
        random_absorb(fresh, 16);
    }
    random_ready = 1;
    for (unsigned i = 0; i < 8U; i++) fresh[i] = random_hardware();
    fresh[8] = random_cycles(); fresh[9] = task_millis(); fresh[10] = (u32)(usize)out; fresh[11] = (u32)size;
    random_absorb(fresh, 12);
    u32 key[8], number = 0; usize at = 0;
    random_chacha(random_key, ++random_block_number, fresh);
    for (unsigned i = 0; i < 8U; i++) { random_key[i] = fresh[i]; key[i] = fresh[8 + i]; }
    while (at < size) {
        random_chacha(key, number++, fresh);
        for (unsigned i = 0; i < 64U && at < size; i++) out[at++] = (u8)(fresh[i / 4U] >> (i % 4U * 8U));
    }
    for (unsigned i = 0; i < 16U; i++) ((volatile u32*)fresh)[i] = 0;
    for (unsigned i = 0; i < 8U; i++) ((volatile u32*)key)[i] = 0;
}
#endif
