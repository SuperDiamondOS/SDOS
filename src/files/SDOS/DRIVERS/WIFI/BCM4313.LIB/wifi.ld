ENTRY(_start)
SECTIONS {
 . = 0;
 .text : ALIGN(16) { *(.text*) }
 .rodata : ALIGN(16) { *(.rodata*) }
 .data : ALIGN(16) { *(.data*) }
 .bss : ALIGN(4096) { *(COMMON) *(.bss*) }
 /* The relocatable loader allocates the actual image, including TCP state.
    STA + AP code no longer fits the old 256 KiB budget. */
 ASSERT(. <= 0x80000, "BCM4313 image too large")
}
