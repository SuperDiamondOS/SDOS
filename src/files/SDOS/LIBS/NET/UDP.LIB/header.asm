%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern udp_open_impl, udp_send_impl, udp_recv_impl, udp_close_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 4
EXPORT 1, 'udp_open'
EXPORT 2, 'udp_send'
EXPORT 3, 'udp_recv'
EXPORT 4, 'udp_close'
align 16, db 0
_start:
entry_1: jmp udp_open_impl
entry_2: jmp udp_send_impl
entry_3: jmp udp_recv_impl
entry_4: jmp udp_close_impl
section .note.GNU-stack noalloc noexec nowrite progbits
