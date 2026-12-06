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

; SDOS USER.LIB binary format (KLIB v2)
; Same format as KERNEL.LIB for importable user libraries.

%define LIB_VERSION 2
%define NAME_SIZE 24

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
dw 2

EXPORT 1, "user_magic", user_magic
EXPORT 2, "user_add2", user_add2

align 16, db 0

user_magic:
    mov eax, 1337
    ret

; int user_add2(int a, int b)
user_add2:
%if SDOS_BITS = 64
    lea eax, [edi + esi]
%else
    mov eax, [esp + 4]
    add eax, [esp + 8]
%endif
    ret
