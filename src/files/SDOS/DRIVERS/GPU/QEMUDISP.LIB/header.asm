%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern gpu_ports_api
db 'KLIB'
dw 2,1
dw 1,0
dd gpu_ports_api-$$
name: db 'gpu_ports_api',0
times 24-($-name) db 0
_start: jmp gpu_ports_api
section .note.GNU-stack noalloc noexec nowrite progbits
