%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern http_get_impl, http_get_ex_impl, http_request_impl, http_request_alloc_impl
extern http_response_free_impl, http_request_body_alloc_impl, http_request_ex_alloc_impl, http_request_stream_impl
extern http_async_open_impl, http_async_poll_impl, http_async_close_impl
extern http_request_policy_impl
extern http_stream_policy_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 13
EXPORT 1, 'http_get'
EXPORT 2, 'http_get_ex'
EXPORT 3, 'http_request'
EXPORT 4, 'http_request_alloc'
EXPORT 5, 'http_response_free'
EXPORT 6, 'http_request_body_alloc'
EXPORT 7, 'http_request_ex_alloc'
EXPORT 8, 'http_request_stream'
EXPORT 9, 'http_async_open'
EXPORT 10, 'http_async_poll'
EXPORT 11, 'http_async_close'
EXPORT 12, 'http_request_policy'
EXPORT 13, 'http_stream_policy'
align 16, db 0
_start:
entry_1: jmp http_get_impl
entry_2: jmp http_get_ex_impl
entry_3: jmp http_request_impl
entry_4: jmp http_request_alloc_impl
entry_5: jmp http_response_free_impl
entry_6: jmp http_request_body_alloc_impl
entry_7: jmp http_request_ex_alloc_impl
entry_8: jmp http_request_stream_impl
entry_9: jmp http_async_open_impl
entry_10: jmp http_async_poll_impl
entry_11: jmp http_async_close_impl
entry_12: jmp http_request_policy_impl
entry_13: jmp http_stream_policy_impl
section .note.GNU-stack noalloc noexec nowrite progbits
