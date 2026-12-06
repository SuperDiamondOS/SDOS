ENTRY(_start)
SECTIONS {
 . = 0x00140000;
 .text : { *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss : { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
 ASSERT(. <= 0x00180000, "SCREENREC exceeds app slot")
}
