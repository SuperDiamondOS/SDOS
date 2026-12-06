ENTRY(usbstack_init)

SECTIONS
{
    . = 0x00280000;

    .text : ALIGN(16)
    {
        *(.text*)
    }

    .rodata : ALIGN(16)
    {
        *(.rodata*)
    }

    .data : ALIGN(64)
    {
        *(.data*)
    }

    .bss : ALIGN(4096)
    {
        *(COMMON)
        *(.bss*)
    }

    ASSERT(. <= 0x00290000, "USB stack exceeds reserved memory window")
}
