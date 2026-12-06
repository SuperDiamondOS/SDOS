%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

; SDOS HTTP.LIB binary format (KLIB v2)
; Exported:
;   int http_get(const struct KernelApi* api,
;                const char* url,
;                char* out_data,
;                unsigned int out_size,
;                unsigned int* out_len);
;
;   int http_get_ex(const struct KernelApi* api, const char* url,
;                   char* out_data, unsigned int out_size,
;                   unsigned int* out_len, int follow_redirects,
;                   int* out_status, char* out_location,
;                   unsigned int location_cap);
;
;   int http_request(const struct KernelApi* api, const char* url,
;                    char* out_data, unsigned int out_size,
;                    int follow_redirects, struct HttpResponse* response);
;   int http_request_alloc(const struct KernelApi* api, const char* url,
;                          int follow_redirects, struct HttpResponse* response);
;   void http_response_free(const struct KernelApi* api,
;                           struct HttpResponse* response);
;
; Real implementations are in C symbols: http_get_impl/http_get_ex_impl/http_request_impl

%define LIB_VERSION 2
%define NAME_SIZE 24

extern http_get_impl
extern http_get_ex_impl
extern http_request_impl
extern http_request_alloc_impl
extern http_request_body_alloc_impl
extern http_request_ex_alloc_impl
extern http_response_free_impl
extern http_request_stream_impl
extern http_async_open_impl, http_async_poll_impl, http_async_close_impl

section .text
global _start
global http_get
global http_get_ex
global http_request
global http_request_alloc
global http_request_body_alloc
global http_request_ex_alloc
global http_response_free
global http_request_stream, http_async_open, http_async_poll, http_async_close

%macro EXPORT 3
    dw %1
    dw 0
    ; KLIB table expects code_off as offset within the file image.
    ; Store offsets within the loaded image; the kernel chooses its base.
    dd (%3 - $$)
%%name_start:
    db %2, 0
    times NAME_SIZE - ($ - %%name_start) db 0
%endmacro

db 'K','L','I','B'
dw LIB_VERSION
dw 11
EXPORT 1, "http_get", http_get
EXPORT 2, "http_get_ex", http_get_ex
EXPORT 3, "http_request", http_request
EXPORT 4, "http_request_alloc", http_request_alloc
EXPORT 5, "http_response_free", http_response_free
EXPORT 6, "http_request_body_alloc", http_request_body_alloc
EXPORT 7, "http_request_ex_alloc", http_request_ex_alloc
EXPORT 8, "http_request_stream", http_request_stream
EXPORT 9, "http_async_open", http_async_open
EXPORT 10, "http_async_poll", http_async_poll
EXPORT 11, "http_async_close", http_async_close

align 16, db 0

_start:
http_get:
    jmp http_get_impl

http_get_ex:
    jmp http_get_ex_impl

http_request:
    jmp http_request_impl

http_request_alloc:
    jmp http_request_alloc_impl

http_response_free:
    jmp http_response_free_impl

http_request_body_alloc:
    jmp http_request_body_alloc_impl

http_request_ex_alloc:
    jmp http_request_ex_alloc_impl
http_request_stream:
    jmp http_request_stream_impl
http_async_open:
    jmp http_async_open_impl
http_async_poll:
    jmp http_async_poll_impl
http_async_close:
    jmp http_async_close_impl

section .note.GNU-stack noalloc noexec nowrite progbits
