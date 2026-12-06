ENTRY(_start)

SECTIONS
{
    /* Relative VMA zero; the KLIB loader applies retained R_386_32
       relocations after selecting any available runtime slot. */
    . = 0;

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

    ASSERT(. <= 0x00040000, "RTL8139.LIB exceeds one runtime library slot")
}
