%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern battery_api, battery_read, acpi_power_off
db 'KLIB'
dw 2,3
dw 1,0
dd battery_api-$$
db 'battery_api',0
times 24-12 db 0
dw 2,20                     ; 4: the first argument is the KernelApi, 16: the third is written, size in the fourth (ring3.h)
dd battery_read-$$
db 'battery_read',0
times 24-13 db 0
dw 2,8                      ; 8: only for the kernel
dd acpi_power_off-$$
db 'acpi_power_off',0
times 24-15 db 0
_start: jmp battery_api
section .note.GNU-stack noalloc noexec nowrite progbits
