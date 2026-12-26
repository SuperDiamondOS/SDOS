ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text.entry) *(.text*) }
 .rodata : ALIGN(4096) { *(.rodata*) }
 .data : ALIGN(4096) { *(.data*) }
 .bss (NOLOAD) : ALIGN(4096) { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
 /* The reach of 32-bit signed addresses in x86-64 code (LIMIT, elf.c). */
 ASSERT(. < 0x7ff00000, "ELF64 module is larger than x86-64 code can address")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
