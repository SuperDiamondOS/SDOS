#include "sound_tap.h"
#include "kernel_api.h"

#define RING (1U<<18)            /* 5.4 seconds */
#define FORGOTTEN 30000U
#define SLACK 4800               /* 100 ms: so exact is what devices say about their queue */
typedef unsigned long long u64;
static struct {
    short* ring;                 /* silence wherever nothing was written since it was read */
    int task;
    u32 clock,last_read,lost;
    u64 now,next,read;           /* 48000ths of a second since START: the time, where writing and reading go on */
    struct SoundFormat format;
    u32 phase;int before[2],sample[2];
} tap;

static void end(void) {
    short* ring=tap.ring;tap.ring=0;
    if(ring)kernel_api_mem_free(ring);
}
static void tick(u32 ms) {
    tap.now+=(u64)(ms-tap.clock)*(SOUND_CAPTURE_RATE/1000U);tap.clock=ms;
}
int sound_tap_on(u32 ms) {
    if(tap.ring&&ms-tap.last_read>FORGOTTEN)end();
    return tap.ring!=0;
}
static usize scaled(usize frames,u32 rate){return frames/rate*SOUND_CAPTURE_RATE+frames%rate*SOUND_CAPTURE_RATE/rate;}
static int value(const u8* p,u32 bits){return bits==16?(short)((unsigned)p[0]|(unsigned)p[1]<<8):((int)p[0]-128)*256;}
static short limit(int v){return (short)(v<-32768?-32768:v>32767?32767:v);}
void sound_tap_write(const struct SoundFormat* f,const void* pcm,usize frames,usize queued,u32 ms) {
    if(!frames||!sound_tap_on(ms)||f->rate<1000||f->rate>384000||!f->channels||f->channels>8||(f->bits!=8&&f->bits!=16))return;
    tick(ms);
    /* Where it is heard. As long as that is about where the last piece ended, it follows that one. */
    u64 start=tap.next<tap.now?tap.now:tap.next;
    if(queued!=TAP_NEXT) {
        u64 last=tap.now+scaled(queued,f->rate),length=scaled(frames,f->rate);
        start=last>length?last-length:0;
        if(start<tap.read)start=tap.read;
        if(start<tap.next+SLACK&&tap.next<start+SLACK)start=tap.next;
    }
    if(start!=tap.next||f->rate!=tap.format.rate||f->channels!=tap.format.channels||f->bits!=tap.format.bits) {
        tap.next=start;tap.phase=0;tap.before[0]=tap.before[1]=tap.sample[0]=tap.sample[1]=0;tap.format=*f;
    }
    const u8* in=pcm;u32 bytes=f->bits/8U;
    for(usize i=0;i<frames;i++) {
        int v[8];for(u32 c=0;c<f->channels;c++,in+=bytes)v[c]=value(in,f->bits);
        int left=v[0],right=f->channels>1?v[1]:v[0];
        /* 4: two in front, two behind; from 5 on: left, right, centre, bass, the others in pairs. */
        if(f->channels==3||f->channels>=5){left+=v[2]/2;right+=v[2]/2;}
        for(u32 c=f->channels>=5?4:2;f->channels>=4&&c+1<f->channels;c+=2){left+=v[c]/2;right+=v[c+1]/2;}
        tap.before[0]=tap.sample[0];tap.before[1]=tap.sample[1];tap.sample[0]=limit(left);tap.sample[1]=limit(right);
        for(;tap.phase<SOUND_CAPTURE_RATE;tap.phase+=f->rate,tap.next++) {
            if(tap.next<tap.read)continue;
            if(tap.next-tap.read>=RING){tap.lost++;continue;}
            short* out=tap.ring+(u32)(tap.next&(RING-1))*2;int part=(int)(tap.phase/2);
            for(int c=0;c<2;c++)out[c]=(short)(tap.before[c]+(tap.sample[c]-tap.before[c])*part/(int)(SOUND_CAPTURE_RATE/2));
        }
        tap.phase-=SOUND_CAPTURE_RATE;
    }
}
u32 sound_tap_ahead(u32 ms) {
    if(!sound_tap_on(ms))return 0;
    tick(ms);return tap.next>tap.now?(u32)(tap.next-tap.now):0;
}
void sound_tap_stop(int played,u32 ms) {
    if(!sound_tap_on(ms))return;
    tick(ms);if(played||tap.next<=tap.now)return;
    for(u64 i=tap.now<tap.read?tap.read:tap.now;i<tap.next&&i-tap.read<RING;i++){short* s=tap.ring+(u32)(i&(RING-1))*2;s[0]=s[1]=0;}
    tap.next=tap.now;
}
int sound_tap_control(struct SoundCapture* r,int task,u32 ms) {
    if(!r||r->size!=sizeof(*r)||r->version!=SOUND_CAPTURE_VERSION)return -2;
    int on=sound_tap_on(ms);
    if(on&&tap.task!=task)return -3;
    if(r->operation==SOUND_CAPTURE_START) {
        if(!on) {
            short* ring=kernel_api_mem_alloc((usize)RING*4U);if(!ring)return -1;
            tap.ring=ring;
        }
        for(u32 i=0;i<RING*2U;i++)tap.ring[i]=0;
        tap.task=task;tap.clock=tap.last_read=ms;tap.lost=0;tap.now=tap.next=tap.read=0;tap.format=(struct SoundFormat){0,0,0};
        r->frames=r->lost=0;return 0;
    }
    if(!on)return -1;
    if(r->operation==SOUND_CAPTURE_STOP){end();return 0;}
    if(r->operation!=SOUND_CAPTURE_READ||(r->frames&&!r->samples))return -2;
    tick(ms);tap.last_read=ms;u32 n=0;
    for(;n<r->frames&&tap.read<tap.now;n++,tap.read++) {
        short* s=tap.ring+(u32)(tap.read&(RING-1))*2;
        r->samples[2*n]=s[0];r->samples[2*n+1]=s[1];s[0]=s[1]=0;
    }
    r->frames=n;r->lost=tap.lost;return 0;
}
