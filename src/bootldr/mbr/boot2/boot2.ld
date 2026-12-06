ENTRY(_start)

SECTIONS
{
    . = 0x10000;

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
        /* Pack DMA buffers by alignment before small state to avoid low-RAM holes. */
        *(SORT_BY_ALIGNMENT(.bss*))
        *(COMMON)
    }

    __bss_end = .;
    ASSERT(__bss_end < 0x80000, "BOOT2 static buffers overlap the stack reserve")
}
