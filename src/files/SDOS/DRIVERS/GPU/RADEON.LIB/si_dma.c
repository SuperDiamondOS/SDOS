/* Register/packet definitions follow AMD's MIT-licensed SI/NI Linux driver.
   See REFERENCE-LICENSE.txt and README.md for the exact upstream references. */
#include "si_dma.h"
#define RB_CNTL 0xd000U
#define RB_BASE 0xd004U
#define RB_RPTR 0xd008U
#define RB_WPTR 0xd00cU
#define DMA_STATUS 0xd034U
#define RING_DWORDS (RADEON_DMA_RING_BYTES/4U)
static const unsigned saved_regs[10]={RB_CNTL,RB_BASE,RB_RPTR,RB_WPTR,0xd01c,0xd020,0xd024,0xd02c,0xd044,0xd048};
static unsigned reg(struct RadeonDma* d,unsigned r){return d->io.reg_read(d->io.opaque,r);}
static void wr(struct RadeonDma* d,unsigned r,unsigned v){d->io.reg_write(d->io.opaque,r,v);}
static void emit(struct RadeonDma* d,unsigned word) {
    d->io.mem_write(d->io.opaque,d->wptr*4,word);
    d->wptr=(d->wptr+1)&(RING_DWORDS-1);d->queued++;
}
static int range(unsigned offset,unsigned size) {
    return size && !(offset&3) && !(size&3) && offset>=RADEON_DMA_SURFACE &&
        offset<=RADEON_DMA_REGION && size<=RADEON_DMA_REGION-offset;
}
int radeon_dma_start(struct RadeonDma* d,const struct RadeonDmaIo* io,RadeonAddress base) {
    if(!d || !io || !io->reg_read || !io->reg_write || !io->mem_read || !io->mem_write ||
       !io->sync || !io->delay_us || (base&255) || base>0x10000000000ULL-RADEON_DMA_REGION)return RADEON_DMA_INVALID;
    if(d->active)return RADEON_DMA_BUSY;
    unsigned char* p=(unsigned char*)d;for(unsigned i=0;i<sizeof(*d);i++)p[i]=0;
    d->io=*io;d->base=base;
    if(reg(d,RB_CNTL)&1U || reg(d,DMA_STATUS)==0xffffffffU || !(reg(d,DMA_STATUS)&1U))return RADEON_DMA_BUSY;
    /* Do not replace another driver's page tables or interpret its GPU VA. */
    if(reg(d,0x1410)&1U)return RADEON_DMA_TRANSLATED;
    for(unsigned i=0;i<10;i++)d->saved[i]=reg(d,saved_regs[i]);
    for(unsigned i=0;i<RADEON_DMA_RING_BYTES;i+=4)io->mem_write(io->opaque,i,0xf0000000U);
    io->mem_write(io->opaque,RADEON_DMA_FENCE,0);
    io->sync(io->opaque,0,RADEON_DMA_FENCE+4);
    wr(d,RB_CNTL,14U<<1);wr(d,RB_RPTR,0);wr(d,RB_WPTR,0);
    wr(d,0xd01c,(unsigned)((base+RADEON_DMA_FENCE+4)>>32));
    wr(d,0xd020,(unsigned)(base+RADEON_DMA_FENCE+4));
    wr(d,RB_BASE,(unsigned)(base>>8));
    wr(d,0xd024,0x80000000U); /* VMID zero, no indirect buffers. */
    wr(d,0xd02c,d->saved[7]&~0x1000001fU); /* Polling, little-endian, no IRQs. */
    wr(d,0xd044,0);wr(d,0xd048,0);
    wr(d,RB_CNTL,(14U<<1)|1U);(void)reg(d,RB_CNTL);d->active=1;
    return 0;
}
int radeon_dma_finish(struct RadeonDma* d) {
    if(!d || !d->active || d->failed)return RADEON_DMA_INVALID;
    if(!d->queued)return 0;
    unsigned seq=++d->sequence;if(!seq)seq=++d->sequence;
    RadeonAddress fence=d->base+RADEON_DMA_FENCE;
    emit(d,0x60000000U);emit(d,(unsigned)fence);emit(d,(unsigned)(fence>>32)&255U);emit(d,seq);
    while(d->wptr&7U)emit(d,0xf0000000U);
    d->io.sync(d->io.opaque,0,RADEON_DMA_RING_BYTES);
    wr(d,0x5480,1); /* HDP_MEM_COHERENCY_FLUSH_CNTL: CPU writes -> GPU. */
    wr(d,RB_WPTR,d->wptr*4);(void)reg(d,RB_WPTR);d->submissions++;
    for(unsigned i=0;i<2000;i++) {
        d->io.sync(d->io.opaque,RADEON_DMA_FENCE,4);
        d->observed_fence=d->io.mem_read(d->io.opaque,RADEON_DMA_FENCE);
        d->rptr=reg(d,RB_RPTR)&0x3fffcU;d->status=reg(d,DMA_STATUS);
        if(d->observed_fence==seq && d->rptr==d->wptr*4){d->queued=0;return 0;}
        d->io.delay_us(d->io.opaque,100);
    }
    d->failed=1;return RADEON_DMA_TIMEOUT;
}
static int reserve(struct RadeonDma* d,unsigned words) {
    if(!d || !d->active || d->failed)return RADEON_DMA_INVALID;
    if(d->queued+words+12>=RING_DWORDS)return radeon_dma_finish(d);
    return 0;
}
int radeon_dma_fill(struct RadeonDma* d,unsigned offset,unsigned bytes,unsigned color) {
    if(!range(offset,bytes))return RADEON_DMA_INVALID;
    while(bytes) {
        unsigned n=bytes>0xffff8U?0xffff8U:bytes;
        int rc=reserve(d,4);if(rc)return rc;RadeonAddress a=d->base+offset;
        emit(d,0xd0000000U|(n/4));emit(d,(unsigned)a);emit(d,color);emit(d,(unsigned)(a>>32)<<16);
        d->filled_bytes+=n;offset+=n;bytes-=n;
    }
    return 0;
}
int radeon_dma_copy(struct RadeonDma* d,unsigned to,unsigned from,unsigned bytes) {
    if(!range(to,bytes) || !range(from,bytes) || (to<from+bytes && from<to+bytes))return RADEON_DMA_INVALID;
    while(bytes) {
        unsigned n=bytes>0xffff8U?0xffff8U:bytes;
        int rc=reserve(d,5);if(rc)return rc;RadeonAddress a=d->base+to,b=d->base+from;
        emit(d,0x34000000U|n);emit(d,(unsigned)a);emit(d,(unsigned)b);
        emit(d,(unsigned)(a>>32)&255);emit(d,(unsigned)(b>>32)&255);
        d->copied_bytes+=n;to+=n;from+=n;bytes-=n;
    }
    return 0;
}
int radeon_dma_test(struct RadeonDma* d) {
    if(!d || !d->active || d->failed)return RADEON_DMA_INVALID;
    const unsigned source=RADEON_DMA_SURFACE,dest=RADEON_DMA_SCRATCH;
    for(unsigned i=0;i<4096;i+=4){d->io.mem_write(d->io.opaque,source+i,0);d->io.mem_write(d->io.opaque,dest+i,0);}
    d->io.sync(d->io.opaque,source,4096);d->io.sync(d->io.opaque,dest,4096);
    int rc=radeon_dma_fill(d,source,4096,0x5aa59669U);
    if(!rc)rc=radeon_dma_fill(d,source+128,256,0x1234cdefU);
    if(!rc)rc=radeon_dma_copy(d,dest,source,4096);
    if(!rc)rc=radeon_dma_finish(d);
    if(rc)return rc;
    d->io.sync(d->io.opaque,source,4096);d->io.sync(d->io.opaque,dest,4096);
    for(unsigned i=0;i<4096;i+=4) {
        unsigned expected=i>=128 && i<384?0x1234cdefU:0x5aa59669U;
        if(d->io.mem_read(d->io.opaque,source+i)!=expected || d->io.mem_read(d->io.opaque,dest+i)!=expected){d->failed=1;return RADEON_DMA_VERIFY;}
    }
    return 0;
}
int radeon_dma_stop(struct RadeonDma* d) {
    if(!d || !d->active)return 0;
    int rc=d->failed?RADEON_DMA_TIMEOUT:radeon_dma_finish(d);
    wr(d,RB_CNTL,reg(d,RB_CNTL)&~1U);wr(d,0xd024,0);
    for(unsigned i=0;i<2000;i++) {
        unsigned status=reg(d,DMA_STATUS);
        if(status!=0xffffffffU && (status&1U)) {
            for(unsigned j=1;j<10;j++)wr(d,saved_regs[j],d->saved[j]);
            wr(d,RB_CNTL,d->saved[0]);d->active=0;return rc;
        }
        d->io.delay_us(d->io.opaque,100);
    }
    d->failed=1;return RADEON_DMA_TIMEOUT;
}
