ENTRY(_start)

SECTIONS
{
    . = 0;
    .text : ALIGN(16) { *(.text*) }
    .rodata : ALIGN(16) { *(.rodata*) }
    .data : ALIGN(16) { *(.data*) }
    .bss : ALIGN(16) { *(COMMON) *(.bss*) }
    ASSERT(. <= 0x00040000, "AAC library exceeds one runtime library slot")
}
