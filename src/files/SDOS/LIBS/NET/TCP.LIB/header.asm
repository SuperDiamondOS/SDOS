%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern tcp_connect_impl, tcp_send_impl, tcp_recv_impl, tcp_close_impl, tcp_facade_impl, tcp_release_impl
extern tcp_start_impl, tcp_poll_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 8
EXPORT 1, 'tcp_connect'
EXPORT 2, 'tcp_send'
EXPORT 3, 'tcp_recv'
EXPORT 4, 'tcp_close'
EXPORT 5, 'tcp_facade'
EXPORT 6, 'tcp_release'
EXPORT 7, 'tcp_start'
EXPORT 8, 'tcp_poll'
align 16, db 0
_start:
entry_1: jmp tcp_connect_impl
entry_2: jmp tcp_send_impl
entry_3: jmp tcp_recv_impl
entry_4: jmp tcp_close_impl
entry_5: jmp tcp_facade_impl
entry_6: jmp tcp_release_impl
entry_7: jmp tcp_start_impl
entry_8: jmp tcp_poll_impl
section .note.GNU-stack noalloc noexec nowrite progbits
