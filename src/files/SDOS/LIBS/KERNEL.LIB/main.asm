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

; SDOS KERNEL.LIB binary format (v2)
; header:
;   magic[4]    = "KLIB"
;   version u16 = 2
;   count   u16 = number of exports
; entries[count]:
;   id       u16
;   flags    u16 (reserved)
;   code_off u32 (offset inside this file)
;   name[24] zero-terminated ASCII
; code section:
;   x86 stubs (currently return -1 / not linked)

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
dw 6

EXPORT 1, "lib_init", lib_init
EXPORT 2, "lib_get_api", lib_get_api
EXPORT 3, "fs_read_file", stub_fs_read_file
EXPORT 4, "fs_write_file", stub_fs_write_file
EXPORT 5, "run_bin", stub_run_bin
EXPORT 6, "proc_spawn", stub_proc_spawn

align 16, db 0

; Stub code section.
; These are real code bytes so KERNEL.LIB is a true binary library container.
; Future dynamic loader work can patch these to actual syscall trampolines.

lib_init:
    xor eax, eax
    ret

lib_get_api:
    xor eax, eax
    ret

stub_fs_read_file:
    mov eax, -1
    ret

stub_fs_write_file:
    mov eax, -1
    ret

stub_run_bin:
    mov eax, -1
    ret

stub_proc_spawn:
    mov eax, -1
    ret
