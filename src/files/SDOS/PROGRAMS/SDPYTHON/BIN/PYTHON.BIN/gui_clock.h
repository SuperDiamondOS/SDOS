#ifndef SDPY_GUI_CLOCK_H
#define SDPY_GUI_CLOCK_H
#define PY_CLOCK_UNAVAILABLE 0xffffffffU
struct PyGuiClock {
    unsigned phase, milliseconds, last_second, cycles_per_ms;
    unsigned long long last_cycle, edge, edge_gap, last_poll;
};
unsigned py_clock_divide(unsigned long long value,unsigned divisor);
unsigned py_clock_sample(struct PyGuiClock*,unsigned long long cycle,unsigned rtc_second);
#endif
