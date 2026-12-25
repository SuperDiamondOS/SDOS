#include "driver_pci.h"

/* Intel HD Audio 1.0a: CORB/RIRB codec commands and a polled PCM output
   stream. No BIOS services, fixed codec node IDs, or ISA DMA are used. */
#define RING_FRAMES 524288U
#define RING_BYTES (RING_FRAMES*4U)
struct HdaBdl { u32 lo, hi, length, flags; };
struct HdaNode { u32 caps, pcm, amp; u8 count, conn[32]; };
static struct HdaNode nodes[128];
static volatile u8* mm;
static struct DriverPci pci;
static u32 corb[256] __attribute__((aligned(128)));
static volatile u32 rirb[512] __attribute__((aligned(128)));
static struct HdaBdl bdl[4] __attribute__((aligned(128)));
static short samples[RING_FRAMES*2U] __attribute__((aligned(4096)));
static u16 corb_mask, rirb_mask, corb_wp, rirb_rp;
static u8 codec, afg, pin, dac, path[16], path_index[16], path_length;
static u32 stream, read_pos, write_pos, queued, codec_id, sample_rate, last_poll_clock;
static int ready, opened, running, fault;
static u8 input_channels;
static u16 stream_format;
static const char* stage="not probed";

static u8 r8(u32 o) { return mm[o]; }
static u16 r16(u32 o) { return *(volatile u16*)(mm+o); }
static u32 r32(u32 o) { return *(volatile u32*)(mm+o); }
static void w8(u32 o,u8 v) { mm[o]=v; }
static void w16(u32 o,u16 v) { *(volatile u16*)(mm+o)=v; }
static void w32(u32 o,u32 v) { *(volatile u32*)(mm+o)=v; }
static void zero(void* p,u32 n) { u8* b=p; while(n--) *b++=0; }
static int wait32(u32 o,u32 mask,u32 value) {
    u32 i; for(i=0;i<1000;i++) { if((r32(o)&mask)==value) return 1; drv_delay_us(10); } return 0;
}
static int command(u8 nid,u32 verb,u32 payload,u32* answer) {
    u32 i;
    u16 next=(u16)((corb_wp+1)&corb_mask);
    if(next==(r16(0x4a)&corb_mask)) { stage="CORB full"; return 0; }
    corb[next]=((u32)codec<<28)|((u32)nid<<20)|(verb<<8)|payload;
    __asm__ volatile("":::"memory");
    corb_wp=next; w16(0x48,next);
    for(i=0;i<10000;i++) {
        u16 wp=r16(0x58)&rirb_mask;
        while(rirb_rp!=wp) {
            u32 response,extra;
            rirb_rp=(u16)((rirb_rp+1)&rirb_mask);
            __asm__ volatile("":::"memory");
            response=rirb[rirb_rp*2]; extra=rirb[rirb_rp*2+1];
            /* Acknowledge consumed responses even with interrupts disabled:
               controllers may pause CORB at the response-count threshold. */
            w8(0x5d,1);
            if(!(extra&0x10U) && (extra&15U)==codec) {
                if(answer) *answer=response;
                return 1;
            }
        }
        drv_delay_us(10);
    }
    stage="codec command timed out"; fault=1; return 0;
}
static u32 parameter(u8 n,u8 p) { u32 a=0; (void)command(n,0xf00,p,&a); return a; }
static int power_node(u8 n) {
    if(n!=afg && !(nodes[n].caps&(1U<<10))) return 1;
    if(!command(n,0x705,0,0)) return 0;
    for(u32 i=0;i<100;i++) {
        u32 a=0; if(!command(n,0xf05,0,&a)) return 0;
        if(!(a&0xf0U)) return 1;
        drv_delay_us(100);
    }
    stage="codec failed to enter D0"; return 0;
}
static int find_path(u8 n,u32 visited[4],u8 depth) {
    if(n>=128 || depth>=16 || (visited[n/32]&(1U<<(n%32)))) return 0;
    if(((nodes[n].caps>>20)&15)==0 && !(nodes[n].caps&(1U<<9))) {
        if(!(nodes[n].pcm&(1U<<17))) return 0;
        dac=n; path[depth]=n; path_length=(u8)(depth+1); return 1;
    }
    visited[n/32]|=1U<<(n%32);
    for(u8 i=0;i<nodes[n].count;i++) if(find_path(nodes[n].conn[i],visited,(u8)(depth+1))) {
        path[depth]=n; path_index[depth]=i; return 1;
    }
    visited[n/32]&=~(1U<<(n%32)); return 0;
}
static int discover(void) {
    u32 range=parameter(0,4), first=range>>16, count=range&255;
    for(u32 f=first;f<first+count && f<128;f++) {
        if((parameter((u8)f,5)&255)!=1) continue;
        afg=(u8)f; if(!power_node(afg)) return 0;
        u32 rr=parameter(afg,4), start=rr>>16, num=rr&255;
        zero(nodes,sizeof(nodes));
        for(u32 n=start;n<start+num && n<128;n++) {
            struct HdaNode* node=&nodes[n];
            node->caps=parameter((u8)n,9);
            node->pcm=parameter((node->caps&16)?(u8)n:afg,0x0a);
            node->amp=parameter((node->caps&8)?(u8)n:afg,0x12);
            if(node->caps&(1U<<8)) {
                u32 length=parameter((u8)n,0x0e), packed=0, prev=0;
                u32 bits=(length&128)?16:8, per=32/bits, mask=(1U<<bits)-1;
                for(u32 j=0;j<(length&127);j++) {
                    if(j%per==0 && !command((u8)n,0xf02,j,&packed)) return 0;
                    u32 v=(packed>>((j%per)*bits))&mask, last=v&(mask>>1);
                    u32 begin=(v&(1U<<(bits-1)))?prev+1:last;
                    for(u32 k=begin;k<=last && k<128;k++) {
                        if(node->count>=32) { stage="codec connection list too large"; return 0; }
                        node->conn[node->count++]=(u8)k;
                    }
                    prev=last;
                }
            }
        }
        /* Fixed speakers first, then headphone/line-out pins. */
        for(u32 pass=0;pass<2;pass++) for(u32 n=start;n<start+num && n<128;n++) {
            u32 cfg=0, cap, dev, seen[4]={0};
            if(((nodes[n].caps>>20)&15)!=4 || (nodes[n].caps&(1U<<9))) continue;
            cap=parameter((u8)n,0x0c);
            if(!(cap&16) || !command((u8)n,0xf1c,0,&cfg) || (cfg>>30)==1) continue;
            dev=(cfg>>20)&15;
            if((pass==0 && dev!=1) || (pass==1 && dev!=0 && dev!=2)) continue;
            if(find_path((u8)n,seen,0)) { pin=(u8)n; return !fault; }
        }
    }
    stage="no analog speaker/headphone route"; return 0;
}
static int controller_init(void) {
    u8 cs,rs;
    mm=(volatile u8*)(usize)drv_pci_bar(&pci,0x10);
    if(!mm) { stage="HDA MMIO BAR unavailable"; return 0; }
    drv_pci_enable(&pci); drv_delay_us(1000);
    w32(0x20,0); w8(0x4c,0); w8(0x5c,0);
    w32(8,r32(8)&~1U);
    if(!wait32(8,1,0)) { stage="HDA reset failed"; return 0; }
    drv_delay_us(1000); w32(8,r32(8)|1);
    if(!wait32(8,1,1)) { stage="HDA reset exit failed"; return 0; }
    drv_delay_us(1000);
    if(!(r16(0)>>12)) { stage="no HDA output stream"; return 0; }
    stream=0x80+((r16(0)>>8)&15)*0x20;
    cs=r8(0x4e); rs=r8(0x5e);
    cs=(cs&0x40)?2:(cs&0x20)?1:0; rs=(rs&0x40)?2:(rs&0x20)?1:0;
    corb_mask=cs==2?255:cs==1?15:1; rirb_mask=rs==2?255:rs==1?15:1;
    zero(corb,sizeof(corb)); zero((void*)rirb,sizeof(rirb));
    w8(0x4e,cs); w8(0x5e,rs);
    w32(0x40,(u32)(usize)corb); w32(0x44,0);
    w32(0x50,(u32)(usize)rirb); w32(0x54,0);
    w16(0x4a,0x8000);
    for(u32 i=0;i<1000 && !(r16(0x4a)&0x8000);i++) drv_delay_us(10);
    w16(0x4a,0); w16(0x48,0); w16(0x58,0x8000);
    corb_wp=0; rirb_rp=0; w16(0x5a,1); w8(0x5d,5);
    /* Enable response status generation for polling; INTCTL remains zero,
       so neither a PCI interrupt nor an ISR is required. */
    w8(0x5c,3); w8(0x4c,2);
    for(codec=0;codec<15;codec++) if(r16(0x0e)&(1U<<codec)) {
        fault=0; codec_id=parameter(0,0);
        if(!fault && codec_id!=0xffffffffU && discover()) return 1;
        if(fault) break;
    }
    w8(0x4c,0); w8(0x5c,0); return 0;
}
int hda_api(void) { return 1; }
int hda_probe(void) {
    if(ready) return 1;
    stage="supported Intel HDA controller not found";
    for(u32 bus=0;bus<256;bus++) for(u32 slot=0;slot<32;slot++) for(u32 fn=0;fn<8;fn++) {
        pci.bus=(u8)bus; pci.slot=(u8)slot; pci.function=(u8)fn;
        u32 id=drv_pci_read(&pci,0);
        if((u16)id==0xffff) { if(fn==0) break; else continue; }
        pci.device=(u16)(id>>16);
        /* PCH analog controller and QEMU ICH6/ICH9. Skip Haswell HDMI. */
        if((u16)id!=0x8086 || (pci.device!=0x8c20 && pci.device!=0x2668 && pci.device!=0x293e)) continue;
        if((drv_pci_read(&pci,8)>>8)!=0x040300) continue;
        if(controller_init()) { ready=1; stage="analog output ready"; return 1; }
        return 0;
    }
    return 0;
}
static int reset_stream(void) {
    w8(stream,0); if(!wait32(stream,2,0)) return 0;
    w8(stream,1); if(!wait32(stream,1,1)) return 0;
    w8(stream,0); if(!wait32(stream,1,0)) return 0;
    zero(samples,sizeof(samples));
    for(u32 i=0;i<4;i++) { bdl[i].lo=(u32)(usize)samples+i*(RING_BYTES/4); bdl[i].hi=0; bdl[i].length=RING_BYTES/4; bdl[i].flags=1; }
    w32(stream+0x18,(u32)(usize)bdl); w32(stream+0x1c,0);
    w32(stream+8,RING_BYTES); w16(stream+12,3); w16(stream+18,stream_format);
    w8(stream+2,0x10); w8(stream+3,0x1c);
    read_pos=write_pos=queued=0; running=0; return 1;
}
int hda_open(u32 rate,u8 channels,u8 bits) {
    u32 support;
    if(!ready && !hda_probe()) return -1;
    if(bits!=16 || (channels!=1 && channels!=2) || (rate!=44100 && rate!=48000)) { stage="PCM requires 44100/48000 Hz, 16-bit mono/stereo"; return -2; }
    support=rate==44100?(1U<<5):(1U<<6);
    if(!(nodes[dac].pcm&support)) { stage="codec does not support requested PCM rate"; return -2; }
    input_channels=channels; sample_rate=rate; stream_format=(u16)((rate==44100?0x4000:0)|0x11);
    opened=0; fault=0;
    if(!reset_stream()) { stage="output stream reset failed"; return -3; }
    for(u32 i=0;i<path_length;i++) {
        u8 n=path[i]; if(!power_node(n)) return -3;
        if(i+1<path_length && nodes[n].count>1 && !command(n,0x701,path_index[i],0)) return -3;
        if(nodes[n].caps&4) {
            /* 0 dB: no stage makes the sound louder or quieter. The volume is the kernel's. */
            u32 gain=nodes[n].amp&127, steps=(nodes[n].amp>>8)&127;
            if(gain>steps) gain=steps;
            if(!command(n,0x300,0xb000|gain,0)) return -3;
        }
        if(nodes[n].caps&2) {
            u32 amp=parameter((nodes[n].caps&8)?n:afg,0x0d);
            if(!command(n,0x300,0x7000|((u32)path_index[i]<<8)|(amp&127),0)) return -3;
        }
    }
    if(!command(dac,0x200,stream_format,0) || !command(dac,0x706,0x10,0)) return -3;
    u32 caps=parameter(pin,0x0c);
    if(!command(pin,0x707,(caps&8)?0xc0:0x40,0)) return -3;
    if(caps&(1U<<16)) if(!command(pin,0x70c,2,0)) return -3;
    opened=1; stage="PCM stream configured"; return 0;
}
void hda_poll(void) {
    if(!running) return;
    u32 clock=r32(0x30),elapsed=clock-last_poll_clock;
    last_poll_clock=clock;
    u32 now=(r32(stream+4)/4U)%RING_FRAMES;
    u32 consumed=(now+RING_FRAMES-read_pos)%RING_FRAMES;
    /* LPIB alone cannot tell that DMA has wrapped while a producer stalled. */
    if(elapsed/24000U >= (RING_FRAMES*1000U)/sample_rate) consumed=RING_FRAMES;
    if(r8(stream+3)&0x18) { stage="HDA DMA/FIFO error"; fault=1; w8(stream,0); running=0; queued=0; return; }
    if(consumed) {
        for(u32 i=0;i<consumed;i++) { u32 p=((read_pos+i)%RING_FRAMES)*2; samples[p]=samples[p+1]=0; }
        queued=consumed>=queued?0:queued-consumed; read_pos=now;
        if(!queued) { w8(stream,0); running=0; }
    }
    w8(stream+3,4);
}
int hda_write(const void* pcm,usize count) {
    const short* p=pcm; usize done=0;
    if(!opened || !p || !count || fault) return -1;
    while(done<count) {
        u32 start=r32(0x30), guard=0;
        hda_poll();
        while(queued>=RING_FRAMES-256U) {
            hda_poll(); if(fault) return -3;
            if((u32)(r32(0x30)-start)>48000000U || ++guard>20000000U) { stage="PCM DMA stalled"; return -4; }
            __asm__ volatile("pause");
        }
        if(!running && !queued && !reset_stream()) return -3;
        u32 n=(u32)(count-done), free=RING_FRAMES-256U-queued;
        if(n>free) n=free;
        for(u32 i=0;i<n;i++) {
            u32 dst=((write_pos+i)%RING_FRAMES)*2;
            samples[dst]=p[(done+i)*input_channels];
            samples[dst+1]=p[(done+i)*input_channels+(input_channels==2?1:0)];
        }
        __asm__ volatile("":::"memory");
        write_pos=(write_pos+n)%RING_FRAMES; queued+=n; done+=n;
        if(!running) { last_poll_clock=r32(0x30); w8(stream,2); running=1; stage="playing analog PCM"; }
    }
    return (int)done;
}
usize hda_buffered(void) { hda_poll(); return queued; }
usize hda_writable(void) {
    hda_poll();
    return opened && !fault ? RING_FRAMES-256U-queued : 0U;
}
int hda_drain(void) {
    if(!opened) return -1;
    u32 start=r32(0x30), guard=0;
    while(queued) {
        hda_poll(); if(fault) return -1;
        if((u32)(r32(0x30)-start)>360000000U || ++guard>500000000U) return -2;
        __asm__ volatile("pause");
    }
    return 0;
}
void hda_stop(void) {
    if(mm && ready) {
        w8(stream,0); (void)wait32(stream,2,0);
        (void)command(dac,0x706,0,0);
    }
    running=opened=0; queued=0;
    /* Keep command DMA alive while loaded; stop all DMA before lib_close. */
    if(mm) { w8(0x4c,0); w8(0x5c,0); }
    ready=0;
}
/* The controller stays in reset, without DMA, until the next probe. */
int hda_shutdown(void) {
    if(!mm) return 0;
    hda_stop();
    w32(0x20,0); w32(8,r32(8)&~1U);
    int rc=wait32(8,1,0)?0:-1;
    drv_pci_write16(&pci,4,(u16)(drv_pci_read(&pci,4)&~4U));
    stage="stopped"; return rc;
}
const char* hda_debug(void) { return stage; }
