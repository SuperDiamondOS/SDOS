%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
extern webp_image_api_impl
extern webp_image_probe_impl
extern webp_image_decode_impl
extern webp_image_decode_scaled_impl
extern webp_image_destroy_impl
section .text
global _start, image_api, image_probe, image_decode, image_destroy, image_decode_scaled
%macro EXPORT 3
    dw %1, 0
    dd (%3 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'K','L','I','B'
dw 2, 5
EXPORT 1, "image_api", image_api
EXPORT 2, "image_probe", image_probe
EXPORT 3, "image_decode", image_decode
EXPORT 4, "image_destroy", image_destroy
EXPORT 5, "image_decode_scaled", image_decode_scaled
align 16, db 0
_start:
image_api:
    jmp webp_image_api_impl
image_probe:
    jmp webp_image_probe_impl
image_decode:
    jmp webp_image_decode_impl
image_destroy:
    jmp webp_image_destroy_impl
image_decode_scaled:
    jmp webp_image_decode_scaled_impl
section .note.GNU-stack noalloc noexec nowrite progbits
