ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text.entry) *(.text*) }
 .rodata : ALIGN(4096) { *(.rodata*) }
 .data : ALIGN(4096) { *(.data*) }
 .bss (NOLOAD) : ALIGN(4096) { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
 ASSERT(. < 0x400000, "ELF64 module exceeds 4 MiB")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
