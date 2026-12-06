%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern mp3_media_api_impl
extern mp3_probe_impl
extern mp3_file_probe_impl
extern mp3_decoder_create_impl
extern mp3_file_decoder_create_impl
extern mp3_decoder_decode_impl
extern mp3_decoder_seek_impl
extern mp3_decoder_destroy_impl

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
EXPORT 1, "media_api", mp3_media_api_impl
EXPORT 2, "mp3_probe", mp3_probe_impl
EXPORT 3, "mp3_decoder_create", mp3_decoder_create_impl
EXPORT 4, "mp3_decoder_decode", mp3_decoder_decode_impl
EXPORT 5, "mp3_decoder_seek", mp3_decoder_seek_impl
EXPORT 6, "mp3_decoder_destroy", mp3_decoder_destroy_impl
EXPORT 7, "mp3_file_probe", mp3_file_probe_impl
EXPORT 8, "mp3_file_decoder_create", mp3_file_decoder_create_impl

align 16, db 0
_start:
    jmp mp3_media_api_impl

section .note.GNU-stack noalloc noexec nowrite progbits
