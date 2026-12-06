ENTRY(_start)
SECTIONS {
    . = 0;
    .text : ALIGN(16) { *(.text*) }
    .rodata : ALIGN(16) { *(.rodata*) }
    .data : ALIGN(16) { *(.data*) }
    .bss : ALIGN(4096) { *(COMMON) *(.bss*) }
    ASSERT(. <= 0x300000, "HDA exceeds 3 MiB image limit")
}
