ENTRY(_start)
SECTIONS {
    . = 0;   /* relocatable: the kernel picks the address */
    .text : { *(.text.start) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { __bss_start = .; *(COMMON) *(.bss*) . = ALIGN(4); __bss_end = .; }
}
