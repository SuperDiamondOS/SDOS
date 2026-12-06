ENTRY(usb_host_init)

SECTIONS
{
    . = USB_HOST_BASE;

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

    ASSERT(. <= USB_HOST_LIMIT, "USB host driver exceeds reserved memory window")
}
