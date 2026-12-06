#include "sdvm.h"

/* Intel SDM Vol. 3C, VMX operation and VMCS encodings. This deliberately
   exposes no host devices, MSRs or host physical addresses to the guest. */
static vm_u64 rdmsr(u32 n){u32 a,d;__asm__ volatile("rdmsr":"=a"(a),"=d"(d):"c"(n));return ((vm_u64)d<<32)|a;}
static void cpuid(u32 n,u32* a,u32* b,u32* c,u32* d){__asm__ volatile("cpuid":"=a"(*a),"=b"(*b),"=c"(*c),"=d"(*d):"a"(n),"c"(0));}
static vm_u64 cr0(void){vm_u64 n;__asm__ volatile("mov %%cr0,%0":"=r"(n));return n;}
static vm_u64 cr3(void){vm_u64 n;__asm__ volatile("mov %%cr3,%0":"=r"(n));return n;}
static vm_u64 cr4(void){vm_u64 n;__asm__ volatile("mov %%cr4,%0":"=r"(n));return n;}
static vm_u64 irq_off(void){vm_u64 f;__asm__ volatile("pushfq;pop %0;cli":"=r"(f)::"memory");return f;}
static void irq_restore(vm_u64 f){__asm__ volatile("push %0;popfq"::"r"(f):"memory","cc");}
static int write_field(vm_u64 field,vm_u64 value) {
    u8 fail;__asm__ volatile("vmwrite %2,%1;setna %0":"=qm"(fail):"r"(field),"r"(value):"cc","memory");return !fail;
}
static vm_u64 read_field(vm_u64 field) {
    vm_u64 value;__asm__ volatile("vmread %1,%0":"=r"(value):"r"(field):"cc");return value;
}
static u32 control(u32 msr,u32 requested){vm_u64 cap=rdmsr(msr);return (requested|(u32)cap)&(u32)(cap>>32);}
static int can_control(u32 msr,u32 bits){return ((u32)(rdmsr(msr)>>32)&bits)==bits;}

const char* vmx_probe(const struct KernelApi* api,int verbose) {
    u32 a,b,c,d;cpuid(0,&a,&b,&c,&d);char name[13];
    vm_copy(name,&b,4);vm_copy(name+4,&d,4);vm_copy(name+8,&c,4);name[12]=0;
    if(verbose){api->print("CPU: ");api->print(name);api->print("\n");}
    if(a<1)return "No CPUID virtualization capability leaf.";
    cpuid(1,&a,&b,&c,&d);
    if(!(c&(1U<<5))) {
        cpuid(0x80000000U,&a,&b,&c,&d);
        if(a>=0x80000001U){cpuid(0x80000001U,&a,&b,&c,&d);if(c&4)return "AMD-V/SVM detected; this first SDVM backend requires Intel VT-x. No guest was started.";}
        return "VT-x is unavailable. Enable firmware virtualization and expose nested VMX if SDOS runs in a VM. QEMU TCG does not provide VMX.";
    }
    vm_u64 feature=rdmsr(0x3a),basic=rdmsr(0x480);
    if(verbose){api->print("IA32_FEATURE_CONTROL: ");vm_hex(api,feature);api->print("\nVMX_BASIC: ");vm_hex(api,basic);api->print("\n");}
    if(!(feature&1))return "Firmware left FEATURE_CONTROL unlocked. SDVM will not change/lock firmware policy; enable VT-x in setup.";
    if(!(feature&4))return "VT-x is locked off by firmware. Enable Intel virtualization in firmware setup.";
    if(cr4()&(1U<<13))return "VMX is already owned by another host component/SDVM instance.";
    if(((basic>>50)&15)!=6||((basic>>32)&0x1fff)>4096)return "Unsupported VMX control-region size/memory type.";
    if(!(basic&(1ULL<<55)))return "True VMX controls are required by this backend.";
    if(!can_control(0x48d,0x49)||!can_control(0x48e,0x81800088U)||!can_control(0x48b,0xc2))
        return "VMX needs EPT, unrestricted guest, external/NMI exits and preemption timer.";
    if(!can_control(0x48f,0x003c8200U)||!can_control(0x490,0xc000))return "Required VMX EFER/PAT/interrupt-acknowledge controls are unavailable.";
    if((rdmsr(0x485)&31)>20)return "VMX timer granularity is too coarse for bounded SDVM execution.";
    vm_u64 ept=rdmsr(0x48c);
    if(!(ept&(1ULL<<6))||!(ept&(1ULL<<14))||!(ept&(1ULL<<20))||!(ept&(1ULL<<25)))return "EPT needs four-level walks, write-back memory and single-context INVEPT.";
    vm_u64 required_cr0=cr0()|0x20; /* native FPU exception reporting during VMX */
    if((required_cr0&rdmsr(0x486))!=rdmsr(0x486)||(required_cr0&~rdmsr(0x487)))return "Host CR0 does not satisfy VMX fixed bits.";
    vm_u64 required=(cr4()|(1U<<13));
    if((required&rdmsr(0x488))!=rdmsr(0x488)||(required&~rdmsr(0x489)))return "Host CR4 does not satisfy VMX fixed bits.";
    if(verbose)api->print("Backend: Intel VT-x, EPT-isolated RAM, built-in BIOS subset\nExperimental 32-bit PC devices / El Torito CD boot; no EFI\n");
    return 0;
}

struct Descriptor {u16 limit;vm_u64 base;} __attribute__((packed));
static int configure(struct Vm* v,vm_u64 ept) {
    struct Descriptor gdtr,idtr;u16 selectors[7];
    __asm__ volatile("sgdt %0;sidt %1":"=m"(gdtr),"=m"(idtr));
    __asm__ volatile("mov %%es,%0;mov %%cs,%1;mov %%ss,%2;mov %%ds,%3;mov %%fs,%4;mov %%gs,%5;str %6":
                     "=m"(selectors[0]),"=m"(selectors[1]),"=m"(selectors[2]),"=m"(selectors[3]),
                     "=m"(selectors[4]),"=m"(selectors[5]),"=m"(selectors[6]));
    if((selectors[6]&7)||selectors[6]+15>gdtr.limit)return 0;
    const u8* tr=(const u8*)(usize)(gdtr.base+selectors[6]);
    vm_u64 trbase=tr[2]|((u32)tr[3]<<8)|((u32)tr[4]<<16)|((u32)tr[7]<<24)|((vm_u64)*(const u32*)(tr+8)<<32);
#define W(f,n) do{if(!write_field((f),(vm_u64)(n)))return 0;}while(0)
    W(0x4000,control(0x48d,0x49)); /* external IRQ / NMI / preemption timer */
    W(0x4002,control(0x48e,0x81800088U)); /* secondary controls, IO, MOV DR, HLT, TSC offset */
    W(0x401e,control(0x48b,0xc2)); /* EPT, unrestricted guest, WBINVD exits */
    W(0x4004,v->pc?0:0xffffffffU);W(0x4006,0);W(0x4008,0);W(0x400a,0);
    W(0x400c,control(0x48f,0x003c8200U));W(0x400e,0);W(0x4010,0);
    W(0x4012,control(0x490,0xc000));W(0x4014,0);W(0x4016,0);
    W(0x4018,0);W(0x401a,0);W(0x201a,ept);
    W(0x6000,v->pc?0x20:~0ULL);W(0x6002,v->pc?rdmsr(0x488):~0ULL);W(0x6004,0x20);W(0x6006,0);
    W(0x2800,~0ULL);W(0x2802,0);W(0x2804,rdmsr(0x277));W(0x2806,0);
    for(unsigned i=0;i<8;i++) {
        W(0x800+i*2,0);W(0x4800+i*2,0xffff);W(0x6806+i*2,0);
        W(0x4814+i*2,i==1?0x9b:i==6?0x10000:i==7?0x8b:0x93);
    }
    W(0x800,v->es>>4);W(0x802,v->cs>>4);W(0x804,v->ss>>4);W(0x806,v->ds>>4);
    W(0x6806,v->es);W(0x6808,v->cs);W(0x680a,v->ss);W(0x680c,v->ds);
    W(0x4812,0x3ff);W(0x4810,0); /* IDTR and GDTR limits */
    W(0x6816,0);W(0x6818,0);W(0x4824,0);W(0x4826,0);W(0x4828,0);
    W(0x482a,0);W(0x6824,0);W(0x6826,0); /* guest SYSENTER */
    W(0x6822,0);W(0x681a,0x400); /* pending debug, DR7 */
    W(0x6800,(rdmsr(0x486)&~0x80000001ULL)|0x20);W(0x6802,0);W(0x6804,rdmsr(0x488));
    W(0x681c,v->rsp);W(0x681e,v->rip);W(0x6820,v->flags);
    for(unsigned i=0;i<7;i++)W(0xc00+i*2,selectors[i]&~7U);
    W(0x6c00,cr0());W(0x6c02,cr3());W(0x6c04,cr4());
    W(0x6c06,rdmsr(0xc0000100));W(0x6c08,rdmsr(0xc0000101));W(0x6c0a,trbase);
    W(0x6c0c,gdtr.base);W(0x6c0e,idtr.base);W(0x4c00,rdmsr(0x174));
    W(0x6c10,rdmsr(0x175));W(0x6c12,rdmsr(0x176));
    W(0x2c00,rdmsr(0x277));W(0x2c02,rdmsr(0xc0000080));
#undef W
    return 1;
}

extern int sdvm_enter(struct VmRegs* registers,int launched);
extern void sdvm_host_irq(unsigned vector);
static void get_state(struct Vm* v) {
    v->rip=read_field(0x681e);v->rsp=read_field(0x681c);v->flags=read_field(0x6820);
    v->cs=read_field(0x6808);v->ss=read_field(0x680a);v->ds=read_field(0x680c);v->es=read_field(0x6806);
    v->cr0=read_field(0x6800);v->cr3=read_field(0x6802);v->cr4=read_field(0x6804);v->efer=read_field(0x2806);
    v->cs_access=(u32)read_field(0x4816);for(unsigned i=0;i<6;i++)v->segments[i]=read_field(0x6806+i*2);
}
static vm_u64* general(struct Vm* v,unsigned n) {
    switch(n){case 0:return &v->regs.ax;case 1:return &v->regs.cx;case 2:return &v->regs.dx;case 3:return &v->regs.bx;case 4:return &v->rsp;case 5:return &v->regs.bp;case 6:return &v->regs.si;case 7:return &v->regs.di;default:return &v->regs.r8+(n-8);}
}
static int dispatch(struct Vm* v,u32 reason) {
    if(reason==1||reason==7||reason==52)return 1; /* physical IRQ / interrupt window / VMX timer */
    if(reason==12){if(v->pc){v->rip+=v->instruction_length;v->halted=1;}else v->stopped=1;return 1;}
    if(reason==30) {
        vm_u64 q=v->qualification;unsigned addr=(v->instruction_info>>7)&7,seg=(v->instruction_info>>15)&7;
        if(!vm_io(v,(u16)(q>>16),(q&7)+1,q&8,q&16,q&32,addr==0?16:32,(q&8)?v->es:v->segments[seg<6?seg:3]))return 0;
        v->rip+=v->instruction_length;return 1;
    } else if(reason==10) {
        vm_cpuid(v);
        v->rip+=v->instruction_length;return 1;
    } else if(reason==31||reason==32) {
        u32 n=v->regs.cx;vm_u64* field=0;
        if(n==0xc0000080)field=&v->efer;else if(n==0x277)field=&v->pat;else if(n>=0x174&&n<=0x176)field=&v->sysenter[n-0x174];
        vm_u64 value=(u32)v->regs.ax|((vm_u64)(u32)v->regs.dx<<32);
        int clock=vm_clock_msr(v,n,reason==32,&value);
        if(clock){
            if(clock<0){v->event=0x80000b0d;v->event_error=0;return 1;}
            if(reason==31){v->regs.ax=(u32)value;v->regs.dx=(u32)(value>>32);}
            v->rip+=v->instruction_length;return 1;
        }
        /* Virtual microcode revision: Linux clears/reads this during probing. */
        if(n==0x8b&&(reason==31||value==0)){
            if(reason==31)v->regs.ax=v->regs.dx=0;
            v->rip+=v->instruction_length;return 1;
        }
        if(!field||(reason==32&&n==0xc0000080&&(value&~0x801ULL))){v->event=0x80000b0d;v->event_error=0;return 1;}
        if(reason==32)*field=value;else {v->regs.ax=(u32)*field;v->regs.dx=(u32)(*field>>32);}
        v->rip+=v->instruction_length;return 1;
    } else if(reason==29) {
        unsigned dr=v->qualification&7,reg=(v->qualification>>8)&15;vm_u64* p=general(v,reg);
        if(v->qualification&16)*p=v->debug[dr];else v->debug[dr]=*p;
        v->rip+=v->instruction_length;return 1;
    } else if(reason==13||reason==54){v->rip+=v->instruction_length;return 1;
    } else if(reason==0)v->failure="Guest CPU exception (isolated from SDOS).";
    else if(reason==2)v->failure="Guest triple fault (isolated from SDOS).";
    else if(reason==48)v->failure="EPT denied guest memory access outside RAM or to BIOS ROM.";
    else if(reason==28)v->failure="Guest control-register transition unsupported; this milestone is real-mode only.";
    else v->failure="Unsupported VM exit; guest stopped without executing host devices/instructions.";
    vm_display_close(v);
    v->api->print("\nVM exit reason: ");vm_hex(v->api,reason);
    v->api->print(" RIP: ");vm_hex(v->api,v->rip);
    v->api->print(" qualification: ");vm_hex(v->api,v->qualification);v->api->print("\n");return 0;
}

int vmx_run(struct Vm* v,u32 timeout) {
    const struct KernelApi* a=v->api;
    const char* unavailable=vmx_probe(a,0);if(unavailable){v->failure=unavailable;return 0;}
    /* The current x64 kernel identity maps contiguous heap allocations below 4G.
       Nothing in this EPT maps SDOS, its page tables, or physical devices. */
    if((usize)v->ram>0xffffffffULL-v->ram_size){v->failure="Guest allocation is not in the identity-mapped DMA heap.";return 0;}
    usize leaves=(v->ram_size+0x1fffff)/0x200000;
    void* raw=a->mem_alloc((leaves+5)*4096+4095);
    if(!raw){v->failure="Cannot allocate VMCS/EPT pages.";return 0;}
    u8* pages=(u8*)(((usize)raw+4095)&~(usize)4095);vm_zero(pages,(leaves+5)*4096);
    vm_u64 vmxon=(usize)pages,vmcs=vmxon+4096;
    vm_u64* pml4=(vm_u64*)(pages+8192),*pdpt=pml4+512,*pd=pdpt+512,*pt=pd+512;
    pml4[0]=(usize)pdpt|7;pdpt[0]=(usize)pd|7;
    for(usize i=0;i<leaves;i++)pd[i]=(usize)(pt+i*512)|7;
    for(usize i=0;i<v->ram_size/4096;i++)pt[i]=((usize)v->ram+i*4096)|0x37;
    for(usize i=0xf0;i<0x100;i++)pt[i]&=~2ULL; /* immutable monitor BIOS stubs */
    *(u32*)pages=*(u32*)(pages+4096)=(u32)rdmsr(0x480)&0x7fffffff;
    u8 host_fx[512] __attribute__((aligned(16))),guest_fx[512] __attribute__((aligned(16)));
    vm_zero(guest_fx,sizeof(guest_fx));*(u16*)guest_fx=0x37f;*(u32*)(guest_fx+24)=0x1f80;
    u32 quantum=1U<<(20-(unsigned)(rdmsr(0x485)&31));
    v->pat=rdmsr(0x277);v->efer=0;v->debug[6]=0xffff0ff0;v->debug[7]=0x400;
    int ok=0,initialized=0;u32 start=a->uptime_ms();
#ifdef SDVM_TEST_TRACE
    u32 traced=start;
#endif
    while(!v->stopped) {
#ifdef SDVM_TEST_TRACE
        if((u32)(a->uptime_ms()-traced)>=10000){traced=a->uptime_ms();a->print("\nVMX tick/RIP/flags/PIC/guest-us: ");vm_hex(a,traced-start);vm_hex(a,v->rip);vm_hex(a,v->flags);vm_hex(a,v->dev.pic[0].isr|((u32)v->dev.pic[0].irr<<8)|((u32)v->dev.pic[0].mask<<16));vm_hex(a,v->dev.clock_us);a->print("\n");}
#endif
        if(vm_timeout_expired(start,a->uptime_ms(),timeout)){a->print("\nSDVM: time limit reached.\n");ok=1;break;}
        int key=vm_input(v);if(key<0){ok=1;break;}if(key)vm_key(v,(u8)key);
        vm_pc_tick(v);
        if(v->halted&&vm_irq_pending(v)<0){a->yield();continue;}
        vm_u64 flags=irq_off(),oldcr0=cr0(),oldcr4=cr4(),oldcr2;int active=0;u8 failed;
        u32 reason=0,instruction_error=0,host_irq=0;
        if(oldcr4&(1U<<13)){irq_restore(flags);v->failure="VMX became busy.";break;}
        __asm__ volatile("mov %%cr2,%0":"=r"(oldcr2));
        __asm__ volatile("mov %0,%%cr0"::"r"(oldcr0|0x20):"memory");
        __asm__ volatile("mov %0,%%cr4"::"r"(oldcr4|(1U<<13)):"memory");
        __asm__ volatile("vmxon %1;setna %0":"=qm"(failed):"m"(vmxon):"cc","memory");
        if(failed){v->failure="VMXON rejected by CPU/hypervisor.";goto quantum_end;}
        active=1;
        if(!initialized) {
            __asm__ volatile("vmclear %1;setna %0":"=qm"(failed):"m"(vmcs):"cc","memory");
            if(failed){v->failure="VMCLEAR failed.";goto quantum_end;}
        }
        __asm__ volatile("vmptrld %1;setna %0":"=qm"(failed):"m"(vmcs):"cc","memory");
        if(failed||(!initialized&&!configure(v,(usize)pml4|0x1e))){v->failure="VMCS initialization failed.";goto quantum_end;}
        initialized=1;
        struct {vm_u64 ept,reserved;} invalidate={(usize)pml4|0x1e,0};
        vm_u64 type=1;
        __asm__ volatile("invept %2,%1;setna %0":"=qm"(failed):"r"(type),"m"(invalidate):"cc","memory");
        if(failed){v->failure="INVEPT failed.";goto quantum_end;}
        /* Timer/IRQ exits bound each quantum, including a guest CLI busy loop.
           VMCLEAR saves the guest; VMXOFF happens BEFORE any host scheduling or
           API call. Killing a yielded SDVM cannot leave VMX active on this CPU. */
        if(!write_field(0x482e,quantum)||!write_field(0x681e,v->rip)||!write_field(0x6c02,cr3())) {
            v->failure="VMCS update failed.";goto quantum_end;
        }
        write_field(0x2806,v->efer);write_field(0x2804,v->pat);
        write_field(0x482a,v->sysenter[0]);write_field(0x6824,v->sysenter[1]);write_field(0x6826,v->sysenter[2]);
        write_field(0x4016,0);
        int waiting_irq=vm_irq_pending(v);
        int can_irq=(read_field(0x6820)&0x200)&&!(read_field(0x4824)&3);
        write_field(0x4002,control(0x48e,0x81800088U|((waiting_irq>=0&&!can_irq)?4:0)));
        if(v->event){write_field(0x4016,v->event);write_field(0x4018,v->event_error);v->event=0;}
        else if(can_irq) {
            int irq=waiting_irq;if(irq>=0){write_field(0x4016,0x80000000U|irq);vm_irq_ack(v,irq);v->halted=0;}
        }
        __asm__ volatile("fxsave %0;fxrstor %1":"=m"(host_fx):"m"(guest_fx):"memory");
        write_field(0x2010,vm_pc_enter(v));
        /* CR2 is not a VMCS field. Preserve it even if an IRQ/IO exit splits
           a guest page fault from the handler's read of its fault address. */
        __asm__ volatile("mov %0,%%cr2"::"r"(v->cr2):"memory");
        int failure=sdvm_enter(&v->regs,0);v->exits++;
        __asm__ volatile("mov %%cr2,%0;mov %1,%%cr2":"=&r"(v->cr2):"r"(oldcr2):"memory");
        vm_pc_leave(v);
        __asm__ volatile("fxsave %0;fxrstor %1":"=m"(guest_fx):"m"(host_fx):"memory");
        reason=(u32)read_field(0x4402);
        if(reason==1)host_irq=(u32)read_field(0x4404);
        instruction_error=(u32)read_field(0x4400);
        if(failure||(reason&0x80000000U))v->failure="VM entry failed; CPU/VMCS state was rejected.";
        else {get_state(v);v->qualification=read_field(0x6400);v->instruction_length=(u32)read_field(0x440c);v->instruction_info=(u32)read_field(0x440e);}
quantum_end:
        if(active)__asm__ volatile("vmclear %0;vmxoff"::"m"(vmcs):"cc","memory");
        __asm__ volatile("mov %0,%%cr4;mov %1,%%cr2;mov %2,%%cr0"::"r"(oldcr4),"r"(oldcr2),"r"(oldcr0):"memory");
        /* VM exit acknowledged the physical PIC/APIC interrupt. Deliver it to
           SDOS only after VMX and all guest state have been removed. */
        if((host_irq&0x80000000U)&&(host_irq&255)>=32&&(host_irq&255)<48)sdvm_host_irq(host_irq&255);
        irq_restore(flags);
        if(v->failure) {
            a->print("VM entry/exit: ");vm_hex(a,reason);a->print(" instruction error: ");vm_hex(a,instruction_error);a->print("\n");break;
        }
        if(!dispatch(v,reason))break;
        a->yield();
    }
    if(v->stopped&&!v->failure)ok=1;
    a->mem_free(raw);return ok;
}
