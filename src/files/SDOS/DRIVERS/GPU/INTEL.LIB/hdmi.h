#ifndef SDOS_HASWELL_HDMI_H
#define SDOS_HASWELL_HDMI_H
#define HSW_ENABLE 0x80000000U
#define HSW_ACTIVE 0x40000000U
#define HSW_DDI_B 0x64100U
#define HSW_DDI_B_TRANSLATION 0x64ea8U /* HDMI translation slot 9 */
#define HSW_PORT_CLK_B 0x46104U
#define HSW_POWER 0x45404U
#define HSW_GMBUS0 0xc5100U
#define HSW_GMBUS1 0xc5104U
#define HSW_GMBUS2 0xc5108U
#define HSW_GMBUS3 0xc510cU
#define HSW_GGTT 0x200000U
#define HSW_GGTT_FLUSH 0x101008U
#define HSW_FRAME_BYTES (8U*1024U*1024U)
#define HSW_PAGES (HSW_FRAME_BYTES/4096U)

enum HswStatus {
    HSW_READY=0, HSW_NO_EDID=1, HSW_DDC_TIMEOUT=2, HSW_BAD_EDID=3,
    HSW_RESOURCE_BUSY=4, HSW_POWER_TIMEOUT=5, HSW_NO_MEMORY=6,
    HSW_GGTT_CONFLICT=7, HSW_CLOCK_TIMEOUT=8, HSW_PIPE_TIMEOUT=9,
    HSW_FRAME_TIMEOUT=10, HSW_STOP_TIMEOUT=11, HSW_MODE_UNSUPPORTED=12
};
struct HswMode { unsigned w,h,clock,ht,hs,he,vt,vs,ve,positive; };
static const struct HswMode hsw_modes[]={
    {640,480,25175,800,656,752,525,490,492,0},
    {800,600,40000,1056,840,968,628,601,605,3},
    {1024,768,65000,1344,1048,1184,806,771,777,0},
    {1280,720,74250,1650,1390,1430,750,725,730,3},
    {1920,1080,148500,2200,2008,2052,1125,1084,1089,3}
};
#define HSW_MODE_COUNT (sizeof(hsw_modes)/sizeof(hsw_modes[0]))

/* WRPLL's reference and feedback divisors are half-integers. Search only the
   documented 48..400 MHz reference / 2.4..4.8 GHz VCO / even post-divider range.
   Arithmetic stays 32-bit, including on the freestanding i686 target. */
static unsigned hsw_wrpll(unsigned khz) {
    unsigned best=0,error=~0U;
    for(unsigned r=14;r<=112;r++)for(unsigned n=2400*r/2700+1;n<=4800*r/2700;n++)
        for(unsigned p=2;p<=64;p+=2) {
            unsigned actual=540000U*n/(p*r),diff=actual>khz?actual-khz:khz-actual;
            if(diff<error){error=diff;best=0xb0000000U|(n<<16)|(p<<8)|r;}
        }
    return error<=khz/1000?best:0;
}
static int hsw_edid_valid(const unsigned char* edid) {
    static const unsigned char magic[]={0,255,255,255,255,255,255,0};
    unsigned sum=0;
    for(unsigned i=0;i<128;i++){sum+=edid[i];if(i<8&&edid[i]!=magic[i])return 0;}
    return !(sum&255)&&edid[18]==1&&(edid[20]&128);
}
static unsigned hsw_edid_modes(const unsigned char* e,const unsigned char* cea) {
    unsigned mask=0;
    if(e[35]&0x20)mask|=1;
    if(e[35]&1)mask|=2;
    if(e[36]&8)mask|=4;
    /* Detailed progressive timings, including exact blank/sync intervals. */
    for(unsigned k=54;k+18<=126;k+=18) {
        const unsigned char* d=e+k;
        unsigned clock=(d[0]|((unsigned)d[1]<<8))*10;
        unsigned w=d[2]|((unsigned)(d[4]&240)<<4),h=d[5]|((unsigned)(d[7]&240)<<4);
        unsigned ht=w+d[3]+((unsigned)(d[4]&15)<<8),vt=h+d[6]+((unsigned)(d[7]&15)<<8);
        for(unsigned i=0;i<HSW_MODE_COUNT;i++)if(clock==hsw_modes[i].clock&&w==hsw_modes[i].w&&
            h==hsw_modes[i].h&&ht==hsw_modes[i].ht&&vt==hsw_modes[i].vt&&!(d[17]&128))mask|=1U<<i;
    }
    if(cea&&cea[0]==2&&cea[2]>=4&&cea[2]<=127) {
        unsigned sum=0;for(unsigned i=0;i<128;i++)sum+=cea[i];
        if(!(sum&255))for(unsigned off=4;off<cea[2];) {
            unsigned tag=cea[off]>>5,n=cea[off]&31;
            if(off+1+n>cea[2])break;
            if(tag==2)for(unsigned j=1;j<=n;j++) {
                unsigned vic=cea[off+j]&127;
                if(vic==1)mask|=1;
                if(vic==4)mask|=8;
                if(vic==16)mask|=16;
            }
            off+=n+1;
        }
    }
    return mask;
}
#endif
