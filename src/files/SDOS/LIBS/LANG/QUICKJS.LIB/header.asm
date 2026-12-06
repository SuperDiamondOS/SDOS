%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern sdnode_run
extern sdweb_api
extern sdworker_api
%macro EXPORT 3
dw %1,0
dd %3-$$
%%name:
db %2,0
times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,3
EXPORT 1,"sdnode_run",sdnode_run
EXPORT 2,"sdweb_api",sdweb_api
EXPORT 3,"sdworker_api",sdworker_api
_start: jmp sdnode_run
section .note.GNU-stack noalloc noexec nowrite progbits
