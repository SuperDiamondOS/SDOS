%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern disk_driver
extern ata_disk_flush_impl
_start:
db 'KLIB'
dw 2,2
dd 0,entry-_start
db 'disk_driver',0
times 24-12 db 0
dw 1,0
dd flush_entry-_start
db 'disk_flush',0
times 24-11 db 0
entry: jmp disk_driver
flush_entry: jmp ata_disk_flush_impl
section .note.GNU-stack noalloc noexec nowrite progbits
