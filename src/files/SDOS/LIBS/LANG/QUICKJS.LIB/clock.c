#include "node_host.h"
#include "../../../PROGRAMS/SDPYTHON/BIN/PYTHON.BIN/gui_clock.c"
static struct PyGuiClock clock_state;
void node_clock_reset(void){unsigned char* p=(unsigned char*)&clock_state;for(unsigned i=0;i<sizeof(clock_state);i++)p[i]=0;}
unsigned node_milliseconds(void) {
    /* The clock chip cannot be read for about 2 ms of every second. */
    if(node_api && node_api->uptime_ms)return node_api->uptime_ms();
    unsigned second=PY_CLOCK_UNAVAILABLE;
    unsigned long long cycles=sdos_cycles();
    if(clock_state.phase<3 || cycles-clock_state.last_poll>=(unsigned long long)clock_state.cycles_per_ms*20U) {
        struct RtcDateTime rtc;
        if(node_api && node_api->rtc_get_time && !node_api->rtc_get_time(&rtc))
            second=((unsigned)rtc.hour*60+rtc.minute)*60+rtc.second;
    }
    return py_clock_sample(&clock_state,cycles,second);
}
