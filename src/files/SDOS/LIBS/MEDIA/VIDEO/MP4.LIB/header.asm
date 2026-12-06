%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern mp4_media_api_impl
extern mp4_probe_impl
extern mp4_get_video_info_impl
extern mp4_get_avc_config_impl
extern mp4_get_video_sample_impl
extern mp4_sample_to_annexb_impl
extern mp4_get_audio_info_impl
extern mp4_get_audio_config_impl
extern mp4_get_audio_sample_impl
extern mp4_stream_api_impl

section .text
global _start
global media_api
global mp4_probe
global mp4_get_video_info
global mp4_get_avc_config
global mp4_get_video_sample
global mp4_sample_to_annexb
global mp4_get_audio_info
global mp4_get_audio_config
global mp4_get_audio_sample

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
dw 10
EXPORT 1, "media_api", media_api
EXPORT 2, "mp4_probe", mp4_probe
EXPORT 3, "mp4_get_video_info", mp4_get_video_info
EXPORT 4, "mp4_get_avc_config", mp4_get_avc_config
EXPORT 5, "mp4_get_video_sample", mp4_get_video_sample
EXPORT 6, "mp4_sample_to_annexb", mp4_sample_to_annexb
EXPORT 7, "mp4_get_audio_info", mp4_get_audio_info
EXPORT 8, "mp4_get_audio_config", mp4_get_audio_config
EXPORT 9, "mp4_get_audio_sample", mp4_get_audio_sample
EXPORT 10, "mp4_stream_api", mp4_stream_api

align 16, db 0

_start:
media_api:
    jmp mp4_media_api_impl
mp4_probe:
    jmp mp4_probe_impl
mp4_get_video_info:
    jmp mp4_get_video_info_impl
mp4_get_avc_config:
    jmp mp4_get_avc_config_impl
mp4_get_video_sample:
    jmp mp4_get_video_sample_impl
mp4_sample_to_annexb:
    jmp mp4_sample_to_annexb_impl
mp4_get_audio_info:
    jmp mp4_get_audio_info_impl
mp4_get_audio_config:
    jmp mp4_get_audio_config_impl
mp4_get_audio_sample:
    jmp mp4_get_audio_sample_impl
mp4_stream_api:
    jmp mp4_stream_api_impl

section .note.GNU-stack noalloc noexec nowrite progbits
