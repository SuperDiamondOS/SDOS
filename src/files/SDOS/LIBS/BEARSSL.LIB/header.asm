%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

; SDOS BEARSSL.LIB binary format (KLIB v2).
; The implementation is relocatable and can be imported by more than one
; client library during the same kernel session.

%define LIB_VERSION 2
%define NAME_SIZE 24

extern bearssl_https_get_impl
extern bearssl_https_get_alloc_impl
extern bearssl_https_request_impl
extern bearssl_https_request_ex_impl
extern bearssl_https_stream_impl
extern bearssl_https_policy_impl
extern bearssl_stream_policy_impl

section .text
global _start
global bearssl_api
global bearssl_https_get
global bearssl_https_get_alloc
global bearssl_https_request
global bearssl_https_ex

%macro EXPORT 3
    dw %1
    dw 0
    dd (%3 - $$)
%%name_start:
    db %2, 0
    times NAME_SIZE - ($ - %%name_start) db 0
%endmacro

db 'K','L','I','B'
dw LIB_VERSION
dw 8

EXPORT 1, "bearssl_api", bearssl_api
EXPORT 2, "bearssl_https_get", bearssl_https_get
EXPORT 3, "bearssl_https_get_alloc", bearssl_https_get_alloc
EXPORT 4, "bearssl_https_request", bearssl_https_request
EXPORT 5, "bearssl_https_ex", bearssl_https_ex
EXPORT 6, "bearssl_https_stream", bearssl_https_stream
EXPORT 7, "bearssl_https_policy", bearssl_https_policy
EXPORT 8, "bearssl_stream_policy", bearssl_stream_policy

align 16, db 0

_start:
    jmp bearssl_api

; int bearssl_api(void)
bearssl_api:
    mov eax, 1
    ret

; int bearssl_https_get(const struct KernelApi* api,
;                       const char* host, unsigned short port,
;                       const char* path, char* out_data,
;                       unsigned int out_size, unsigned int* out_len)
bearssl_https_get:
    jmp bearssl_https_get_impl

; Dynamically grows an allocator-owned response buffer.
bearssl_https_get_alloc:
    jmp bearssl_https_get_alloc_impl

bearssl_https_request:
    jmp bearssl_https_request_impl

bearssl_https_ex:
    jmp bearssl_https_request_ex_impl
bearssl_https_stream:
    jmp bearssl_https_stream_impl
bearssl_https_policy:
    jmp bearssl_https_policy_impl
bearssl_stream_policy:
    jmp bearssl_stream_policy_impl

section .note.GNU-stack noalloc noexec nowrite progbits
