%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern vga640_api, vga640_probe, vga640_backend, vga640_mode
extern vga640_present, vga640_palette
%macro EXPORT 3
 dw %1,0
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,6
EXPORT 1,'display_driver_api',vga640_api
EXPORT 2,'display_probe',vga640_probe
EXPORT 3,'display_backend',vga640_backend
EXPORT 4,'display_set_mode',vga640_mode
EXPORT 5,'display_present',vga640_present
EXPORT 6,'display_palette',vga640_palette
_start: jmp vga640_api
section .note.GNU-stack noalloc noexec nowrite progbits
