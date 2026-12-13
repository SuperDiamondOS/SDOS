%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern browsvc_open_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 1
EXPORT 1, 'browsvc_open'
align 16, db 0
_start:
entry_1: jmp browsvc_open_impl
section .note.GNU-stack noalloc noexec nowrite progbits
