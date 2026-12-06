ENTRY(_start)
SECTIONS {
 . = 0;
 .text : ALIGN(16) { *(.text*) }
 .rodata : ALIGN(16) { *(.rodata*) }
 .data : ALIGN(16) { *(.data*) }
 .bss : ALIGN(16) { *(COMMON) *(.bss*) }
 /* Heap-loaded ELF library, not the legacy 256 KiB application slot.
    The existing library loader accepts images up to 4 MiB. */
 ASSERT(. <= 0x80000, "FONT exceeds its bounded library image")
}
