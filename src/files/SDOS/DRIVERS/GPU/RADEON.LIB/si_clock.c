/* The engine clock. The values are what the card's own BIOS (its table SetEngineClock) writes
   for each speed of its own PowerPlay table. Nothing is calculated here, so there is no speed
   that is not in this list. */
#include "si_clock.h"
#define SPLL 0x600U
#define SPLL_2 0x604U
#define SPLL_3 0x608U
#define SPLL_STATUS 0x614U
#define POST_DIVIDER 0x07f00000U
#define VOLTAGE_PINS 0x60108040U
#define VOLTAGE_900 0x40000040U
static const unsigned timing_regs[4]={0x27b0,0x2774,0x2778,0x2808};
static const struct Speed {unsigned mhz,post,feedback,timing[4];} speeds[]={
    {300,0x00400000,0x100b1c70,{0x08080808,0x0a0a0404,0x060c070d,0x00018c63}},
    {400,0x00400000,0x100ed090,{0x0b0b0b0b,0x0e0e0505,0x08100912,0x00018c64}},
    {650,0x00200000,0x100c0970,{0x13131313,0x17170808,0x0d1c101f,0x00018c67}},
};
#define SPEEDS (sizeof(speeds)/sizeof(*speeds))
static unsigned rd(const struct RadeonDmaIo* io,unsigned r){return io->reg_read(io->opaque,r);}
static void wr(const struct RadeonDmaIo* io,unsigned r,unsigned v){io->reg_write(io->opaque,r,v);}
static const struct Speed* find(unsigned mhz){for(unsigned i=0;i<SPEEDS;i++)if(speeds[i].mhz==mhz)return &speeds[i];return 0;}
unsigned radeon_clock_now(const struct RadeonDmaIo* io) {
    unsigned post=rd(io,SPLL)&POST_DIVIDER,feedback=rd(io,SPLL_3);
    for(unsigned i=0;i<SPEEDS;i++)if(speeds[i].post==post && speeds[i].feedback==feedback)return speeds[i].mhz;
    return 0;
}
unsigned radeon_clock_temperature(const struct RadeonDmaIo* io){return (rd(io,0x714)>>9)&511U;}
/* The values above are for one chip with one kind of memory at 900 mV: is it this one? */
static int known(const struct RadeonDmaIo* io) {
    const struct Speed* s=find(radeon_clock_now(io));unsigned leakage=(rd(io,0x174)>>4)&0x3ff;
    if(!s || (rd(io,SPLL)&~POST_DIVIDER)!=0x80000000U || (rd(io,SPLL_2)&0x1ff)!=1)return 0;
    if((rd(io,0x7a8)&VOLTAGE_PINS)!=VOLTAGE_900 || leakage<=0x27d || leakage>0x2d0)return 0;
    if(rd(io,0x2bb8)!=0x00584bc1U || rd(io,0x2760)!=0x000012a9U)return 0;
    for(unsigned i=0;i<4;i++)if(rd(io,timing_regs[i])!=s->timing[i])return 0;
    return 1;
}
static int changed(const struct RadeonDmaIo* io) {
    for(unsigned i=0;i<2000;i++){if(rd(io,SPLL_STATUS)&2)return 0;io->delay_us(io->opaque,5);}
    return -1;
}
static int request(const struct RadeonDmaIo* io,unsigned bit) {
    wr(io,SPLL_2,rd(io,SPLL_2)|bit);int rc=changed(io);wr(io,SPLL_2,rd(io,SPLL_2)&~bit);return rc;
}
static int pll(const struct RadeonDmaIo* io,const struct Speed* s) {
    wr(io,SPLL,rd(io,SPLL)|8U);                          /* run from the crystal meanwhile */
    int rc=request(io,1U<<23);
    if(rc){wr(io,SPLL,rd(io,SPLL)&~8U);return rc;}       /* nothing has changed yet */
    wr(io,0x620,rd(io,0x620)&~3U);
    wr(io,SPLL,rd(io,SPLL)&0xf80ffc0bU);
    wr(io,SPLL_3,s->feedback);
    rc=request(io,1U<<24);
    wr(io,SPLL_2,rd(io,SPLL_2)|(1U<<27));wr(io,SPLL_2,rd(io,SPLL_2)&~(1U<<27));(void)rd(io,SPLL_STATUS);
    wr(io,SPLL,(rd(io,SPLL)&0xf80fffffU)|s->post);
    if(request(io,1U<<23))rc=-1;
    if(rc)return rc;                                     /* stays on the slow crystal: safe */
    wr(io,SPLL,rd(io,SPLL)&~8U);
    return request(io,1U<<23);
}
int radeon_clock_set(const struct RadeonDmaIo* io,unsigned mhz) {
    const struct Speed* s=find(mhz);unsigned now=radeon_clock_now(io);
    if(!s)return RADEON_CLOCK_NOT_A_SPEED;
    if(now==mhz)return 0;
    if(!known(io))return RADEON_CLOCK_OTHER_CARD;
    if(rd(io,0x8010)&0x80000000U)return RADEON_CLOCK_BUSY;
    /* The memory's waiting times are counted in engine clocks: they are never too short. */
    if(mhz>now)for(unsigned i=0;i<4;i++)wr(io,timing_regs[i],s->timing[i]);
    if(pll(io,s))return RADEON_CLOCK_NO_LOCK;
    if(mhz<now)for(unsigned i=0;i<4;i++)wr(io,timing_regs[i],s->timing[i]);
    io->delay_us(io->opaque,100);
    return radeon_clock_now(io)==mhz?0:RADEON_CLOCK_NO_LOCK;
}
