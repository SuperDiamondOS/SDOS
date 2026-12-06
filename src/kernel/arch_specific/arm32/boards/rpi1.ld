ENTRY(_start)
SECTIONS {
 . = 0x00200000;
 .text : { *(.text.boot) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(COMMON) *(.bss*) . = ALIGN(4); __bss_end = .; }
 /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
 ASSERT(. < 0x00600000, "Pi kernel overlaps bootstrap stack")
}
