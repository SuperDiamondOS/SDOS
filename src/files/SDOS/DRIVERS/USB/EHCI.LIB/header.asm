[BITS 32]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern usb_host_probe_impl
extern usb_host_init_impl
extern usb_host_read_sector_impl
extern usb_host_write_sector_impl
extern usb_host_get_status_impl
extern usb_host_get_name_impl
extern usb_host_get_error_stage_impl

section .text
global usb_host_probe
global usb_host_init
global usb_host_read_sector
global usb_host_write_sector
global usb_host_get_status
global usb_host_get_name
global usb_host_get_error_stage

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
dw 7

EXPORT 1, "host_probe", usb_host_probe
EXPORT 2, "host_init", usb_host_init
EXPORT 3, "host_read_sector", usb_host_read_sector
EXPORT 4, "host_write_sector", usb_host_write_sector
EXPORT 5, "host_get_status", usb_host_get_status
EXPORT 6, "host_get_name", usb_host_get_name
EXPORT 7, "host_get_error_stage", usb_host_get_error_stage

align 16, db 0

usb_host_probe:
    jmp usb_host_probe_impl

usb_host_init:
    jmp usb_host_init_impl

usb_host_read_sector:
    jmp usb_host_read_sector_impl

usb_host_write_sector:
    jmp usb_host_write_sector_impl

usb_host_get_status:
    jmp usb_host_get_status_impl

usb_host_get_name:
    jmp usb_host_get_name_impl

usb_host_get_error_stage:
    jmp usb_host_get_error_stage_impl

section .note.GNU-stack noalloc noexec nowrite progbits
