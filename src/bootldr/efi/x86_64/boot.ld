OUTPUT_FORMAT(elf64-x86-64)
ENTRY(efi_entry)
SECTIONS
{
    . = 0x1000;
    .text : { *(.text .text.*) }
    . = ALIGN(0x1000);
    .data : { *(.rodata .rodata.*) *(.data .data.*) }
    . = ALIGN(0x1000);
    .bss : { *(.bss .bss.*) *(COMMON) }
    /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
