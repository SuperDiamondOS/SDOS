ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text*) }
 .rodata : { *(.rodata*) }
 .data : ALIGN(16) { *(.data*) }
 .bss : ALIGN(16) { *(.bss*) *(COMMON) }
}
