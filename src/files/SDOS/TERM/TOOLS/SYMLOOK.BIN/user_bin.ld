ENTRY(_start)
SECTIONS {
    . = 0x00140000;
    .text : { *(.text.start) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { __bss_start = .; *(COMMON) *(.bss*) . = ALIGN(4); __bss_end = .; }
    ASSERT(. <= 0x00180000, "application exceeds slot")
}
