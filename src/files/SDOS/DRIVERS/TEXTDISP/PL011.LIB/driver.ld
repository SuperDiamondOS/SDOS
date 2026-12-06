ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text.header) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .bss : { *(COMMON) *(.bss*) BYTE(0); }
 /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
 ASSERT(. < 65536, "PL011 module exceeds boot handoff reservation")
}
