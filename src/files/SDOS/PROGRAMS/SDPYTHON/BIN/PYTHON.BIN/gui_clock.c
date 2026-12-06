#include "gui_clock.h"

/* Saturating 64/32 division, without hosted libgcc helpers on i686. */
unsigned py_clock_divide(unsigned long long value,unsigned divisor) {
    unsigned high=(unsigned)(value>>32),low=(unsigned)value;
    if(!divisor || high>=divisor)return 0xffffffffU;
    for(unsigned bit=0;bit<32;bit++) {
        unsigned carry=high>>31;
        high=(high<<1)|(low>>31);low<<=1;
        if(carry || high>=divisor){high-=divisor;low|=1U;}
    }
    return low;
}
unsigned py_clock_sample(struct PyGuiClock* c,unsigned long long cycle,unsigned second) {
    if(c->phase==3) {
        unsigned elapsed=py_clock_divide(cycle-c->last_cycle,c->cycles_per_ms);
        c->milliseconds+=elapsed;
        c->last_cycle+=(unsigned long long)elapsed*c->cycles_per_ms;
    }
    if(second>=86400U)return c->phase==3?c->milliseconds:PY_CLOCK_UNAVAILABLE;
    unsigned long long gap=cycle-c->last_poll;
    if(!c->phase) {
        c->phase=1;c->last_second=second;c->edge=cycle;c->last_cycle=cycle;
    } else if(second!=c->last_second) {
        unsigned delta=(second+86400U-c->last_second)%86400U;
        unsigned long long period=cycle-c->edge;
        unsigned edge_window=py_clock_divide(period,20U);
        if(c->phase<3 && delta<=10U)c->milliseconds+=delta*1000U;
        /* Two well-observed RTC edges avoid calibrating on the partial first
           second, or on a long blocking-I/O gap. Wall-clock changes never
           move an already calibrated game clock backwards/forwards. */
        if(c->phase>=2 && delta==1U && gap<=edge_window && c->edge_gap<=edge_window) {
            unsigned frequency=py_clock_divide(period,1000U);
            if(frequency>=1000U && frequency<=100000000U) {
                if(c->phase<3){c->cycles_per_ms=frequency;c->last_cycle=cycle;}
                else c->cycles_per_ms=(c->cycles_per_ms*3U+frequency)/4U;
                c->phase=3;
            }
        }
        if(c->phase<3)c->phase=2;
        c->last_second=second;c->edge=cycle;c->edge_gap=gap;
    }
    c->last_poll=cycle;
    return c->milliseconds;
}
