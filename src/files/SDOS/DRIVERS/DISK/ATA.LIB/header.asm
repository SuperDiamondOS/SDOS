%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern disk_driver
extern ata_disk_flush_impl
extern disk_media
_start:
db 'KLIB'
dw 2,3
dd 0,entry-_start
db 'disk_driver',0
times 24-12 db 0
dw 1,0
dd flush_entry-_start
db 'disk_flush',0
times 24-11 db 0
dw 2,0
dd media_entry-_start
db 'disk_media',0
times 24-11 db 0
entry: jmp disk_driver
flush_entry: jmp ata_disk_flush_impl
media_entry: jmp disk_media
section .note.GNU-stack noalloc noexec nowrite progbits
