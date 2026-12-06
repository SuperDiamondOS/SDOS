ENTRY(_start)

SECTIONS
{
    . = 0x140000;
    .text : ALIGN(4) { *(.text*) }
    .rodata : ALIGN(4) { *(.rodata*) }
    .data : ALIGN(4) { *(.data*) }
    __bss_start = .;
    .bss : ALIGN(4) { *(COMMON) *(.bss*) }
    __bss_end = .;
    ASSERT(. <= 0x180000, "AUDIO.BIN exceeds one process slot")
}
