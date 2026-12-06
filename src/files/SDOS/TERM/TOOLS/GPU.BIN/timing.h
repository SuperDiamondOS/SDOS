#ifndef SDOS_GPU_TIMING_H
#define SDOS_GPU_TIMING_H
struct GpuTiming {
    unsigned last, animation_ms, sample_start, frames, fps10;
    int started, ready;
};
static inline void gpu_timing_start(struct GpuTiming* t,unsigned now) {
    *t=(struct GpuTiming){0};t->last=t->sample_start=now;t->started=1;
}
static inline unsigned gpu_animation_tick(struct GpuTiming* t,unsigned now) {
    unsigned delta=now-t->last;t->last=now;
    /* A blocked driver should not teleport the demo across the window. */
    if(delta>100U)delta=100U;
    t->animation_ms+=delta;return t->animation_ms;
}
static inline void gpu_frame_presented(struct GpuTiming* t,unsigned now) {
    unsigned elapsed=now-t->sample_start;
    t->frames++;
    if(elapsed>=1000U) {
        /* Bound multiplication even after an unusually long scheduler pause. */
        t->fps10=t->frames<=429496U?t->frames*10000U/elapsed:0;
        t->frames=0;t->sample_start=now;t->ready=1;
    }
}
static inline void gpu_fps_text(const struct GpuTiming* t,char out[16]) {
    unsigned n=t->fps10/10U,i=0;char digits[10];char* p=out;
    *p++='F';*p++='P';*p++='S';*p++=':';*p++=' ';
    if(!t->ready){*p++='-';*p++='-';*p=0;return;}
    do {digits[i++]=(char)('0'+n%10U);n/=10U;}while(n);
    while(i)*p++=digits[--i];
    *p++='.';*p++=(char)('0'+t->fps10%10U);*p=0;
}
#endif
