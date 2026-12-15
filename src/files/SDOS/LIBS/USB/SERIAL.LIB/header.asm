%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
; Export table for SERIAL.LIB (KLIB v2). Flags words are stamped by
; src/build/build.py from SDOS_RING / SDOS_CAN_RING_3_IMPORT.
section .text
global _start
extern serial_abi
extern serial_init
extern serial_list
extern serial_open
extern serial_set_baud
extern serial_write
extern serial_read
extern serial_close
extern serial_error_text
%macro EXPORT 3
dw %1,0
dd %3-$$
%%name:
db %2,0
times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2,9
EXPORT 1,"serial_abi",serial_abi
EXPORT 2,"serial_init",serial_init
EXPORT 3,"serial_list",serial_list
EXPORT 4,"serial_open",serial_open
EXPORT 5,"serial_set_baud",serial_set_baud
EXPORT 6,"serial_write",serial_write
EXPORT 7,"serial_read",serial_read
EXPORT 8,"serial_close",serial_close
EXPORT 9,"serial_error_text",serial_error_text
_start: jmp serial_abi
section .note.GNU-stack noalloc noexec nowrite progbits
