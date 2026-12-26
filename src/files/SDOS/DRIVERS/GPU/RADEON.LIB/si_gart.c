/* Registers and entry bits: Linux v6.12 drivers/gpu/drm/radeon (si.c, sid.h, radeon.h), MIT;
   see README.md. Only context 0 is used; nothing is set for programs of the card's own. */
#include "si_gart.h"
#define CONTEXT0 0x1410U
#define TABLE_START 0x155cU
#define TABLE_END 0x157cU
static const unsigned saved_regs[]={0x2064,0x1400,0x1408,0x2034,0x2038,0x203c,TABLE_START,TABLE_END,0x153c,0x1518,0x1430,0x15d4,0x15d8,0x15dc,CONTEXT0};
#define SAVED (sizeof(saved_regs)/sizeof(*saved_regs))
static unsigned rd(struct RadeonGart* g,unsigned r){return g->io.reg_read(g->io.opaque,r);}
static void wr(struct RadeonGart* g,unsigned r,unsigned v){g->io.reg_write(g->io.opaque,r,v);}
static void flush(struct RadeonGart* g) {
    wr(g,0x5480,1);(void)rd(g,0x5480);      /* what the processor wrote has arrived */
    wr(g,0x1478,1);g->io.delay_us(g->io.opaque,100);
}
int radeon_gart_map(struct RadeonGart* g,unsigned page,RadeonAddress memory,unsigned count,unsigned flags) {
    if(!g || !g->active || page>=RADEON_GART_PAGES || !count || count>RADEON_GART_PAGES-page || (memory&4095))return -1;
    if((flags!=RADEON_GART_READ && flags!=RADEON_GART_WRITE) || memory+count*4096ULL>0x10000000000ULL)return -1;
    for(unsigned i=0;i<count;i++) {
        unsigned at=g->table+(page+i)*8;RadeonAddress entry=(memory?memory+i*4096ULL:g->spare)|flags;
        g->io.mem_write(g->io.opaque,at,(unsigned)entry);g->io.mem_write(g->io.opaque,at+4,(unsigned)(entry>>32));
    }
    g->io.sync(g->io.opaque,g->table+page*8,count*8);
    for(unsigned i=0;i<count;i++) {
        RadeonAddress entry=(memory?memory+i*4096ULL:g->spare)|flags;unsigned at=g->table+(page+i)*8;
        if(g->io.mem_read(g->io.opaque,at)!=(unsigned)entry || g->io.mem_read(g->io.opaque,at+4)!=(unsigned)(entry>>32))return -2;
    }
    flush(g);return 0;
}
int radeon_gart_start(struct RadeonGart* g,const struct RadeonDmaIo* io,RadeonAddress base,unsigned table,
                      RadeonAddress first,RadeonAddress end,unsigned spare) {
    if(!g || !io || !spare || (spare&4095) || ((base+table)&4095) || (first&0xffffffU) || (end&0xffffffU) || end<=first ||
       base<first || base+table+RADEON_GART_PAGES*8>end || end+RADEON_GART_PAGES*4096ULL>0x10000000000ULL)return -1;
    if(g->active)return -2;
    g->io=*io;g->window=end;g->table=table;g->spare=spare;
    if((rd(g,CONTEXT0)&1) || rd(g,CONTEXT0)==0xffffffffU)return -3;
    for(unsigned i=0;i<SAVED;i++)g->saved[i]=rd(g,saved_regs[i]);
    g->active=1;
    int rc=radeon_gart_map(g,0,0,RADEON_GART_PAGES,RADEON_GART_READ);
    if(rc){g->active=0;return rc;}
    /* The card's own memory goes past the table, all else through it. */
    wr(g,0x2034,(unsigned)(first>>12));wr(g,0x2038,(unsigned)((end-1)>>12));wr(g,0x203c,(unsigned)((base+RADEON_DMA_SCRATCH)>>12));
    wr(g,0x2064,0x55bU);wr(g,0x1400,0xb8603U);wr(g,0x1404,3);wr(g,0x1408,0x120004U);
    wr(g,TABLE_START,(unsigned)(end>>12));wr(g,TABLE_END,(unsigned)(end>>12)+RADEON_GART_PAGES-1);
    wr(g,0x153c,(unsigned)((base+table)>>12));wr(g,0x1518,spare>>12);wr(g,0x1430,0);
    wr(g,CONTEXT0,0x11U);wr(g,0x15d4,0);wr(g,0x15d8,0);wr(g,0x15dc,0);
    flush(g);
    if(rd(g,CONTEXT0)!=0x11U || rd(g,0x153c)!=(unsigned)((base+table)>>12)){radeon_gart_stop(g);return -4;}
    return 0;
}
void radeon_gart_stop(struct RadeonGart* g) {
    if(!g || !g->active)return;
    wr(g,CONTEXT0,0);flush(g);
    for(unsigned i=0;i<SAVED;i++)wr(g,saved_regs[i],g->saved[i]);
    wr(g,0x1404,3);flush(g);g->active=0;
}
void radeon_gart_forget(const struct RadeonDmaIo* io) {
    if(io->reg_read(io->opaque,CONTEXT0)!=0x11U || io->reg_read(io->opaque,TABLE_END)-io->reg_read(io->opaque,TABLE_START)!=RADEON_GART_PAGES-1)return;
    io->reg_write(io->opaque,CONTEXT0,0);io->reg_write(io->opaque,0x1478,1);io->delay_us(io->opaque,100);
}