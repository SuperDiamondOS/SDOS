%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern sdgl_api
db 'KLIB'
dw 2,1
dw 1,0
dd sdgl_api-$$
db 'sdgl_api',0
times 15 db 0
_start: jmp sdgl_api
section .note.GNU-stack noalloc noexec nowrite progbits
