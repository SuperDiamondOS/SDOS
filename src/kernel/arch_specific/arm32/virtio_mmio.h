#ifndef SDOS_VIRTIO_MMIO_H
#define SDOS_VIRTIO_MMIO_H
#include "types.h"

#define VQ_SIZE 64U
struct VirtDesc {u32 low,high,length;u16 flags,next;};
struct VirtUsed {u32 id,length;};
struct VirtQueue {
    struct VirtDesc desc[VQ_SIZE] __attribute__((aligned(16)));
    struct {volatile u16 flags,index;u16 ring[VQ_SIZE],event;} avail;
    struct {volatile u16 flags,index;volatile struct VirtUsed ring[VQ_SIZE];u16 event;} used __attribute__((aligned(4)));
    volatile u32* regs;
    u16 consumed;
    u16 number;
};
#ifdef SDOS_VIRTIO_HOST_TEST
#include "virtio_cpu_mock.h"
#else
static inline void virt_barrier(void){__asm__ volatile("dmb sy":::"memory");}
static inline u32 virt_ticks(void){u32 lo,hi;__asm__ volatile("mrrc p15,0,%0,%1,c14":"=r"(lo),"=r"(hi));return lo;}
static inline u32 virt_frequency(void){u32 n;__asm__ volatile("mrc p15,0,%0,c14,c0,0":"=r"(n));return n;}
#endif
static inline int virt_reset(volatile u32* r) {
    r[0x70/4]=0;virt_barrier();u32 start=virt_ticks(),limit=virt_frequency();
    while(r[0x70/4])if((u32)(virt_ticks()-start)>limit)return -1;
    return 0;
}
static inline int virt_begin(u32 base,u32 device) {
    volatile u32* r=(volatile u32*)(usize)base;
    if(!base||r[0]!=0x74726976||r[1]!=2||r[2]!=device||virt_reset(r))return -1;
    r[0x70/4]=1;r[0x70/4]=3;
    r[0x14/4]=1;if(!(r[0x10/4]&1U))return -1;
    r[0x24/4]=0;r[0x20/4]=0;r[0x24/4]=1;r[0x20/4]=1;
    r[0x70/4]=11;virt_barrier();return (r[0x70/4]&8)?0:-1;
}
static inline int virt_queue(struct VirtQueue* q,u32 base,u16 number) {
    u8* p=(u8*)q;for(usize i=0;i<sizeof(*q);i++)p[i]=0;
    q->regs=(volatile u32*)(usize)base;q->number=number;
    volatile u32* r=q->regs;r[0x30/4]=number;
    if(r[0x44/4]||r[0x34/4]<VQ_SIZE)return -1;
    q->avail.flags=1; /* Polling, no interrupt delivery required. */
    r[0x38/4]=VQ_SIZE;
    r[0x80/4]=(u32)(usize)q->desc;r[0x84/4]=0;
    r[0x90/4]=(u32)(usize)&q->avail;r[0x94/4]=0;
    r[0xa0/4]=(u32)(usize)&q->used;r[0xa4/4]=0;
    virt_barrier();r[0x44/4]=1;return 0;
}
static inline void virt_desc(struct VirtQueue* q,u16 i,const void* p,u32 size,u16 flags,u16 next) {
    q->desc[i]=(struct VirtDesc){(u32)(usize)p,0,size,flags,next};
}
static inline void virt_offer(struct VirtQueue* q,u16 head) {
    u16 index=q->avail.index;q->avail.ring[index%VQ_SIZE]=head;
    virt_barrier();q->avail.index=(u16)(index+1);virt_barrier();
}
static inline void virt_notify(struct VirtQueue* q){
    q->regs[0x50/4]=q->number;
#ifdef SDOS_VIRTIO_HOST_TEST
    virt_test_notify(q);
#endif
}
static inline int virt_pop(struct VirtQueue* q,u32* id,u32* length) {
    u16 end=q->used.index;virt_barrier();
    if(end==q->consumed)return 0;
    if((u16)(end-q->consumed)>VQ_SIZE)return -1;
    volatile struct VirtUsed* u=&q->used.ring[q->consumed%VQ_SIZE];
    *id=u->id;*length=u->length;if(*id>=VQ_SIZE)return -1;
    q->consumed++;q->regs[0x64/4]=q->regs[0x60/4]&3;return 1;
}
static inline int virt_wait(struct VirtQueue* q,u32* length) {
    u32 start=virt_ticks(),limit=virt_frequency()*2U,id=0;int result;
    do {
        result=virt_pop(q,&id,length);
        if(result>0)return id==0?0:-1;
        if(result<0)break;
    }while((u32)(virt_ticks()-start)<limit);
    /* Persistent queue/buffers remain reserved even if a broken device does
       not complete reset. Never put outstanding DMA on a caller's stack. */
    (void)virt_reset(q->regs);return -1;
}
#endif
