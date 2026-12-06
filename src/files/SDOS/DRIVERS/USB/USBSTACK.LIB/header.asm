[BITS 32]

%define LIB_VERSION 2
%define NAME_SIZE 24

extern usbstack_init_impl
extern usbstack_read_sector_impl
extern usbstack_write_sector_impl
extern usbstack_get_status_impl
extern usbstack_get_controller_impl
extern usbstack_get_last_error_impl
extern usbstack_get_error_stage_impl
extern usbstack_get_attempt_result_impl
extern usbstack_get_attempt_stage_impl

section .text
global usbstack_init
global usbstack_read_sector
global usbstack_write_sector
global usbstack_get_status
global usbstack_get_controller
global usbstack_get_last_error
global usbstack_get_error_stage
global usbstack_get_attempt_result
global usbstack_get_attempt_stage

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
dw 9

EXPORT 1, "usb_init", usbstack_init
EXPORT 2, "usb_read_sector", usbstack_read_sector
EXPORT 3, "usb_write_sector", usbstack_write_sector
EXPORT 4, "usb_get_status", usbstack_get_status
EXPORT 5, "usb_get_controller", usbstack_get_controller
EXPORT 6, "usb_get_last_error", usbstack_get_last_error
EXPORT 7, "usb_get_error_stage", usbstack_get_error_stage
EXPORT 8, "usb_get_attempt_result", usbstack_get_attempt_result
EXPORT 9, "usb_get_attempt_stage", usbstack_get_attempt_stage

align 16, db 0

usbstack_init:
    jmp usbstack_init_impl

usbstack_read_sector:
    jmp usbstack_read_sector_impl

usbstack_write_sector:
    jmp usbstack_write_sector_impl

usbstack_get_status:
    jmp usbstack_get_status_impl

usbstack_get_controller:
    jmp usbstack_get_controller_impl

usbstack_get_last_error:
    jmp usbstack_get_last_error_impl

usbstack_get_error_stage:
    jmp usbstack_get_error_stage_impl

usbstack_get_attempt_result:
    jmp usbstack_get_attempt_result_impl

usbstack_get_attempt_stage:
    jmp usbstack_get_attempt_stage_impl

section .note.GNU-stack noalloc noexec nowrite progbits
