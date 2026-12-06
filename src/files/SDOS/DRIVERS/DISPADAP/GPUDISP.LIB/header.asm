%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern gpudisp_api, gpudisp_init
db 'KLIB'
dw 2,2
dw 1,0
dd gpudisp_api-$$
api_name: db 'gpudisp_api',0
times 24-($-api_name) db 0
dw 2,0
dd gpudisp_init-$$
init_name: db 'gpudisp_init',0
times 24-($-init_name) db 0
_start: jmp gpudisp_api
section .note.GNU-stack noalloc noexec nowrite progbits
