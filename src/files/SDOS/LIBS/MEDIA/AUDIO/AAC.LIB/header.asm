%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern aac_media_api_impl
extern aac_probe_impl
extern aac_file_probe_impl
extern aac_decoder_create_impl
extern aac_file_decoder_create_impl
extern aac_decoder_create_raw_impl
extern aac_decoder_decode_impl
extern aac_decoder_destroy_impl

section .text
global _start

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
EXPORT 1, "media_api", aac_media_api_impl
EXPORT 2, "aac_probe", aac_probe_impl
EXPORT 3, "aac_file_probe", aac_file_probe_impl
EXPORT 4, "aac_decoder_create", aac_decoder_create_impl
EXPORT 5, "aac_file_decoder_create", aac_file_decoder_create_impl
EXPORT 6, "aac_decoder_create_raw", aac_decoder_create_raw_impl
EXPORT 7, "aac_decoder_decode", aac_decoder_decode_impl
EXPORT 8, "aac_decoder_destroy", aac_decoder_destroy_impl

align 16, db 0
_start:
    jmp aac_media_api_impl

section .note.GNU-stack noalloc noexec nowrite progbits
