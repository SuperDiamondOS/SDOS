#ifndef SDOS_BCM2835_H
#define SDOS_BCM2835_H
#include "types.h"
static inline void bcm_barrier(void) {
    u32 zero=0;__asm__ volatile("mcr p15,0,%0,c7,c10,5"::"r"(zero):"memory");
}
static inline u32 bcm_read(u32 address){bcm_barrier();return *(volatile u32*)(usize)address;}
static inline void bcm_write(u32 address,u32 value){bcm_barrier();*(volatile u32*)(usize)address=value;}
static inline u32 bcm_time(void){return bcm_read(0x20003004);}
static inline void bcm_delay(u32 us){u32 start=bcm_time();while((u32)(bcm_time()-start)<us){}}
static inline int bcm_mailbox(volatile u32* message) {
    u32 value=(u32)(usize)message|8U,start=bcm_time();
    while(bcm_read(0x2000b898)&0x80000000U)if((u32)(bcm_time()-start)>1000000)return -1;
    bcm_write(0x2000b8a0,value);
    while((u32)(bcm_time()-start)<1000000) {
        if(!(bcm_read(0x2000b898)&0x40000000U)&&bcm_read(0x2000b880)==value) {
            bcm_barrier();return message[1]==0x80000000U?0:-1;
        }
    }
    return -1;
}
static inline u32 bcm_clock(u32 id) {
    volatile u32 msg[8] __attribute__((aligned(16)))={32,0,0x30002,8,0,id,0,0};
    return bcm_mailbox(msg)?0:msg[6];
}
#endif
