%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern gpu_ports_api, gpu_ports_init
db 'KLIB'
dw 2,2
dw 1,0
dd gpu_ports_api-$$
api_name: db 'gpu_ports_api',0
times 24-($-api_name) db 0
dw 2,0
dd gpu_ports_init-$$
init_name: db 'gpu_ports_init',0
times 24-($-init_name) db 0
_start: jmp gpu_ports_api
section .note.GNU-stack noalloc noexec nowrite progbits
