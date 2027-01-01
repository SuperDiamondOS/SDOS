/* The other processors: how they are found (ACPI), started and spoken to (local APIC).
   What they do then is in core/task/task.c, the picture of it all in cpus.h. */
#include "platform64.h"
#include "cpus.h"
#include "kernel_api.h"
#include "ring3.h"
#include "task.h"
#include "driver_pci.h"
#include "fat32.h"

#define START_PAGE 0x8000U              /* soft_restart.c uses it later, when they are stopped */
#define STACK_BYTES 16384U
#define TIMER_VECTOR 0x40U
#define SPURIOUS_VECTOR 0x4fU

struct Tss {u32 reserved;u64 rsp[3];u64 reserved2;u64 ist[7];u64 reserved3;u16 reserved4,iomap;} __attribute__((packed));
struct Gate {u16 low,selector;u8 ist,type;u16 middle;u32 high,reserved;} __attribute__((packed));
struct Table {u16 size;u64 base;} __attribute__((packed));
/* At the end of the code in smp.asm. */
struct Start {struct Table gdt;u8 unused[6];u64 stack;u32 index,cr0,cr4,efer;} __attribute__((packed));

extern const u8 cpus_trampoline[],cpus_trampoline_end[],cpus_trampoline_data[];
extern void cpus_timer_entry(void),cpus_wake_entry(void),cpus_flush_entry(void);
extern u64 tss_more[2U*(CPUS_MAX-1U)];          /* start.asm: behind the descriptors of processor 0 */

static struct Tss tss[CPUS_MAX];                /* 0 is not used, main.c has it */
static u32 apic_id[CPUS_MAX];
static u32 count=1,timer_start;
static volatile u32 online;
static int x2;                                  /* registers as MSRs instead of in memory */
static usize apic_at;

static u64 msr(u32 number){u32 low,high;__asm__ volatile("rdmsr":"=a"(low),"=d"(high):"c"(number));return (u64)high<<32|low;}
static void msr_set(u32 number,u64 value){__asm__ volatile("wrmsr"::"c"(number),"a"((u32)value),"d"((u32)(value>>32)):"memory");}
static u32 apic(u32 at){return x2?(u32)msr(0x800U+(at>>4)):*(volatile u32*)(apic_at+at);}
static void apic_set(u32 at,u32 value){if(x2)msr_set(0x800U+(at>>4),value);else *(volatile u32*)(apic_at+at)=value;}
enum {A_ID=0x20,A_TPR=0x80,A_EOI=0xb0,A_SPURIOUS=0xf0,A_COMMAND=0x300,A_TARGET=0x310,A_TIMER=0x320,A_PERF=0x340,
      A_LINT0=0x350,A_LINT1=0x360,A_ERROR=0x370,A_COUNT=0x380,A_NOW=0x390,A_DIVIDE=0x3e0};

/* The task register tells them apart: 0x28 is processor 0, the others follow from 0x58 on. */
unsigned cpus_index(void){
    u16 selector;__asm__ volatile("str %0":"=r"(selector));
    return selector<0x58U?0:(unsigned)(selector-0x58U)/16U+1U;
}
static void command(u32 id,u32 what){
    usize flags;__asm__ volatile("pushfq; pop %0; cli":"=r"(flags)::"memory");
    __sync_synchronize();
    if(x2)msr_set(0x830U,(u64)id<<32|what);
    else {
        apic_set(A_TARGET,id<<24);apic_set(A_COMMAND,what);
        for(u32 i=0;i<1000000U&&(apic(A_COMMAND)&0x1000U);i++)__asm__ volatile("pause");
    }
    __asm__ volatile("push %0; popfq"::"r"(flags):"memory","cc");
}
void cpus_send(unsigned index,enum CpuMessage message){command(apic_id[index],0x4000U|(u32)message);}
void cpus_end_of_interrupt(void){apic_set(A_EOI,0);}
void cpus_reload_tables(void){u64 cr3;__asm__ volatile("mov %%cr3,%0; mov %0,%%cr3":"=r"(cr3)::"memory");}
void cpus_timer(int on){apic_set(A_COUNT,on?timer_start:0);}

static void apic_start(int first){
    u64 base=msr(0x1bU);
    if(x2&&!(base&0x400U)){msr_set(0x1bU,base|0x800U);msr_set(0x1bU,base|0xc00U);}
    else if(!(base&0x800U))msr_set(0x1bU,base|0x800U);
    int was_on=first&&(apic(A_SPURIOUS)&0x100U);
    apic_set(A_SPURIOUS,0x100U|SPURIOUS_VECTOR);
    apic_set(A_TPR,0);
    /* The old interrupt controller (timer) goes on through processor 0. */
    if(!was_on){apic_set(A_LINT0,first?0x700U:0x10000U);apic_set(A_LINT1,first?0x400U:0x10000U);}
    apic_set(A_ERROR,0x10000U);
    apic_set(A_DIVIDE,3);                       /* by 16 */
    apic_set(A_TIMER,first?0x10000U:0x20000U|TIMER_VECTOR);
    apic_set(A_COUNT,0);
}
void cpus_main(unsigned index){
    struct Tss* t=&tss[index];
    u64 base=(usize)t,limit=sizeof(*t)-1U;
    tss_more[2U*index-2U]=(limit&65535U)|((base&0xffffffU)<<16)|(0x89UL<<40)|((base>>24&255U)<<56);
    tss_more[2U*index-1U]=base>>32;
    u16 selector=(u16)(0x58U+(index-1U)*16U);__asm__ volatile("ltr %0"::"r"(selector));
    extern struct Table cpus_idt;__asm__ volatile("lidt %0"::"m"(cpus_idt));
    ring3_arch_init();
    /* Entry 1 of the PAT: write combining, as paging_write_combine() sets it on processor 0. */
    msr_set(0x277U,(msr(0x277U)&~0xff00UL)|0x100UL);
    msr_set(0xc0000100U,0);
    apic_start(0);
    online=index;
    cpus_run(index);
}
struct Table cpus_idt;
static void gate(unsigned vector,void (*target)(void)){
    struct Gate* g=(struct Gate*)cpus_idt.base+vector;u64 p=(usize)target;
    *g=(struct Gate){(u16)p,0x18,0,0x8e,(u16)(p>>16),(u32)(p>>32),0};
}
__attribute__((naked)) static void spurious(void) {__asm__ volatile("iretq");}

/* MADT: one entry for each processor. Those that are switched off in the firmware stay so. */
static void find(u32 own,u32 most){
    const u8* table=kernel_api_acpi_table("APIC");
    if(!table)return;
    u32 length=*(const u32*)(const void*)(table+4);
    for(u32 at=44;at+2U<=length&&table[at+1U]>=2U;at+=table[at+1U]){
        const u8* e=table+at;u32 id;
        if(e[0]==0&&e[1]>=8U&&(e[4]&1U))id=e[3];
        else if(e[0]==9&&e[1]>=16U&&(e[8]&1U))id=*(const u32*)(const void*)(e+4);
        else continue;
        if(id==own||(!x2&&id>254U)||count>=most)continue;
        int known=0;for(u32 i=1;i<count;i++)known|=apic_id[i]==id;
        if(!known)apic_id[count++]=id;
    }
}
/* KERNEL.INI: CPU_CORES=1 to 16, without it all. */
static u32 wanted(void){
    static const char key[]="cpu_cores=";
    char text[4096];usize size=0;
    if(fat32_read_file("/SDOS/CONFIG/KERNEL.INI",text,sizeof(text)-1U,&size)||size>=sizeof(text))return CPUS_MAX;
    text[size]=0;
    for(const char* p=text;*p;){
        u32 n=0,value=0;
        for(;*p&&*p!='\n'&&*p!='\r';p++){
            char c=*p;if(c==' '||c=='\t')continue;
            if(c>='A'&&c<='Z')c=(char)(c+32);
            if(n==sizeof(key)-1U){if(c<'0'||c>'9'||value>1000U){value=0;break;}value=value*10U+(u32)(c-'0');}
            else n=n<sizeof(key)&&c==key[n]?n+1U:sizeof(key);
        }
        if(value)return value>CPUS_MAX?CPUS_MAX:value;
        while(*p&&*p!='\n'&&*p!='\r')p++;
        while(*p=='\n'||*p=='\r')p++;
    }
    return CPUS_MAX;
}
static const char* problem;
const char* cpus_problem(void){return problem;}
static unsigned alone(const char* why){problem=why;return count=1;}
unsigned cpus_start(void){
    u32 a=1,b,c=0,d,most=wanted();
    __asm__ volatile("cpuid":"+a"(a),"=b"(b),"+c"(c),"=d"(d));
    if(most<2U)return alone("CPU_CORES=1");
    if(!(d&0x200U)||!(d&0x10000U))return alone("no APIC or PAT");
    u64 base=msr(0x1bU);
    x2=(base&0x400U)!=0;apic_at=base&0xffffff000UL;
    if(!x2&&(apic_at<0x100000UL||apic_at>=1UL<<32))return alone("APIC address");
    u32 own=x2?apic(A_ID):apic(A_ID)>>24;
    apic_id[0]=own;find(own,most);
    if(count<2U)return alone(kernel_api_acpi_table("APIC")?0:"no ACPI table");
    if(!ring3_prepare())return alone("not enough memory");
    __asm__ volatile("sidt %0":"=m"(cpus_idt));
    gate(TIMER_VECTOR,cpus_timer_entry);gate(CPU_WAKE,cpus_wake_entry);gate(CPU_FLUSH,cpus_flush_entry);gate(SPURIOUS_VECTOR,spurious);
    apic_start(1);
    apic_set(A_COUNT,0xffffffffU);drv_delay_us(20000);
    timer_start=(0xffffffffU-apic(A_NOW))/20U;apic_set(A_COUNT,0);
    if(timer_start<16U)return alone("APIC timer stands still");

    volatile u8* page=(volatile u8*)(usize)START_PAGE;
    for(const u8* p=cpus_trampoline;p<cpus_trampoline_end;p++)*page++=*p;
    volatile struct Start* s=(volatile struct Start*)(usize)(START_PAGE+(u32)(cpus_trampoline_data-cpus_trampoline));
    struct Table gdt;u64 cr0,cr4;
    __asm__ volatile("sgdt %0; mov %%cr0,%1; mov %%cr4,%2":"=m"(gdt),"=r"(cr0),"=r"(cr4));
    s->gdt.size=gdt.size;s->gdt.base=gdt.base;s->cr0=(u32)cr0;s->cr4=(u32)cr4;s->efer=(u32)msr(0xc0000080U)&0x901U;
    u32 started=1;
    for(u32 i=1;i<count;i++){
        /* The fault stack begins at a multiple of its size, see faults.asm. */
        u8* stacks=kernel_api_table_alloc(3U*STACK_BYTES);
        if(!stacks)break;
        u64 fault=((usize)stacks+STACK_BYTES-1U)&~(u64)(STACK_BYTES-1U);
        u8* stack=kernel_api_table_alloc(STACK_BYTES+16U);
        if(!stack)break;
        kernel_api_mem_disown(stacks);kernel_api_mem_disown(stack);
        apic_id[started]=apic_id[i];
        tss[started].ist[0]=fault+STACK_BYTES;tss[started].iomap=sizeof(tss[0]);
        s->stack=((usize)stack+STACK_BYTES+15U)&~15UL;s->index=started;
        __sync_synchronize();
        command(apic_id[started],0x4500U);drv_delay_us(10000);                        /* INIT */
        for(u32 n=0;n<2U&&online!=started;n++){command(apic_id[started],0x4600U|START_PAGE>>12);drv_delay_us(n?1000:300);}
        for(u32 n=0;n<200U&&online!=started;n++)drv_delay_us(1000);
        if(online!=started){problem="a processor did not start";command(apic_id[started],0x4500U);drv_delay_us(1000);break;} /* a late one must not run with the stack of the next */
        started++;
    }
    return count=started;
}
/* INIT: they wait for a start command that does not come. Never processor 0: it would start the firmware. */
void cpus_halt_others(void){
    unsigned own=cpus_index();
    for(u32 i=1;i<count;i++)if(i!=own)command(apic_id[i],0x4500U);
}
void x86_64_set_rsp0_of(unsigned index,usize top){tss[index].rsp[0]=top;}
