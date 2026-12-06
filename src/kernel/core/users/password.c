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
static u32 r(u32 x,int n){return(x>>n)|(x<<(32-n));}
static void transform(struct Sha* s){
    u32 w[64];for(int i=0;i<16;i++){const u8* p=s->block+i*4;w[i]=(u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
    for(int i=16;i<64;i++){u32 a=w[i-15],b=w[i-2];w[i]=w[i-16]+(r(a,7)^r(a,18)^(a>>3))+w[i-7]+(r(b,17)^r(b,19)^(b>>10));}
    u32 a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for(int i=0;i<64;i++){u32 t=h+(r(e,6)^r(e,11)^r(e,25))+((e&f)^(~e&g))+constants[i]+w[i];u32 t2=(r(a,2)^r(a,13)^r(a,22))+((a&b)^(a&c)^(b&c));h=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+t2;}
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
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
void password_derive(const char* password,const u8 salt[16],u32 rounds,u8 out[32]){
    u8 key[64]={0},pad[64],u[32],first[20];u32 len=0;while(password[len])len++;
    if(len>64){struct Sha s=start();add(&s,(const u8*)password,len);finish(&s,key);}else for(u32 i=0;i<len;i++)key[i]=(u8)password[i];
    struct Sha inner=start(),outer=start();for(int i=0;i<64;i++)pad[i]=key[i]^0x36;add(&inner,pad,64);
    for(int i=0;i<64;i++)pad[i]=key[i]^0x5c;add(&outer,pad,64);
    for(int i=0;i<16;i++)first[i]=salt[i];first[16]=first[17]=first[18]=0;first[19]=1;
    hmac(&inner,&outer,first,20,u);for(int i=0;i<32;i++)out[i]=u[i];
    for(u32 n=1;n<rounds;n++){
        hmac(&inner,&outer,u,32,u);for(int i=0;i<32;i++)out[i]^=u[i];
        if(!(n&4095U))password_progress();
    }
    volatile u8* v=key;for(int i=0;i<64;i++)v[i]=0;
    v=(volatile u8*)&inner;for(usize i=0;i<sizeof(inner);i++)v[i]=0;
    v=(volatile u8*)&outer;for(usize i=0;i<sizeof(outer);i++)v[i]=0;
}
