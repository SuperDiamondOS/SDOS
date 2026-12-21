ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text.entry) *(.text*) }
 .rodata : ALIGN(4096) { *(.rodata*) }
 .data : ALIGN(4096) { *(.data*) }
 .bss (NOLOAD) : ALIGN(4096) { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
 /* Same limit as the library loader (LIB_LIMIT, library.c). */
 ASSERT(. < 0x40000000, "ELF64 module exceeds 1 GiB loader limit")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
