ENTRY(_start)

SECTIONS
{
    . = 0;   /* relocatable: the kernel picks the address */

    .text : ALIGN(4)
    {
        *(.text*)
    }

    .rodata : ALIGN(4)
    {
        *(.rodata*)
    }

    .data : ALIGN(4)
    {
        *(.data*)
    }

    __bss_start = .;

    .bss : ALIGN(4)
    {
        *(COMMON)
        *(.bss*)
    }

    __bss_end = .;
}
