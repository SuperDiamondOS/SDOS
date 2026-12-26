ENTRY(usb_host_init)
/* Relocatable: the kernel gives the driver its own memory, whatever its size. */
SECTIONS
{
    . = 0;
    .text : ALIGN(16) { *(.text*) }
    .rodata : ALIGN(16) { *(.rodata*) }
    .data : ALIGN(64) { *(.data*) }
    .bss : ALIGN(4096) { *(COMMON) *(.bss*) }
}
