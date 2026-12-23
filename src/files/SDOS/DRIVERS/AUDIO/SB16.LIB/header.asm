%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern sb16_driver_api_impl
extern sb16_probe_impl
extern sb16_open_impl
extern sb16_write_impl
extern sb16_stop_impl
extern sb16_poll_impl
extern sb16_buffered_frames_impl
extern sb16_drain_impl
extern sb16_bind_dma_impl
extern sb16_writable_frames_impl
extern sb16_shutdown_impl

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
dw 11
EXPORT 1, "audio_driver_api", sb16_driver_api_impl
EXPORT 2, "audio_probe", sb16_probe_impl
EXPORT 3, "audio_open", sb16_open_impl
EXPORT 4, "audio_write", sb16_write_impl
EXPORT 5, "audio_stop", sb16_stop_impl
EXPORT 6, "audio_poll", sb16_poll_impl
EXPORT 7, "audio_buffered_frames", sb16_buffered_frames_impl
EXPORT 8, "audio_drain", sb16_drain_impl
EXPORT 9, "audio_bind_dma", sb16_bind_dma_impl
EXPORT 10, "audio_writable_frames", sb16_writable_frames_impl
EXPORT 11, "driver_shutdown", sb16_shutdown_impl

align 16, db 0
_start:
    jmp sb16_driver_api_impl

section .note.GNU-stack noalloc noexec nowrite progbits
