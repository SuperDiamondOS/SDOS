%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern fb_api, fb_probe, fb_backend, fb_mode, fb_present, fb_palette, fb_present32
extern fb_init, fb_check_mode, fb_panel_info
%macro EXPORT 3
 dw %1,0
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,10
EXPORT 1,'display_driver_api',fb_api
EXPORT 2,'display_probe',fb_probe
EXPORT 3,'display_backend',fb_backend
EXPORT 4,'display_set_mode',fb_mode
EXPORT 5,'display_present',fb_present
EXPORT 6,'display_palette',fb_palette
EXPORT 7,'display_init',fb_init
EXPORT 8,'display_check_mode',fb_check_mode
EXPORT 9,'display_panel_info',fb_panel_info
EXPORT 10,'display_present32',fb_present32
_start: jmp fb_api
section .note.GNU-stack noalloc noexec nowrite progbits
