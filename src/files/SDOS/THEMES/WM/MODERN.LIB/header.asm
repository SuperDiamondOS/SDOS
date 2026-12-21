%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern theme_info, theme_panel
db 'KLIB'
dw 2,2
%assign ordinal 1
%macro export 1
 dw ordinal,0
 %assign ordinal ordinal+1
 dd %1-$$
 %%name: db %str(%1),0
 times 24-($-%%name) db 0
%endmacro
export theme_info
export theme_panel
_start: jmp theme_info
section .note.GNU-stack noalloc noexec nowrite progbits
