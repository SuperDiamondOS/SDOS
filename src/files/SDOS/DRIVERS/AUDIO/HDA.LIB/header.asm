%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern hda_api, hda_probe, hda_open, hda_write, hda_stop
extern hda_poll, hda_buffered, hda_drain, hda_debug
extern hda_writable, hda_shutdown
%macro EXPORT 3
    dw %1, 0
    dd %3 - $$
%%name: db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 11
EXPORT 1, 'audio_driver_api', hda_api
EXPORT 2, 'audio_probe', hda_probe
EXPORT 3, 'audio_open', hda_open
EXPORT 4, 'audio_write', hda_write
EXPORT 5, 'audio_stop', hda_stop
EXPORT 6, 'audio_poll', hda_poll
EXPORT 7, 'audio_buffered_frames', hda_buffered
EXPORT 8, 'audio_drain', hda_drain
EXPORT 9, 'audio_debug', hda_debug
EXPORT 10, 'audio_writable_frames', hda_writable
EXPORT 11, 'driver_shutdown', hda_shutdown
_start: jmp hda_api
section .note.GNU-stack noalloc noexec nowrite progbits
