[BITS 64]
section .text.entry
global _start
extern app_main
_start:
    sub rsp,8
    call app_main
    add rsp,8
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
