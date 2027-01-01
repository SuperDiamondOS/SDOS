#include "platform64.h"
#include "kernel_api.h"
#include "kernel_ext_api.h"
#include "terminal.h"
#include "ring3.h"
#include "paging.h"
#include "cpus.h"
void print64(const char* s){terminal_print(s);}
void put64(char c){terminal_put_char(c);}
void hex64(u64 n){static const char h[]="0123456789ABCDEF";print64("0x");for(int i=15;i>=0;i--)put64(h[(n>>(i*4))&15]);}
struct Gate {u16 low,selector;u8 ist,type;u16 middle;u32 high,reserved;} __attribute__((packed));
struct Tss {u32 reserved;u64 rsp[3];u64 reserved2;u64 ist[7];u64 reserved3;u16 reserved4,iomap;} __attribute__((packed));
static struct Gate idt[256];static struct Tss tss;
static u8 fault_stack[16384] __attribute__((aligned(16384)));   /* see faults.asm */
extern void* isr64_table[32];extern u64 tss_descriptor[2];
static void interrupts_init(void) {
    tss.ist[0]=(usize)fault_stack+sizeof(fault_stack);tss.rsp[0]=0x90000;tss.iomap=sizeof(tss);
    u64 base=(usize)&tss,limit=sizeof(tss)-1;
    tss_descriptor[0]=(limit&65535)|((base&0xffffff)<<16)|(0x89UL<<40)|((limit>>16&15)<<48)|((base>>24&255)<<56);
    tss_descriptor[1]=base>>32;u16 selector=0x28;__asm__ volatile("ltr %0"::"r"(selector));
    /* int3 and into may be used from ring 3 (DPL 3 gates, like other OSes). */
    for(unsigned i=0;i<256;i++){u64 p=(usize)isr64_table[i<32?i:31];idt[i]=(struct Gate){p&65535,0x18,1,(u8)(i==3||i==4?0xee:0x8e),(p>>16)&65535,p>>32,0};}
    struct {u16 size;u64 base;} __attribute__((packed)) descriptor={sizeof(idt)-1,(usize)idt};
    __asm__ volatile("lidt %0"::"m"(descriptor));out8(0x70,0);
}
/* Kernel stack for interrupts arriving from CPL 3 (core/ring3). */
void x86_64_set_rsp0_of(unsigned cpu,usize top);   /* smp.c */
void x86_64_set_rsp0(usize top){unsigned cpu=cpus_index();if(cpu)x86_64_set_rsp0_of(cpu,top);else tss.rsp[0]=top;}
/* Returns when the frame was changed so that the program handles its fault. */
void panic64(u64* f) {
    int user=(f[18]&3)==3;
    if(user)cpus_enter();
    if(f[15]==14){u64 at;__asm__ volatile("mov %%cr2,%0":"=r"(at));if(paging_fault(at,(unsigned)f[16])){if(user)cpus_leave();return;}}
    if(user&&ring3_fault_deliver((usize*)f)){cpus_leave();return;}
    /* A CPL 3 fault stops only that app, never the kernel. */
    if((f[18]&3)==3)ring3_fault((unsigned)f[15],(usize)f[17],(usize)f[16],(usize)f[20],(const usize*)f);
    /* A ring 0 app faulting in its own code: stop only that app (unless it
       was built with SDOS_I_LOVE_BSODS=1). Returns if not recoverable. */
    ring0_fault_check((unsigned)f[15],(usize)f[17],(usize)f[16],(usize)f[20],(const usize*)f);
    __asm__ volatile("cli");cpus_halt_others();terminal_set_color(0x1f);terminal_clear();print64("SDOS_CPU_EXCEPTION x86_64\n\n");
    static const char* names[]={"R15","R14","R13","R12","R11","R10","R9","R8","RBP","RDI","RSI","RDX","RCX","RBX","RAX","Vector","Error","RIP","CS","RFLAGS","RSP","SS"};
    for(unsigned i=15;i<22;i++){print64(names[i]);print64(": ");hex64(f[i]);print64("\n");}
    u64 cr2;__asm__ volatile("mov %%cr2,%0":"=r"(cr2));print64("CR2: ");hex64(cr2);print64("\n");
    for(unsigned i=0;i<15;i++){print64(names[i]);print64(": ");hex64(f[i]);print64(i%2?"\n":"  ");}
    print64("\nx86_64 kernel halted.\n");for(;;)__asm__ volatile("hlt");
}

/* Translate boot data only. No i686 callback is callable in long mode. */
extern void kext_main(const struct KernelExtApi*);
void kmain64(void) {
    terminal_init();interrupts_init();
    print64("SDOS x86_64: shared kernel, long mode active\n");
    static struct KernelExtApi boot;
    boot.print=terminal_print;boot.put_char=terminal_put_char;
    boot.clear=terminal_clear;boot.set_color=terminal_set_color;
    boot.power_shutdown=kernel_api_power_shutdown;
    if(*(const volatile u32*)0x7004==0x534d4150U) {
        boot.memory_map=(const struct KernelMemoryRange*)0x7010;
        boot.memory_map_count=*(const volatile u16*)0x7000;
        if(boot.memory_map_count>32)boot.memory_map_count=0;
    }
    kext_main(&boot);
    kernel_api_power_shutdown();
}
