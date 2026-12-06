#include "panel.h"
#include "../GPUDISP.LIB/gpudisp_hw.h"

#define PANEL_ENABLE 0x80000000U
#define PANEL_BYTES (8U*1024*1024)
#define PANEL_PITCH 5504U
#define PANEL_SOURCE ((1365U<<16)|767U)
static struct IntelPanelHost panel_host;
static struct IntelPanelInfo panel_info;
static struct BootVideo panel_boot;
static volatile unsigned char *panel_mmio;
static unsigned panel_aperture,panel_aperture_bytes,panel_slot,panel_pipe;
static unsigned panel_original[8];
static unsigned char *panel_allocation,*panel_memory;
static int panel_initialized,panel_capable,panel_native,panel_mapped,panel_poisoned;

static unsigned panel_rd(unsigned r){return gpu_read32(panel_mmio,r);}
static void panel_wr(unsigned r,unsigned v){gpu_write32(panel_mmio,r,v);(void)panel_rd(r);}
static unsigned panel_pr(unsigned r){return r+panel_pipe*0x1000U;}
static unsigned panel_pf(unsigned r){return r+panel_pipe*0x800U;}
static unsigned panel_wm(void){return panel_pipe==2?0x45200U:0x45100U+panel_pipe*4;}
static int panel_status(unsigned s){panel_info.status=s;return -1;}
static int panel_frame(void) {
    unsigned start=panel_host.uptime_ms(),first=panel_rd(panel_pr(0x70040));
    for(unsigned n=0;n<10000000U;n++) {
        if(panel_rd(panel_pr(0x70040))!=first)return 1;
        if((unsigned)(panel_host.uptime_ms()-start)>=100)return 0;
        __asm__ volatile("pause");
    }
    return 0;
}
static void panel_snapshot(void) {
    panel_info.ddi=panel_rd(0x64000);
    panel_info.transcoder=panel_rd(0x6f400);
    panel_info.pipeconf=panel_rd(0x7f008);
    panel_info.htotal=panel_rd(0x6f000);panel_info.vtotal=panel_rd(0x6f00c);
    panel_info.pipesrc=panel_rd(panel_pr(0x6001c));
    panel_info.source_width=((panel_info.pipesrc>>16)&0xfff)+1;
    panel_info.source_height=(panel_info.pipesrc&0xfff)+1;
    panel_info.plane=panel_rd(panel_pr(0x70180));
    panel_info.stride=panel_rd(panel_pr(0x70188));
    panel_info.surface=panel_rd(panel_pr(0x7019c));
    panel_info.fitter=panel_rd(panel_pf(0x68080));
}
static int panel_validate(void) {
    panel_snapshot();
    unsigned input=(panel_info.transcoder>>12)&7;
    if(!(panel_info.ddi&PANEL_ENABLE)||!(panel_info.transcoder&PANEL_ENABLE)||
       (panel_info.transcoder&(7U<<28))||
       (panel_info.transcoder&(7U<<24))!=(2U<<24)||
       (panel_info.pipeconf&0xc0000000U)!=0xc0000000U||
       (input!=0&&input!=4&&input!=5&&input!=6)||
       (input==5?1U:input==6?2U:0U)!=panel_pipe)
        return panel_status(PANEL_LINK_OFF);
    if(panel_rd(panel_pr(0x60400))&PANEL_ENABLE)return panel_status(PANEL_LINK_OFF);
    /* Samsung LTN156AT32L01 report: preserve the firmware's trained eDP link,
       M/N, PLL, lane count, bpc and sync polarity. Never synthesize timings. */
    if(panel_info.htotal!=((1525U<<16)|1365U)||
       panel_rd(0x6f004)!=panel_info.htotal||
       panel_rd(0x6f008)!=((1445U<<16)|1413U)||
       panel_info.vtotal!=((789U<<16)|767U)||
       panel_rd(0x6f010)!=panel_info.vtotal||
       panel_rd(0x6f014)!=((774U<<16)|769U)||
       (panel_info.pipeconf&(3U<<21)))return panel_status(PANEL_UNKNOWN_TIMING);
    panel_info.native_width=1366;panel_info.native_height=768;
    if((panel_info.plane&(PANEL_ENABLE|(15U<<26)))!=(PANEL_ENABLE|(6U<<26))||
       (panel_info.plane&((1U<<25)|(1U<<22)|(1U<<20)|(1U<<15)|(1U<<10)))||
       panel_rd(panel_pr(0x701a4))||panel_rd(panel_pr(0x70184)))
        return panel_status(PANEL_UNSAFE_PLANE);
    if((panel_rd(0x43208)|panel_rd(0x64800)|panel_rd(0x43408))&PANEL_ENABLE)
        return panel_status(PANEL_LOW_POWER); /* FBC, PSR, IPS need full ownership. */
    for(unsigned p=0;p<3;p++) {
        unsigned base=p*0x1000;
        if((panel_rd(0x70280+base)&PANEL_ENABLE)||(panel_rd(0x70080+base)&0x3f))
            return panel_status(PANEL_UNSAFE_PLANE);
        if(!(panel_rd(0x70180+base)&PANEL_ENABLE))continue;
        unsigned surface=panel_rd(0x7019c+base)&0xfffff000U;
        unsigned stride=panel_rd(0x70188+base)&0xffffffc0U;
        unsigned height=(panel_rd(0x6001c+base)&0xfffU)+1;
        if((panel_rd(0x70180+base)&(1U<<10))||!stride||stride>65536U||
           surface>=panel_aperture_bytes||stride*height>panel_aperture_bytes-surface)
            return panel_status(PANEL_GGTT_CONFLICT);
        if(p==panel_pipe&&panel_native)continue;
        /* Include one MiB of guard space for undocumented firmware offsets. */
        unsigned end=surface+stride*height;
        if(surface<panel_slot+PANEL_BYTES&&end+1024U*1024>panel_slot)
            return panel_status(PANEL_GGTT_CONFLICT);
    }
    unsigned expected=panel_native?PANEL_SOURCE:((panel_boot.width-1)<<16)|(panel_boot.height-1);
    if(panel_info.pipesrc!=expected||panel_info.stride!=(panel_native?PANEL_PITCH:panel_boot.pitch)||
       panel_info.surface!=(panel_native?panel_slot:panel_boot.address-panel_aperture)||
       (!panel_native&&(panel_boot.red_shift!=16||panel_boot.green_shift!=8||panel_boot.blue_shift)))
        return panel_status(PANEL_BOOT_MISMATCH);
    if(panel_info.fitter&PANEL_ENABLE) {
        if(((panel_info.fitter>>29)&3)!=panel_pipe)return panel_status(PANEL_UNSAFE_PLANE);
    } else if(!panel_native&&expected!=PANEL_SOURCE)return panel_status(PANEL_BOOT_MISMATCH);
    return 0;
}
int fb_init(const struct IntelPanelHost *h) {
    if(panel_initialized)return panel_capable&&!panel_poisoned?0:-1;
    if(!h||h->size<sizeof(*h)||!h->uptime_ms||!h->allocate||!h->release||!h->physical_address)return -1;
    if(!boot_video_valid())return -1;
    panel_host=*h;panel_boot=*boot_video();panel_initialized=1;
    if(gpu_pci_read(16,0)!=0x04168086U||gpu_pci_read(16,0x2c)!=0x380117aaU)
        return panel_status(PANEL_WRONG_DEVICE);
    unsigned bar=gpu_pci_read(16,0x10),fb=gpu_pci_read(16,0x18);
    if((bar&7)!=4||(fb&7)!=4||gpu_pci_read(16,0x14)||gpu_pci_read(16,0x1c)||
       (bar&~15U)<0x10000000U||(bar&~15U)>0xffc00000U||(fb&~15U)<0x10000000U)
        return panel_status(PANEL_BAD_BAR);
    unsigned short command=(unsigned short)gpu_pci_read(16,4);
    if(!(command&2))return panel_status(PANEL_BAD_BAR);
    GpuAddress flags=gpu_lock();
    gpu_pci_command(16,(unsigned short)(command&~2U));
    gpu_pci_write(16,0x18,~0U);
    unsigned mask=gpu_pci_read(16,0x18)&~15U;
    gpu_pci_write(16,0x18,fb);gpu_pci_command(16,command);gpu_unlock(flags);
    panel_aperture=fb&~15U;panel_aperture_bytes=~mask+1U;
    if(!mask||panel_aperture_bytes<32U*1024*1024||panel_aperture_bytes>512U*1024*1024||
       (panel_aperture_bytes&(panel_aperture_bytes-1))||panel_aperture_bytes-1>~0U-panel_aperture)
        return panel_status(PANEL_BAD_BAR);
    /* HDMI owns the final eight MiB; the panel owns the preceding eight MiB. */
    panel_slot=panel_aperture_bytes-2*PANEL_BYTES;
    panel_mmio=gpu_map(bar&~15U,4U*1024*1024);
    if(!panel_mmio)return panel_status(PANEL_BAD_BAR);
    unsigned input=(panel_rd(0x6f400)>>12)&7;
    panel_pipe=input==5?1:input==6?2:0;panel_info.pipe=panel_pipe;
    if(panel_validate())return -1;
    unsigned regs[]={panel_pr(0x6001c),panel_pr(0x70188),panel_pr(0x7019c),
        panel_pf(0x68080),panel_pf(0x68070),panel_pf(0x68074),panel_wm(),panel_pr(0x70180)};
    for(unsigned i=0;i<8;i++)panel_original[i]=panel_rd(regs[i]);
    panel_capable=1;
    panel_info.status=panel_boot.width==1366&&panel_boot.height==768?PANEL_NATIVE:PANEL_READY;
    return 0;
}
int fb_check_mode(int w,int h) {
    if(panel_poisoned||!boot_video_valid())return -1;
    if(!panel_initialized)return w==(int)boot_video()->width&&h==(int)boot_video()->height?0:-1;
    if(w==(int)panel_boot.width&&h==(int)panel_boot.height)return 0;
    return panel_capable&&w==1366&&h==768?0:-1;
}
int fb_panel_info(struct IntelPanelInfo *out) {
    if(!out||out->size<sizeof(*out))return -1;
    struct IntelPanelInfo value=panel_info;
    value.size=sizeof(value);value.version=INTEL_PANEL_INFO_VERSION;
    int at_native=!panel_poisoned&&(panel_native||(panel_capable&&panel_boot.width==1366&&panel_boot.height==768));
    value.flags=(panel_capable&&!panel_poisoned?INTEL_PANEL_CAN_NATIVE:0)|(at_native?INTEL_PANEL_IS_NATIVE:0);
    value.boot_width=panel_initialized?panel_boot.width:boot_video()->width;
    value.boot_height=panel_initialized?panel_boot.height:boot_video()->height;
    value.width=boot_video()->width;value.height=boot_video()->height;value.pitch=boot_video()->pitch;
    *out=value;return 0;
}
static int panel_map(void) {
    if(panel_mapped)return 0;
    panel_allocation=panel_host.allocate(PANEL_BYTES+4095);
    if(!panel_allocation)return panel_status(PANEL_NO_MEMORY);
    panel_memory=(unsigned char*)(((GpuAddress)panel_allocation+4095)&~(GpuAddress)4095);
    unsigned physical=panel_host.physical_address(panel_memory);
    if(!physical||(physical&4095)||physical>~0U-PANEL_BYTES)goto bad;
    for(unsigned i=0;i<PANEL_BYTES/4096;i++)
        if(panel_host.physical_address(panel_memory+i*4096)!=physical+i*4096)goto bad;
    for(unsigned i=0;i<PANEL_BYTES;i++)panel_memory[i]=0;
#ifndef GPUDISP_TEST
    for(unsigned i=0;i<PANEL_BYTES;i+=64)__asm__ volatile("clflush (%0)"::"r"(panel_memory+i):"memory");
    __asm__ volatile("mfence":::"memory");
#endif
    for(unsigned i=0;i<PANEL_BYTES/4096;i++)
        panel_wr(0x200000+((panel_slot>>12)+i)*4,(physical+i*4096)|1U);
    panel_wr(0x101008,1);panel_mapped=1;return 0;
bad:
    panel_host.release(panel_allocation);panel_allocation=panel_memory=0;
    return panel_status(PANEL_NO_MEMORY);
}
static void panel_program(int native) {
    /* Native link timing is unchanged (i915 intel_update_pipe_config fastset).
       LP watermarks must stay off across both drivers after a source resize. */
    for(unsigned r=0x45108;r<=0x45110;r+=4)panel_wr(r,panel_rd(r)&~PANEL_ENABLE);
    panel_wr(panel_wm(),native?(panel_original[6]&~(127U<<16))|(127U<<16):panel_original[6]);
    panel_wr(panel_pr(0x6001c),native?PANEL_SOURCE:panel_original[0]);
    if(panel_original[3]&PANEL_ENABLE) {
        panel_wr(panel_pf(0x68080),native?0:panel_original[3]);
        panel_wr(panel_pf(0x68070),native?0:panel_original[4]);
        panel_wr(panel_pf(0x68074),native?0:panel_original[5]);
    }
    panel_wr(panel_pr(0x70188),native?PANEL_PITCH:panel_original[1]);
    panel_wr(panel_pr(0x70180),panel_original[7]);
    panel_wr(panel_pr(0x7019c),native?panel_slot:panel_original[2]);
}
static int panel_scanout_matches(int native) {
    unsigned surface=native?panel_slot:panel_original[2];
    /* A latched surface does not prove that the source size/stride changed.
       Confirm geometry too before publishing new BootVideo dimensions. */
    return panel_rd(panel_pr(0x6001c))==(native?PANEL_SOURCE:panel_original[0])&&
        panel_rd(panel_pr(0x70188))==(native?PANEL_PITCH:panel_original[1])&&
        panel_rd(panel_pr(0x70180))==panel_original[7]&&
        panel_rd(panel_pr(0x7019c))==surface&&
        (panel_rd(panel_pr(0x701ac))&0xfffff000U)==surface&&
        panel_rd(panel_pf(0x68080))==(native?0:panel_original[3])&&
        (!(panel_original[3]&PANEL_ENABLE)||
         (panel_rd(panel_pf(0x68070))==(native?0:panel_original[4])&&
          panel_rd(panel_pf(0x68074))==(native?0:panel_original[5])));
}
static int panel_set_mode(int w,int h) {
    if(fb_check_mode(w,h))return -1;
    int native=panel_capable&&w==1366&&h==768&&
        (panel_boot.width!=1366||panel_boot.height!=768);
    if(native==panel_native)return 0;
    if(panel_validate()){panel_capable=0;return -1;}
    if(!panel_frame())return panel_status(PANEL_FRAME_TIMEOUT);
    if(native&&panel_map())return -1;
    if(!panel_frame())return panel_status(PANEL_FRAME_TIMEOUT);
    panel_program(native);
    if(!panel_frame()||!panel_frame()||!panel_scanout_matches(native)) {
        panel_program(panel_native);
        if(!panel_frame()||!panel_frame()||!panel_scanout_matches(panel_native)) {
            panel_poisoned=1;panel_capable=0;panel_snapshot();return panel_status(PANEL_QUARANTINED);
        }
        panel_snapshot();
        return panel_status(PANEL_FRAME_TIMEOUT);
    }
    /* Keep GGTT backing pinned for library/kernel lifetime, even after rollback.
       Terminal/panic rendering uses the same CPU-visible aperture mapping. */
    GpuAddress flags=gpu_lock();
    if(native) {
        boot_video()->address=panel_aperture+panel_slot;
        boot_video()->width=1366;boot_video()->height=768;boot_video()->pitch=PANEL_PITCH;
    } else {
        unsigned text=boot_video()->text_mode;*boot_video()=panel_boot;boot_video()->text_mode=text;
    }
    gpu_unlock(flags);
    panel_native=native;panel_info.status=native?PANEL_NATIVE:PANEL_READY;
    panel_snapshot();return 0;
}
