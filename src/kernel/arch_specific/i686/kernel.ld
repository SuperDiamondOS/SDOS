ENTRY(_start)

SECTIONS
{
    . = 0x200000;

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

    ASSERT(. <= 0x280000, "Kernel code overlaps preloaded USB modules")
    /* BOOT2 preloads USB modules at 0x280000..0x342000. Growing kernel
       state must not erase those drivers while clearing BSS. */
    . = 0x350000;
    .bss (NOLOAD) : ALIGN(4096)
    {
        __bss_start = .;
        *(COMMON)
        *(.bss*)
    }

    __bss_end = .;
    ASSERT(__bss_end <= 0x400000, "Kernel BSS overlaps framebuffer memory")
}
