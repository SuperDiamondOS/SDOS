#include "boot.h"
extern u8 __loader_end[];
static struct RpiBootInfo boot;
void __aeabi_memcpy8(void* dst,const void* src,u32 size) {
    u8* d=dst;const u8* s=src;while(size--)*d++=*s++;
}
static void error(const char* reason) {
    rpi_print("\nSDOS_BOOT_ERROR\n");rpi_print(reason);rpi_print("\nSystem halted.\n");rpi_halt();
}
void rpi_exception(u32 vector,u32 lr,u32 flags) {
    rpi_print("\nSDOS_CPU_EXCEPTION\nVector: ");rpi_hex(vector);
    rpi_print("\nLR: ");rpi_hex(lr);rpi_print("\nSPSR: ");rpi_hex(flags);rpi_halt();
}
void rpi_main(u32 machine,u32 args) {
    boot=(struct RpiBootInfo){.magic=RPI_BOOT_MAGIC,.version=1,.size=sizeof(boot),
        .machine=machine,.firmware_args=args,.peripherals=RPI_PERIPHERALS,
        .loader_end=(u32)__loader_end};
    rpi_console_init(&boot);
    rpi_print("SDOSLDR ARM32 / Raspberry Pi 1 B+\n");
    if(boot.ram_base||boot.ram_size<128U*1024*1024)error("Cannot query usable ARM memory from firmware.");
    if(args<0x100||args>=boot.ram_size-0x100000)error("Invalid firmware DTB/ATAG address.");
    if(rpi_payload((const u8*)args,0x100000,&boot.payload,&boot.payload_size)!=1)
        error("Missing kernel payload: config.txt needs initramfs SDOS/KERNEL.ELF 0x02000000");
    if(boot.payload<boot.loader_end||boot.payload>=boot.ram_size||
       boot.payload_size>boot.ram_size-boot.payload)error("Kernel payload is outside usable RAM.");
    struct RpiElf image;
    const char* failure=rpi_elf_validate((const u8*)boot.payload,boot.payload_size,&boot,&image);
    if(failure)error(failure);
    rpi_print("Loading ARMv6 kernel from FAT32 firmware payload...\n");
    for(u32 i=0;i<image.count;i++) {
        const struct RpiSegment* s=&image.segments[i];
        u8* to=(u8*)s->destination;const u8* from=(const u8*)boot.payload+s->source;
        for(u32 n=0;n<s->file_size;n++)to[n]=from[n];
        for(u32 n=s->file_size;n<s->memory_size;n++)to[n]=0;
    }
    rpi_print("Jumping to shared kernel at ");rpi_hex(image.entry);rpi_print("\n");
    rpi_enter(image.entry,&boot,machine,args);
    error("Kernel returned unexpectedly.");
}
