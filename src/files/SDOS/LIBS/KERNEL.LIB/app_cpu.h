#ifndef SDOS_APP_CPU_H
#define SDOS_APP_CPU_H
#ifdef SDOS_ARM32
int sdos_context_save(void** state) __attribute__((returns_twice));
void sdos_context_restore(void** state,int value) __attribute__((noreturn));
#else
#define sdos_context_save(state) __builtin_setjmp(state)
#define sdos_context_restore(state,value) __builtin_longjmp(state,value)
#endif
/* Only timing/idle hints belong here. Device access goes through KernelApi. */
static inline unsigned long long sdos_cycles(void) {
    unsigned lo,hi;
#if defined(SDOS_RPI1)
    volatile unsigned* timer=(volatile unsigned*)0x20003004;
    unsigned again;do {hi=timer[1];lo=timer[0];again=timer[1];}while(hi!=again);
#elif defined(SDOS_ARM32)
    __asm__ volatile("mrrc p15,0,%0,%1,c14":"=r"(lo),"=r"(hi));
#else
    __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
#endif
    return ((unsigned long long)hi<<32)|lo;
}
static inline void sdos_cpu_relax(void) {
#if defined(SDOS_RPI1)
    __asm__ volatile("nop");
#elif defined(SDOS_ARM32)
    __asm__ volatile("yield");
#else
    __asm__ volatile("pause");
#endif
}
#endif
