#include "routerspot.h"
/* Match the Wi-Fi driver's fail-closed hardware entropy policy. No clock seed. */
int rs_random(u8* out,usize n){
    rs_zero(out,n);
#if defined(SDOS_ARM32)
    return -1;
#else
    u8* begin=out;usize total=n;
    u32 a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    if(!(c&(1U<<30)))return -1;
    while(n){
        u32 value=0;u8 ok=0;
        for(u32 i=0;i<100&&!ok;i++)__asm__ volatile("rdrand %0; setc %1":"=r"(value),"=qm"(ok));
        if(!ok){rs_zero(begin,total);rs_zero(&value,sizeof(value));return -1;}
        usize take=n<4?n:4;rs_copy(out,&value,take);out+=take;n-=take;rs_zero(&value,sizeof(value));
    }
    return 0;
#endif
}
