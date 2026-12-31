%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
%macro entry 2
dw 1,0
dd stub_%2-_start
%%name: db %1,0
times 24-($-%%name) db 0
%endmacro
_start:
db 'KLIB'
dw 2,7
entry 'disk_driver',driver
entry 'disk_usb_bind',usb_bind
entry 'disk_enumerate',enumerate
entry 'disk_media_state',media_state
entry 'disk_media_present',media_present
entry 'disk_flush',flush
entry 'disk_hotplug',hotplug
%macro stub 1
extern disk_%1
stub_%1: jmp disk_%1
%endmacro
stub driver
stub usb_bind
stub enumerate
stub media_state
stub media_present
stub flush
stub hotplug
section .note.GNU-stack noalloc noexec nowrite progbits
