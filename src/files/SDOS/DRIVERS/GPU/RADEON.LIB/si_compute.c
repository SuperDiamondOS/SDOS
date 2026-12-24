/* Hainan/GFX6 command processor and GCN compute rendering. Register and
   packet meanings follow AMD's SI driver and Mesa; see vendor metadata. */
#include "si_compute.h"
#include "triangle_shader.h"
#define CP_HALT 0x15000000U
#define CP_ME 0x86d8U
#define CP_WPTR 0xc114U
#define CP_RPTR 0x8700U
#define CP_CNTL 0xc104U
#define RING_WORDS (RADEON_DMA_RING_BYTES/4)
#define PACKET(op,count) (0xc0000000U|((count)<<16)|((op)<<8))
static const unsigned saved_regs[]={
    CP_ME,CP_CNTL,0xc100,0xc10c,0xc110,0x8540,0x85bc,0x85c8,
    0x8704,0xc1fc,0xc1a8,0x8760,0x8764,0x98f8,0x8c00,0x913c,
    0xb82c,0xb858,0xb85c,0xb854,0xb860
};
static unsigned reg(struct RadeonCompute* c,unsigned r){return c->io.reg_read(c->io.opaque,r);}
static void wr(struct RadeonCompute* c,unsigned r,unsigned v){c->io.reg_write(c->io.opaque,r,v);}
static void emit(struct RadeonCompute* c,unsigned v) {
    c->io.mem_write(c->io.opaque,c->wptr*4,v);c->wptr=(c->wptr+1)&(RING_WORDS-1);
}
static void sh(struct RadeonCompute* c,unsigned r,unsigned v) {
    emit(c,PACKET(0x76,1)|2);emit(c,(r-0xb000)/4);emit(c,v);
}
/* Gives the ring to the card; the end of the work is c->sequence in the fence. */
static void give(struct RadeonCompute* c,int shader) {
    if(shader) {
        emit(c,PACKET(0x46,0)|2);emit(c,7U|(4U<<8)); /* CS_PARTIAL_FLUSH */
        emit(c,PACKET(0x43,3)|2);emit(c,(1U<<18)|(1U<<22)|(1U<<23));
        emit(c,0xffffffffU);emit(c,0);emit(c,10);
    }
    unsigned seq=++c->sequence;RadeonAddress fence=c->base+RADEON_DMA_FENCE;
    /* WRITE_DATA through the ME, with confirmation; no interrupt generation. */
    emit(c,PACKET(0x37,3));emit(c,(5U<<8)|(1U<<20));
    emit(c,(unsigned)fence);emit(c,(unsigned)(fence>>32));emit(c,seq);
    while(c->wptr&7)emit(c,0x80000000U); /* Single-DWORD type-2 NOP. */
    c->io.sync(c->io.opaque,0,RADEON_DMA_RING_BYTES);
    wr(c,0x5480,1);wr(c,CP_WPTR,c->wptr);c->submissions++;
}
static int submit(struct RadeonCompute* c,int shader) {
    if(!c->active || c->failed)return -1;
    give(c,shader);unsigned seq=c->sequence;
    for(unsigned i=0;i<10000;i++) {
        c->io.sync(c->io.opaque,RADEON_DMA_FENCE,4);
        c->fence=c->io.mem_read(c->io.opaque,RADEON_DMA_FENCE);
        c->rptr=reg(c,CP_RPTR)&(RING_WORDS-1);
        if(c->fence==seq && c->rptr==c->wptr)return 0;
        c->io.delay_us(c->io.opaque,i<400?5:100);
    }
    c->failed=1;return -31;
}
static void firmware(struct RadeonCompute* c,unsigned address,unsigned data,const unsigned char* bytes) {
    wr(c,address,0);
    for(unsigned i=0;i<8576;i+=4) {
        unsigned v=((unsigned)bytes[i]<<24)|((unsigned)bytes[i+1]<<16)|((unsigned)bytes[i+2]<<8)|bytes[i+3];
        wr(c,data,v);
    }
    wr(c,address,0);
}
int radeon_compute_start(struct RadeonCompute* c,const struct RadeonDmaIo* io,RadeonAddress base,
                         const unsigned char* pfp,const unsigned char* me,const unsigned char* ce) {
    if(!c || !io || !io->reg_read || !io->reg_write || !io->mem_read || !io->mem_write ||
       !io->sync || !io->delay_us || !pfp || !me || !ce || (base&255) || base>0x10000000000ULL-RADEON_DMA_REGION)return -1;
    if(c->active)return -2;
    unsigned char* p=(unsigned char*)c;for(unsigned i=0;i<sizeof(*c);i++)p[i]=0;
    c->io=*io;c->base=base;
    if((reg(c,CP_ME)&CP_HALT)!=CP_HALT || reg(c,CP_CNTL) || (reg(c,0x8010)&0x80000000U) ||
       reg(c,0x8010)==0xffffffffU || (reg(c,0x1410)&1))return -30;
    for(unsigned i=0;i<sizeof(saved_regs)/sizeof(*saved_regs);i++)c->saved[i]=reg(c,saved_regs[i]);
    c->active=1;
    /* Offscreen compute only: preserve the firmware-initialized memory
       controller and Intel display. Never perform a whole-GPU reset. */
    wr(c,CP_ME,CP_HALT);wr(c,0xc1a8,0);wr(c,0x8540,0);
    firmware(c,0xc150,0xc154,pfp);firmware(c,0xc168,0xc16c,ce);firmware(c,0xc15c,0xc160,me);
    wr(c,0xc158,0);wr(c,0x85bc,0);wr(c,0x85c8,0);wr(c,0x8704,0);wr(c,0xc1fc,0);
    wr(c,0x8760,0x2b16);wr(c,0x8764,0x6030);wr(c,0x98f8,0x02010001);
    wr(c,0x8c00,0);wr(c,0x913c,4);
    for(unsigned i=0;i<RADEON_DMA_RING_BYTES;i+=8){io->mem_write(io->opaque,i,PACKET(0x10,0));io->mem_write(io->opaque,i+4,0);}
    io->mem_write(io->opaque,RADEON_DMA_FENCE,0);
    for(unsigned i=0;i<sizeof(radeon_triangle_shader)/4;i++)io->mem_write(io->opaque,RADEON_SHADER_CODE+i*4,radeon_triangle_shader[i]);
    io->sync(io->opaque,0,RADEON_DMA_REGION);
    unsigned ctl=13U|(9U<<8)|(1U<<27);
    wr(c,CP_CNTL,ctl|(1U<<31));wr(c,CP_WPTR,0);
    wr(c,0xc10c,(unsigned)(base+RADEON_DMA_FENCE+4));wr(c,0xc110,(unsigned)((base+RADEON_DMA_FENCE+4)>>32));
    io->delay_us(io->opaque,1000);wr(c,CP_CNTL,ctl);wr(c,0xc100,(unsigned)(base>>8));
    emit(c,PACKET(0x44,5));emit(c,1);emit(c,0);emit(c,7);emit(c,1U<<16);emit(c,0);emit(c,0);
    emit(c,PACKET(0x11,2));emit(c,3);emit(c,0xc000);emit(c,0xe000);
    wr(c,CP_ME,0);
    int rc=submit(c,0);if(rc)return rc;
    emit(c,PACKET(0x28,1));emit(c,0x80000000);emit(c,0x80000000);
    sh(c,0xb82c,0x190);sh(c,0xb858,0xffffffffU);sh(c,0xb85c,0xffffffffU);
    sh(c,0xb860,0);sh(c,0xb854,0);
    return submit(c,0);
}
int radeon_compute_frame(struct RadeonCompute* c,unsigned w,unsigned h,const struct RadeonTriangle* triangles,unsigned count,unsigned background) {
    if(!c || !c->active || c->failed || !w || !h || w>1024 || h>1024 || w*h>RADEON_DMA_SURFACE_BYTES/4 ||
       count>RADEON_SHADER_TRIANGLES || (count && !triangles))return -1;
    for(unsigned i=0;i<count;i++) {
        for(unsigned j=0;j<9;j++)if(triangles[i].xyz[j]<-65536 || triangles[i].xyz[j]>65536)return -1;
        const unsigned* words=(const unsigned*)&triangles[i];
        for(unsigned j=0;j<10;j++)c->io.mem_write(c->io.opaque,RADEON_SHADER_INPUT+i*40+j*4,words[j]);
    }
    c->io.sync(c->io.opaque,RADEON_SHADER_INPUT,count*40);
    emit(c,PACKET(0x43,3)|2);emit(c,(1U<<22)|(1U<<23)|(1U<<27)|(1U<<29));
    emit(c,0xffffffffU);emit(c,0);emit(c,10);
    sh(c,0xb810,0);sh(c,0xb814,0);sh(c,0xb818,0);
    sh(c,0xb81c,64);sh(c,0xb820,1);sh(c,0xb824,1);
    sh(c,0xb830,(unsigned)((c->base+RADEON_SHADER_CODE)>>8));
    sh(c,0xb834,(unsigned)((c->base+RADEON_SHADER_CODE)>>40));
    sh(c,0xb848,0x002f0085); /* LLVM: 23 VGPRs, 20 SGPRs, no scratch. */
    sh(c,0xb84c,(12U<<1)|(1U<<7)|(1U<<8));
    RadeonAddress surface=c->base+RADEON_DMA_SURFACE,input=c->base+RADEON_SHADER_INPUT;
    unsigned user[12]={(unsigned)surface,(unsigned)(surface>>32),w*h*4,0x00027000,
                       (unsigned)input,(unsigned)(input>>32),count*40,0x00027000,w,h,count,background};
    emit(c,PACKET(0x76,12)|2);emit(c,(0xb900-0xb000)/4);
    for(unsigned i=0;i<12;i++)emit(c,user[i]);
    emit(c,PACKET(0x15,3)|2);emit(c,(w+63)/64);emit(c,h);emit(c,1);emit(c,1U|(1U<<2));
    c->dispatches++;
    int rc=submit(c,1);if(!rc)c->io.sync(c->io.opaque,RADEON_DMA_SURFACE,w*h*4);
    return rc;
}
static int run(struct RadeonCompute* c,unsigned code,unsigned rsrc1,unsigned size,unsigned params,unsigned x,unsigned y) {
    if(!c || !c->active || c->failed || !x || !y || x>1024 || y>4096 || (code&255))return -1;
    emit(c,PACKET(0x43,3)|2);emit(c,(1U<<22)|(1U<<23)|(1U<<27)|(1U<<29));
    emit(c,0xffffffffU);emit(c,0);emit(c,10);
    sh(c,0xb810,0);sh(c,0xb814,0);sh(c,0xb818,0);
    sh(c,0xb81c,64);sh(c,0xb820,1);sh(c,0xb824,1);
    sh(c,0xb830,(unsigned)((c->base+code)>>8));sh(c,0xb834,(unsigned)((c->base+code)>>40));
    sh(c,0xb848,rsrc1);sh(c,0xb84c,(5U<<1)|(1U<<7)|(1U<<8));
    unsigned user[5]={(unsigned)c->base,(unsigned)(c->base>>32),size,0x00027000,params};
    emit(c,PACKET(0x76,5)|2);emit(c,(0xb900-0xb000)/4);
    for(unsigned i=0;i<5;i++)emit(c,user[i]);
    emit(c,PACKET(0x15,3)|2);emit(c,x);emit(c,y);emit(c,1);emit(c,1U|(1U<<2));
    c->dispatches++;return 0;
}
int radeon_compute_run(struct RadeonCompute* c,unsigned code,unsigned rsrc1,unsigned size,unsigned params,unsigned x,unsigned y) {
    int rc=run(c,code,rsrc1,size,params,x,y);return rc?rc:submit(c,1);
}
int radeon_compute_done(struct RadeonCompute* c,unsigned ticket) {
    if(!c || !c->active || c->failed)return -1;
    if((int)(c->fence-ticket)>=0)return 1;
    c->io.sync(c->io.opaque,RADEON_DMA_FENCE,4);
    c->fence=c->io.mem_read(c->io.opaque,RADEON_DMA_FENCE);
    return (int)(c->fence-ticket)>=0;
}
/* A few runs may wait in the ring: each takes less than 128 of its words. */
static int room(struct RadeonCompute* c) {
    if(c->sequence-c->fence<RADEON_COMPUTE_WAITING)return 0;
    for(unsigned i=0;;i++) {
        int rc=radeon_compute_done(c,c->sequence-RADEON_COMPUTE_WAITING+1);
        if(rc)return rc<0?rc:0;
        if(i>=20000){c->failed=1;return -31;}
        c->io.delay_us(c->io.opaque,50);
    }
}
int radeon_compute_begin(struct RadeonCompute* c,unsigned code,unsigned rsrc1,unsigned size,unsigned params,unsigned x,unsigned y,unsigned* ticket) {
    if(!c || !ticket || !c->active || c->failed)return -1;
    int rc=room(c);if(!rc)rc=run(c,code,rsrc1,size,params,x,y);
    if(rc)return rc;
    give(c,1);*ticket=c->sequence;return 0;
}
/* The command processor copies by itself (CP_DMA, confirmed writes). Unlike what a shader does,
   this goes through the page table of si_gart.c. */
#define COPY_MOST 0x1fff00U
int radeon_compute_copy(struct RadeonCompute* c,RadeonAddress from,RadeonAddress to,unsigned bytes,unsigned* ticket) {
    if(!c || !ticket || !c->active || c->failed || !bytes || bytes>16U*1024U*1024U || ((from|to|bytes)&3) ||
       from>0x10000000000ULL-bytes || to>0x10000000000ULL-bytes)return -1;
    int rc=room(c);if(rc)return rc;
    while(bytes) {
        unsigned n=bytes<COPY_MOST?bytes:COPY_MOST;
        emit(c,PACKET(0x41,4));emit(c,(unsigned)from);emit(c,(1U<<31)|(unsigned)(from>>32));  /* the next packet waits */
        emit(c,(unsigned)to);emit(c,(unsigned)(to>>32));emit(c,n);
        from+=n;to+=n;bytes-=n;
    }
    give(c,0);*ticket=c->sequence;return 0;
}
int radeon_compute_test(struct RadeonCompute* c) {
    int rc=radeon_compute_frame(c,64,64,0,0,0x004369ab);if(rc)return rc;
    for(unsigned i=0;i<4096;i++)if(c->io.mem_read(c->io.opaque,RADEON_DMA_SURFACE+i*4)!=0x004369ab)return -32;
    struct RadeonTriangle t[2]={{{-32768,-32768,32768,32768,-32768,32768,0,32768,32768},0xff},
                               {{-32768,-32768,-32768,32768,-32768,-32768,0,32768,-32768},0xff0000}};
    for(unsigned order=0;order<2;order++) {
        rc=radeon_compute_frame(c,64,64,t,2,0x004369ab);if(rc)return rc;
        if(c->io.mem_read(c->io.opaque,RADEON_DMA_SURFACE+(32*64+32)*4)!=0xff0000 ||
           c->io.mem_read(c->io.opaque,RADEON_DMA_SURFACE)!=0x004369ab)return -32;
        struct RadeonTriangle swap=t[0];t[0]=t[1];t[1]=swap;
    }
    return 0;
}
int radeon_compute_stop(struct RadeonCompute* c) {
    if(!c || !c->active)return 0;
    wr(c,CP_ME,CP_HALT);
    for(unsigned n=0;n<10000;n++) {
        unsigned status=reg(c,0x8010);
        if(status!=0xffffffffU && !(status&0x80000000U)) {
            for(unsigned i=1;i<sizeof(saved_regs)/sizeof(*saved_regs);i++)wr(c,saved_regs[i],c->saved[i]);
            wr(c,CP_ME,c->saved[0]);c->active=0;return 0;
        }
        c->io.delay_us(c->io.opaque,100);
    }
    c->failed=1;return -33;
}
