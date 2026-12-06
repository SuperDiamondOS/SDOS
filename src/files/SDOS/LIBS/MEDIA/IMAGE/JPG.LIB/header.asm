%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern jpg_image_api_impl
extern jpg_image_probe_impl
extern jpg_image_decode_impl
extern jpg_image_decode_scaled_impl
extern jpg_image_destroy_impl
extern jpg_image_is_jfif_impl

section .text
global _start
global image_api
global image_probe
global image_decode
global image_decode_scaled
global image_destroy
global image_is_jfif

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
dw 6
EXPORT 1, "image_api", image_api
EXPORT 2, "image_probe", image_probe
EXPORT 3, "image_decode", image_decode
EXPORT 4, "image_destroy", image_destroy
EXPORT 5, "image_decode_scaled", image_decode_scaled
EXPORT 6, "image_is_jfif", image_is_jfif

align 16, db 0

_start:
image_api:
    jmp jpg_image_api_impl
image_probe:
    jmp jpg_image_probe_impl
image_decode:
    jmp jpg_image_decode_impl
image_destroy:
    jmp jpg_image_destroy_impl
image_decode_scaled:
    jmp jpg_image_decode_scaled_impl
image_is_jfif:
    jmp jpg_image_is_jfif_impl

section .note.GNU-stack noalloc noexec nowrite progbits
