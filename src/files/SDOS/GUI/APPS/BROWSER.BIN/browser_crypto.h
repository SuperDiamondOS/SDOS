/* Older kernels have a predictable /dev/urandom, so Web Crypto does not use it.
   RDRAND (the CPU's conditioned hardware DRBG) is used when present. Without
   it (QEMU's default CPUs, pre-2012 x86, every ARM board) crypto.getRandomValues
   and randomUUID used to throw, which broke ordinary pages such as Cloudflare
   Turnstile. Fallback: a SipHash-2-4 generator keyed from timing jitter
   (cycle counter / loop-count races against the millisecond clock), re-stirred
   on every request and ratcheted after every output, with a one-time console
   warning. Weaker than hardware RNG; do not generate long-term keys there. */
#define BROWSER_RANDOM_LIMIT 65536U
static u8* browser_random_buffer;
static int browser_rdrand_support=-1;
static int browser_rdrand_supported(void) {
#if defined(__i386__) || defined(__x86_64__)
    if(browser_rdrand_support<0){
        unsigned a,b,c,d;
        __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1U),"c"(0U));
        browser_rdrand_support=(c&(1U<<30))!=0;
    }
    return browser_rdrand_support;
#else
    return 0;
#endif
}
typedef unsigned long long browser_u64;
#define BROWSER_ROTL(x,b) (((x)<<(b))|((x)>>(64-(b))))
#define BROWSER_SIPROUND do{v0+=v1;v1=BROWSER_ROTL(v1,13);v1^=v0;v0=BROWSER_ROTL(v0,32);v2+=v3;v3=BROWSER_ROTL(v3,16);v3^=v2;\
    v0+=v3;v3=BROWSER_ROTL(v3,21);v3^=v0;v2+=v1;v1=BROWSER_ROTL(v1,17);v1^=v2;v2=BROWSER_ROTL(v2,32);}while(0)
static browser_u64 browser_sip(const browser_u64 key[2],const browser_u64* m,unsigned n) {
    browser_u64 v0=key[0]^0x736f6d6570736575ULL,v1=key[1]^0x646f72616e646f6dULL,
                v2=key[0]^0x6c7967656e657261ULL,v3=key[1]^0x7465646279746573ULL;
    for(unsigned i=0;i<=n;i++){browser_u64 w=i<n?m[i]:(browser_u64)n<<59;v3^=w;BROWSER_SIPROUND;BROWSER_SIPROUND;v0^=w;}
    v2^=0xffU;BROWSER_SIPROUND;BROWSER_SIPROUND;BROWSER_SIPROUND;BROWSER_SIPROUND;
    return v0^v1^v2^v3;
}
static browser_u64 browser_cycles(void) {
#if defined(__i386__) || defined(__x86_64__)
    u32 lo,hi;__asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));return ((browser_u64)hi<<32)|lo;
#else
    return 0;
#endif
}
static browser_u64 browser_jitter_key[2],browser_jitter_count;
static int browser_jitter_ready;
/* One jitter sample: spin until the millisecond clock ticks, recording how far
   the loop got and the cycle counter; both race the clock interrupt. */
static browser_u64 browser_jitter_sample(void) {
    u32 start=js_kernel->uptime_ms?js_kernel->uptime_ms():0;browser_u64 spins=0;
    while(js_kernel->uptime_ms&&js_kernel->uptime_ms()==start&&spins<4000000ULL)spins++;
    return (spins<<32)^browser_cycles()^start;
}
static void browser_jitter_stir(unsigned samples) {
    browser_u64 m[8];volatile u32 here=0;
    for(unsigned round=0;round<samples;round++){
        for(unsigned i=0;i<6;i++)m[i]=browser_jitter_sample();
        m[6]=(browser_u64)(usize)&here^((browser_u64)(usize)js_kernel<<20);m[7]=++browser_jitter_count;
        browser_jitter_key[0]^=browser_sip(browser_jitter_key,m,8);
        browser_jitter_key[1]+=browser_sip(browser_jitter_key,m,8);
    }
    (void)here;
}
static int browser_random_word(u32* out) {
#if defined(__i386__) || defined(__x86_64__)
    if(browser_rdrand_supported())for(unsigned attempt=0;attempt<10;attempt++){
        unsigned char ready;u32 word;
        __asm__ volatile("rdrand %0; setc %1":"=r"(word),"=qm"(ready)::"cc");
        if(ready){*out=word;return 0;}
    }
#endif
    if(!browser_jitter_ready){
        /* ~24 clock ticks of jitter (about 24-50 ms once per browser run). */
        browser_jitter_stir(4);browser_jitter_ready=1;
        bd_log("warn","No hardware RNG (RDRAND): crypto.getRandomValues uses a timing-jitter generator.");
    }
    browser_u64 m[3]={++browser_jitter_count,browser_cycles(),browser_jitter_key[1]};
    browser_u64 value=browser_sip(browser_jitter_key,m,3);
    m[0]=~m[0];browser_jitter_key[0]^=browser_sip(browser_jitter_key,m,3);   /* Ratchet. */
    *out=(u32)(value^(value>>32));return 0;
}
static int browser_random_supported(void) {return 1;}
static void browser_random_clear(void) {
    if(!browser_random_buffer)return;
    volatile u8* p=browser_random_buffer;for(unsigned i=0;i<BROWSER_RANDOM_LIMIT;i++)p[i]=0;
    js_kernel->mem_free(browser_random_buffer);browser_random_buffer=0;
}
static int browser_random_reply(const double* numbers,usize count,struct WebReply* reply) {
    if(count!=1||!numbers||!(numbers[0]>=0&&numbers[0]<=BROWSER_RANDOM_LIMIT)||numbers[0]!=(usize)numbers[0])return -1;
    usize size=(usize)numbers[0];
    if(size){
        if(!browser_random_supported())return -1;
        if(!browser_random_buffer)browser_random_buffer=js_kernel->mem_alloc(BROWSER_RANDOM_LIMIT);
        if(!browser_random_buffer)return -1;
        /* Fallback path: mix fresh timing into the key on every request
           without waiting for a clock tick (pages call this many times). */
        if(!browser_rdrand_supported()&&browser_jitter_ready){
            browser_u64 m[2]={browser_cycles(),js_kernel->uptime_ms?js_kernel->uptime_ms():0};
            browser_jitter_key[1]^=browser_sip(browser_jitter_key,m,2);
        }
        for(usize offset=0;offset<size;){
            u32 word;if(browser_random_word(&word)){browser_random_clear();return -1;}
            for(unsigned i=0;i<4&&offset<size;i++,offset++)browser_random_buffer[offset]=(u8)(word>>(i*8));
        }
    }
    reply->kind=3;reply->data=browser_random_buffer;reply->length=size;return 0;
}
