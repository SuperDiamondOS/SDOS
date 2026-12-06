ENTRY(_start)
SECTIONS {
    . = 0x140000;
    .text : { *(.text*) }
    .rodata : ALIGN(4) { *(.rodata*) }
    .data : ALIGN(4) { *(.data*) }
    __bss_start = .;
    .bss : ALIGN(4) { *(COMMON) *(.bss*) }
    __bss_end = .;
}
