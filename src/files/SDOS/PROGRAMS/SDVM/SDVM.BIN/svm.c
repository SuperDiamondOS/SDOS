#include "sdvm.h"

/* AMD APM volume 2, SVM VMCB offsets. All guest mappings use private RAM. */
static vm_u64 msr(u32 n){u32 a,d;__asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(n));return ((vm_u64)d<<32)|a;}
static void set_msr(u32 n,vm_u64 v){__asm__ volatile("wrmsr"::"c"(n),"a"((u32)v),"d"((u32)(v>>32)):"memory");}
static void cpuid(u32 n,u32* a,u32* b,u32* c,u32* d){__asm__ volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(n),"c"(0));}
const char* svm_probe(const struct KernelApi* a,int verbose) {
    u32 ax,b,c,d;cpuid(0x80000000,&ax,&b,&c,&d);if(ax<0x8000000a)return "AMD-V/SVM is not exposed by this CPU/hypervisor.";
    cpuid(0x80000001,&ax,&b,&c,&d);if(!(c&4))return "AMD-V/SVM is not exposed by this CPU/hypervisor.";
    if(msr(0xc0010114)&16)return "AMD-V is disabled in firmware (VM_CR.SVMDIS). Enable SVM in firmware setup.";
    if(msr(0xc0000080)&0x1000)return "SVM is already owned by another host component.";
    cpuid(0x8000000a,&ax,&b,&c,&d);
    if(verbose||!(d&1)||b<2){
        a->print("SVM ASID count: ");vm_hex(a,b);a->print("  SVM feature bits: ");vm_hex(a,d);a->print("\n");
    }
    if(!(d&1))return "AMD-V is exposed without nested paging (NPT). For QEMU use ACCEL=tcg and CPU=max; TCG alone is not enough.";
    if(b<2)return "AMD-V exposes fewer than two ASIDs (address-space identifiers). A nonzero guest ASID is required; check the outer VM's CPU settings.";
    if(verbose)a->print("Backend: AMD-V/SVM with nested paging; private guest RAM, no device passthrough\n");
    return 0;
}
const char* vm_probe(const struct KernelApi* a,int requested,int verbose,int* chosen) {
    u32 ax,b,c,d;cpuid(1,&ax,&b,&c,&d);*chosen=requested?requested:(c&(1U<<5))?1:2;
    return *chosen==1?vmx_probe(a,verbose):svm_probe(a,verbose);
}
#define Q(o) (*(vm_u64*)(cb+(o)))
#define D(o) (*(u32*)(cb+(o)))
#define H(o) (*(u16*)(cb+(o)))
static void segment(u8* cb,unsigned offset,u16 selector,u16 attr,u32 limit,vm_u64 base) {
    H(offset)=selector;H(offset+2)=attr;D(offset+4)=limit;Q(offset+8)=base;
}
extern void sdvm_svm_enter(struct VmRegs* regs,void* vmcb,void* host_vmcb);
static void sync_state(struct Vm* v,u8* cb) {
#ifdef SDVM_TEST_TRACE
    if(v->cr0!=Q(0x558)){v->api->print("\nCR state: ");vm_hex(v->api,Q(0x558));vm_hex(v->api,Q(0x550));v->api->print(" RIP ");vm_hex(v->api,Q(0x578));v->api->print("\n");}
#endif
    v->rip=Q(0x578);v->rsp=Q(0x5d8);v->flags=Q(0x570);v->regs.ax=Q(0x5f8);
    v->es=Q(0x408);v->cs=Q(0x418);v->ss=Q(0x428);v->ds=Q(0x438);
    v->cr0=Q(0x558);v->cr3=Q(0x550);v->cr4=Q(0x548);v->efer=Q(0x4d0)&~0x1000ULL;
    v->cs_access=H(0x412);
    for(unsigned i=0;i<6;i++)v->segments[i]=Q(0x408+i*16);
}
int svm_run(struct Vm* v,u32 timeout) {
    const struct KernelApi* a=v->api;const char* why=svm_probe(a,0);if(why){v->failure=why;return 0;}
    if((usize)v->ram>0xffffffffULL-v->ram_size){v->failure="SVM guest RAM must be in the identity-mapped heap.";return 0;}
    usize leaves=(v->ram_size+0x1fffff)/0x200000;
    void* raw=a->mem_alloc((leaves+11)*4096+4095);if(!raw){v->failure="Cannot allocate SVM control pages.";return 0;}
    u8* cb=(u8*)(((usize)raw+4095)&~(usize)4095);vm_zero(cb,(leaves+11)*4096);
    u8* host=cb+4096,*hsave=cb+8192,*iopm=cb+12288,*msrpm=cb+24576;
    for(unsigned i=0;i<12288;i++)iopm[i]=255;
    for(unsigned i=0;i<8192;i++)msrpm[i]=255;
    vm_u64* pml4=(vm_u64*)(cb+32768),*pdpt=pml4+512,*pd=pdpt+512,*pt=pd+512;
    pml4[0]=(usize)pdpt|7;pdpt[0]=(usize)pd|7;
    for(usize i=0;i<leaves;i++)pd[i]=(usize)(pt+i*512)|7;
    for(usize i=0;i<v->ram_size/4096;i++)pt[i]=((usize)v->ram+i*4096)|7;
    for(unsigned i=0xf0;i<0x100;i++)pt[i]&=~2ULL;
    D(8)=v->pc?0:0xffffffffU;
    D(0xc)=(1U<<0)|(1U<<1)|(1U<<3)|(1U<<15)|(1U<<18)|(1U<<22)|(1U<<24)|(1U<<26)|(1U<<27)|(1U<<28)|(1U<<31);
    D(0x10)=0x3fff; /* intercept SVM instructions, cache flush, MONITOR/MWAIT/XSETBV */
    Q(0x40)=(usize)iopm;Q(0x48)=(usize)msrpm;D(0x58)=1;
    D(0x60)=1U<<24;Q(0x90)=1;Q(0xb0)=(usize)pml4;
    for(unsigned i=0;i<6;i++)segment(cb,0x400+i*16,0,i==1?0x9b:0x93,0xffff,0);
    segment(cb,0x400,v->es>>4,0x93,65535,v->es);segment(cb,0x410,v->cs>>4,0x9b,65535,v->cs);
    segment(cb,0x420,v->ss>>4,0x93,65535,v->ss);segment(cb,0x430,v->ds>>4,0x93,65535,v->ds);
    segment(cb,0x460,0,0,0,0);segment(cb,0x480,0,0,0x3ff,0);
    segment(cb,0x470,0,0x82,0xffff,0);segment(cb,0x490,0,0x8b,0xffff,0);
    Q(0x4d0)=0x1000;Q(0x558)=0x10;Q(0x560)=0x400;Q(0x568)=0xffff0ff0;
    Q(0x570)=v->flags;Q(0x578)=v->rip;Q(0x5d8)=v->rsp;Q(0x668)=0x0007040600070406ULL;
    u8 host_fx[512] __attribute__((aligned(16))),guest_fx[512] __attribute__((aligned(16)));
    vm_zero(guest_fx,512);*(u16*)guest_fx=0x37f;*(u32*)(guest_fx+24)=0x1f80;
    /* QEMU 9.2's Windows build canonicalizes segment bases with a 32-bit
       C long. Detect that defect with a harmless HLT before running a guest. */
    vm_u64 boot_rip=v->rip,boot_cs=v->cs;int preflight=1;
    v->ram[0xf1000]=0xf4;segment(cb,0x410,0xf000,0x9b,65535,0xf0000);v->rip=0x1000;
    Q(0x468)=0x12345678;
    u32 start=a->uptime_ms();int ok=0;
#ifdef SDVM_TEST_TRACE
    u32 traced=start;
#endif
    while(!v->stopped) {
#ifdef SDVM_TEST_TRACE
        if((u32)(a->uptime_ms()-traced)>=10000){traced=a->uptime_ms();a->print("\nSVM tick/RIP/flags/PIC/exit: ");vm_hex(a,traced-start);vm_hex(a,v->rip);vm_hex(a,v->flags);vm_hex(a,v->dev.pic[0].isr|((u32)v->dev.pic[0].irr<<8)|((u32)v->dev.pic[0].mask<<16));vm_hex(a,Q(0x70));a->print("\n");}
#endif
        if(vm_timeout_expired(start,a->uptime_ms(),timeout)){a->print("\nSDVM: time limit reached.\n");ok=1;break;}
        int key=vm_input(v);if(key<0){ok=1;break;}if(key)vm_key(v,(u8)key);
        if(!preflight)vm_pc_tick(v);
        int pending_irq=preflight?-1:vm_irq_pending(v);D(0x60)&=~256U;
        if(pending_irq>=0){D(0x60)|=256|(15U<<16)|(1U<<20);D(0x64)=pending_irq;if(v->flags&0x200)v->halted=0;}
        if(v->halted){a->yield();continue;}
        Q(0x578)=v->rip;Q(0x5f8)=v->regs.ax;cb[0x5c]=1;D(0xc0)=0;
        vm_u64 flags;__asm__ volatile("pushfq;pop %0;cli":"=r"(flags)::"memory");
        vm_u64 oldefer=msr(0xc0000080),oldsave=msr(0xc0010117),oldcr2;
        __asm__ volatile("mov %%cr2,%0":"=r"(oldcr2));
        if(oldefer&0x1000){__asm__ volatile("push %0;popfq"::"r"(flags):"memory","cc");v->failure="SVM became busy.";break;}
        vm_u64 dr[6];__asm__ volatile("mov %%dr0,%0;mov %%dr1,%1;mov %%dr2,%2;mov %%dr3,%3;mov %%dr6,%4;mov %%dr7,%5":"=r"(dr[0]),"=r"(dr[1]),"=r"(dr[2]),"=r"(dr[3]),"=r"(dr[4]),"=r"(dr[5]));
        __asm__ volatile("mov %0,%%dr0;mov %1,%%dr1;mov %2,%%dr2;mov %3,%%dr3"::"r"(v->debug[0]),"r"(v->debug[1]),"r"(v->debug[2]),"r"(v->debug[3]):"memory");
        set_msr(0xc0000080,oldefer|0x1000);set_msr(0xc0010117,(usize)hsave);
        __asm__ volatile("fxsave %0;fxrstor %1":"=m"(host_fx):"m"(guest_fx):"memory");
        Q(0x50)=vm_pc_enter(v);
        sdvm_svm_enter(&v->regs,cb,host);v->exits++;
        vm_pc_leave(v);
        __asm__ volatile("fxsave %0;fxrstor %1":"=m"(guest_fx):"m"(host_fx):"memory");
        __asm__ volatile("mov %%dr0,%0;mov %%dr1,%1;mov %%dr2,%2;mov %%dr3,%3":"=r"(v->debug[0]),"=r"(v->debug[1]),"=r"(v->debug[2]),"=r"(v->debug[3]));
        __asm__ volatile("mov %0,%%dr0;mov %1,%%dr1;mov %2,%%dr2;mov %3,%%dr3;mov %4,%%dr6;mov %5,%%dr7"::"r"(dr[0]),"r"(dr[1]),"r"(dr[2]),"r"(dr[3]),"r"(dr[4]),"r"(dr[5]):"memory");
        __asm__ volatile("mov %0,%%cr2"::"r"(oldcr2):"memory");
        set_msr(0xc0010117,oldsave);set_msr(0xc0000080,oldefer);
        __asm__ volatile("push %0;popfq"::"r"(flags):"memory","cc");
        if(pending_irq>=0&&!(D(0x60)&256))vm_irq_ack(v,pending_irq);
        sync_state(v,cb);vm_u64 reason=Q(0x70),next=Q(0xc8);
        v->qualification=Q(0x78);v->instruction_length=next>v->rip?(u32)(next-v->rip):0;
        if(preflight){
            if(reason==0x60||reason==0x61){a->yield();continue;}
            if(reason!=0x78||Q(0x468)!=0x12345678){
                vm_display_close(v);
                a->print("SDVM: SVM descriptor-base self-test failed. Expected 0x12345678, got ");vm_hex(a,Q(0x468));a->print("\n");
                v->failure="Broken nested SVM implementation. Windows QEMU 9.2 has this bug; update Windows QEMU to 10.2 or newer, or use Debian QEMU. Guest not started.";break;
            }
            Q(0x468)=0;segment(cb,0x410,boot_cs>>4,0x9b,65535,boot_cs);v->cs=boot_cs;v->rip=boot_rip;preflight=0;continue;
        }
        if(reason==0x60||reason==0x61){a->yield();continue;}
        if(reason==0x72){vm_cpuid(v);v->rip+=2;}
        else if(reason==0x78){v->rip++;if(v->pc)v->halted=1;else v->stopped=1;}
        else if(reason==0x7b) {
            vm_u64 q=Q(0x78);v->instruction_length=(u32)(Q(0x80)-v->rip);
            unsigned bits=(q&0x80)?16:32,size=(q>>4)&7,seg=(q>>10)&7;
            vm_u64 base=seg<6?Q(0x408+seg*16):v->ds;
            if(!vm_io(v,(u16)(q>>16),size,q&1,q&4,q&8,bits,(q&1)?v->es:base))break;
            v->rip+=v->instruction_length;
        } else if(reason==0x7c) {
            u32 n=v->regs.cx;vm_u64 value=(u32)v->regs.ax|((vm_u64)(u32)v->regs.dx<<32);int write=Q(0x78)&1,valid=1;unsigned off=0;
            int clock=vm_clock_msr(v,n,write,&value);
            if(clock){
                if(clock<0){D(0xa8)=0x80000b0d;D(0xac)=0;}
                else {if(!write){v->regs.ax=(u32)value;v->regs.dx=(u32)(value>>32);}v->rip+=2;}
                a->yield();continue;
            }
            if(n==0xc0000080)off=0x4d0;else if(n==0x277)off=0x668;else if(n==0x174)off=0x628;else if(n==0x175)off=0x630;else if(n==0x176)off=0x638;
            if(n==0x8b){if(write&&value)valid=0;else if(!write)v->regs.ax=v->regs.dx=0;}
            else if(off){if(write){if(n==0xc0000080){if(value&~0x801ULL)valid=0;else Q(off)=value|0x1000;}else Q(off)=value;}
                else {value=Q(off);if(n==0xc0000080)value&=~0x1000ULL;v->regs.ax=(u32)value;v->regs.dx=(u32)(value>>32);}}
            else valid=0;
            if(valid)v->rip+=2;else {D(0xa8)=0x80000b0d;D(0xac)=0;}
        } else if(reason==0x76||reason==0x89){v->rip+=2;} /* private RAM: INVD/WBINVD need no host flush */
        else {
            vm_display_close(v);
            v->failure=reason==0x7f?"Guest shutdown/triple fault (AMD exit 0x7F), not an unsupported opcode.":reason==0x400?"Nested paging denied access outside guest RAM or to ROM.":reason==~0ULL?"AMD VMRUN rejected the VMCB.":"Unsupported AMD-V exit; guest stopped safely.";
            a->print("\nSVM exit: ");vm_hex(a,reason);a->print(" RIP: ");vm_hex(a,v->rip);a->print(" info: ");vm_hex(a,Q(0x78));a->print(" / ");vm_hex(a,Q(0x80));a->print("\n");
            a->print("Guest CR0/CR2/CR3/CR4/EFER: ");vm_hex(a,Q(0x558));a->print(" ");vm_hex(a,Q(0x640));a->print(" ");vm_hex(a,Q(0x550));a->print(" ");vm_hex(a,Q(0x548));a->print(" ");vm_hex(a,Q(0x4d0));a->print("\n");
#ifdef SDVM_TEST_TRACE
            a->print("FS selector/base ");vm_hex(a,H(0x440));vm_hex(a,Q(0x448));a->print("\n");
#endif
            break;
        }
        a->yield();
    }
    if(v->stopped&&!v->failure)ok=1;
    a->mem_free(raw);return ok;
}
