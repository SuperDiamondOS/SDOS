ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { KEEP(*(.text.entry)) *(.text*) }
 .rodata : { *(.rodata*) }
 .data : { *(.data*) }
 .got : { *(.got) }
 .bss (NOLOAD) : { *(.bss*) *(COMMON) }
 /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
 /* Same limit as the library loader (LIB_LIMIT, library.c). */
 ASSERT(. < 3840M, "ARM module does not fit into 32-bit addresses")
}
