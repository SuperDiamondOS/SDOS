#ifndef SDOS_SI_DMA_H
#define SDOS_SI_DMA_H
#define RADEON_DMA_REGION (2U*1024U*1024U)
#define RADEON_DMA_RING_BYTES 65536U
#define RADEON_DMA_FENCE 0x10000U
#define RADEON_DMA_SURFACE 0x20000U
#define RADEON_DMA_SURFACE_BYTES 0x100000U
#define RADEON_DMA_SCRATCH 0x120000U
typedef unsigned long long RadeonAddress;
/* All memory offsets are relative to a reserved VRAM region, never CPU RAM.
   The command encoder cannot submit arbitrary register writes or user packets. */
struct RadeonDmaIo {
    void* opaque;
    unsigned (*reg_read)(void*,unsigned);
    void (*reg_write)(void*,unsigned,unsigned);
    unsigned (*mem_read)(void*,unsigned);
    void (*mem_write)(void*,unsigned,unsigned);
    void (*sync)(void*,unsigned,unsigned);
    void (*delay_us)(void*,unsigned);
};
struct RadeonDma {
    struct RadeonDmaIo io;
    RadeonAddress base;
    unsigned saved[10],wptr,queued,sequence,submissions,filled_bytes,copied_bytes;
    unsigned observed_fence,rptr,status;
    int active,failed;
};
enum { RADEON_DMA_OK=0,RADEON_DMA_INVALID=-1,RADEON_DMA_BUSY=-2,
       RADEON_DMA_TRANSLATED=-3,RADEON_DMA_TIMEOUT=-4,RADEON_DMA_VERIFY=-5 };
int radeon_dma_start(struct RadeonDma*,const struct RadeonDmaIo*,RadeonAddress);
int radeon_dma_fill(struct RadeonDma*,unsigned offset,unsigned bytes,unsigned color);
int radeon_dma_copy(struct RadeonDma*,unsigned to,unsigned from,unsigned bytes);
int radeon_dma_finish(struct RadeonDma*);
int radeon_dma_test(struct RadeonDma*);
int radeon_dma_stop(struct RadeonDma*);
#endif
