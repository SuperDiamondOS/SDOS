%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern radeon_api, radeon_probe, radeon_query
extern radeon_hw_query, radeon_hw_test, radeon_hw_open, radeon_hw_status
extern radeon_shader_open, radeon_shader_test
extern radeon_gl_open, radeon_gl_raster, radeon_gl_copy, radeon_gl_close, driver_shutdown, radeon_clock
extern radeon_gl_begin, radeon_gl_done, radeon_gl_map, radeon_gl_send
; EXPORT number, name, function, 4 if its first argument is the KernelApi (ring3.h)
%macro EXPORT 3-4 0
 dw %1,%4
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,19
EXPORT 1,'gpu_driver_api',radeon_api
EXPORT 2,'gpu_probe',radeon_probe
EXPORT 3,'gpu_query',radeon_query
EXPORT 4,'radeon_hw_query',radeon_hw_query
EXPORT 5,'radeon_hw_test',radeon_hw_test,4
EXPORT 6,'radeon_hw_open',radeon_hw_open,4
EXPORT 7,'radeon_hw_status',radeon_hw_status
EXPORT 8,'radeon_shader_open',radeon_shader_open,4
EXPORT 9,'radeon_shader_test',radeon_shader_test,4
EXPORT 10,'radeon_gl_open',radeon_gl_open,4
EXPORT 11,'radeon_gl_raster',radeon_gl_raster
EXPORT 12,'radeon_gl_copy',radeon_gl_copy
EXPORT 13,'radeon_gl_close',radeon_gl_close
EXPORT 14,'driver_shutdown',driver_shutdown
EXPORT 15,'radeon_clock',radeon_clock,4
EXPORT 16,'radeon_gl_begin',radeon_gl_begin
EXPORT 17,'radeon_gl_done',radeon_gl_done
EXPORT 18,'radeon_gl_map',radeon_gl_map
EXPORT 19,'radeon_gl_send',radeon_gl_send
_start: jmp radeon_api
section .rodata
align 4
global radeon_pfp_firmware, radeon_me_firmware, radeon_ce_firmware
radeon_pfp_firmware: incbin 'vendor/radeon-firmware/HAINAN_pfp.bin'
radeon_me_firmware: incbin 'vendor/radeon-firmware/HAINAN_me.bin'
radeon_ce_firmware: incbin 'vendor/radeon-firmware/HAINAN_ce.bin'
section .note.GNU-stack noalloc noexec nowrite progbits
