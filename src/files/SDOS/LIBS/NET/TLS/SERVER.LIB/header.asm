%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
extern tls_server_api
section .text
global _start
db 'K','L','I','B'
dw 2,1
dw 1,0
dd (_start-$$)
db 'tls_server_api',0
times 24-15 db 0
align 16,db 0
_start:
    jmp tls_server_api
section .note.GNU-stack noalloc noexec nowrite progbits
