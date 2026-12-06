#include "gpudisp.h"
#include "gpudisp_hw.h"
#include "hdmi.h"

/* Lenovo G510 17aa:3801: i915 reports eDP on DDI A, HDMI on DDI B.
   Do not apply this board routing or PHY setup to unrelated Intel hardware. */
static struct GpuDisplayHost host;
static struct GpuDisplayOutput output;
static volatile unsigned char *mmio;
static unsigned int aperture, aperture_size, gtt_start, modes;
static unsigned int saved_ptes[HSW_PAGES], mapped_pages;
static unsigned int saved_reg[64], saved_value[64], saved_count;
static unsigned char *allocation, *framebuffer;
static int probed, available, pipe=-1, pll=-1, active, poisoned, misses;
static unsigned char cached_edid[128];
static int have_edid, have_cea, need_cea;
static enum HswStatus ddc_error;

static unsigned rd(unsigned reg){return gpu_read32(mmio,reg);}
static void wr(unsigned reg,unsigned value){gpu_write32(mmio,reg,value);(void)rd(reg);}
static unsigned now(void){return host.uptime_ms?host.uptime_ms():0;}
static int wait_bits(unsigned reg,unsigned mask,unsigned wanted,unsigned ms) {
    unsigned start=now();
    for(unsigned spin=0;spin<10000000U;spin++) {
        if((rd(reg)&mask)==wanted)return 1;
        if((unsigned)(now()-start)>=ms)return 0;
        __asm__ volatile("pause");
    }
    return 0;
}
static int delay(unsigned ms) {
    unsigned start=now();
    for(unsigned spin=0;spin<10000000U;spin++) {
        if((unsigned)(now()-start)>=ms)return 1;
        __asm__ volatile("pause");
    }
    return 0;
}
static void remember(unsigned reg) {
    unsigned i;for(i=0;i<saved_count;i++)if(saved_reg[i]==reg)break;
    if(i==saved_count&&saved_count<64){saved_reg[i]=reg;saved_value[i]=rd(reg);saved_count++;}
}
static void saved_write(unsigned reg,unsigned value) {
    remember(reg);
    wr(reg,value);
}
static void restore(void) {
    /* A primary-panel fastset may have happened while HDMI was active. Its
       new scanout invalidates the old shared low-power watermark calculation. */
    int panel_resized=0;
    for(unsigned p=0;p<3;p++)if(rd(0x70180+p*0x1000)&HSW_ENABLE) {
        unsigned slot=aperture_size-2*HSW_FRAME_BYTES;
        if((rd(0x7019c+p*0x1000)&0xfffff000U)==slot||
           (rd(0x701ac+p*0x1000)&0xfffff000U)==slot)panel_resized=1;
    }
    while(saved_count){
        --saved_count;unsigned reg=saved_reg[saved_count],value=saved_value[saved_count];
        if(panel_resized&&reg>=0x45108&&reg<=0x45110)value&=~HSW_ENABLE;
        wr(reg,value);
    }
}
static unsigned pr(unsigned offset){return offset+(unsigned)pipe*0x1000U;}
static unsigned pll_reg(void){return 0x46040U+(unsigned)pll*0x20U;}
static int status(enum HswStatus code,int rc){output.reserved=(unsigned)code;return rc;}

static void probe(void) {
    if(probed)return;
    probed=1;
    const unsigned bdf=2U<<3;
    if(gpu_pci_read(bdf,0)!=0x04168086U||gpu_pci_read(bdf,0x2c)!=0x380117aaU)return;
    unsigned bar=gpu_pci_read(bdf,0x10),fb=gpu_pci_read(bdf,0x18);
    if((bar&7)!=4||(fb&7)!=4||gpu_pci_read(bdf,0x14)||gpu_pci_read(bdf,0x1c))return;
    unsigned base=bar&~15U;aperture=fb&~15U;
    if(base<0x10000000U||base>0xffc00000U||aperture<0x10000000U)return;
    /* Preserve the live adapter's BARs and command/status register. No GPU
       reset, global VGA writes, or firmware framebuffer remapping. */
    GpuAddress flags=gpu_lock();
    unsigned short command=(unsigned short)gpu_pci_read(bdf,4);
    gpu_pci_command(bdf,(unsigned short)(command&~2U));
    gpu_pci_write(bdf,0x18,~0U);
    unsigned mask=gpu_pci_read(bdf,0x18)&~15U;
    gpu_pci_write(bdf,0x18,fb);
    gpu_pci_command(bdf,command);
    gpu_unlock(flags);
    aperture_size=~mask+1U;
    if(!(command&2)||!mask||aperture_size<32U*1024*1024||aperture_size>512U*1024*1024||
       (aperture_size&(aperture_size-1))||aperture_size-1>~0U-aperture)return;
    mmio=gpu_map(base,4U*1024*1024);
    if(!mmio||rd(HSW_DDI_B)==~0U)return;
    output=(struct GpuDisplayOutput){.size=sizeof(output),.key=0x00000201,
        .flags=GPUDISP_OUTPUT_HOTPLUG|GPUDISP_OUTPUT_MODESET,.width=640,.height=480,
        .max_width=1920,.max_height=1080,.framebuffer_bytes=HSW_FRAME_BYTES};
    const char name[]="INTEL-HDMI-B (G510)";
    for(unsigned i=0;i<sizeof(name);i++)output.name[i]=name[i];
    available=1;
}
static int ddc_ready(unsigned mask,unsigned start) {
    for(unsigned spin=0;spin<1000000U;spin++) {
        unsigned s=rd(HSW_GMBUS2);
        if(s&(1U<<10))return 0;
        if(s&mask)return 1;
        if((unsigned)(now()-start)>=50){ddc_error=HSW_DDC_TIMEOUT;return 0;}
        __asm__ volatile("pause");
    }
    ddc_error=HSW_DDC_TIMEOUT;return 0;
}
static int edid_read(unsigned index,unsigned char* bytes) {
    /* DDC is polled, not interrupt driven. Do not steal a busy firmware bus. */
    ddc_error=HSW_NO_EDID;
    if(rd(HSW_GMBUS2)&(1U<<9))return 0;
    unsigned old0=rd(HSW_GMBUS0),old4=rd(0xc5110),old5=rd(0xc5120),start=now();
    wr(0xc5110,0);wr(0xc5120,0);wr(HSW_GMBUS0,5); /* DDI B DDC, 100 kHz */
    wr(HSW_GMBUS1,(1U<<30)|(3U<<25)|(128U<<16)|(index<<8)|(0x50U<<1)|1U);
    int ok=1;
    for(unsigned off=0;off<128;off+=4) {
        if(!ddc_ready(1U<<11,start)){ok=0;break;}
        unsigned word=rd(HSW_GMBUS3);
        for(unsigned n=0;n<4;n++)bytes[off+n]=(unsigned char)(word>>(n*8));
    }
    if(ok)ok=ddc_ready(1U<<14,start);
    wr(HSW_GMBUS1,(1U<<30)|(4U<<25));
    if(!wait_bits(HSW_GMBUS2,1U<<9,0,20)){ok=0;ddc_error=HSW_DDC_TIMEOUT;}
    if(!ok){wr(HSW_GMBUS1,1U<<31);wr(HSW_GMBUS1,0);}
    wr(HSW_GMBUS0,old0);wr(0xc5120,old5);wr(0xc5110,old4);
    return ok;
}
static int refresh(void) {
    probe();if(!available)return 0;
    unsigned char edid[128],cea[128];
    /* One 100 kHz block per call (about 12 ms), never a base+CTA pair. Keep
       validated CTA modes cached while the base EDID is unchanged. Preserve
       the working 50/20 ms clock-stretch/error tolerance; a genuinely slow
       bus is handled by the monitor poller's 20 ms circuit breaker. */
    if(need_cea) {
        need_cea=0;
        if(edid_read(128,cea)) {
            unsigned sum=0;for(unsigned i=0;i<128;i++)sum+=cea[i];
            if(!(sum&255)) {
                modes=hsw_edid_modes(cached_edid,cea);have_cea=1;
                output.connected=1;misses=0;
                if(output.reserved<=HSW_BAD_EDID)output.reserved=HSW_READY;
                return 0;
            }
            ddc_error=HSW_BAD_EDID;
        }
        output.connected=0;have_edid=have_cea=0;modes=0;
        if(output.reserved<=HSW_BAD_EDID)output.reserved=ddc_error;
        return 0;
    }
    if(!edid_read(0,edid)) {
        if(++misses>=2||!output.connected){
            output.connected=0;output.reserved=ddc_error;
            have_edid=have_cea=need_cea=0;modes=0;
        }
        return 0;
    }
    if(!hsw_edid_valid(edid)) {
        if(++misses>=2||!output.connected){
            output.connected=0;output.reserved=HSW_BAD_EDID;
            have_edid=have_cea=need_cea=0;modes=0;
        }
        return 0;
    }
    int changed=!have_edid;
    for(unsigned i=0;i<128;i++)if(cached_edid[i]!=edid[i])changed=1;
    if(changed) {
        for(unsigned i=0;i<128;i++)cached_edid[i]=edid[i];
        have_edid=1;have_cea=0;modes=hsw_edid_modes(edid,0);
    }
    misses=0;
    need_cea=edid[126]&&!have_cea;
    /* A reconnect must expose the complete cached mode set before the monitor
       owner restores a saved HDMI mode (which may exist only in CTA). */
    output.connected=!need_cea;
    if(output.reserved<=HSW_BAD_EDID)output.reserved=HSW_READY;
    return 0;
}
static int free_pipe(void) {
    unsigned edp=rd(0x6f400),input=(edp>>12)&7;
    int panel=(edp&HSW_ENABLE)?(input==5?1:input==6?2:0):-1;
    for(int p=1;p<=2;p++)if(p!=panel&&!(rd(0x70008+(unsigned)p*0x1000)&(HSW_ENABLE|HSW_ACTIVE))&&
        !(rd(0x60400+(unsigned)p*0x1000)&HSW_ENABLE)&&
        !(rd(0x70180+(unsigned)p*0x1000)&HSW_ENABLE))return p;
    return -1;
}
static int free_pll(void) {
    for(int p=0;p<2;p++) {
        if(rd(0x46040+(unsigned)p*0x20)&HSW_ENABLE)continue;
        int used=0;
        for(unsigned port=0;port<5;port++)if((rd(0x46100+port*4)>>29)==4U+(unsigned)p)used=1;
        if(!used)return p;
    }
    return -1;
}
static int gtt_safe(void) {
    /* HDMI owns the final 8 MiB; DISPADAP/INTEL reserves the preceding 8 MiB
       for the internal panel. Check the live scanouts of both owners. */
    gtt_start=aperture_size-HSW_FRAME_BYTES;
    for(unsigned p=0;p<3;p++) {
        unsigned base=p*0x1000;
        if((rd(0x70280+base)&HSW_ENABLE)||(rd(0x70080+base)&0x3f))return 0;
        if(!(rd(0x70180+base)&HSW_ENABLE))continue;
        unsigned surface=rd(0x7019c+base)&0xfffff000U;
        unsigned stride=rd(0x70188+base)&0xffffffc0U;
        unsigned h=(rd(0x6001c+base)&0xfffU)+1;
        if(!stride||stride>65536U||surface>=gtt_start||
           stride*h+1024U*1024U>gtt_start-surface)return 0;
    }
    return 1;
}
static int map_frame(void) {
    if(!gtt_safe())return status(HSW_GGTT_CONFLICT,GPUDISP_ERR_DEVICE);
    if(!allocation) {
        allocation=host.allocate(HSW_FRAME_BYTES+4095);
        if(!allocation)return status(HSW_NO_MEMORY,GPUDISP_ERR_DEVICE);
        framebuffer=(unsigned char*)(((GpuAddress)allocation+4095)&~(GpuAddress)4095);
    }
    unsigned physical=host.physical_address(framebuffer);
    if(!physical||(physical&4095)||physical>~0U-HSW_FRAME_BYTES)
        return status(HSW_NO_MEMORY,GPUDISP_ERR_DEVICE);
    /* Validate contiguity before any GTT entry is changed. */
    for(unsigned p=0;p<HSW_PAGES;p++)
        if(host.physical_address(framebuffer+p*4096)!=physical+p*4096)
            return status(HSW_NO_MEMORY,GPUDISP_ERR_DEVICE);
    for(unsigned i=0;i<HSW_FRAME_BYTES;i++)framebuffer[i]=0;
#ifndef GPUDISP_TEST
    for(unsigned i=0;i<HSW_FRAME_BYTES;i+=64)
        __asm__ volatile("clflush (%0)"::"r"(framebuffer+i):"memory");
    __asm__ volatile("mfence":::"memory");
#endif
    for(unsigned p=0;p<HSW_PAGES;p++) {
        unsigned reg=HSW_GGTT+((gtt_start>>12)+p)*4;
        saved_ptes[p]=rd(reg);wr(reg,(physical+p*4096)|1U);mapped_pages++;
    }
    wr(HSW_GGTT_FLUSH,1);
    return 0;
}
static void unmap_frame(void) {
    for(unsigned p=0;p<mapped_pages;p++)wr(HSW_GGTT+((gtt_start>>12)+p)*4,saved_ptes[p]);
    if(mapped_pages)wr(HSW_GGTT_FLUSH,1);
    mapped_pages=0;
}
static int stop(void) {
    if(!saved_count)return 0;
    if(pipe>=0) {
        wr(pr(0x70180),rd(pr(0x70180))&~HSW_ENABLE);
        wr(pr(0x7019c),rd(pr(0x7019c)));
        wr(pr(0x70008),rd(pr(0x70008))&~HSW_ENABLE);
        if(!wait_bits(pr(0x70008),HSW_ACTIVE,0,100)) {
            /* DMA may still reference these pages. Keep all mappings and the
               allocation pinned; never turn a timeout into freed-memory DMA. */
            poisoned=1;output.enabled=0;
            return status(HSW_STOP_TIMEOUT,GPUDISP_ERR_DEVICE);
        }
        wr(pr(0x60400),0);
        wr(0x46140+(unsigned)pipe*4,0);
    }
    wr(HSW_DDI_B,rd(HSW_DDI_B)&~HSW_ENABLE);
    if(!wait_bits(HSW_DDI_B,1U<<7,1U<<7,20)) {
        poisoned=1;output.enabled=0;
        return status(HSW_STOP_TIMEOUT,GPUDISP_ERR_DEVICE);
    }
    wr(HSW_PORT_CLK_B,7U<<29);
    if(pll>=0)wr(pll_reg(),rd(pll_reg())&~HSW_ENABLE);
    unmap_frame();restore();active=0;output.enabled=0;pipe=pll=-1;
    return 0;
}
static int frame_wait(unsigned p,unsigned frames) {
    unsigned reg=0x70040+p*0x1000,start=now(),first=rd(reg);
    for(unsigned spin=0;spin<10000000U;spin++) {
        if((unsigned)(rd(reg)-first)>=frames)return 1;
        if((unsigned)(now()-start)>=100)return 0;
        __asm__ volatile("pause");
    }
    return 0;
}
static int check_mode(unsigned index,unsigned w,unsigned h) {
    if(index||!available)return GPUDISP_ERR_ARGUMENT;
    for(unsigned i=0;i<HSW_MODE_COUNT;i++)if(hsw_modes[i].w==w&&hsw_modes[i].h==h)
        return modes&(1U<<i)?0:GPUDISP_ERR_MODE;
    return GPUDISP_ERR_MODE;
}
static int set_mode(unsigned index,unsigned w,unsigned h,int enabled) {
    if(index||!available)return GPUDISP_ERR_ARGUMENT;
    if(poisoned)return GPUDISP_ERR_DEVICE;
    if(!enabled)return stop();
    if(check_mode(index,w,h))return status(HSW_MODE_UNSUPPORTED,GPUDISP_ERR_MODE);
    if(!output.connected)return GPUDISP_ERR_DEVICE;
    if(active&&output.width==w&&output.height==h)return 0;
    if(active&&stop())return GPUDISP_ERR_DEVICE;
    /* Do not steal a firmware-owned HDMI link or the panel's pipe/PLL. */
    if(rd(HSW_DDI_B)&HSW_ENABLE)return status(HSW_RESOURCE_BUSY,GPUDISP_ERR_DEVICE);
    pipe=free_pipe();pll=free_pll();
    if(pipe<0||pll<0)return status(HSW_RESOURCE_BUSY,GPUDISP_ERR_DEVICE);
    const struct HswMode* m=hsw_modes;
    for(unsigned i=0;i<HSW_MODE_COUNT;i++)if(hsw_modes[i].w==w&&hsw_modes[i].h==h)m=hsw_modes+i;
    unsigned clock=hsw_wrpll(m->clock);
    if(!clock)return status(HSW_MODE_UNSUPPORTED,GPUDISP_ERR_MODE);
    if(map_frame())return GPUDISP_ERR_DEVICE;
    /* The failure path may need these even before the enable sequence reaches
       them. Snapshot every register that stop() can modify up front. */
    remember(pr(0x70180));remember(pr(0x7019c));remember(pr(0x70008));remember(pr(0x60400));
    remember(0x46140+(unsigned)pipe*4);remember(HSW_DDI_B);remember(HSW_PORT_CLK_B);remember(pll_reg());
    unsigned failure=HSW_POWER_TIMEOUT;
    saved_write(HSW_POWER,rd(HSW_POWER)|HSW_ENABLE);
    if(!wait_bits(HSW_POWER,HSW_ACTIVE,HSW_ACTIVE,20))goto fail;
    failure=HSW_CLOCK_TIMEOUT;
    saved_write(pll_reg(),clock);
    if(!delay(1))goto fail; /* WRPLL warmup requires at least 20 us. */
    saved_write(HSW_PORT_CLK_B,(4U+(unsigned)pll)<<29);
    saved_write(0x46140+(unsigned)pipe*4,2U<<29); /* DDI B pipe clock */
    /* DVI-compatible RGB TMDS works on HDMI sinks without audio/infoframes.
       Preserve firmware's HDMI translation if present; otherwise 800 mV/0 dB. */
    if(!(rd(HSW_DDI_B_TRANSLATION)&0x00ffffffU)) {
        saved_write(HSW_DDI_B_TRANSLATION,0x00ffffff);
        saved_write(HSW_DDI_B_TRANSLATION+4,0x00040006);
    }
    saved_write(pr(0x60000),((m->ht-1)<<16)|(w-1));
    saved_write(pr(0x60004),((m->ht-1)<<16)|(w-1));
    saved_write(pr(0x60008),((m->he-1)<<16)|(m->hs-1));
    saved_write(pr(0x6000c),((m->vt-1)<<16)|(h-1));
    saved_write(pr(0x60010),((m->vt-1)<<16)|(h-1));
    saved_write(pr(0x60014),((m->ve-1)<<16)|(m->vs-1));
    saved_write(pr(0x60028),0);
    saved_write(pr(0x6001c),((w-1)<<16)|(h-1));
    saved_write(0x68080+(unsigned)pipe*0x800,0); /* no panel fitter */
    /* Disable shared low-power watermarks while two pipes are fetching. */
    for(unsigned reg=0x45108;reg<=0x45110;reg+=4)saved_write(reg,rd(reg)&~HSW_ENABLE);
    unsigned wm=pipe==1?0x45104:0x45200;
    saved_write(wm,(127U<<16)|16U); /* Haswell WM0 primary field is 7 bits. */
    saved_write(pr(0x60400),HSW_ENABLE|(1U<<28)|(1U<<24)|
        ((m->positive&1)?1U<<16:0)|((m->positive&2)?1U<<17:0));
    saved_write(pr(0x70008),HSW_ENABLE);
    saved_write(HSW_DDI_B,(rd(HSW_DDI_B)&(1U<<16))|HSW_ENABLE);
    failure=HSW_PIPE_TIMEOUT;
    if(!wait_bits(pr(0x70008),HSW_ACTIVE,HSW_ACTIVE,100))goto fail;
    /* Haswell multi-pipe workaround: wait two frame starts on an existing
       pipe before enabling the newly added primary plane. */
    unsigned reference=(unsigned)pipe;
    for(unsigned p=0;p<3;p++)if(p!=(unsigned)pipe&&
        (rd(0x70180+p*0x1000)&HSW_ENABLE)){reference=p;break;}
    failure=HSW_FRAME_TIMEOUT;
    if(!frame_wait(reference,2))goto fail;
    unsigned pitch=(w*4+63)&~63U;
    saved_write(pr(0x70188),pitch);
    saved_write(pr(0x701a4),0);
    saved_write(pr(0x70180),HSW_ENABLE|(6U<<26)); /* linear BGRX8888, no CSC/dither */
    saved_write(pr(0x7019c),gtt_start);
    if(!frame_wait((unsigned)pipe,1))goto fail;
    output.enabled=1;output.width=w;output.height=h;output.pitch=pitch;
    active=1;return status(HSW_READY,0);
fail:
    if(stop())return GPUDISP_ERR_DEVICE;
    return status((enum HswStatus)failure,GPUDISP_ERR_DEVICE);
}
static unsigned count(void){return available?1U:0U;}
static int info(unsigned index,struct GpuDisplayOutput* out) {
    if(index||!available||!out)return GPUDISP_ERR_ARGUMENT;
    *out=output;return 0;
}
static int present(unsigned index,const unsigned char* pixels,unsigned stride,
                   int x,int y,int w,int h,const unsigned* palette) {
    if(index||!available||!pixels||!palette)return GPUDISP_ERR_ARGUMENT;
    if(!active||!output.enabled||!output.connected)return GPUDISP_ERR_DISABLED;
    if(stride<output.width||stride>~0U/output.height)return GPUDISP_ERR_ARGUMENT;
    long long right=(long long)x+w,bottom=(long long)y+h;
    if(w<=0||h<=0||right<=0||bottom<=0||x>=(int)output.width||y>=(int)output.height)return 0;
    if(x<0)x=0;
    if(y<0)y=0;
    if(right>output.width)right=output.width;
    if(bottom>output.height)bottom=output.height;
    for(unsigned row=(unsigned)y;row<(unsigned)bottom;row++) {
        unsigned* to=(unsigned*)(framebuffer+row*output.pitch);
        const unsigned char* from=pixels+(GpuAddress)row*stride;
        for(unsigned col=(unsigned)x;col<(unsigned)right;col++)to[col]=palette[from[col]]&0xffffffU;
#ifndef GPUDISP_TEST
        for(unsigned col=(unsigned)x&~15U;col<(unsigned)right;col+=16)
            __asm__ volatile("clflush (%0)"::"r"(to+col):"memory");
#endif
    }
#ifndef GPUDISP_TEST
    __asm__ volatile("mfence":::"memory");
#endif
    return 0;
}
int gpu_ports_init(const struct GpuDisplayHost* h) {
    if(!h||h->size<sizeof(*h)||!h->uptime_ms||!h->allocate||!h->release||!h->physical_address)
        return GPUDISP_ERR_ARGUMENT;
    host=*h;
    /* Initial provider loading precedes saved-layout bootstrap and the automatic
       poll timer. Complete the initial EDID there so a saved HDMI output is not
       mistaken for an unplugged one. Subsequent refresh calls remain staged. */
    if(!probed){refresh();if(need_cea)refresh();}
    return 0;
}
static const struct GpuDisplayProvider api={GPUDISP_ABI_VERSION,sizeof(api),count,info,set_mode,present,refresh,check_mode};
const struct GpuDisplayProvider* gpu_ports_api(void){return &api;}
