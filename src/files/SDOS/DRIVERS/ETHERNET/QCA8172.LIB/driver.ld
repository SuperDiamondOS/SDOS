ENTRY(_start)
SECTIONS {
 . = 0;
 .text : ALIGN(16) { *(.text*) }
 .rodata : ALIGN(16) { *(.rodata*) }
 .data : ALIGN(16) { *(.data*) }
 .bss : ALIGN(4096) { *(COMMON) *(.bss*) }
 /* ELF libraries are heap-sized; include NIC DMA rings and 16 TCP contexts. */
 ASSERT(. <= 0x80000, "QCA8172 exceeds library memory budget")
}
