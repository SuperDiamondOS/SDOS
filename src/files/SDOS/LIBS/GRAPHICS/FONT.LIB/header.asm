%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern sdos_font_api
db 'KLIB'
dw 2,1
dw 1,0
dd sdos_font_api-$$
export_name: db 'sdos_font_api',0
times 24-($-export_name) db 0
_start: jmp sdos_font_api
section .note.GNU-stack noalloc noexec nowrite progbits
