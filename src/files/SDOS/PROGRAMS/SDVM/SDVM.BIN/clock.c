#include "sdvm.h"

/* KVM's documented pvclock ABI, implemented by SDVM on either CPU backend.
   Only clock/no-IO-delay features are exposed: no KVM MMU/APIC/hypercalls. */
struct PvTime {
    u32 version,pad0;vm_u64 tsc,ns;u32 multiplier;
    signed char shift;u8 flags,pad[2];
} __attribute__((packed));
struct PvWall {u32 version,sec,ns;} __attribute__((packed));
_Static_assert(sizeof(struct PvTime)==32,"pvclock ABI");
_Static_assert(sizeof(struct PvWall)==12,"wallclock ABI");

static void barrier(void){__asm__ volatile("":::"memory");}
static void* guest_area(struct Vm* v,vm_u64 pa,usize size) {
    if((pa&3)||pa>v->ram_size||size>v->ram_size-pa)return 0;
    if(pa<0x100000&&pa+size>0xf0000)return 0; /* immutable BIOS ROM */
    return v->ram+(usize)pa;
}
void vm_clock_update(struct Vm* v) {
    if(!(v->dev.clock_msr&1)||!v->dev.tsc_khz)return;
    volatile struct PvTime* p=guest_area(v,v->dev.clock_msr&~1ULL,sizeof(*p));
    if(!p)return;
    vm_u64 mul=(1000000ULL<<32)/v->dev.tsc_khz;
    signed char shift=0;
    while(mul>0xffffffffULL){mul>>=1;shift++;}
    while(mul<0x80000000ULL){mul<<=1;shift--;}
    u32 version=v->dev.clock_version+2;v->dev.clock_version=version;
    p->version=version-1;barrier();
    p->pad0=0;p->tsc=v->dev.clock_tsc;
    p->ns=v->dev.clock_tsc/v->dev.tsc_khz*1000000+
        v->dev.clock_tsc%v->dev.tsc_khz*1000000/v->dev.tsc_khz;
    p->multiplier=(u32)mul;p->shift=shift;p->flags=1;p->pad[0]=p->pad[1]=0;
    barrier();p->version=version;
}
int vm_clock_msr(struct Vm* v,u32 msr,int write,vm_u64* value) {
    if(msr!=0x4b564d00&&msr!=0x4b564d01)return 0;
    if(!v->pc||!v->dev.tsc_khz)return -1;
    vm_u64* saved=msr==0x4b564d00?&v->dev.wall_msr:&v->dev.clock_msr;
    if(!write){*value=*saved;return 1;}
    if(msr==0x4b564d01){
        if((*value&1)&&!guest_area(v,*value&~1ULL,sizeof(struct PvTime)))return -1;
        *saved=*value;vm_clock_update(v);return 1;
    }
    volatile struct PvWall* p=guest_area(v,*value,sizeof(*p));
    if(!p)return -1;
    *saved=*value;u32 version=v->dev.wall_version+2;v->dev.wall_version=version;
    p->version=version-1;barrier();
    /* Match the virtual CMOS boot epoch (2026-01-01), not the host wallclock. */
    p->sec=1767225600U;p->ns=0;
    barrier();p->version=version;return 1;
}
