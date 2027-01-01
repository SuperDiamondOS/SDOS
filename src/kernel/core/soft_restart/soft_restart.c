/* SEMIREBOOT, kernel side. See core/boot/soft_boot.h for the whole path. */
#include "soft_restart.h"
#include "soft_boot.h"
#include "kernel_ext_api.h"
#include "boot_video.h"
#include "driver_pci.h"
#include "modules.h"
#include "driver_manager.h"
#include "fat32.h"
#include "disk.h"

typedef unsigned long long Wide;
extern void kernel_api_heap_live_range(u32* base,u32* end);
extern struct KernelModuleEntry kernel_module_table[];
extern const u32 kernel_module_count;

/* soft_restart.asm: copied to one low page, runs there with paging off. */
#define STUB_ADDRESS 0x8000U
#define STUB_TABLE 0x8800U
#define STUB_RANGES 64U
struct StubTable {
    u32 long_mode,mbr,boot2,boot2_words,count;
    struct {u32 base,size;} ranges[STUB_RANGES];
};
extern const u8 soft_restart_stub[],soft_restart_stub_end[];
extern void soft_restart_enter(u32 page_table) __attribute__((noreturn));

static struct SoftImage* const image=(struct SoftImage*)(usize)SOFT_IMAGE_ADDRESS;
static const char* const boot_files[]={
#ifndef SDOS_X86_64
    "/SDOS/DRIVERS/USB/USBSTACK.LIB","/SDOS/DRIVERS/USB/OHCI.LIB",
#endif
    "/SDOS/DRIVERS/USB/XHCI.LIB","/SDOS/DRIVERS/USB/EHCI.LIB","/SDOS/DRIVERS/USB/UHCI.LIB",
    "/SDOS/DRIVERS/DISK/AHCI.LIB","/SDOS/DRIVERS/DISK/NVME.LIB"};

static u32 low32(u32 address){return *(const volatile u32*)(usize)address;}
static int fail(void (*print)(const char*),const char* what,const char* why){
    print("SEMIREBOOT: ");print(what);print(why);print("\n");return -1;
}

/* ---- memory map ------------------------------------------------------ */
struct Span {Wide base,end;};
static const struct KernelMemoryRange* const memory_map=(const struct KernelMemoryRange*)0x600;
static u32 map_count(void){
    u32 n=low32(0x5f0)&0xffffU;
    return low32(0x5f4)==0x534d4150U&&n<=32U?n:0;
}
static struct Span map_span(u32 i){
    const struct KernelMemoryRange* r=&memory_map[i];
    Wide base=((Wide)r->base_high<<32)|r->base_low;
    return (struct Span){base,base+(((Wide)r->length_high<<32)|r->length_low)};
}
/* Removes [base,end) from the list. */
static u32 cut(struct Span* list,u32 count,Wide base,Wide end){
    for(u32 i=0;i<count;){
        struct Span s=list[i];
        if(end<=s.base||base>=s.end||base>=end){i++;continue;}
        if(base>s.base&&end<s.end){
            if(count<STUB_RANGES)list[count++]=(struct Span){end,s.end};
            list[i++].end=base;
        }else if(base>s.base)list[i++].end=base;
        else if(end<s.end)list[i++].base=end;
        else list[i]=list[--count];
    }
    return count;
}
/* All RAM that may be cleared: what the firmware calls usable, except its own
   data page, the boot display's font, the stub and the image. */
static u32 clearable(struct Span* list){
    u32 count=0,n=map_count();
    for(u32 i=0;i<n;i++)if(memory_map[i].type==1U)list[count++]=map_span(i);
    for(u32 i=0;i<n;i++)if(memory_map[i].type!=1U){struct Span s=map_span(i);count=cut(list,count,s.base,s.end);}
    count=cut(list,count,0,0x1000);
    if(boot_video_valid())count=cut(list,count,0x5000,0x7000);
    count=cut(list,count,STUB_ADDRESS,STUB_ADDRESS+0x1000);
    return cut(list,count,SOFT_IMAGE_ADDRESS,SOFT_IMAGE_ADDRESS+((image->size+4095U)&~4095U));
}

/* ---- image ----------------------------------------------------------- */
static u8* image_end(void){return (u8*)image+image->size;}
static struct SoftFile* image_add(const char* name){
    struct SoftFile* f=&image->files[image->count];u32 i=0;
    for(;name[i]&&i<sizeof(f->path)-1U;i++)f->path[i]=name[i];
    f->path[i]=0;f->offset=image->size;return f;
}
static void image_commit(struct SoftFile* f,usize size){
    f->size=(u32)size;image->count++;image->size=(image->size+(u32)size+15U)&~15U;
}
static int load(const char* path,usize* size){
    return fat32_load_file(path,image_end(),SOFT_IMAGE_MAX-image->size,size)&&*size>=64U;
}
/* The kernel refuses modules of another build, and without SDFS it cannot
   mount /data. Find that out now, not after the restart. */
static int module_matches(const u32* kernel,u32 kernel_words,const u32* module,usize module_size){
    for(u32 i=0;i+4U<=module_size/4U;i++)if(module[i]==KERNEL_MODULE_MAGIC)
        for(u32 k=0;k+3U<=kernel_words;k++)
            if(kernel[k]==module[i+2]&&kernel[k+1]==module[i+3]&&kernel[k+2]==module[i+1])return 1;
    return 0;
}
static int check_modules(const struct SoftFile* kernel,void (*print)(const char*)){
    for(u32 i=0;i<kernel_module_count;i++){
        char path[64]=KERNEL_MODULE_DIR;usize n=sizeof(KERNEL_MODULE_DIR)-1U,size=0;
        for(const char* s=kernel_module_table[i].name;*s&&n<sizeof(path)-5U;s++)path[n++]=*s;
        for(const char* s=".LIB";;s++){path[n++]=*s;if(!*s)break;}
        if(!load(path,&size))return fail(print,path," is missing or unreadable.");
        if(!module_matches((const u32*)(const void*)((const u8*)image+kernel->offset),kernel->size/4U,
                           (const u32*)(const void*)image_end(),size))
            return fail(print,path," and /SDOS/KERNEXT.BIN are from different builds; copy both from the same image.");
    }
    return 0;
}

int soft_restart_prepare(int any_build,void (*print)(const char*)){
    u32 heap,heap_end,n=map_count();
    /* What the boot sector leaves behind: the drive, the memory map, itself. */
    if(!(low32(0x500)&0x80U)||!n||low32(0x7dfc)>>16!=0xaa55U)
        return fail(print,"","only possible after a BIOS start from an SDOS disk. Use POWER REBOOT.");
    kernel_api_heap_live_range(&heap,&heap_end);
    int room=0;
    for(u32 i=0;i<n;i++){
        struct Span s=map_span(i);
        if(memory_map[i].type==1U){if(s.base<=SOFT_IMAGE_ADDRESS&&s.end>=SOFT_IMAGE_ADDRESS+SOFT_IMAGE_MAX)room|=1;}
        else if(s.base<SOFT_IMAGE_ADDRESS+SOFT_IMAGE_MAX&&s.end>SOFT_IMAGE_ADDRESS)room|=2;
    }
    if(room!=1||heap<SOFT_IMAGE_ADDRESS+SOFT_IMAGE_MAX)return fail(print,"","not enough memory (96 MB needed).");

    image->magic=0;image->count=0;image->size=sizeof(*image);
    struct FsMountInfo root;u8* at=image_end();
    if(!fat32_get_mount_info(0,&root)||!disk_read_sector(root.disk_id,0,at))
        return fail(print,"","the boot sector could not be read.");
    /* Boot code from files if they exist. BOOT2 and the kernel want to know from
       it only which partition SDOS is on: signature and one entry. */
    static u8 code_file[512];usize size=0;
    int files=!fat32_read_file("/SDOS/BOOT/MBR.BIN",code_file,sizeof(code_file),&size)&&size==512U;
    if(files)for(u32 i=0;i<440U;i++)at[i]=code_file[i];
    u32 tag=*(const u32*)(const void*)(at+SOFT_TAG_OFFSET),sectors=*(const u16*)(const void*)(at+SOFT_TAG_OFFSET+4U);
    if(at[510]!=0x55||at[511]!=0xaa||tag!=SOFT_TAG||!sectors||sectors>127U)
        return fail(print,"","the boot loader is too old; copy /SDOS/BOOT/MBR.BIN and BOOT2.BIN from a new image.");
    u32 identity[2];fat32_root_identity(&identity[0],&identity[1]);
    for(u32 i=440U;i<510U;i++)at[i]=0;
    at[450]=0x0c;at[458]=1;
    for(u32 i=0;i<4U;i++){at[440U+i]=(u8)(identity[0]>>(i*8U));at[454U+i]=(u8)(identity[1]>>(i*8U));}
    image_commit(image_add("MBR"),512);
    if(files){
        if(!load("/SDOS/BOOT/BOOT2.BIN",&size)||(size+511U)/512U!=sectors)
            return fail(print,"","/SDOS/BOOT/BOOT2.BIN does not belong to MBR.BIN; copy both from the same image.");
        for(u8* p=image_end()+size;size<sectors*512U;size++)*p++=0;
    }else if(!disk_read_sectors(root.disk_id,1,sectors,image_end()))return fail(print,"","BOOT2 could not be read.");
    image_commit(image_add("BOOT2"),sectors*512U);
    struct SoftFile* kernel=image_add("/SDOS/KERNEXT.BIN");
    const u8* code=image_end();
    if(!load(kernel->path,&size))return fail(print,kernel->path," could not be read.");
    /* The first instructions of start.asm (cli, cld) and i686 entry.asm (cld). */
#ifdef SDOS_X86_64
    int good=code[0]==0xfa&&code[1]==0xfc;
#else
    int good=code[0]==0xfc;
#endif
    if(!good||size<0x10000U||size>0x80000U)return fail(print,kernel->path," is not a kernel for this computer.");
    image_commit(kernel,size);
    if(!any_build&&check_modules(kernel,print))return -1;
    for(u32 i=0;i<sizeof(boot_files)/sizeof(boot_files[0]);i++){
        struct SoftFile* f=image_add(boot_files[i]);
        if(!fat32_is_file(f->path))continue;   /* optional for BOOT2 too */
        if(!load(f->path,&size))return fail(print,f->path," could not be read.");
        image_commit(f,size);
    }
    image->checksum=soft_checksum(image);image->magic=SOFT_RESTART_MAGIC;
    return 0;
}

/* ---- hardware -------------------------------------------------------- */
static void out16(u16 port,u16 value){__asm__ volatile("outw %0,%1"::"a"(value),"Nd"(port));}
static void wait_bits(volatile u32* reg,u32 mask,u32 wanted){
    for(u32 i=0;i<200U&&(*reg&mask)!=wanted;i++)drv_delay_us(100);
}
/* Only for devices no driver has stopped (driver_shutdown), such as a chip the
   firmware used for a network boot.
   Network and sound chips keep running on their own: with DMA merely switched
   off they would go on with their old descriptors, over the new kernel's
   memory, as soon as the next driver allows DMA again. A trip through D3 (or a
   function level reset) puts them back into their power-on state. */
static void reset_function(const struct DriverPci* d){
    u8 pm=drv_pci_cap(d,1),pcie=drv_pci_cap(d,0x10);
    u32 saved[16],control=pcie?drv_pci_read(d,(u8)(pcie+8))&0xffffU:0,link=pcie?drv_pci_read(d,(u8)(pcie+16))&0xffffU:0;
    for(u32 i=0;i<16U;i++)saved[i]=drv_pci_read(d,(u8)(i*4U));
    u32 state=pm?drv_pci_read(d,(u8)(pm+4)):0;
    if(pm&&!(state&8U)){                                   /* loses its state in D3 */
        drv_pci_write16(d,(u8)(pm+4),(u16)((state&~0x8103U)|3U));drv_delay_us(20000);
        drv_pci_write16(d,(u8)(pm+4),(u16)(state&~0x8103U));drv_delay_us(20000);
    }else if(pcie&&(drv_pci_read(d,(u8)(pcie+4))&(1U<<28))){
        drv_pci_write16(d,(u8)(pcie+8),(u16)(control|0x8000U));drv_delay_us(100000);
    }else return;
    for(u32 i=4;i<16U;i++)if(i!=11U)drv_pci_write(d,(u8)(i*4U),saved[i]);
    drv_pci_write(d,12,saved[3]&0xffffU);
    if(pcie){
        drv_pci_write16(d,(u8)(pcie+8),(u16)(control&~0x8000U));
        drv_pci_write16(d,(u8)(pcie+16),(u16)link);
    }
    drv_pci_write16(d,4,(u16)(saved[1]&~4U));
}
/* Stops the engines whose next driver expects them idle, then takes away DMA
   from every device: nothing may write to RAM once it has been cleared.
   Display adapters keep it; the firmware's picture stays on. */
static void stop_device(const struct DriverPci* d){
    u32 kind=drv_pci_read(d,8)>>8,command=drv_pci_read(d,4);
    if((drv_pci_read(d,12)>>16&0x7fU)||(kind>>16)==6U||(kind>>16)==3U)return;
    u32 bar=command&2U?drv_pci_bar(d,(kind>>8)==0x0106U?0x24:0x10):0;
    if(bar&&kind==0x010802U){                              /* NVMe */
        volatile u32* nvme=(volatile u32*)(usize)bar;
        nvme[5]&=~1U;wait_bits(nvme+7,1U,0);
    }
    if(bar&&(kind==0x0c0330U||kind==0x0c0320U)){           /* xHCI, EHCI: run/stop */
        volatile u32* op=(volatile u32*)(usize)(bar+*(volatile u8*)(usize)bar);
        op[0]&=~1U;wait_bits(op+1,kind==0x0c0330U?1U:0x1000U,kind==0x0c0330U?1U:0x1000U);
    }else if(kind==0x0c0300U&&(command&1U)){               /* UHCI */
        u32 io=drv_pci_read(d,0x20);
        if(io&1U){out16((u16)(io&0xffe0U),0);drv_delay_us(2000);}
    }else if(bar&&(kind>>8)==0x0106U){                     /* AHCI: each port */
        volatile u32* hba=(volatile u32*)(usize)bar;
        for(u32 i=0,ports=hba[3];i<32U;i++)if(ports&(1U<<i)){
            volatile u32* cmd=hba+64+i*32U+6;
            if(!(*cmd&0xc011U))continue;
            *cmd&=~1U;wait_bits(cmd,0x8000U,0);
            *cmd&=~0x10U;wait_bits(cmd,0x4000U,0);
        }
    }
    drv_pci_write16(d,4,(u16)(command&~4U));
    if((command&4U)&&((kind>>16)==2U||(kind>>16)==4U)){drv_delay_us(1000);reset_function(d);}
}
static void stop_devices(void){
    for(u32 bus=0;bus<256U;bus++)for(u32 slot=0;slot<32U;slot++)for(u32 f=0;f<8U;f++){
        struct DriverPci d={(u8)bus,(u8)slot,(u8)f,0,0};
        if((drv_pci_read(&d,0)&0xffffU)==0xffffU){if(!f)break;continue;}
        u32 header=drv_pci_read(&d,12);
        stop_device(&d);
        if(!f&&!(header&0x800000U))break;
    }
    drv_delay_us(20000);                                   /* writes already under way */
}

#ifdef SDOS_X86_64
/* RAM above 4 GiB is not in the kernel's page tables: map it 1 GiB at a time. */
static void clear_high(Wide base,Wide end){
    volatile Wide *pml4=(volatile Wide*)0x800000,*pdpt=(volatile Wide*)0xc000,*pd=(volatile Wide*)0xd000;
    const Wide giga=1ULL<<30,window=2ULL<<39;
    for(u32 i=0;i<512U;i++)pdpt[i]=0;
    pdpt[0]=0xd003;pml4[2]=0xc003;
    while(base<end){
        Wide start=base&~(giga-1),stop=start+giga<end?start+giga:end;
        for(u32 i=0;i<512U;i++)pd[i]=(start+((Wide)i<<21))|0x83U;
        __asm__ volatile("mov %%cr3,%%rax; mov %%rax,%%cr3":::"rax","memory");
        void* at=(void*)(window+(base-start));Wide words=(stop-base)/8U;
        __asm__ volatile("rep stosq":"+D"(at),"+c"(words):"a"(0ULL):"memory");
        base=stop;
    }
}
#endif

extern int disk_lazy(int on) __attribute__((weak));
void soft_restart_run(void){
    (void)fat32_data_hold(0);
    if(disk_lazy)(void)disk_lazy(0);
    for(usize i=0;i<disk_get_count();i++)(void)disk_flush(disk_get_id(i));
    __asm__ volatile("cli");
    drv_out8(0x70,0x8f);                                   /* no NMI until real mode */
    driver_shutdown_all();
    stop_devices();

    volatile u8* stub=(volatile u8*)(usize)STUB_ADDRESS;
    for(usize i=0;i<4096U;i++)stub[i]=0;
    for(const u8* p=soft_restart_stub;p<soft_restart_stub_end;p++)*stub++=*p;
    struct StubTable* t=(struct StubTable*)(usize)STUB_TABLE;
    t->mbr=SOFT_IMAGE_ADDRESS+image->files[0].offset;
    t->boot2=SOFT_IMAGE_ADDRESS+image->files[1].offset;t->boot2_words=image->files[1].size/4U;
    struct Span list[STUB_RANGES];u32 count=clearable(list);
    for(u32 i=0;i<count;i++){
        Wide base=(list[i].base+15U)&~15ULL,end=list[i].end&~15ULL;
#ifdef SDOS_X86_64
        Wide high=base>0x100000000ULL?base:0x100000000ULL;
        if(end>high)clear_high(high,end);
#endif
        if(end>0x100000000ULL)end=0x100000000ULL;
        if(base>=end)continue;
        t->ranges[t->count].base=(u32)base;t->ranges[t->count++].size=(u32)(end-base);
    }
    u32 tables=0;
#ifdef SDOS_X86_64
    /* Identity map of the first 4 MiB, for the way out of long mode. */
    t->long_mode=1;tables=0x9000;
    volatile Wide* page=(volatile Wide*)0x9000;
    for(u32 i=0;i<3U*512U;i++)page[i]=0;
    page[0]=0xa003;page[512]=0xb003;page[1024]=0x83;page[1025]=0x200083;
#endif
    soft_restart_enter(tables);
}
