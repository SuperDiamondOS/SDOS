/* The page table of the Radeon against a pretend memory controller that goes through it as the card does. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "si_gart.h"
#define BASE 0xf47f000000ULL
#define FIRST 0xf400000000ULL
#define END 0xf480000000ULL
static unsigned regs[0x10000/4],mem[RADEON_DMA_REGION/4],flushed,stuck,drop;
static unsigned rd(void* o,unsigned r){(void)o;return regs[r/4];}
static void wr(void* o,unsigned r,unsigned v){(void)o;if(r==0x1478 && (v&1))flushed=1;if(r==0x1410 && stuck)return;regs[r/4]=v;}
static unsigned mr(void* o,unsigned a){(void)o;assert(!(a&3) && a<RADEON_DMA_REGION);return mem[a/4];}
static void mw(void* o,unsigned a,unsigned v){(void)o;assert(!(a&3) && a>=0x1c0000 && a<0x1c8000);flushed=0;if(!drop)mem[a/4]=v;}
static void sy(void* o,unsigned a,unsigned n){(void)o;assert(a+n<=RADEON_DMA_REGION);}
static void de(void* o,unsigned u){(void)o;(void)u;}
/* Where an access lands: 1 the card's memory, 2 memory of the computer, 0 nowhere. */
static int walk(RadeonAddress a,int write,RadeonAddress* to) {
    assert(flushed);
    unsigned page=(unsigned)(a>>12);
    if(!(regs[0x1410/4]&1)){*to=a;return a>=FIRST && a<END;}
    assert(regs[0x2064/4]==0x55b);
    if(page>=regs[0x2034/4] && page<=regs[0x2038/4]){*to=a;return 1;}
    if(page<regs[0x155c/4] || page>regs[0x157c/4]){*to=(RadeonAddress)regs[0x1518/4]<<12;return 2;}
    RadeonAddress at=((RadeonAddress)regs[0x153c/4]<<12)+(page-regs[0x155c/4])*8ULL-BASE;assert(at<RADEON_DMA_REGION);
    RadeonAddress entry=mem[at/4]|(RadeonAddress)mem[at/4+1]<<32;assert(!(entry>>40) && (entry&7)==7 && (entry&0x20));
    if(write && !(entry&0x40))return 0;
    *to=(entry&~4095ULL)|(a&4095);return 2;
}
int main(void) {
    struct RadeonDmaIo io={0,rd,wr,mr,mw,sy,de};struct RadeonGart g;memset(&g,0,sizeof(g));RadeonAddress to;
    for(unsigned i=0;i<0x4000;i++)regs[i]=i*7919U;
    regs[0x1410/4]=0;unsigned before[0x4000];memcpy(before,regs,sizeof(regs));
    assert(radeon_gart_map(&g,0,0x100000,1,RADEON_GART_READ)<0);
    assert(radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000001)<0 && radeon_gart_start(&g,&io,BASE,0x1c0100,FIRST,END,0x5000000)<0 && radeon_gart_start(&g,&io,BASE,0x1c0000,END,FIRST,0x5000000)<0);
    assert(!memcmp(before,regs,sizeof(regs)));
    regs[0x1410/4]=1;assert(radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000000)==-3);regs[0x1410/4]=0;
    drop=1;assert(radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000000)==-2 && !g.active && !(regs[0x1410/4]&1));drop=0;
    stuck=1;memcpy(regs,before,sizeof(regs));assert(radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000000)==-4 && !g.active);stuck=0;
    memcpy(regs,before,sizeof(regs));
    assert(!radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000000) && g.window==END);
    for(RadeonAddress a=FIRST;a<END;a+=0x1234560){assert(walk(a,1,&to)==1 && to==a);}
    for(unsigned p=0;p<RADEON_GART_PAGES;p++){assert(walk(END+p*4096ULL+20,0,&to)==2 && to==0x5000014);assert(!walk(END+p*4096ULL,1,&to));}
    assert(!radeon_gart_map(&g,3,0xfff00000,256,RADEON_GART_WRITE));             /* up to the last page below 4 GiB */
    assert(radeon_gart_map(&g,3,0xfffff00000ULL,257,RADEON_GART_WRITE)<0 && radeon_gart_map(&g,4090,0x100000,7,RADEON_GART_WRITE)<0 && radeon_gart_map(&g,0,0x100800,1,RADEON_GART_WRITE)<0 && radeon_gart_map(&g,0,0x100000,1,1)<0);
    for(unsigned i=0;i<256;i++)assert(walk(END+(3+i)*4096ULL+i*4,1,&to)==2 && to==0xfff00000U+i*4096+i*4);
    assert(!walk(END+2*4096,1,&to) && !walk(END+259*4096,1,&to));
    assert(!radeon_gart_map(&g,3,0x15ff80000ULL,256,RADEON_GART_WRITE));         /* memory above 4 GiB */
    for(unsigned i=0;i<256;i++)assert(walk(END+(3+i)*4096ULL+i*4,1,&to)==2 && to==0x15ff80000ULL+i*4096+i*4);
    assert(!radeon_gart_map(&g,0,0,RADEON_GART_PAGES,RADEON_GART_READ) && !walk(END+3*4096,1,&to));
    radeon_gart_stop(&g);regs[0x5480/4]=before[0x5480/4];regs[0x1478/4]=before[0x1478/4];regs[0x1404/4]=before[0x1404/4];
    assert(!memcmp(before,regs,sizeof(regs)) && !g.active);
    assert(!radeon_gart_start(&g,&io,BASE,0x1c0000,FIRST,END,0x5000000));radeon_gart_forget(&io);assert(!(regs[0x1410/4]&1));
    regs[0x1410/4]=3;radeon_gart_forget(&io);assert(regs[0x1410/4]==3);       /* somebody else's */
    puts("radeon page table: ok");return 0;
}