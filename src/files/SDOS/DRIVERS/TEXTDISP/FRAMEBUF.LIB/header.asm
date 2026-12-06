%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern textdisp_api, textdisp_probe, textdisp_present
%macro EXPORT 3
 dw %1,0
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,3
EXPORT 1,'textdisp_api',textdisp_api
EXPORT 2,'textdisp_probe',textdisp_probe
EXPORT 3,'textdisp_present',textdisp_present
_start: jmp textdisp_api
section .note.GNU-stack noalloc noexec nowrite progbits
