ENTRY(_start)
SECTIONS {
 . = 0x40200000;
 .text : { *(.text.boot) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(COMMON) *(.bss*) . = ALIGN(4); __bss_end = .; }
 /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
 ASSERT(. < 0x40600000, "ARM kernel overlaps bootstrap stack")
}
