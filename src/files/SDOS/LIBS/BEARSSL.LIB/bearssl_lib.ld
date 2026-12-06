ENTRY(_start)

SECTIONS
{
    /* BearSSL contains function-pointer tables and other absolute references.
       Link at relative VMA zero and retain relocations for the KLIB loader. */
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

    ASSERT(. <= 0x00040000, "BEARSSL.LIB exceeds one runtime library slot")
}
