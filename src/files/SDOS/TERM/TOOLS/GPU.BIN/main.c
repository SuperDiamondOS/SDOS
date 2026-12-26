#include "gpu.h"
#include "../../../DRIVERS/GPU/RADEON.LIB/radeon.h"
static char report[8192];static unsigned used;
static void put(const char* s){while(*s && used+1<sizeof(report))report[used++]=*s++;report[used]=0;}
static void hex(unsigned n){put("0x");for(int i=7;i>=0;i--){char s[2]={"0123456789ABCDEF"[(n>>(i*4))&15],0};put(s);}}
static int eq(const char* a,const char* b){while(*a && *b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return !*a && !*b;}
static int token(const char** p,char* out,unsigned size){unsigned n=0;while(**p==' ')(*p)++;while(**p && **p!=' '){if(n+1>=size)return -1;out[n++]=*(*p)++;}out[n]=0;return 0;}
static void list(const struct KernelApi* api) {
    put("GPU RENDER/COPY DRIVERS\n");
    for(unsigned i=0;i<api->gpu_get_count();i++) {
        struct GpuInfo info;if(api->gpu_get_info(i,&info))continue;
        put(info.name);put(info.active?" [active]":info.available?" [available]":" [not render-ready]");
        put("\n  ");put(info.driver_path);put("\n");
    }
    put("QEMU_FAST and SOFTWARE use CPU copies, not GPU OpenGL.\n");
    put("OpenGL: Hainan GCN shaders when detected; SOFTWARE otherwise.\n\nDISPLAY ADAPTERS (scanout, separate from rendering)\n");
    for(unsigned i=0;i<api->display_get_count();i++) {
        struct DisplayAdapterInfo info;if(api->display_get_info(i,&info))continue;
        put(info.name);put(info.active?" [active]\n":info.available?" [available]\n":" [unavailable]\n");
    }
}
static void hardware_report(const struct RadeonHwReport* r) {
    static const char* regs[RADEON_HW_REG_COUNT]={"CONFIG_MEMSIZE","MC_VM_FB_LOCATION","HDP_NONSURFACE_BASE","HDP_NONSURFACE_INFO","BIF_FB_EN","MC_BLACKOUT","GRBM_STATUS","SRBM_STATUS","SRBM_STATUS2","CP_ME_CNTL","CP_RB0_CNTL","VM_CONTEXT0_CNTL","VM_L2_CNTL","DMA0_RB_CNTL","DMA0_STATUS","DMA0_RPTR","DMA0_WPTR","DMA1_RB_CNTL","GB_ADDR_CONFIG"};
    put("\nRADEON HARDWARE\nStage: ");put(r->stage);put("\nResult: ");hex((unsigned)r->error);
    put("\nMMIO: ");hex(r->mmio_base);put("  VRAM aperture: ");hex(r->aperture_base);
    put("\nAperture bytes (0=not sized): ");hex(r->aperture_bytes);put("  VRAM MiB: ");hex(r->vram_mb);
    for(unsigned i=0;i<RADEON_HW_REG_COUNT;i++){put("\n");put(regs[i]);put(": ");hex(r->registers[i]);}
    put("\nSubmissions: ");hex(r->submissions);put("  Filled bytes: ");hex(r->filled_bytes);
    put("\nCopied bytes: ");hex(r->copied_bytes);put("  Fence: ");hex(r->fence);
    put("\nRPTR: ");hex(r->rptr);put("  WPTR: ");hex(r->wptr);
    put("\nCP submissions: ");hex(r->cp_submissions);put("  Shader dispatches: ");hex(r->shader_dispatches);
    put("\nCP fence: ");hex(r->cp_fence);put("  RPTR/WPTR: ");hex(r->cp_rptr);put(" / ");hex(r->cp_wptr);
    put(r->shutdown_safe?"\nShutdown: safe / no active DMA\n":"\nShutdown: NOT CONFIRMED; reboot before retrying\n");
}
static void radeon(const struct KernelApi* api) {
    put("\nRADEON FOUNDATION\n");
    int h=api->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB");
    if(h<=0){put("RADEON.LIB is missing or could not load.\n");return;}
    int (*query)(struct RadeonInfo*,unsigned)=api->lib_get_export(h,"gpu_query");
    struct RadeonInfo info;
    if(!query || query(&info,sizeof(info)))put("Invalid Radeon diagnostic API.\n");
    else if(!info.found)put("No AMD/ATI display device detected. Normal on QEMU std VGA.\n");
    else {
        put(info.supported_chip?"Radeon HD 8570M / Hainan (1002:6663)\n":"AMD display found; chip not yet supported.\n");
        put("PCI bus:slot.function = ");hex(info.bus);put(":");hex(info.slot);put(".");hex(info.function);
        put("\nDevice/vendor: ");hex(info.vendor_device);put("  subsystem: ");hex(info.subsystem);
        put("\nRevision: ");hex(info.revision);put("  command: ");hex(info.command);
        put("\nPower state (0=D0, 3=D3, FFFFFFFF=unknown): ");hex(info.power_state);
        put("\nPCIe link status: ");hex(info.pcie_link);
        for(unsigned i=0;i<6;i++){put("\nBAR");char n[2]={(char)('0'+i),0};put(n);put(" raw: ");hex(info.bars[i]);}
        put("\nROM BAR: ");hex(info.rom);
        put("\nGCN shader backend: experimental; requires GPU SHADER TEST\n");
        int (*snapshot)(struct RadeonHwReport*,unsigned)=api->lib_get_export(h,"radeon_hw_query");
        struct RadeonHwReport r;
        if(snapshot){snapshot(&r,sizeof(r));hardware_report(&r);}
    }
    put("INFO uses read-only PCI/MMIO. No reset, MMIO writes, or power changes.\n");
    put("GPU DMA TEST explicitly tests fills, copies, fences and CPU readback.\n");
    put("GPU SHADER TEST checks real GCN rendering and overlapping-triangle depth.\n");
    put("Keep Intel/VBE/VGA for display output while Radeon is brought up.\n");
    api->lib_close(h);
}
static void number(unsigned n){char s[11];int i=10;s[10]=0;do s[--i]=(char)(48+n%10);while((n/=10));put(s+i);}
/* The engine clock is a setting of RADEON.LIB: it is used when a program opens the card. */
static void clock_setting(const struct KernelApi* api,const char* want) {
    unsigned mhz=0,now=0,degrees=0;
    if(*want){for(;*want>=48 && *want<=57 && mhz<100000;want++)mhz=mhz*10+(unsigned)(*want-48);if(*want || !mhz){api->print("GPU CLOCK [300|400|650]\n");return;}}
    int h=api->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB");
    int (*clock)(const struct KernelApi*,unsigned,unsigned*,unsigned*)=h>0?api->lib_get_export(h,"radeon_clock"):0;
    int rc=clock?clock(api,mhz,&now,&degrees):-1;
    if(rc==-40)put("This card runs at 300, 400 or 650 MHz only.\n");
    else if(rc==-2)put("The setting could not be saved in /SDOS/CONFIG/RADEON.INI.\n");
    else if(rc<0)put("No Radeon HD 8570M can be reached.\n");
    else {
        put("Radeon engine clock now: ");number(now);put(" MHz, ");number(degrees);put(" C\nFor programs that draw with it: ");number(rc?(unsigned)rc:300);
        put(" MHz\n");if(rc>300)put("It returns to 300 MHz when the program ends, fails its test or reaches 90 C.\n");
    }
    api->print(report);if(h>0)api->lib_close(h);
}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line();char op[32],name[128],path[256]={0},extra[32];used=0;
    if(token(&args,op,sizeof(op)) || token(&args,name,sizeof(name)))goto help;
    if(eq(op,"OPENGL")) {
        if(token(&args,extra,sizeof(extra)) || *args || (*extra && !eq(extra,"RADEON") && !eq(extra,"SOFTWARE")) || (!eq(name,"2D") && !eq(name,"3D")))goto help;
        api->print("OPENGL.LIB: Radeon uses GCN shader rendering, not CPU spans.\n");
        api->print(gpu_demo(api,eq(name,"3D"),!*extra?-1:eq(extra,"RADEON"))?"OpenGL demo could not start or its device failed.\n":"OpenGL demo closed.\n");return;
    }
    if(eq(op,"VULKAN")) { /* a program of its own, from the source expansion lwjgl */
        static const char program[]="/SDOS/TERM/TOOLS/VULKAN.BIN";
        const char* all=args;
        if(token(&args,extra,sizeof(extra)) || (*extra && !eq(extra,"RADEON") && !eq(extra,"SOFTWARE")) || (!eq(name,"2D") && !eq(name,"3D") && !eq(name,"TEST")))goto help;
        put(name);put(all);
        if(!api->fs_is_file(program))api->print("VULKAN.BIN is missing: it comes with the source expansion lwjgl (x86_64).\n");
        else if(api->run_bin_with_args(program,report)<0)api->print("VULKAN.BIN could not be started.\n");
        return;
    }
    if(eq(op,"CLOCK")){if(*args)goto help;clock_setting(api,name);return;}
    if(eq(op,"DMA") || eq(op,"SHADER")) {
        int shader=eq(op,"SHADER");
        if(!eq(name,"TEST") || token(&args,extra,sizeof(extra)))goto help;
        if(*extra && (!eq(extra,"-O") || token(&args,path,sizeof(path)) || !*path))goto help;
        if(token(&args,extra,sizeof(extra)) || *extra)goto help;
        struct VideoInfo video;api->video_get_info(&video);
        if(video.mode!=VIDEO_MODE_TEXT){api->print("Run the Radeon hardware test from text mode.\n");return;}
        int h=api->lib_open("/SDOS/DRIVERS/GPU/RADEON.LIB");
        int (*test)(const struct KernelApi*,struct RadeonHwReport*,unsigned)=h>0?api->lib_get_export(h,shader?"radeon_shader_test":"radeon_hw_test"):0;
        if(!test)put("RADEON.LIB hardware test exports are missing.\n");
        else {
            struct RadeonHwReport r;
            api->print(shader?"Radeon GCN test: firmware, CP, GPU coverage/depth and readback...\n":"Radeon DMA test: checking VRAM, GPU fills/copies, fence and readback...\n");
            int rc=test(api,&r,sizeof(r));
            put(shader?"RADEON SHADER TEST\n":"RADEON DMA TEST\n");hardware_report(&r);
            if(!shader)put("This is a pixel-engine test, not GPU shader/3D acceleration.\n");
            put("Result: ");put(r.stage);put("\n");
            put(shader?(rc?"RADEON SHADER TEST FAILED\n":"RADEON SHADER TEST PASSED\n"):(rc?"RADEON DMA TEST FAILED\n":"RADEON DMA TEST PASSED\n"));
        }
        if(h>0)api->lib_close(h);
        if(*path)api->print(api->fs_write_file(path,report,used)?"GPU report could not be written.\n":"GPU report saved.\n");
        else api->print(report);
        return;
    }
    if(eq(op,"USE") || eq(op,"DISPLAY")) {
        struct VideoInfo video;api->video_get_info(&video);
        if(!*name || *args)goto help;
        if(video.mode!=VIDEO_MODE_TEXT){api->print("Select drivers from text mode.\n");return;}
        int rc=eq(op,"USE")?api->gpu_set_active(name):api->display_set_active(name);
        api->print(rc?"Driver unavailable; the active driver was not changed.\n":"Driver selected for this boot.\n");
        if(rc && eq(name,"RADEON")){radeon(api);api->print(report);}return;
    }
    if(*op && !eq(op,"INFO") && !eq(op,"LIST") && !eq(op,"DRIVERS") && !eq(op,"REFRESH"))goto help;
    if(*name) {
        if(!eq(name,"-O") || token(&args,path,sizeof(path)) || !*path || token(&args,extra,sizeof(extra)) || *extra)goto help;
    }
    if(eq(op,"REFRESH"))api->gpu_refresh();
    list(api);radeon(api);
    if(*path)api->print(api->fs_write_file(path,report,used)?"GPU report could not be written.\n":"GPU report saved.\n");
    else api->print(report);
    return;
help:
    api->print("GPU INFO [-o /gpu.txt]\nGPU LIST | GPU REFRESH\nGPU USE <render/copy driver>\nGPU DISPLAY <display adapter>\nGPU CLOCK [300|400|650]\nGPU DMA TEST [-o /gpu-dma.txt]\nGPU SHADER TEST [-o /gpu-shader.txt]\nGPU OPENGL 2D [RADEON|SOFTWARE] | GPU OPENGL 3D [RADEON|SOFTWARE]\nGPU VULKAN 2D|3D|TEST [RADEON|SOFTWARE] [SECONDS]\nHainan uses GPU shader coverage/depth and CPU readback for its window.\nHardware is experimental and requires the self-test to pass.\nFPS footer: completed app frames/second, sampled over at least one second.\nIncludes render/readback/present time; excludes mouse-only redraws.\nThe demo retains its 33ms limiter; this is not an uncapped GPU benchmark.\nUse SCREENREC --help for background desktop recording.\n");
}
