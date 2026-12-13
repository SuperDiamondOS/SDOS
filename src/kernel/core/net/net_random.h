#ifndef SDOS_NET_RANDOM_H
#define SDOS_NET_RANDOM_H
/* Driver libraries link no kernel RNG. Seed SipHash-2-4 keys from every local
   source (RDRAND only when present, cycle counter, MAC, clocks), keep stirring
   with frame arrival timing, and ratchet the key after every output. */
typedef unsigned long long net_u64;
#define NET_ROTL(x,b) (((x)<<(b))|((x)>>(64-(b))))
#define NET_SIPROUND do{v0+=v1;v1=NET_ROTL(v1,13);v1^=v0;v0=NET_ROTL(v0,32);v2+=v3;v3=NET_ROTL(v3,16);v3^=v2;\
    v0+=v3;v3=NET_ROTL(v3,21);v3^=v0;v2+=v1;v1=NET_ROTL(v1,17);v1^=v2;v2=NET_ROTL(v2,32);}while(0)
static net_u64 net_rng_key[2],net_rng_pool[2],net_rng_count;
static int net_rng_ready;
static net_u64 net_sip(const net_u64 key[2],const net_u64* m,unsigned n) {
    net_u64 v0=key[0]^0x736f6d6570736575ULL,v1=key[1]^0x646f72616e646f6dULL,
            v2=key[0]^0x6c7967656e657261ULL,v3=key[1]^0x7465646279746573ULL;
    for(unsigned i=0;i<=n;i++){net_u64 w=i<n?m[i]:(net_u64)n<<59;v3^=w;NET_SIPROUND;NET_SIPROUND;v0^=w;}
    v2^=0xffU;NET_SIPROUND;NET_SIPROUND;NET_SIPROUND;NET_SIPROUND;
    return v0^v1^v2^v3;
}
static net_u64 net_cycles(void) {
#if defined(__i386__)||defined(__x86_64__)
    u32 lo,hi;__asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));return ((net_u64)hi<<32)|lo;
#elif defined(SDOS_ARM32)
    return virt_ticks();
#else
    return 0;
#endif
}
static int net_rdrand(net_u64* out) {
#if defined(__i386__)||defined(__x86_64__)
    static int support=-1;
    if(support<0){u32 a=1,b,c,d;__asm__ volatile("cpuid":"+a"(a),"=b"(b),"=c"(c),"=d"(d));(void)b;(void)d;support=!!(c&(1U<<30));}
    for(unsigned retry=0;support&&retry<10;retry++) {
        u32 value;u8 ok;__asm__ volatile("rdrand %0; setc %1":"=r"(value),"=qm"(ok)::"cc");
        if(ok){*out=((*out)<<32)^value^net_cycles();return 1;}
    }
#endif
    (void)out;return 0;
}
static void net_random_stir(u32 event) {
    net_rng_pool[0]^=net_cycles()^((net_u64)event<<32);net_rng_pool[1]+=net_rng_pool[0];
    net_rng_pool[0]=NET_ROTL(net_rng_pool[0],13)^net_rng_pool[1];net_rng_pool[1]=NET_ROTL(net_rng_pool[1],32);
}
static net_u64 net_random64(void) {
    if(!net_rng_ready) {
        static const net_u64 iv[2]={0x53444f532d6e6574ULL,0x72616e646f6d2d31ULL};
        net_u64 m[16];unsigned n=0;volatile u32 here=0;
        m[n++]=net_cycles();
        for(unsigned i=0;i<8;i++){m[n]=0;if(net_rdrand(&m[n])&&net_rdrand(&m[n]))n++;}
        m[n++]=((net_u64)tcp_now()<<32)^((net_u64)g_net.rx_packets<<16)^g_net.tx_packets;
        m[n++]=((net_u64)read_be32(g_net.mac)<<16)^read_be16(g_net.mac+4)^((net_u64)read_be32(g_net.ip)<<40);
        m[n++]=((net_u64)(usize)&here<<24)^(net_u64)(usize)&g_net;
        m[n++]=net_rng_pool[0];m[n++]=net_rng_pool[1];m[n++]=net_cycles();(void)here;
        net_rng_key[0]=net_sip(iv,m,n);net_rng_key[1]=net_sip(net_rng_key,m,n);net_rng_ready=1;
    }
    net_u64 m[4]={++net_rng_count,net_cycles(),net_rng_pool[0],net_rng_pool[1]^((net_u64)tcp_now()<<32)};
    net_u64 out=net_sip(net_rng_key,m,4);
    m[0]=~m[0];net_rng_key[0]^=net_sip(net_rng_key,m,4);
    if(net_rdrand(&m[1]))net_rng_key[1]^=m[1];
    return out;
}
static u32 net_random32(void){return (u32)net_random64();}
#endif
