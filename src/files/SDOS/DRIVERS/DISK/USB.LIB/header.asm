%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern disk_driver
extern usb_disk_wraps_transport
_start:
db 'KLIB'
dw 2,2
dd 0,entry-_start
db 'disk_driver',0
times 24-12 db 0
dw 1,0
dd wraps_entry-_start
db 'disk_wraps_transport',0
times 24-21 db 0
entry: jmp disk_driver
wraps_entry: jmp usb_disk_wraps_transport
section .note.GNU-stack noalloc noexec nowrite progbits
