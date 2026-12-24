#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "si_compute.h"
#include "sdgl.h"
typedef unsigned uint4 __attribute__((vector_size(16)));
void render(uint4,uint4,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
static struct Mock {
    unsigned regs[0x10000/4],mem[RADEON_DMA_REGION/4],microcode,writes,elapsed;
    unsigned rptr,dispatches,flushes;
    RadeonAddress base;
    int stall,corrupt,busy;
} f;
/* Memory of the computer behind the page table, as CP_DMA sees it. */
#define WINDOW 0xf480000000ULL
static unsigned outside[1<<20],copies;static RadeonAddress next_from,next_to;
static unsigned char firmware[8576];
static unsigned offset_of(RadeonAddress addr,unsigned bytes) {
    assert(addr>=f.base && addr-f.base<=RADEON_DMA_REGION && bytes<=RADEON_DMA_REGION-(addr-f.base));
    assert(!(addr&3));return (unsigned)(addr-f.base);
}
unsigned raw_load(uint4 s,unsigned offset,unsigned soffset,unsigned aux) __asm__("llvm.amdgcn.raw.buffer.load.i32");
void raw_store(unsigned v,uint4 s,unsigned offset,unsigned soffset,unsigned aux) __asm__("llvm.amdgcn.raw.buffer.store.i32");
unsigned raw_load(uint4 s,unsigned offset,unsigned soffset,unsigned aux) {
    assert(!soffset && !aux && offset+4<=s[2]);
    return f.mem[offset_of(((RadeonAddress)s[1]<<32)|s[0],s[2])/4+offset/4];
}
void raw_store(unsigned v,uint4 s,unsigned offset,unsigned soffset,unsigned aux) {
    assert(!soffset && !aux && offset+4<=s[2]);
    f.mem[offset_of(((RadeonAddress)s[1]<<32)|s[0],s[2])/4+offset/4]=v;
}
static unsigned rd(void* p,unsigned r){assert(p==&f && !(r&3) && r<0x10000);return f.regs[r/4];}
static unsigned word(void){unsigned v=f.mem[f.rptr];f.rptr=(f.rptr+1)&16383;return v;}
static void execute(unsigned end) {
    unsigned guard=16384;
    while(f.rptr!=end) {
        assert(guard--);unsigned h=word();if(h==0x80000000)continue;
        assert((h>>30)==3);unsigned op=(h>>8)&255,n=((h>>16)&0x3fff)+1;
        unsigned payload[32];assert(n<=32);for(unsigned i=0;i<n;i++)payload[i]=word();
        if(op==0x76) {
            assert(h&2);unsigned at=0xb000+payload[0]*4;assert(at>=0xb800 && at+n*4<0xba00);
            for(unsigned i=1;i<n;i++)f.regs[(at+(i-1)*4)/4]=payload[i];
        } else if(op==0x37) {
            assert(n==4 && payload[0]==0x100500);
            unsigned at=offset_of(((RadeonAddress)payload[2]<<32)|payload[1],4);
            assert(at==RADEON_DMA_FENCE);f.mem[at/4]=payload[3];
        } else if(op==0x15) {
            assert((h&2) && n==4 && payload[2]==1 && payload[3]==5);
            assert(f.regs[0xb81c/4]==64 && f.regs[0xb820/4]==1 && f.regs[0xb824/4]==1);
            assert(f.regs[0xb848/4]==0x2f0085 && f.regs[0xb84c/4]==0x198);
            assert(((RadeonAddress)f.regs[0xb830/4]<<8)==f.base+RADEON_SHADER_CODE);
            unsigned* u=f.regs+0xb900/4;
            uint4 surface={u[0],u[1],u[2],u[3]},triangles={u[4],u[5],u[6],u[7]};
            assert(payload[0]==(u[8]+63)/64 && payload[1]==u[9]);
            /* This is a host reference execution of the same shader source,
               not evidence that a physical Radeon executed its machine code. */
            for(unsigned y=0;y<payload[1];y++)for(unsigned x=0;x<payload[0];x++)for(unsigned lane=0;lane<64;lane++)
                render(surface,triangles,u[8],u[9],u[10],u[11],x,y,lane);
            if(f.corrupt)f.mem[RADEON_DMA_SURFACE/4]^=1;
            f.dispatches++;
        } else if(op==0x43) {
            assert(n==4 && payload[1]==0xffffffffU && payload[2]==0);
            if(payload[0]&(1<<18))f.flushes++;
        } else if(op==0x46) {assert(n==1 && payload[0]==0x407);}
        else if(op==0x41) {
            RadeonAddress from=((RadeonAddress)(payload[1]&0xffff)<<32)|payload[0],to=((RadeonAddress)payload[3]<<32)|payload[2];
            assert(n==5 && (payload[1]&0xffff0000U)==0x80000000U && payload[4] && payload[4]<(1U<<21) && !((payload[4]|from|to)&3));
            if(next_from)assert(from==next_from && to==next_to);
            next_from=from+payload[4];next_to=to+payload[4];copies++;
            if(from>=f.base && from<f.base+RADEON_DMA_REGION && to>=WINDOW) {
                assert(to-WINDOW+payload[4]<=sizeof(outside));memcpy((char*)outside+(to-WINDOW),f.mem+offset_of(from,payload[4])/4,payload[4]);
            }
        } else assert(op==0x10 || op==0x11 || op==0x44 || op==0x28);
    }
    f.regs[0x8700/4]=end;
}
static void wr(void* p,unsigned r,unsigned v) {
    assert(p==&f && !(r&3) && r<0x10000);f.writes++;f.regs[r/4]=v;
    if(r==0xc154 || r==0xc160 || r==0xc16c){assert(v==0x12345678);f.microcode++;}
    if(r==0xc114 && !f.regs[0x86d8/4] && !f.stall)execute(v);
}
static unsigned mr(void* p,unsigned o){assert(p==&f && !(o&3) && o<RADEON_DMA_REGION);return f.mem[o/4];}
static void mw(void* p,unsigned o,unsigned v){assert(p==&f && !(o&3) && o<RADEON_DMA_REGION);f.mem[o/4]=v;}
static void sync_mem(void* p,unsigned o,unsigned n){assert(p==&f && o<=RADEON_DMA_REGION && n<=RADEON_DMA_REGION-o);}
static void delay(void* p,unsigned us){assert(p==&f);f.elapsed+=us;}
static const struct RadeonDmaIo io={&f,rd,wr,mr,mw,sync_mem,delay};
static void reset(void) {
    memset(&f,0,sizeof(f));f.base=0xf407e00000ULL;f.regs[0x86d8/4]=0x15000000;
    for(unsigned i=0;i<sizeof(firmware);i+=4){firmware[i]=0x12;firmware[i+1]=0x34;firmware[i+2]=0x56;firmware[i+3]=0x78;}
}
static void protocol(void) {
    struct RadeonCompute c={0};reset();
    assert(radeon_compute_start(&c,&io,f.base+1,firmware,firmware,firmware)==-1 && !f.writes);
    f.regs[0x86d8/4]=0;
    assert(radeon_compute_start(&c,&io,f.base,firmware,firmware,firmware)==-30 && !f.writes);
    reset();assert(!radeon_compute_start(&c,&io,f.base,firmware,firmware,firmware));
    assert(f.microcode==6432);assert(!radeon_compute_test(&c));assert(f.dispatches==3 && f.flushes==3);
    assert(radeon_compute_frame(&c,1024,1024,0,0,0)==-1);
    struct RadeonTriangle bad={{65537,0,0,0,0,0,0,0,0},0};
    assert(radeon_compute_frame(&c,1,1,&bad,1,0)==-1);
    for(unsigned i=0;i<500;i++)assert(!radeon_compute_frame(&c,1,1,0,0,i));
    assert(f.mem[RADEON_DMA_SURFACE/4]==499 && c.dispatches==503);
    assert(!radeon_compute_stop(&c) && !c.active && f.regs[0xc104/4]==0 && f.regs[0x86d8/4]==0x15000000);
    reset();memset(&c,0,sizeof(c));assert(!radeon_compute_start(&c,&io,f.base,firmware,firmware,firmware));
    f.corrupt=1;assert(radeon_compute_test(&c)==-32);assert(!radeon_compute_stop(&c));
    reset();memset(&c,0,sizeof(c));f.stall=1;
    assert(radeon_compute_start(&c,&io,f.base,firmware,firmware,firmware)==-31 && c.failed);
    f.regs[0x8010/4]=0xffffffffU;assert(radeon_compute_stop(&c)==-33 && c.active);
}
static void copying(void) {
    struct RadeonCompute c={0};unsigned t,last=0;reset();
    assert(radeon_compute_copy(&c,f.base,WINDOW,4,&t)==-1);
    assert(!radeon_compute_start(&c,&io,f.base,firmware,firmware,firmware));
    unsigned writes=f.writes;
    assert(radeon_compute_copy(&c,f.base,WINDOW,0,&t)==-1 && radeon_compute_copy(&c,f.base,WINDOW,6,&t)==-1 && radeon_compute_copy(&c,f.base+2,WINDOW,4,&t)==-1);
    assert(radeon_compute_copy(&c,f.base,WINDOW,16*1024*1024+4,&t)==-1 && radeon_compute_copy(&c,f.base,0xffffffffffULL-3,8,&t)==-1 && f.writes==writes);
    for(unsigned i=0;i<900;i++) {                         /* round the ring a few times */
        unsigned n=(i*52+4)&0xfffc,at=RADEON_DMA_SURFACE+(i*68&0xffc);f.mem[at/4]=i;f.mem[(at+n)/4-1]=~i;outside[n/4]=0x77;next_from=0;
        assert(!radeon_compute_copy(&c,f.base+at,WINDOW,n,&t) && t!=last && radeon_compute_done(&c,t)==1);last=t;
        assert(outside[n/4]==0x77 && outside[n/4-1]==~i && (n==4 || outside[0]==i));
    }
    /* a full screen of 1366x768 and the most: in pieces that follow each other */
    static const unsigned sizes[3]={1366*768*4,16*1024*1024,0x1fff00};static const unsigned pieces[3]={3,9,1};
    for(unsigned i=0;i<3;i++){copies=0;next_from=0;assert(!radeon_compute_copy(&c,0xf400000000ULL,0xf500000000ULL,sizes[i],&t));
        assert(copies==pieces[i] && next_from==0xf400000000ULL+sizes[i] && next_to==0xf500000000ULL+sizes[i]);}
    f.stall=1;for(unsigned i=0;i<RADEON_COMPUTE_WAITING;i++)assert(!radeon_compute_copy(&c,f.base,WINDOW,64,&t) && !radeon_compute_done(&c,t));
    assert(radeon_compute_copy(&c,f.base,WINDOW,64,&t)==-31 && c.failed && radeon_compute_copy(&c,f.base,WINDOW,64,&t)==-1);
}
static unsigned triangles_seen,clears_seen;static int recorded[9];
static int device_clear(void* p,unsigned color){(void)p;(void)color;clears_seen++;return 0;}
static int device_triangle(void* p,const int* xyz,unsigned color){(void)p;(void)color;memcpy(recorded,xyz,sizeof(recorded));triangles_seen++;return 0;}
static int device_read(void* p,unsigned char* pixels,unsigned pitch){(void)p;for(unsigned y=0;y<8;y++)for(unsigned x=0;x<8;x++)pixels[y*pitch+x]=99;return 0;}
static int device_close(void* p){(void)p;return 0;}
static void gl_dispatch(void) {
    const struct SdGlApi* gl=sdgl_api();struct SdGlContext c;unsigned char pixels[64];unsigned short depth[64];
    memset(pixels,0xa5,sizeof(pixels));memset(depth,0xa5,sizeof(depth));
    assert(!gl->create(&c,pixels,depth,8,8));
    struct SdGlDevice d={2,3,"mock shader",0,device_clear,0,device_read,device_close,device_triangle};
    assert(!gl->attachDevice(&c,&d));gl->glClear(&c,SDGL_COLOR_BUFFER_BIT|SDGL_DEPTH_BUFFER_BIT);
    gl->glBegin(&c,SDGL_TRIANGLES);gl->glVertex3x(&c,-32768,-32768,0);gl->glVertex3x(&c,32768,-32768,0);gl->glVertex3x(&c,0,32768,0);gl->glEnd(&c);
    assert(clears_seen==1 && triangles_seen==1 && recorded[0]==-32768 && recorded[3]==32768);
    for(unsigned i=0;i<64;i++){assert(pixels[i]==0xa5);assert(depth[i]==0xa5a5);}
    assert(!gl->glFinish(&c));for(unsigned i=0;i<64;i++)assert(pixels[i]==99);
}
int main(void) {
    protocol();copying();gl_dispatch();
    puts("PASS: copies by the command processor: pieces, limits, ring wrap, full ring");
    puts("PASS: CP firmware upload, GCN dispatch ABI, GPU address bounds, cache writeback, ring wrap, timeouts, readback rejection");
    puts("PASS: shader host-reference coverage/depth; GL hardware path leaves CPU pixels/depth untouched until readback");
    puts("Hardware execution is NOT tested by this host simulation.");return 0;
}
