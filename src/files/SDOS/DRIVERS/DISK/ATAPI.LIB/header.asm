%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern disk_driver
extern optical_info
extern disk_media
extern disk_enumerate
_start:
db 'KLIB'
dw 2,4
dw 1,0
dd driver_entry-_start
db 'disk_driver',0
times 24-12 db 0
dw 2,0
dd info_entry-_start
db 'optical_info',0
times 24-13 db 0
dw 3,0
dd media_entry-_start
db 'disk_media',0
times 24-11 db 0
dw 4,0
dd enumerate_entry-_start
db 'disk_enumerate',0
times 24-15 db 0
driver_entry: jmp disk_driver
info_entry: jmp optical_info
media_entry: jmp disk_media
enumerate_entry: jmp disk_enumerate
section .note.GNU-stack noalloc noexec nowrite progbits
