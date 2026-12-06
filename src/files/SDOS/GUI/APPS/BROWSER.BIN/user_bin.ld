ENTRY(_start)

SECTIONS
{
    . = 0x140000;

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
    ASSERT(__bss_end <= 0x180000, "BROWSER.BIN exceeds the i686 application slot")
}
