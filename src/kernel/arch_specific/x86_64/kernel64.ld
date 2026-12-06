ENTRY(_start)
SECTIONS {
 . = 0x00200000;
 .text : { KEEP(*(.entry32)) *(.text*) }
 .rodata : ALIGN(4096) { *(.rodata*) }
 .data : ALIGN(4096) { *(.data*) }
 __file_end = .;
 .bss (NOLOAD) : ALIGN(4096) { __bss_start = .; *(COMMON) *(.bss*) __bss_end = .; }
 ASSERT(__file_end - 0x200000 <= 524288, "x64 kernel file exceeds BOOT2 load limit")
 ASSERT(__bss_end < 0x400000, "x64 kernel BSS overlaps framebuffer reservation")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
