ENTRY(_start)

SECTIONS
{
    . = 0x1A0000;

    .text : ALIGN(16)
    {
        *(.text*)
    }

    .rodata : ALIGN(16)
    {
        *(.rodata*)
    }

    .data : ALIGN(16)
    {
        *(.data*)
    }

    .bss : ALIGN(16)
    {
        *(COMMON)
        *(.bss*)
    }
    ASSERT(. <= 0x200000, "FAT32.LIB runs into the kernel")
}
