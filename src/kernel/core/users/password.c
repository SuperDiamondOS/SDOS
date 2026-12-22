#include "password.h"
/* SHA-256 and PBKDF2-HMAC-SHA256. Tests compare published vectors and hashlib. */
struct Sha {u32 h[8],bytes;u8 block[64];};
__attribute__((weak)) void password_progress(void){}
static const u32 constants[64]={
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
/* One 64-byte block; a sign-in needs 1.2 million of them. w holds the block as
   16 numbers, with room for the 48 derived ones. */
#if defined(__i386__) || defined(__x86_64__)
/* In assembly because SDC keeps little in registers. The eight working values
   stay in memory at %0 and swap roles instead of moving; eax, ecx and edx are
   scratch, which leaves enough registers on i686. */
#define ROUND(a,b,c,d,e,f,g,h,w) \
    "movl " e "(%0),%%eax\n movl %%eax,%%edx\n rorl $14,%%edx\n xorl %%eax,%%edx\n rorl $5,%%edx\n xorl %%eax,%%edx\n rorl $6,%%edx\n" \
    "movl " f "(%0),%%ecx\n xorl " g "(%0),%%ecx\n andl %%eax,%%ecx\n xorl " g "(%0),%%ecx\n addl %%ecx,%%edx\n" \
    "addl " h "(%0),%%edx\n addl " w "(%1),%%edx\n addl %%edx," d "(%0)\n" \
    "movl " a "(%0),%%eax\n movl %%eax,%%ecx\n rorl $9,%%ecx\n xorl %%eax,%%ecx\n rorl $11,%%ecx\n xorl %%eax,%%ecx\n rorl $2,%%ecx\n addl %%ecx,%%edx\n" \
    "movl %%eax,%%ecx\n orl " b "(%0),%%ecx\n andl " c "(%0),%%ecx\n andl " b "(%0),%%eax\n orl %%ecx,%%eax\n addl %%eax,%%edx\n movl %%edx," h "(%0)\n"
/* The number at %0 from those 16, 15, 7 and 2 places before it. */
#define DERIVE(w16,w15,w7,w2,w0) \
    "movl " w15 "(%0),%%eax\n movl %%eax,%%edx\n rorl $11,%%edx\n xorl %%eax,%%edx\n rorl $7,%%edx\n shrl $3,%%eax\n xorl %%eax,%%edx\n" \
    "addl " w16 "(%0),%%edx\n addl " w7 "(%0),%%edx\n" \
    "movl " w2 "(%0),%%eax\n movl %%eax,%%ecx\n rorl $2,%%ecx\n xorl %%eax,%%ecx\n rorl $17,%%ecx\n shrl $10,%%eax\n xorl %%eax,%%ecx\n addl %%ecx,%%edx\n movl %%edx," w0 "(%0)\n"
#define CONSTANT(at) "movl " at "(%1),%%eax\n addl %%eax," at "(%0)\n"
static void compress(u32 state[8],u32 w[64]){
    u32 v[8];int i;
    for(i=0;i<8;i++)v[i]=state[i];
    for(i=16;i<64;i+=4)__asm__ volatile(DERIVE("-64","-60","-28","-8","0") DERIVE("-60","-56","-24","-4","4")
        DERIVE("-56","-52","-20","0","8") DERIVE("-52","-48","-16","4","12")::"r"(w+i):"eax","ecx","edx","memory","cc");
    for(i=0;i<64;i+=8){
        __asm__ volatile(CONSTANT("0") CONSTANT("4") CONSTANT("8") CONSTANT("12") CONSTANT("16") CONSTANT("20") CONSTANT("24") CONSTANT("28")
            ::"r"(w+i),"r"(constants+i):"eax","memory","cc");
        __asm__ volatile(ROUND("0","4","8","12","16","20","24","28","0") ROUND("28","0","4","8","12","16","20","24","4")
            ROUND("24","28","0","4","8","12","16","20","8") ROUND("20","24","28","0","4","8","12","16","12")
            ROUND("16","20","24","28","0","4","8","12","16") ROUND("12","16","20","24","28","0","4","8","20")
            ROUND("8","12","16","20","24","28","0","4","24") ROUND("4","8","12","16","20","24","28","0","28")
            ::"r"(v),"r"(w+i):"eax","ecx","edx","memory","cc");
    }
    for(i=0;i<8;i++)state[i]+=v[i];
}
#else
#define ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
#define ROUND(a,b,c,d,e,f,g,h,i) \
    t=h+(ROR(e,6)^ROR(e,11)^ROR(e,25))+(g^(e&(f^g)))+constants[i]+w[i]; \
    d+=t;h=t+(ROR(a,2)^ROR(a,13)^ROR(a,22))+((a&b)|(c&(a|b)));
static void compress(u32 state[8],u32 w[64]){
    u32 x,y,t;
    for(int i=16;i<64;i++){x=w[i-15];y=w[i-2];w[i]=w[i-16]+(ROR(x,7)^ROR(x,18)^(x>>3))+w[i-7]+(ROR(y,17)^ROR(y,19)^(y>>10));}
    u32 a=state[0],b=state[1],c=state[2],d=state[3],e=state[4],f=state[5],g=state[6],h=state[7];
    for(int i=0;i<64;i+=8){
        ROUND(a,b,c,d,e,f,g,h,i) ROUND(h,a,b,c,d,e,f,g,i+1) ROUND(g,h,a,b,c,d,e,f,i+2) ROUND(f,g,h,a,b,c,d,e,i+3)
        ROUND(e,f,g,h,a,b,c,d,i+4) ROUND(d,e,f,g,h,a,b,c,i+5) ROUND(c,d,e,f,g,h,a,b,i+6) ROUND(b,c,d,e,f,g,h,a,i+7)
    }
    state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;state[4]+=e;state[5]+=f;state[6]+=g;state[7]+=h;
}
#endif
static void transform(struct Sha* s){
    u32 w[64];for(int i=0;i<16;i++){const u8* p=s->block+i*4;w[i]=(u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
    compress(s->h,w);
}
static struct Sha start(void){return(struct Sha){.h={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19}};}
static void add(struct Sha* s,const u8* p,u32 n){while(n--){s->block[s->bytes++&63]=*p++;if(!(s->bytes&63))transform(s);}}
static void finish(struct Sha* s,u8 out[32]){
    u32 bits=s->bytes*8;u8 x=128;add(s,&x,1);x=0;while((s->bytes&63)!=56)add(s,&x,1);
    u8 tail[8]={0,0,0,0,(u8)(bits>>24),(u8)(bits>>16),(u8)(bits>>8),(u8)bits};add(s,tail,8);
    for(int i=0;i<32;i++)out[i]=(u8)(s->h[i/4]>>(24-8*(i%4)));
}
static void hmac(const struct Sha* in,const struct Sha* outer,const u8* data,u32 n,u8 out[32]){
    struct Sha s=*in;add(&s,data,n);finish(&s,out);s=*outer;add(&s,out,32);finish(&s,out);
}
/* HMAC of the 32 bytes in u, replacing them. inner and outer already hold the
   key block, so each hash is one more block with fixed padding. */
static void again(const u32 inner[8],const u32 outer[8],u32 u[8],u32 w[64]){
    u32 state[8];int i;
    for(i=0;i<8;i++){w[i]=u[i];state[i]=inner[i];}
    w[8]=0x80000000;for(i=9;i<15;i++)w[i]=0;w[15]=96*8;
    compress(state,w);
    for(i=0;i<8;i++){w[i]=state[i];u[i]=outer[i];}
    w[8]=0x80000000;for(i=9;i<15;i++)w[i]=0;w[15]=96*8;
    compress(u,w);
}
void password_derive(const char* password,const u8 salt[16],u32 rounds,u8 out[32]){
    u8 key[64]={0},pad[64],u[32],first[20];u32 len=0;while(password[len])len++;
    if(len>64){struct Sha s=start();add(&s,(const u8*)password,len);finish(&s,key);}else for(u32 i=0;i<len;i++)key[i]=(u8)password[i];
    struct Sha inner=start(),outer=start();for(int i=0;i<64;i++)pad[i]=key[i]^0x36;add(&inner,pad,64);
    for(int i=0;i<64;i++)pad[i]=key[i]^0x5c;add(&outer,pad,64);
    for(int i=0;i<16;i++)first[i]=salt[i];first[16]=first[17]=first[18]=0;first[19]=1;
    hmac(&inner,&outer,first,20,u);
    u32 x[8],sum[8],w[64];
    for(int i=0;i<8;i++)sum[i]=x[i]=(u32)u[i*4]<<24|(u32)u[i*4+1]<<16|(u32)u[i*4+2]<<8|u[i*4+3];
    for(u32 n=1;n<rounds;n++){
        again(inner.h,outer.h,x,w);for(int i=0;i<8;i++)sum[i]^=x[i];
        if(!(n&511U))password_progress(); /* let the other programs run */
    }
    for(int i=0;i<32;i++)out[i]=(u8)(sum[i/4]>>(24-8*(i%4)));
    volatile u8* v=key;for(int i=0;i<64;i++)v[i]=0;
    v=(volatile u8*)&inner;for(usize i=0;i<sizeof(inner);i++)v[i]=0;
    v=(volatile u8*)&outer;for(usize i=0;i<sizeof(outer);i++)v[i]=0;
    v=pad;for(int i=0;i<64;i++)v[i]=0;
    v=(volatile u8*)w;for(usize i=0;i<sizeof(w);i++)v[i]=0;
    v=(volatile u8*)x;for(usize i=0;i<sizeof(x);i++)v[i]=0;
}
