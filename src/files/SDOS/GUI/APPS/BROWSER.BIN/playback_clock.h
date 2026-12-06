#ifndef SDOS_BROWSER_PLAYBACK_CLOCK_H
#define SDOS_BROWSER_PLAYBACK_CLOCK_H
#include "types.h"

typedef unsigned long long PlaybackCycles;

/* Saturating 64/32 division without a hosted libgcc dependency on i686. */
static u32 playback_divide(PlaybackCycles value, u32 divisor) {
    u32 high=(u32)(value>>32), low=(u32)value;
    if(!divisor || high>=divisor) return 0xffffffffU;
    for(u32 bit=0;bit<32U;bit++) {
        u32 carry=high>>31;
        high=(high<<1)|(low>>31); low<<=1;
        if(carry || high>=divisor) {high-=divisor;low|=1U;}
    }
    return low;
}

static u32 playback_scale(u32 value,u32 from,u32 to) {
    return from ? playback_divide((PlaybackCycles)value*to,from) : 0U;
}

struct PlaybackTimeline {
    u32 milliseconds;
    u32 last_tick;
    int started;
};

static void playback_seek(struct PlaybackTimeline* clock,u32 position,u32 now) {
    clock->milliseconds=position;clock->last_tick=now;clock->started=1;
}

static void playback_tick(struct PlaybackTimeline* clock,u32 now) {
    if(clock->started) {
        u32 elapsed=now-clock->last_tick;
        clock->milliseconds=elapsed>0xffffffffU-clock->milliseconds ?
                            0xffffffffU : clock->milliseconds+elapsed;
    }
    clock->last_tick=now;clock->started=1;
}

static u32 playback_audio_position(u32 start,u32 submitted,u32 queued,u32 rate) {
    u32 played=submitted>queued ? submitted-queued : 0U;
    u32 elapsed=playback_scale(played,rate,1000U);
    return elapsed>0xffffffffU-start ? 0xffffffffU : start+elapsed;
}
#endif
