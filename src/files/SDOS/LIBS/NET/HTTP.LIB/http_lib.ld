ENTRY(http_get)

SECTIONS
{
    /* Relative VMA zero plus retained relocations lets the kernel place this
       non-PIC image in any dynamic-library slot. */
    . = 0;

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

    ASSERT(. <= 0x00040000, "HTTP.LIB exceeds one runtime library slot")
}
