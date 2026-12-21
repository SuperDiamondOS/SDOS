#include "platform.h"
#include "driver_pci.h"
#include "calibration.h"

const struct KernelApi* battery_kernel;
char battery_log[512];
static unsigned long long ticks_per_us, epoch;
static unsigned long long cycles(void) {u32 a,d;__asm__ volatile("rdtsc":"=a"(a),"=d"(d));return ((unsigned long long)d<<32)|a;}
static int invariant_tsc(void) {
    u32 a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000000U),"c"(0));
    if(a<0x80000007U)return 0;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(0x80000007U),"c"(0));
    return (d&(1U<<8))!=0;
}
void battery_copy(char* out,usize cap,const char* in) {usize n=0;if(!cap)return;while(in && in[n] && n+1<cap){out[n]=in[n];n++;}out[n]=0;}
u8 battery_in8(u16 port) {u8 n;__asm__ volatile("inb %1,%0":"=a"(n):"Nd"(port));return n;}
void battery_out8(u16 port,u8 n) {__asm__ volatile("outb %0,%1"::"a"(n),"Nd"(port));}
int battery_platform_init(const struct KernelApi* api) {
    battery_kernel=api; battery_log[0]=0;
    /* Keep calibration across snapshots in this library instance. */
    if(battery_calibrate(api,cycles,&ticks_per_us,&epoch,invariant_tsc()))return 1;
    battery_copy(battery_log,sizeof(battery_log),"RTC calibration unavailable; ACPI evaluation not started.");return 0;
}
static int checksum(const u8* p,usize n){u8 sum=0;while(n--)sum+=*p++;return sum==0;}
static int signature(const u8* p){const char* s="RSD PTR ";for(u32 i=0;i<8;i++)if(p[i]!=(u8)s[i])return 0;return checksum(p,20);}
uacpi_status uacpi_kernel_get_rsdp(uacpi_phys_addr* out) {
    u16 segment;__asm__ volatile("movw 0x40e,%0":"=r"(segment));
    u32 ebda=(u32)segment<<4;
    for(u32 region=0;region<2;region++) {
        u32 start=region?0xe0000U:ebda,end=region?0x100000U:ebda+1024;
        if(!region && (ebda<0x80000 || ebda>0x9fc00))continue;
        for(u32 at=start;at+20<=end;at+=16)if(signature((const u8*)(usize)at)){*out=at;return UACPI_STATUS_OK;}
    }
    return UACPI_STATUS_NOT_FOUND;
}
void* uacpi_kernel_map(uacpi_phys_addr address,uacpi_size length) {
    if(address>0xFFFFFFFFULL || !length || length>0xFFFFFFFFULL-address)return 0;
    /* i686 keeps one unmapped fault-probe page (paging.c); there are no
       per-process app slots aliasing low memory any more. */
    if(address<0x140000 && address+length>0x13f000)return 0;
    return (void*)(usize)address;
}
void uacpi_kernel_unmap(void* p,uacpi_size n){(void)p;(void)n;}
void uacpi_kernel_log(uacpi_log_level level,const char* s){if(level<=UACPI_LOG_WARN)battery_copy(battery_log,sizeof(battery_log),s);}
void* uacpi_kernel_alloc(uacpi_size n){return battery_kernel->mem_alloc(n);}
void uacpi_kernel_free(void* p){if(p)battery_kernel->mem_free(p);}
uacpi_u64 uacpi_kernel_get_nanoseconds_since_boot(void){return ticks_per_us?(cycles()-epoch)/ticks_per_us*1000ULL:0;}
void uacpi_kernel_stall(uacpi_u8 us){unsigned long long stop=cycles()+ticks_per_us*us;while(cycles()<stop)__asm__ volatile("pause");}
void uacpi_kernel_sleep(uacpi_u64 ms){if(ms>2000)ms=2000;unsigned long long stop=cycles()+ticks_per_us*ms*1000ULL;while(cycles()<stop)__asm__ volatile("pause");}

struct IoRange {u32 base,length;};
uacpi_status uacpi_kernel_io_map(uacpi_io_addr base,uacpi_size len,uacpi_handle* out){
    if(base>65535 || !len || len>65536-base)return UACPI_STATUS_INVALID_ARGUMENT;
    struct IoRange* p=uacpi_kernel_alloc(sizeof(*p));if(!p)return UACPI_STATUS_OUT_OF_MEMORY;
    p->base=(u32)base;p->length=len;*out=p;return UACPI_STATUS_OK;
}
void uacpi_kernel_io_unmap(uacpi_handle h){uacpi_kernel_free(h);}
#define IO_ACCESS(bits,suffix) \
uacpi_status uacpi_kernel_io_read##bits(uacpi_handle h,uacpi_size off,uacpi_u##bits* out){ \
    struct IoRange* p=h;if(!p || off>p->length || bits/8>p->length-off)return UACPI_STATUS_INVALID_ARGUMENT; \
    __asm__ volatile("in" suffix " %1,%0":"=a"(*out):"Nd"((u16)(p->base+off)));return UACPI_STATUS_OK;} \
uacpi_status uacpi_kernel_io_write##bits(uacpi_handle h,uacpi_size off,uacpi_u##bits value){ \
    struct IoRange* p=h;if(!p || off>p->length || bits/8>p->length-off)return UACPI_STATUS_INVALID_ARGUMENT; \
    __asm__ volatile("out" suffix " %0,%1"::"a"(value),"Nd"((u16)(p->base+off)));return UACPI_STATUS_OK;}
IO_ACCESS(8,"b")
IO_ACCESS(16,"w")
IO_ACCESS(32,"l")

uacpi_status uacpi_kernel_pci_device_open(uacpi_pci_address a,uacpi_handle* out){
    if(a.segment || a.device>31 || a.function>7)return UACPI_STATUS_INVALID_ARGUMENT;
    struct DriverPci* p=uacpi_kernel_alloc(sizeof(*p));if(!p)return UACPI_STATUS_OUT_OF_MEMORY;
    p->bus=a.bus;p->slot=a.device;p->function=a.function;*out=p;return UACPI_STATUS_OK;
}
void uacpi_kernel_pci_device_close(uacpi_handle h){uacpi_kernel_free(h);}
#define PCI_ACCESS(bits) \
uacpi_status uacpi_kernel_pci_read##bits(uacpi_handle h,uacpi_size off,uacpi_u##bits* value){ \
    if(!h || off>256-bits/8 || (off&(bits/8-1)))return UACPI_STATUS_INVALID_ARGUMENT; \
    *value=(uacpi_u##bits)(drv_pci_read(h,(u8)off)>>((off&3)*8));return UACPI_STATUS_OK;} \
uacpi_status uacpi_kernel_pci_write##bits(uacpi_handle h,uacpi_size off,uacpi_u##bits value){ \
    if(!h || off>256-bits/8 || (off&(bits/8-1)))return UACPI_STATUS_INVALID_ARGUMENT; \
    struct DriverPci* p=h;drv_out32(0xcf8,0x80000000U|((u32)p->bus<<16)|((u32)p->slot<<11)|((u32)p->function<<8)|(off&0xfc)); \
    struct IoRange range={0xcfc+(off&3),bits/8};return uacpi_kernel_io_write##bits(&range,0,value);}
PCI_ACCESS(8)
PCI_ACCESS(16)
PCI_ACCESS(32)

static uacpi_handle make_lock(void){u32* p=uacpi_kernel_alloc(sizeof(u32));if(p)*p=0;return p;}
uacpi_handle uacpi_kernel_create_mutex(void){return make_lock();}
void uacpi_kernel_free_mutex(uacpi_handle h){uacpi_kernel_free(h);}
uacpi_handle uacpi_kernel_create_event(void){return make_lock();}
void uacpi_kernel_free_event(uacpi_handle h){uacpi_kernel_free(h);}
uacpi_thread_id uacpi_kernel_get_thread_id(void){return (uacpi_thread_id)(usize)(battery_kernel->proc_getpid?battery_kernel->proc_getpid()+1:1);}
uacpi_status uacpi_kernel_acquire_mutex(uacpi_handle h,uacpi_u16 timeout){
    unsigned long long end=cycles()+ticks_per_us*(timeout==65535?2000:timeout)*1000ULL;
    do {if(__sync_bool_compare_and_swap((u32*)h,0,1))return UACPI_STATUS_OK;__asm__ volatile("pause");}while(cycles()<end);
    return UACPI_STATUS_TIMEOUT;
}
void uacpi_kernel_release_mutex(uacpi_handle h){__sync_lock_release((u32*)h);}
uacpi_bool uacpi_kernel_wait_for_event(uacpi_handle h,uacpi_u16 timeout){
    unsigned long long end=cycles()+ticks_per_us*(timeout==65535?2000:timeout)*1000ULL;
    do {u32 count=*(volatile u32*)h;if(count && __sync_bool_compare_and_swap((u32*)h,count,count-1))return UACPI_TRUE;}while(cycles()<end);
    return UACPI_FALSE;
}
void uacpi_kernel_signal_event(uacpi_handle h){__sync_fetch_and_add((u32*)h,1);}
void uacpi_kernel_reset_event(uacpi_handle h){__sync_lock_test_and_set((u32*)h,0);}
uacpi_handle uacpi_kernel_create_spinlock(void){return make_lock();}
void uacpi_kernel_free_spinlock(uacpi_handle h){uacpi_kernel_free(h);}
uacpi_cpu_flags uacpi_kernel_lock_spinlock(uacpi_handle h){usize flags;__asm__ volatile("pushf; pop %0; cli":"=r"(flags)::"memory");while(__sync_lock_test_and_set((u32*)h,1))__asm__ volatile("pause");return flags;}
void uacpi_kernel_unlock_spinlock(uacpi_handle h,uacpi_cpu_flags flags){__sync_lock_release((u32*)h);__asm__ volatile("push %0; popf"::"r"((usize)flags):"memory","cc");}
uacpi_status uacpi_kernel_handle_firmware_request(uacpi_firmware_request* r){(void)r;return UACPI_STATUS_DENIED;}
uacpi_status uacpi_kernel_install_interrupt_handler(uacpi_u32 irq,uacpi_interrupt_handler fn,uacpi_handle ctx,uacpi_handle* out){(void)irq;(void)fn;(void)ctx;(void)out;return UACPI_STATUS_UNIMPLEMENTED;}
uacpi_status uacpi_kernel_uninstall_interrupt_handler(uacpi_interrupt_handler f,uacpi_handle h){(void)f;(void)h;return UACPI_STATUS_UNIMPLEMENTED;}
uacpi_status uacpi_kernel_schedule_work(uacpi_work_type t,uacpi_work_handler f,uacpi_handle h){(void)t;f(h);return UACPI_STATUS_OK;}
uacpi_status uacpi_kernel_wait_for_work_completion(void){return UACPI_STATUS_OK;}
void* memcpy(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;return d;}
void* memset(void* d,int c,usize n){u8* a=d;while(n--)*a++=(u8)c;return d;}
void* memmove(void* d,const void* s,usize n){if((usize)d<(usize)s)return memcpy(d,s,n);u8* a=d;const u8* b=s;while(n){n--;a[n]=b[n];}return d;}
