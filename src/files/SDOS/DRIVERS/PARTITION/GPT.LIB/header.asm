%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
BITS SDOS_BITS
section .text
global _start
extern partition_driver
_start:
db 'KLIB'
dw 2,1
dd 0,entry-_start
db 'partition_driver',0
times 24-17 db 0
entry: jmp partition_driver
section .note.GNU-stack noalloc noexec nowrite progbits
