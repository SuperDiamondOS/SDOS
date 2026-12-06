%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern h264_media_api_impl
extern h264_probe_impl
extern h264_read_sps_impl
extern h264_decoder_create_impl
extern h264_decoder_decode_impl
extern h264_decoder_destroy_impl
extern h264_last_error_impl

section .text
global _start
global media_api
global h264_probe
global h264_read_sps
global h264_decoder_create
global h264_decoder_decode
global h264_decoder_destroy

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
dw 7
EXPORT 1, "media_api", media_api
EXPORT 2, "h264_probe", h264_probe
EXPORT 3, "h264_read_sps", h264_read_sps
EXPORT 4, "h264_decoder_create", h264_decoder_create
EXPORT 5, "h264_decoder_decode", h264_decoder_decode
EXPORT 6, "h264_decoder_destroy", h264_decoder_destroy
EXPORT 7, "h264_last_error", h264_last_error

align 16, db 0

_start:
media_api:
    jmp h264_media_api_impl
h264_probe:
    jmp h264_probe_impl
h264_read_sps:
    jmp h264_read_sps_impl
h264_decoder_create:
    jmp h264_decoder_create_impl
h264_decoder_decode:
    jmp h264_decoder_decode_impl
h264_decoder_destroy:
    jmp h264_decoder_destroy_impl
h264_last_error:
    jmp h264_last_error_impl

section .note.GNU-stack noalloc noexec nowrite progbits
