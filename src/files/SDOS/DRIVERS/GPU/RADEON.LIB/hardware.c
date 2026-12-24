#include "radeon.h"
#include "si_dma.h"
#include "si_compute.h"
#include "si_clock.h"
#include "si_gart.h"
#include "user_api.h"
#include "driver_pci.h"
#include "radeon_gl.h"
#include "raster_shader.h"
#include "../../../LIBS/GRAPHICS/OPENGL.LIB/sdgl_device.h"
static const unsigned registers[RADEON_HW_REG_COUNT]={
    0x5428,0x2024,0x2c04,0x2c08,0x5490,0x20ac,0x8010,0xe50,0xec4,
    0x86d8,0xc104,0x1410,0x1400,0xd000,0xd034,0xd008,0xd00c,0xd800,0x98f8
};
static struct Hardware {
    const struct KernelApi* api;
    struct RadeonDma dma;
    struct RadeonCompute compute;
    struct RadeonGart gart;
    RadeonAddress fb,fb_end;
    unsigned char* pages;      /* from mem_alloc: the spare page and those of the test */
    unsigned wrong_at,wrong_is,seen[12];       /* what the test of direct writing found */
    struct RadeonTriangle triangles[RADEON_SHADER_TRIANGLES];
    unsigned triangle_count,background;
    struct RadeonHwReport report;
    unsigned mmio,vram,width,height,cache_line;
    unsigned char* backup;
    unsigned mapped;           /* bytes of the window that lead to the program's memory */
    int acquired;
} hw;
/* What a user needs at the end of the visible memory; the first RADEON_DMA_REGION bytes are the driver's. */
static unsigned region_size=RADEON_DMA_REGION;
#define GL_REGION (120U*1024U*1024U)       /* of 128 MiB that the processor can see */
#define GL_RASTER_CODE 0x140000U
#define GL_COPY_CODE 0x180000U
#define GL_PAGE_TABLE 0x1c0000U
static void zero(void* p,unsigned n){for(unsigned i=0;i<n;i++)((unsigned char*)p)[i]=0;}
static void stage(struct RadeonHwReport* r,int error,const char* s) {
    r->error=error;unsigned i=0;for(;s[i] && i+1<sizeof(r->stage);i++)r->stage[i]=s[i];r->stage[i]=0;
}
static unsigned mmio_read(void* unused,unsigned reg){(void)unused;return *(volatile unsigned*)(usize)(hw.mmio+reg);}
static void mmio_write(void* unused,unsigned reg,unsigned value){(void)unused;*(volatile unsigned*)(usize)(hw.mmio+reg)=value;}
static unsigned mem_read(void* unused,unsigned offset){(void)unused;return *(volatile unsigned*)(usize)(hw.vram+offset);}
static void mem_write(void* unused,unsigned offset,unsigned value){(void)unused;*(volatile unsigned*)(usize)(hw.vram+offset)=value;}
static void sync_vram(void* unused,unsigned offset,unsigned count) {
    (void)unused;
    if(offset>RADEON_DMA_REGION || count>RADEON_DMA_REGION-offset)return;
    unsigned end=offset+count;
    for(unsigned i=offset&~(hw.cache_line-1);i<end;i+=hw.cache_line) {
        const void* address=(const void*)(usize)(hw.vram+i);
        __asm__ volatile("clflush (%0)"::"r"(address):"memory");
    }
    __sync_synchronize();
}
static void service_input(void) {
    if(hw.api && hw.api->yield)hw.api->yield();
}
static void delay(void* unused,unsigned us){
    static unsigned pending;
    (void)unused;drv_delay_us(us);pending+=us;
    if(pending>=1000){pending=0;service_input();}
}
static unsigned bar_base(const struct RadeonInfo* p,unsigned i) {
    unsigned v=p->bars[i];
    if(!v || v==0xffffffffU || (v&1) || ((v&6)==4 && (i==5 || p->bars[i+1])))return 0;
    v&=~15U;return v>=0x10000000U && v<=0xffff0000U?v:0;
}
int radeon_hw_query(struct RadeonHwReport* out,unsigned size) {
    if(!out || size<sizeof(*out))return -1;
    zero(out,sizeof(*out));out->version=2;out->shutdown_safe=1;
    if(radeon_query(&out->pci,sizeof(out->pci)) || !out->pci.found){stage(out,-10,"No Radeon device present");return out->error;}
    if(!out->pci.supported_chip){stage(out,-11,"Only Hainan 1002:6663 is supported");return out->error;}
    if(out->pci.power_state!=0 || !(out->pci.command&2)){stage(out,-12,"Radeon is not in D0 with PCI memory enabled");return out->error;}
    out->mmio_base=bar_base(&out->pci,2);out->aperture_base=bar_base(&out->pci,0);
    if(!out->mmio_base || !out->aperture_base){stage(out,-13,"Unsupported or unassigned PCI BAR");return out->error;}
    /* This list contains direct status/configuration registers only. No
       indexed registers, interrupt acknowledgements, or reset registers. */
    for(unsigned i=0;i<RADEON_HW_REG_COUNT;i++)out->registers[i]=*(volatile unsigned*)(usize)(out->mmio_base+registers[i]);
    out->vram_mb=out->registers[0]&65535U;
    if(out->registers[0]==0xffffffffU || !out->vram_mb || out->vram_mb>16384){stage(out,-14,"VRAM/MMIO is unavailable; board initialization is required");return out->error;}
    stage(out,0,"Read-only Radeon register snapshot");return 0;
}
static unsigned aperture_size(const struct RadeonInfo* p) {
    struct DriverPci d={(u8)p->bus,(u8)p->slot,(u8)p->function,0,0};
    unsigned low=p->bars[0],high=p->bars[1],masklow,maskhigh=0xffffffffU;
    unsigned long flags;
    __asm__ volatile("pushf; pop %0; cli":"=r"(flags)::"memory");
    /* Standard PCI BAR sizing, only after verifying this offload GPU is idle.
       Restore both BAR halves and the exact command register before MMIO. */
    drv_pci_write16(&d,4,(u16)(p->command&~6U));
    drv_pci_write(&d,0x10,0xffffffffU);
    if((low&6)==4)drv_pci_write(&d,0x14,0xffffffffU);
    masklow=drv_pci_read(&d,0x10)&~15U;
    if((low&6)==4)maskhigh=drv_pci_read(&d,0x14);
    drv_pci_write(&d,0x10,low);if((low&6)==4)drv_pci_write(&d,0x14,high);
    drv_pci_write16(&d,4,(u16)p->command);
    __asm__ volatile("push %0; popf"::"r"(flags):"memory","cc");
    unsigned bytes=0U-masklow;
    if(maskhigh!=0xffffffffU || bytes<0x1000000U || (bytes&(bytes-1)) || bytes>0x40000000U)return 0;
    return bytes;
}
/* ---- the engine clock: a setting of this driver ---- */
#define SETTINGS "/SDOS/CONFIG/RADEON.INI"
static struct RadeonDmaIo card_io(void){return (struct RadeonDmaIo){&hw,mmio_read,mmio_write,mem_read,mem_write,sync_vram,delay};}
/* clock=MHZ. A line trying=1 is there from before the change until the card has passed its test
   at the new speed: if it froze the computer, the next start finds it and stays at 300 MHz. */
static unsigned setting(const struct KernelApi* api) {
    char s[128];usize n=0;unsigned mhz=0;
    if(!api->fs_read_file || api->fs_read_file(SETTINGS,s,sizeof(s)-1,&n) || n>=sizeof(s))return 0;
    s[n]=0;
    for(char* p=s;*p;p++) {
        if(p!=s && p[-1]!=10)continue;
        const char *a="trying=1",*b="clock=";unsigned i=0;
        while(a[i] && p[i]==a[i])i++;
        if(!a[i])return 0;
        for(i=0;b[i] && p[i]==b[i];)i++;
        if(!b[i])for(mhz=0;p[i]>=48 && p[i]<=57 && mhz<10000;i++)mhz=mhz*10+(unsigned)(p[i]-48);
    }
    return mhz;
}
static int save_setting(const struct KernelApi* api,unsigned mhz,int trying) {
    char s[32]="clock=000\n";if(mhz>999)return -1;
    s[6]=(char)(48+mhz/100);s[7]=(char)(48+mhz/10%10);s[8]=(char)(48+mhz%10);unsigned n=10;
    if(trying)for(const char* a="trying=1\n";*a;)s[n++]=*a++;
    return api->fs_write_file(SETTINGS,s,n);
}
static void safe_clock(void) {
    if(!hw.mmio)return;
    struct RadeonDmaIo io=card_io();unsigned now=radeon_clock_now(&io);
    if(now && now!=RADEON_CLOCK_SAFE)radeon_clock_set(&io,RADEON_CLOCK_SAFE);
}
/* After the self-test at 300 MHz. An error here is no error of the card: it goes on at 300. */
static int raise_clock(const struct KernelApi* api) {
    unsigned mhz=setting(api);struct RadeonDmaIo io=card_io();
    if(!mhz || mhz<=RADEON_CLOCK_SAFE || radeon_clock_temperature(&io)>=RADEON_CLOCK_HOT-10)return 0;
    if(save_setting(api,mhz,1))return 0;
    int rc=radeon_clock_set(&io,mhz);
    for(unsigned i=0;i<8 && !rc;i++)rc=radeon_compute_test(&hw.compute);
    if(!rc)return save_setting(api,mhz,0);
    safe_clock();return radeon_compute_test(&hw.compute);
}
static void counters(void) {
    hw.report.shutdown_safe=!hw.dma.active && !hw.compute.active;
    hw.report.cp_submissions=hw.compute.submissions;hw.report.shader_dispatches=hw.compute.dispatches;
    hw.report.cp_fence=hw.compute.fence;hw.report.cp_rptr=hw.compute.rptr;hw.report.cp_wptr=hw.compute.wptr;
    if(hw.dma.failed && !hw.report.error)stage(&hw.report,RADEON_DMA_TIMEOUT,"Radeon pixel submission or completion fence failed");
    hw.report.submissions=hw.dma.submissions;hw.report.filled_bytes=hw.dma.filled_bytes;
    hw.report.copied_bytes=hw.dma.copied_bytes;hw.report.fence=hw.dma.observed_fence;
    hw.report.rptr=hw.dma.rptr;hw.report.wptr=hw.dma.wptr*4;
}
static int close_device(void* state) {
    if(state!=&hw)return -1;
    int rc=radeon_compute_stop(&hw.compute);
    int dma_rc=radeon_dma_stop(&hw.dma);if(!rc)rc=dma_rc;counters();
    radeon_gart_stop(&hw.gart);
    if(hw.pages && !hw.compute.active){hw.api->mem_free(hw.pages);hw.pages=0;}
    if(hw.backup) {
        if(!hw.dma.active && !hw.compute.active && hw.acquired) {
            for(unsigned i=0;i<RADEON_DMA_REGION;i+=4)mem_write(0,i,*(unsigned*)(hw.backup+i));
            sync_vram(0,0,RADEON_DMA_REGION);
        }
        /* The GPU only ever sees VRAM addresses, not this CPU backup. */
        hw.api->mem_free(hw.backup);hw.backup=0;
    }
    if(!hw.compute.active)safe_clock();
    if(hw.dma.active || hw.compute.active)stage(&hw.report,-20,"GPU did not become idle; reboot before another Radeon test");
    hw.acquired=0;return rc;
}
static unsigned rgba(unsigned index) {
    if(index<16)return index==15?0xffffffU:0;
    if(index>=232){unsigned v=8+(index-232)*10;return v*0x10101U;}
    index-=16;return (index/36*51<<16)|((index/6%6)*51<<8)|(index%6*51);
}
static int clear_device(void* state,unsigned color) {
    if(state!=&hw || !hw.acquired || color>255)return -1;
    return radeon_dma_fill(&hw.dma,RADEON_DMA_SURFACE,hw.width*hw.height*4,rgba(color));
}
static int span_device(void* state,unsigned x,unsigned y,unsigned count,unsigned color) {
    if(state!=&hw || !hw.acquired || color>255 || y>=hw.height || x>hw.width || count>hw.width-x)return -1;
    if(!count)return 0;
    return radeon_dma_fill(&hw.dma,RADEON_DMA_SURFACE+(y*hw.width+x)*4,count*4,rgba(color));
}
static int readback_device(void* state,unsigned char* pixels,unsigned pitch) {
    if(state!=&hw || !hw.acquired || !pixels || pitch<hw.width || pitch>65536)return -1;
    int rc=radeon_dma_finish(&hw.dma);counters();
    if(rc){stage(&hw.report,rc,"Radeon frame fence timed out");return rc;}
    sync_vram(0,RADEON_DMA_SURFACE,hw.width*hw.height*4);
    for(unsigned y=0;y<hw.height;y++) {
      if((y&15U)==0)service_input();
      for(unsigned x=0;x<hw.width;x++) {
        unsigned v=mem_read(0,RADEON_DMA_SURFACE+(y*hw.width+x)*4);
        unsigned r=(v>>16)&255,g=(v>>8)&255,b=v&255;
        pixels[y*pitch+x]=(unsigned char)(16+((r*5+127)/255)*36+((g*5+127)/255)*6+(b*5+127)/255);
      }
    }
    return 0;
}
int radeon_hw_status(struct RadeonHwReport* out,unsigned size) {
    if(!out || size<sizeof(*out))return -1;counters();*out=hw.report;return 0;
}
int radeon_hw_open(const struct KernelApi* api,unsigned width,unsigned height,struct SdGlDevice* device,struct RadeonHwReport* out,unsigned size) {
    if(!out || size<sizeof(*out) || !api || !api->mem_alloc || !api->mem_free || !device)return -1;
    if(hw.acquired || hw.dma.active || hw.compute.active){*out=hw.report;stage(out,-15,"Radeon device is already in use or requires reboot");return -15;}
    zero(&hw,sizeof(hw));zero(device,sizeof(*device));hw.api=api;
    int rc=radeon_hw_query(&hw.report,sizeof(hw.report));if(rc)goto failure;
    if(!width || !height || width>1024 || height>1024 || width*height>RADEON_DMA_SURFACE_BYTES/4) {
        stage(&hw.report,-16,"Off-screen surface must fit within 1 MiB");goto failure;
    }
    if(!(hw.report.pci.command&4) || (hw.report.registers[6]&0x80000000U) ||
       hw.report.registers[14]==0xffffffffU || !(hw.report.registers[14]&1U) ||
       (hw.report.registers[13]&1) || (hw.report.registers[17]&1)) {
        stage(&hw.report,-17,"GPU is busy or bus mastering is disabled; no reset was attempted");goto failure;
    }
    if((hw.report.registers[4]&3)!=3 || hw.report.registers[5] || (hw.report.registers[11]&1)) {
        stage(&hw.report,-18,"BIOS VRAM aperture is disabled or existing GPU paging is active");goto failure;
    }
    unsigned a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    hw.cache_line=((b>>8)&255)*8;
    if(!(d&(1U<<19)) || !hw.cache_line || (hw.cache_line&(hw.cache_line-1))) {
        stage(&hw.report,-19,"CPU lacks the required cache-flush instruction");goto failure;
    }
    hw.mmio=hw.report.mmio_base;hw.report.aperture_bytes=aperture_size(&hw.report.pci);
    unsigned visible=hw.report.aperture_bytes,mb=hw.report.vram_mb;
    if(mb<4096 && visible>mb*1024U*1024U)visible=mb*1024U*1024U;
    if(visible<region_size || hw.report.aperture_base>0xffffffffU-visible) {
        stage(&hw.report,-21,"VRAM aperture size could not be verified below 4 GiB");goto failure;
    }
    unsigned region=visible-region_size,location=hw.report.registers[1];
    RadeonAddress fb=(RadeonAddress)(location&65535U)<<24,top=((RadeonAddress)(location>>16)+1)<<24;
    RadeonAddress cpu_fb=(RadeonAddress)hw.report.registers[2]<<8;
    if(top<=fb || cpu_fb<fb || cpu_fb+visible>top) {
        stage(&hw.report,-22,"BIOS CPU aperture and GPU framebuffer addresses disagree");goto failure;
    }
    hw.vram=hw.report.aperture_base+region;hw.width=width;hw.height=height;hw.fb=fb;hw.fb_end=top;
    hw.backup=api->mem_alloc(RADEON_DMA_REGION);
    if(!hw.backup){stage(&hw.report,-23,"Not enough RAM to preserve the VRAM test area");goto failure;}
    sync_vram(0,0,RADEON_DMA_REGION);
    for(unsigned i=0;i<RADEON_DMA_REGION;i+=4)*(unsigned*)(hw.backup+i)=mem_read(0,i);
    hw.acquired=1;
    for(unsigned i=0;i<64;i+=4)mem_write(0,RADEON_DMA_SCRATCH+i,0xa50f0000U+i);
    sync_vram(0,RADEON_DMA_SCRATCH,64);
    for(unsigned i=0;i<64;i+=4)if(mem_read(0,RADEON_DMA_SCRATCH+i)!=0xa50f0000U+i) {
        stage(&hw.report,-24,"CPU VRAM write/read verification failed");goto failure;
    }
    struct RadeonDmaIo io={&hw,mmio_read,mmio_write,mem_read,mem_write,sync_vram,delay};
    rc=radeon_dma_start(&hw.dma,&io,cpu_fb+region);
    if(rc){stage(&hw.report,rc,"DMA ring refused to start; see register snapshot");goto failure;}
    rc=radeon_dma_test(&hw.dma);
    if(rc){stage(&hw.report,rc,rc==RADEON_DMA_TIMEOUT?"DMA fence timed out; hardware initialization remains incomplete":"DMA fill/copy readback did not match");goto failure;}
    counters();stage(&hw.report,0,"GPU fill, copy, fence and CPU readback PASSED");
    *device=(struct SdGlDevice){2,SDGL_DEVICE_GPU_PIXELS,"Radeon DMA pixels / CPU geometry",&hw,clear_device,span_device,readback_device,close_device,0};
    *out=hw.report;return 0;
failure:
    if(hw.backup || hw.dma.active)close_device(&hw);
    *out=hw.report;return out->error?out->error:-1;
}
int radeon_hw_test(const struct KernelApi* api,struct RadeonHwReport* out,unsigned size) {
    struct SdGlDevice device;int rc=radeon_hw_open(api,64,64,&device,out,size);
    if(!rc){int stop=device.close(device.state);if(stop)rc=stop;radeon_hw_status(out,size);}
    return rc;
}
static int shader_clear(void* state,unsigned color) {
    if(state!=&hw || !hw.acquired || color>255 || hw.compute.failed)return -1;
    hw.triangle_count=0;hw.background=rgba(color);return 0;
}
static int shader_triangle(void* state,const int* xyz,unsigned color) {
    if(state!=&hw || !hw.acquired || !xyz || color>255 || hw.compute.failed || hw.triangle_count>=RADEON_SHADER_TRIANGLES)return -1;
    for(unsigned i=0;i<9;i++)if(xyz[i]<-65536 || xyz[i]>65536)return -1;
    struct RadeonTriangle* t=&hw.triangles[hw.triangle_count++];
    for(unsigned i=0;i<9;i++)t->xyz[i]=xyz[i];t->color=rgba(color);return 0;
}
static int shader_readback(void* state,unsigned char* pixels,unsigned pitch) {
    if(state!=&hw || !hw.acquired || !pixels || pitch<hw.width || pitch>65536)return -1;
    int rc=radeon_compute_frame(&hw.compute,hw.width,hw.height,hw.triangles,hw.triangle_count,hw.background);
    counters();if(rc){stage(&hw.report,rc,"GCN render/compute fence failed; no CPU rendering fallback");return rc;}
    for(unsigned y=0;y<hw.height;y++) {
        if((y&15U)==0)service_input();
        for(unsigned x=0;x<hw.width;x++) {
            unsigned v=mem_read(0,RADEON_DMA_SURFACE+(y*hw.width+x)*4);
            unsigned r=(v>>16)&255,g=(v>>8)&255,b=v&255;
            pixels[y*pitch+x]=(unsigned char)(16+((r*5+127)/255)*36+((g*5+127)/255)*6+(b*5+127)/255);
        }
    }
    return 0;
}
extern const unsigned char radeon_pfp_firmware[],radeon_me_firmware[],radeon_ce_firmware[];
static unsigned firmware_check(const unsigned char* data) {
    unsigned hash=2166136261U;
    for(unsigned i=0;i<8576;i++)hash=(hash^data[i])*16777619U;
    return hash;
}
int radeon_shader_open(const struct KernelApi* api,unsigned w,unsigned h,struct SdGlDevice* device,struct RadeonHwReport* out,unsigned size) {
    if(!out || size<sizeof(*out))return -1;
    if(firmware_check(radeon_pfp_firmware)!=0xb457c280U || firmware_check(radeon_me_firmware)!=0xaaeb6318U ||
       firmware_check(radeon_ce_firmware)!=0xa2925e1bU) {
        zero(out,sizeof(*out));out->shutdown_safe=1;stage(out,-34,"Embedded Hainan firmware is corrupt; no GPU writes attempted");return -34;
    }
    int rc=radeon_hw_open(api,w,h,device,out,size);if(rc)return rc;
    zero(device,sizeof(*device));
    rc=radeon_dma_stop(&hw.dma);
    if(rc){stage(&hw.report,rc,"DMA did not stop before starting the graphics command processor");goto fail;}
    struct RadeonDmaIo io={&hw,mmio_read,mmio_write,mem_read,mem_write,sync_vram,delay};
    rc=radeon_compute_start(&hw.compute,&io,hw.dma.base,radeon_pfp_firmware,radeon_me_firmware,radeon_ce_firmware);
    if(rc){stage(&hw.report,rc,"Hainan firmware/command-processor initialization failed");goto fail;}
    rc=radeon_compute_test(&hw.compute);
    if(rc){stage(&hw.report,rc,"GCN shader coverage/depth/readback self-test failed");goto fail;}
    counters();stage(&hw.report,0,"GCN shader rendering and GPU depth/readback self-test PASSED");
    *device=(struct SdGlDevice){2,SDGL_DEVICE_GPU_PIXELS|SDGL_DEVICE_GPU_TRIANGLES,
        "Hainan GCN shader renderer",&hw,shader_clear,0,shader_readback,close_device,shader_triangle};
    *out=hw.report;return 0;
fail:
    close_device(&hw);*out=hw.report;return rc;
}
/* A program that crashed (or a restart without a reset) leaves the command processor on. It
   is only taken from there if nobody has given it work for a while. */
static int take_over(const struct KernelApi* api) {
    struct RadeonHwReport r;
    if(radeon_hw_query(&r,sizeof(r)))return 0;           /* the open that follows says why */
    hw.api=api;hw.mmio=r.mmio_base;struct RadeonDmaIo io=card_io();
    if((mmio_read(0,0x86d8)&0x15000000U)==0x15000000U && !mmio_read(0,0xc104)){radeon_gart_forget(&io);return 0;}
    unsigned write=mmio_read(0,0xc114);
    for(unsigned i=0;i<40;i++) {
        if(mmio_read(0,0xc114)!=write || (mmio_read(0,0x8010)&0x80000000U))return -1;
        for(unsigned j=0;j<5;j++)delay(0,1000);
    }
    mmio_write(0,0x86d8,0x15000000U);delay(0,1000);
    if(mmio_read(0,0x8010)&0x80000000U)return -1;
    mmio_write(0,0xc104,0);radeon_gart_forget(&io);return 0;
}
/* The speed now, and the temperature; mhz=0 changes nothing, else it becomes the setting. */
int radeon_clock(const struct KernelApi* api,unsigned mhz,unsigned* now,unsigned* degrees) {
    struct RadeonHwReport r;struct RadeonDmaIo io=card_io();
    if(!api || !now || !degrees || hw.acquired)return -1;
    int rc=radeon_hw_query(&r,sizeof(r));if(rc)return rc;
    hw.mmio=r.mmio_base;*now=radeon_clock_now(&io);*degrees=radeon_clock_temperature(&io);hw.mmio=0;
    if(!mhz)return (int)setting(api);
    if(mhz!=300 && mhz!=400 && mhz!=650)return RADEON_CLOCK_NOT_A_SPEED;
    return save_setting(api,mhz,0)?-2:(int)mhz;
}
int radeon_gl_open(const struct KernelApi* api,struct RadeonGl* gl,struct RadeonHwReport* out,unsigned size) {
    if(!api || !gl || !out || size<sizeof(*out) || !api->mem_protect)return -1;
    if(hw.acquired || hw.dma.active || hw.compute.active)return -15;
    if(take_over(api)){zero(out,sizeof(*out));out->shutdown_safe=1;stage(out,-35,"Another program is using the Radeon");return -35;}
    safe_clock();                                       /* a program that crashed left it higher */
    struct SdGlDevice device;region_size=GL_REGION;
    int rc=radeon_shader_open(api,64,64,&device,out,size);region_size=RADEON_DMA_REGION;if(rc)return rc;
    if(api->mem_protect((void*)(usize)hw.vram,GL_REGION,MEM_PROTECT_DEVICE)) {
        stage(&hw.report,-36,"The card's memory cannot be made fast to write");close_device(&hw);*out=hw.report;return -36;
    }
    for(unsigned i=0;i<sizeof(radeon_raster_shader)/4;i++)mem_write(0,GL_RASTER_CODE+i*4,radeon_raster_shader[i]);
    for(unsigned i=0;i<sizeof(radeon_copy_shader)/4;i++)mem_write(0,GL_COPY_CODE+i*4,radeon_copy_shader[i]);
    sync_vram(0,GL_RASTER_CODE,RADEON_DMA_REGION-GL_RASTER_CODE);
    if(raise_clock(api)){stage(&hw.report,-37,"The card failed its test after a change of its clock");close_device(&hw);*out=hw.report;return -37;}
    gl->version=1;gl->size=GL_REGION;gl->first=RADEON_DMA_REGION;gl->memory=(volatile unsigned char*)(usize)hw.vram;gl->state=&hw;
    *out=hw.report;return 0;
}
static int gl_run(void* state,unsigned code,unsigned rsrc1,unsigned params,unsigned x,unsigned y) {
    if(state!=&hw || !hw.acquired || (params&3) || params<RADEON_DMA_REGION || params>GL_REGION-64)return -1;
    int rc=radeon_compute_run(&hw.compute,code,rsrc1,GL_REGION,params,x,y);
    /* What the processor reads next is not an old copy in the card's host interface. */
    mmio_write(0,0x5480,1);(void)mmio_read(0,0x5480);__sync_synchronize();
    if(rc){counters();stage(&hw.report,rc,"OpenGL shader fence failed");}
    return rc;
}
int radeon_gl_raster(void* state,unsigned params,unsigned x,unsigned y){return gl_run(state,GL_RASTER_CODE,RADEON_RASTER_RSRC1,params,x,y);}
int radeon_gl_copy(void* state,unsigned params,unsigned x,unsigned y){return gl_run(state,GL_COPY_CODE,RADEON_COPY_RSRC1,params,x,y);}
int radeon_gl_begin(void* state,unsigned params,unsigned x,unsigned y,unsigned* ticket) {
    if(state!=&hw || !hw.acquired || (params&3) || params<RADEON_DMA_REGION || params>GL_REGION-64)return -1;
    static unsigned runs;
    if(!(++runs&255U)) {                                /* too hot? then slower for the rest of this program */
        struct RadeonDmaIo io=card_io();
        if(radeon_clock_temperature(&io)>=RADEON_CLOCK_HOT && radeon_clock_now(&io)>RADEON_CLOCK_SAFE) {
            for(unsigned i=0;i<20000 && !radeon_compute_done(&hw.compute,hw.compute.sequence);i++)delay(0,50);
            for(unsigned i=0;i<1000 && (mmio_read(0,0x8010)&0x80000000U);i++)delay(0,50);
            safe_clock();
        }
    }
    int rc=radeon_compute_begin(&hw.compute,GL_RASTER_CODE,RADEON_RASTER_RSRC1,GL_REGION,params,x,y,ticket);
    if(rc){counters();stage(&hw.report,rc,"OpenGL shader could not start");}
    return rc;
}
int radeon_gl_done(void* state,unsigned ticket) {
    if(state!=&hw || !hw.acquired)return -1;
    int rc=radeon_compute_done(&hw.compute,ticket);
    if(rc>0){mmio_write(0,0x5480,1);(void)mmio_read(0,0x5480);__sync_synchronize();}
    return rc;
}
/* ---- the card writes into the computer's memory ---- */
#define DIRECT "/SDOS/CONFIG/RADEON.MEM"
#define TEST_PAGES 4U
/* From one address of the card to another; what the processor reads next is not an old copy. */
static int test_copy(RadeonAddress from,RadeonAddress to,unsigned pages) {
    unsigned ticket;int rc=radeon_compute_copy(&hw.compute,from,to,pages*4096,&ticket);if(rc)return rc;
    for(unsigned i=0;!(rc=radeon_compute_done(&hw.compute,ticket));i++) {
        if(i>=20000){hw.compute.failed=1;return -31;}
        delay(0,5);
    }
    mmio_write(0,0x5480,1);(void)mmio_read(0,0x5480);__sync_synchronize();return rc<0?rc:0;
}
/* Every step is one that does no harm if the one before it did not do what it should: first the
   card only reads (its table forbids writing), then it writes between two pages it must leave alone. */
static int test_direct(void) {
    unsigned* spare=(unsigned*)(((usize)hw.pages+4095)&~(usize)4095),*t=spare+1024;
    RadeonAddress window=hw.gart.window,surface=hw.compute.base+RADEON_DMA_SURFACE;unsigned memory=(unsigned)(usize)t;
    for(unsigned i=0;i<1024;i++)spare[i]=0x51a7e000U+i;
    for(unsigned i=0;i<TEST_PAGES*1024;i++)t[i]=i*2654435761U^0x3c5a0f69U;
    if(radeon_compute_test(&hw.compute))return -1;       /* its own memory is where it was */
    if(radeon_gart_map(&hw.gart,0,memory,TEST_PAGES,RADEON_GART_READ))return -2;
    for(unsigned i=0;i<(TEST_PAGES+1)*1024;i++)mem_write(0,RADEON_DMA_SURFACE+i*4,0);
    sync_vram(0,RADEON_DMA_SURFACE,(TEST_PAGES+1)*4096);
    if(test_copy(window,surface,TEST_PAGES+1))return -3;
    sync_vram(0,RADEON_DMA_SURFACE,(TEST_PAGES+1)*4096);
    for(unsigned i=0;i<(TEST_PAGES+1)*1024;i++)
        if(mem_read(0,RADEON_DMA_SURFACE+i*4)!=(i<TEST_PAGES*1024?i*2654435761U^0x3c5a0f69U:0x51a7e000U+(i&1023))){hw.wrong_at=i;hw.wrong_is=mem_read(0,RADEON_DMA_SURFACE+i*4);return -4;}
    if(radeon_gart_map(&hw.gart,1,memory+4096,2,RADEON_GART_WRITE))return -5;
    for(unsigned round=0;round<32;round++) {
        for(unsigned i=0;i<2048;i++)mem_write(0,RADEON_DMA_SURFACE+i*4,(i+round*77)*40503U+0x1357U);
        sync_vram(0,RADEON_DMA_SURFACE,8192);
        if(test_copy(surface,window+4096,2))return -6;
        for(unsigned i=0;i<2048;i++)if(((volatile unsigned*)t)[1024+i]!=(i+round*77)*40503U+0x1357U){hw.wrong_at=i;hw.wrong_is=t[1024+i];return -7;}
        for(unsigned i=0;i<1024;i++)if(t[i]!=(i*2654435761U^0x3c5a0f69U) || t[3072+i]!=((3072+i)*2654435761U^0x3c5a0f69U) || spare[i]!=0x51a7e000U+i)return -8;
    }
    return 0;
}
/* The bridge above the card must let it reach memory. */
static void open_bridge(void) {
    for(unsigned slot=0;slot<32;slot++)for(unsigned f=0;f<8;f++) {
        struct DriverPci d={0,(u8)slot,(u8)f,0,0};
        if(drv_pci_read(&d,0)==0xffffffffU || ((drv_pci_read(&d,0xc)>>16)&127)!=1 || ((drv_pci_read(&d,0x18)>>8)&255)!=hw.report.pci.bus)continue;
        unsigned command=drv_pci_read(&d,4)&65535U;if(!(command&4))drv_pci_write16(&d,4,(u16)(command|4));
    }
}
/* What the card's memory controller says, before it is switched off again. */
static const unsigned looked_at[12]={0x2024,0x2028,0x202c,0x2030,0x2034,0x2038,0x155c,0x153c,0x1410,0x2064,0x14fc,0x14dc};
/* "off", the step that failed, where and what the first wrong word was, the registers above. */
static void write_off(int rc) {
    char s[256];unsigned n=0,v[15]={(unsigned)-rc,hw.wrong_at,hw.wrong_is};
    for(unsigned i=0;i<12;i++)v[3+i]=hw.seen[i];
    for(const char* a="off";*a;)s[n++]=*a++;
    for(unsigned i=0;i<15;i++){s[n++]=' ';for(int b=28;b>=0;b-=4)s[n++]="0123456789abcdef"[(v[i]>>b)&15];}
    s[n++]='\n';hw.api->fs_write_file(DIRECT,s,n);
}
/* The file says "trying" while the card does this for the first time: if that froze the computer,
   the next start finds it and never tries again. */
static int start_direct(void) {
    char s[512];usize n=0;int known=0;
    if(!hw.api->fs_read_file(DIRECT,s,sizeof(s)-1,&n) && n) {
        if(s[0]!='w')return -20;                         /* trying, or off */
        known=1;
    }
    if(!known && hw.api->fs_write_file(DIRECT,"trying\n",7))return -21;
    hw.pages=hw.api->mem_alloc((TEST_PAGES+2)*4096);
    if(!hw.pages)return -22;                             /* "trying" stays: harmless */
    unsigned spare=((unsigned)(usize)hw.pages+4095)&~4095U;struct RadeonDmaIo io=card_io();open_bridge();
    int rc=radeon_gart_start(&hw.gart,&io,hw.compute.base,GL_PAGE_TABLE,hw.fb,hw.fb_end,spare);
    if(!rc){rc=test_direct();if(rc)rc-=30;}
    if(rc) {
        for(unsigned i=0;i<12;i++)hw.seen[i]=mmio_read(0,looked_at[i]);
        radeon_gart_stop(&hw.gart);
        if(!hw.compute.active || hw.compute.failed || radeon_compute_test(&hw.compute))hw.compute.failed=1;
        write_off(rc);
    } else if(!known)hw.api->fs_write_file(DIRECT,"works\n",6);
    return rc;
}
int radeon_gl_map(void* state,void* memory,unsigned bytes) {
    static int refused;
    if(state!=&hw || !hw.acquired || !hw.compute.active || hw.compute.failed)return -1;
    for(unsigned i=0;i<20000 && !radeon_compute_done(&hw.compute,hw.compute.sequence);i++)delay(0,50);
    if(radeon_compute_done(&hw.compute,hw.compute.sequence)<=0)return -2;
    hw.mapped=0;if(hw.gart.active && radeon_gart_map(&hw.gart,0,0,RADEON_GART_PAGES,RADEON_GART_READ))return -3;
    if(!memory)return 0;
    usize at=(usize)memory;unsigned count=bytes/4096;
    if(!bytes || (bytes&4095) || (at&4095) || count>RADEON_GART_PAGES || at>0xffffffffU || bytes>0xffffffffU-(unsigned)at)return -4;
    if(!hw.gart.active) {
        if(refused)return refused;
        int rc=start_direct();if(rc)return refused=rc;
        if(radeon_gart_map(&hw.gart,0,0,RADEON_GART_PAGES,RADEON_GART_READ))return -3;
    }
    if(radeon_gart_map(&hw.gart,0,(unsigned)at,count,RADEON_GART_WRITE))return -3;
    hw.mapped=bytes;return 0;
}
int radeon_gl_send(void* state,unsigned from,unsigned to,unsigned bytes,unsigned* ticket) {
    if(state!=&hw || !hw.acquired || !hw.gart.active || from<RADEON_DMA_REGION || from>GL_REGION || bytes>GL_REGION-from || to>hw.mapped || bytes>hw.mapped-to)return -1;
    return radeon_compute_copy(&hw.compute,hw.compute.base+from,hw.gart.window+to,bytes,ticket);
}
int radeon_gl_close(void* state){return close_device(state);}
/* Before a restart or switching off (driver_manager.h): the engines finish what they do and
   stop. Interrupts are off and no other task may run: without hw.api delay() does not yield. */
int driver_shutdown(void) {
    hw.api=0;
    int rc=radeon_compute_stop(&hw.compute),dma_rc=radeon_dma_stop(&hw.dma);
    radeon_gart_stop(&hw.gart);
    if(!hw.compute.active)safe_clock();
    hw.acquired=0;return rc?rc:dma_rc;
}
int radeon_shader_test(const struct KernelApi* api,struct RadeonHwReport* out,unsigned size) {
    struct SdGlDevice device;int rc=radeon_shader_open(api,64,64,&device,out,size);
    if(!rc){rc=device.close(device.state);radeon_hw_status(out,size);}return rc;
}
