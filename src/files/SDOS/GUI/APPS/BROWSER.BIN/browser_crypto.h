/* Web Crypto must not use the deterministic /dev/urandom testing device.
   RDRAND is the CPU's conditioned hardware DRBG; unsupported hardware fails
   closed rather than silently returning predictable bytes. */
#define BROWSER_RANDOM_LIMIT 65536U
static u8* browser_random_buffer;
static int browser_random_supported(void) {
#if defined(__i386__) || defined(__x86_64__)
    unsigned a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1U),"c"(0U));
    return (c&(1U<<30))!=0;
#else
    return 0;
#endif
}
static int browser_random_word(u32* out) {
#if defined(__i386__) || defined(__x86_64__)
    for(unsigned attempt=0;attempt<10;attempt++){
        unsigned char ready;u32 word;
        __asm__ volatile("rdrand %0; setc %1":"=r"(word),"=qm"(ready)::"cc");
        if(ready){*out=word;return 0;}
    }
#else
    (void)out;
#endif
    return -1;
}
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
        for(usize offset=0;offset<size;){
            u32 word;if(browser_random_word(&word)){browser_random_clear();return -1;}
            for(unsigned i=0;i<4&&offset<size;i++,offset++)browser_random_buffer[offset]=(u8)(word>>(i*8));
        }
    }
    reply->kind=3;reply->data=browser_random_buffer;reply->length=size;return 0;
}
