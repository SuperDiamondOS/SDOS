%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
%if SDOS_BITS = 32
[ORG 0]
%else
section .text
global _start
_start:
%endif

; SDOS display-adapter KLIB. These drivers select scan-out hardware and mode
; programming only. Rendering acceleration lives under DRIVERS/GPU.

%define LIB_VERSION 2
%define NAME_SIZE 24
%define VIDEO_BACKEND_VGA 0
%define VIDEO_BACKEND_BGA 1

%macro EXPORT 3
    dw %1
    dw 0
    dd %3-$$
%%name_start:
    db %2, 0
    times NAME_SIZE - ($ - %%name_start) db 0
%endmacro

db 'K','L','I','B'
dw LIB_VERSION
dw 3

EXPORT 1, "display_driver_api", display_driver_api
EXPORT 2, "display_probe", display_probe
EXPORT 3, "display_backend", display_backend

align 16, db 0

display_driver_api:
    mov eax, 1
    ret

display_backend:
%ifdef DISPLAY_DRIVER_VGA
    xor eax, eax
%else
    mov eax, VIDEO_BACKEND_BGA
%endif
    ret

display_probe:
%ifdef DISPLAY_DRIVER_VGA
    mov eax, 1
    ret
%elifdef DISPLAY_DRIVER_QEMU_STD
    xor ax, ax
    mov dx, 0x01CE
    out dx, ax
    mov dx, 0x01CF
    in ax, dx
    call is_bga_id
    test eax, eax
    jnz .done
    xor ax, ax
    mov dx, 0x01CE
    out dx, ax
    mov dx, 0x01D0
    in ax, dx
    call is_bga_id
.done:
    ret
%else
    ; A protected-mode VBE mode setter is not implemented yet.
    xor eax, eax
    ret
%endif

is_bga_id:
    cmp ax, 0xB0C0
    jb .no
    cmp ax, 0xB0CF
    ja .no
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret
