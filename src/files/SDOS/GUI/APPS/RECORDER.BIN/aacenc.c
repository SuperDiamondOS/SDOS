#include "aacenc.h"
#include "aac_tables.h"

#define HALF 1024               /* values of a frame */
#define POINTS 512              /* of the complex Fourier transform inside */
#define BANDS 45                /* up to 19.5 kHz */
#define ZERO_LEVEL 100
static const u16 band_start[BANDS+1]={0,4,8,12,16,20,24,28,32,36,40,48,56,64,72,80,88,96,108,120,132,144,160,176,196,216,240,264,
    292,320,352,384,416,448,480,512,544,576,608,640,672,704,736,768,800,832};
struct AacEnc {
    struct EncMemory memory;
    float window[HALF],turn_re[POINTS],turn_im[POINTS],root_re[POINTS/2],root_im[POINTS/2],step[256];   /* step: 2^(-3n/16) */
    u16 order[POINTS];
    float before[2][HALF],in[2*HALF],re[POINTS],im[POINTS],value[2][HALF],power[2][HALF];
    int level[2][HALF],scale[2][BANDS],base[2][BANDS];
    u8 book[2][BANDS];
};
struct Out {u8* data;u32 at,acc;int count;};
static void put(struct Out* o,u32 v,int bits) {
    while(bits>16){bits-=16;put(o,v>>bits&0xffffU,16);}
    if(!bits)return;
    o->acc=o->acc<<bits|(v&((1U<<bits)-1U));o->count+=bits;
    while(o->count>=8){o->count-=8;if(o->at<AAC_MAX_BYTES)o->data[o->at++]=(u8)(o->acc>>o->count);}
}
static float root(float v) {
    if(v<=0)return 0;
    union {float f;u32 i;} u={v};
    u.i=(u.i>>1)+0x1fbc0000U;float r=u.f;
    for(int i=0;i<3;i++)r=0.5f*(r+v/r);
    return r;
}
/* Sine and cosine of x in 0..pi/2 (series). */
static void angle(double x,double* s,double* c) {
    double xx=x*x,ts=x,tc=1;*s=x;*c=1;
    for(int i=1;i<12;i++){tc*=-xx/((2*i-1)*(2*i));ts*=-xx/((2*i)*(2*i+1));*c+=tc;*s+=ts;}
}
#define PI 3.14159265358979323846
struct AacEnc* aacenc_open(const struct EncMemory* memory) {
    struct AacEnc* e=memory->get(sizeof(*e));if(!e)return 0;
    for(usize i=0;i<sizeof(*e);i++)((u8*)e)[i]=0;
    e->memory=*memory;double s,c;
    for(int i=0;i<HALF;i++){angle(PI/(2*HALF)*(i+0.5)/2,&s,&c);e->window[i]=(float)(2*s*c);}       /* sin(2a) */
    for(int i=0;i<POINTS;i++){angle(2*PI/(2*HALF)*(i+0.125),&s,&c);e->turn_re[i]=(float)c;e->turn_im[i]=(float)-s;}
    for(int i=0;i<POINTS/2;i++) {
        double a=2*PI*i/POINTS;int back=a>PI/2;angle(back?PI-a:a,&s,&c);
        e->root_re[i]=(float)(back?-c:c);e->root_im[i]=(float)-s;
    }
    for(int i=0;i<POINTS;i++){int r=0;for(int b=0;b<9;b++)if(i>>b&1)r|=256>>b;e->order[i]=(u16)r;}
    double part=0.87812608018664974155;                     /* 2^(-3/16) */
    double v=1;for(int i=0;i<256;i++){e->step[i]=(float)v;v*=part;}
    return e;
}
void aacenc_close(struct AacEnc* e){if(e)e->memory.free(e);}

/* in[2048], windowed, becomes 1024 frequencies: 2 * sum in[n] cos(2 pi/2048 (n+512.5)(k+0.5)). */
static void spectrum(struct AacEnc* e,float* out) {
    const float* x=e->in;enum {N=2*HALF,Q=N/4};
    for(int n=0;n<POINTS;n++) {
        float a,b;
        if(n<POINTS/2){a=-x[3*Q-1-2*n]-x[3*Q+2*n];b=x[Q-1-2*n]-x[Q+2*n];}
        else{a=x[2*n-Q]-x[3*Q-1-2*n];b=-x[Q+2*n]-x[5*Q-1-2*n];}
        float c=e->turn_re[n],s=e->turn_im[n];int at=e->order[n];
        /* a: the folded value 2n, b: the one 1023-2n */
        e->re[at]=a*c-b*s;e->im[at]=a*s+b*c;
    }
    for(int half=1;half<POINTS;half*=2)for(int k=0;k<half;k++) {
        float wr=e->root_re[k*(POINTS/2/half)],wi=e->root_im[k*(POINTS/2/half)];
        for(int i=k;i<POINTS;i+=2*half) {
            int j=i+half;float tr=e->re[j]*wr-e->im[j]*wi,ti=e->re[j]*wi+e->im[j]*wr;
            e->re[j]=e->re[i]-tr;e->im[j]=e->im[i]-ti;e->re[i]+=tr;e->im[i]+=ti;
        }
    }
    for(int k=0;k<POINTS;k++) {
        float c=e->turn_re[k],s=e->turn_im[k],r=e->re[k]*c-e->im[k]*s,i=e->re[k]*s+e->im[k]*c;
        out[2*k]=2*r;out[HALF-1-2*k]=-2*i;
    }
}
/* How coarse each band may be: the noise stays a fixed distance below the sound of the band, more so where
   the ear is good, and never goes below what nobody hears. */
static void choose_scales(struct AacEnc* e,int ch) {
    const float* x=e->value[ch];float* power=e->power[ch];
    for(int b=0;b<BANDS;b++) {
        int from=band_start[b],to=band_start[b+1],n=to-from;float energy=0,mean=0,top=0;
        for(int i=from;i<to;i++) {
            float v=x[i]<0?-x[i]:x[i],r=root(v);power[i]=root(v*r);     /* |x|^(3/4) */
            energy+=v*v;mean+=r;if(v>top)top=v;
        }
        energy/=(float)n;mean/=(float)n;
        float below=b<10?250.0f:b<20?160.0f:b<30?80.0f:b<38?30.0f:14.0f,noise=energy/below;
        if(noise<900.0f)noise=900.0f;                       /* values here are about 32 times samples */
        if(top*top<noise*3){e->base[ch][b]=-1;continue;}    /* not worth anything */
        /* noise = (16/9)/12 * sqrt|x| * q^1.5, q = 2^((scale-100)/4) */
        float target=noise*6.75f/(mean>0.001f?mean:0.001f);int s=0;
        while(target>=1.29683955f&&s<200){target*=0.77110541f;s++;}     /* 2^(3/8) for each step */
        s+=ZERO_LEVEL;
        /* no level above 8191 */
        float largest=root(top*root(top));
        while(s<250&&largest*e->step[s-ZERO_LEVEL]>=8000.0f)s++;
        e->base[ch][b]=s;
    }
}
static int take(int v){return v<0?-v:v;}
static int escape_bits(int v){int n=4;while(v>>(n+1))n++;return n-4+1+n;}
static int band_bits(const int* q,int n,int book) {
    int bits=0;const u8* len=aac_lengths[book-1];
    if(book<=4)for(int i=0;i<n;i+=4) {
        if(book<=2)bits+=len[27*q[i]+9*q[i+1]+3*q[i+2]+q[i+3]+40];
        else bits+=len[27*take(q[i])+9*take(q[i+1])+3*take(q[i+2])+take(q[i+3])]+!!q[i]+!!q[i+1]+!!q[i+2]+!!q[i+3];
    } else for(int i=0;i<n;i+=2) {
        int a=q[i],b=q[i+1];
        if(book<=6){bits+=len[9*a+b+40];continue;}
        int aa=take(a),bb=take(b);bits+=!!a+!!b;
        if(book<=8)bits+=len[8*aa+bb];
        else if(book<=10)bits+=len[13*aa+bb];
        else {
            if(aa>=16)bits+=escape_bits(aa);
            if(bb>=16)bits+=escape_bits(bb);
            bits+=len[17*(aa<16?aa:16)+(bb<16?bb:16)];
        }
    }
    return bits;
}
static void put_band(struct Out* o,const int* q,int n,int book) {
    const u8* len=aac_lengths[book-1];const u16* code=aac_codes[book-1];int wide=book<=4?4:2;
    for(int i=0;i<n;i+=wide) {
        int at=0,size=book<=2?3:book<=4?3:book<=6?9:book<=8?8:book<=10?13:17;
        for(int k=0;k<wide;k++) {
            int v=q[i+k];
            if(book>2&&book!=5&&book!=6){v=take(v);if(book==11&&v>16)v=16;}
            at=at*size+v;
        }
        if(book<=2||book==5||book==6){put(o,code[at+40],len[at+40]);continue;}
        put(o,code[at],len[at]);
        for(int k=0;k<wide;k++)if(q[i+k])put(o,q[i+k]<0,1);
        if(book==11)for(int k=0;k<2;k++) {
            int v=take(q[i+k]),b=4;if(v<16)continue;
            while(v>>(b+1))b++;
            for(int j=4;j<b;j++)put(o,1,1);
            put(o,0,1);put(o,(u32)v-(1U<<b),b);
        }
    }
}
/* Levels, scales and code books of one side; returns about how many bits they take. coarser: added to all scales. */
static int side(struct AacEnc* e,int ch,int coarser) {
    int last=-1,bits=0,cost[BANDS][12];
    for(int b=0;b<BANDS;b++) {
        int from=band_start[b],to=band_start[b+1],n=to-from,top=0,*q=e->level[ch]+from;
        int s=e->base[ch][b]<0?-1:e->base[ch][b]+coarser;
        if(s>250)s=250;
        if(s>=0&&last>=0){if(s>last+60)s=last+60;if(s<last-60)s=last-60;}
        if(s>=0){float f=e->step[s-ZERO_LEVEL];const float* x=e->value[ch]+from;const float* p=e->power[ch]+from;
            for(int i=0;i<n;i++){int v=(int)(p[i]*f+0.4054f);if(v>8191)v=8191;q[i]=x[i]<0?-v:v;if(v>top)top=v;}}
        if(!top){for(int i=0;i<n;i++)q[i]=0;s=-1;}
        e->scale[ch][b]=s;
        for(int k=0;k<12;k++)cost[b][k]=1000000;
        if(!top)cost[b][0]=0;
        for(int k=1;k<12;k++) {
            static const u16 most[12]={0,1,1,2,2,4,4,7,7,12,12,8191};
            if(top<=most[k]&&(top||k==1||k==5))cost[b][k]=band_bits(q,n,k);
        }
        if(s>=0){bits+=last>=0?aac_sf_bits[s-last+60]:1;last=s;}
    }
    /* The cheapest books: changing to another one costs 9 bits. */
    int sum[12];u8 from_book[BANDS][12];
    for(int k=0;k<12;k++)sum[k]=9+cost[0][k];
    for(int b=1;b<BANDS;b++) {
        int least=0;for(int k=1;k<12;k++)if(sum[k]<sum[least])least=k;
        int other=sum[least]+9;
        for(int k=0;k<12;k++) {
            if(sum[k]<=other)from_book[b][k]=(u8)k;else{from_book[b][k]=(u8)least;sum[k]=other;}
            sum[k]+=cost[b][k];if(sum[k]>100000000)sum[k]=100000000;
        }
    }
    int k=0;for(int i=1;i<12;i++)if(sum[i]<sum[k])k=i;
    bits+=sum[k];
    for(int b=BANDS-1;b>=0;b--){e->book[ch][b]=(u8)k;if(b)k=from_book[b][k];}
    return bits;
}
static void put_side(struct AacEnc* e,struct Out* o,int ch) {
    int first=ZERO_LEVEL;
    for(int b=0;b<BANDS;b++)if(e->book[ch][b]&&e->scale[ch][b]>=0){first=e->scale[ch][b];break;}
    put(o,(u32)first,8);
    for(int b=0;b<BANDS;) {
        int end=b+1;while(end<BANDS&&e->book[ch][end]==e->book[ch][b])end++;
        int n=end-b;put(o,e->book[ch][b],4);while(n>=31){put(o,31,5);n-=31;}
        put(o,(u32)n,5);b=end;
    }
    int last=first;
    for(int b=0;b<BANDS;b++)if(e->book[ch][b]) {
        int s=e->scale[ch][b]<0?last:e->scale[ch][b];         /* only zeros, inside a longer section */
        put(o,aac_sf_code[s-last+60],aac_sf_bits[s-last+60]);last=s;
    }
    put(o,0,3);                                             /* no pulses, noise shaping, gain control */
    for(int b=0;b<BANDS;b++)if(e->book[ch][b])put_band(o,e->level[ch]+band_start[b],band_start[b+1]-band_start[b],e->book[ch][b]);
}
int aacenc_frame(struct AacEnc* e,const short* samples,u8 out[AAC_MAX_BYTES]) {
    struct Out o={out,0,0,0};int quiet=1;
    for(int i=0;i<2*HALF&&quiet;i++)if(samples[i]||e->before[i&1][i>>1]!=0)quiet=0;
    if(!quiet)for(int ch=0;ch<2;ch++) {
        for(int i=0;i<HALF;i++) {
            float now=samples[2*i+ch];
            e->in[i]=e->before[ch][i]*e->window[i];e->in[HALF+i]=now*e->window[HALF-1-i];e->before[ch][i]=now;
        }
        spectrum(e,e->value[ch]);choose_scales(e,ch);
    }
    put(&o,1,3);put(&o,0,4);put(&o,1,1);put(&o,0,4);           /* two sides, long sine window */
    put(&o,quiet?0:BANDS,6);put(&o,0,1);put(&o,0,2);
    if(quiet)for(int ch=0;ch<2;ch++){put(&o,ZERO_LEVEL,8);put(&o,0,3);}
    else {
        for(int coarser=0;coarser<=150;coarser+=3)if(side(e,0,coarser)+side(e,1,coarser)<=6600)break;
        put_side(e,&o,0);put_side(e,&o,1);
    }
    put(&o,7,3);if(o.count)put(&o,0,8-o.count);
    return (int)o.at;
}
