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
db 'KLIB'
dw 2, 1
dw 1, 1    ; export 1, flags KLIB_RING3: runs in the importer's ring (PYTHON.BIN is ring 3)
dd module_entry-$$
db 'sdpython_module', 0
times 24-16 db 0
align 16, db 0

; Position-independent ABI descriptor for import native.
module_entry:
%if SDOS_BITS = 64
    lea rax, [rel descriptor]
    ret
double_value:
    cmp edi, 1
    jne .error
    cmp dword [rsi], 1
    jne .error
    mov eax, [rsi + 4]
    add eax, eax
    jo .error
    mov dword [rdx], 1
    mov [rdx + 4], eax
    xor eax, eax
    ret
.error:
    mov eax, 1
    ret
align 8, db 0
descriptor: dd 0x59504453, 1, 24, 1
    dq exports
exports: dq export_name, double_value
export_name: db 'double_value', 0
%else
    call .base
.base:
    pop eax
    sub eax, .base
    lea edx, [eax + exports]
    mov [eax + descriptor + 16], edx
    lea edx, [eax + export_name]
    mov [eax + exports], edx
    lea edx, [eax + double_value]
    mov [eax + exports + 4], edx
    add eax, descriptor
    ret

double_value:
    cmp dword [esp + 4], 1
    jne .error
    mov edx, [esp + 8]
    cmp dword [edx], 1
    jne .error
    mov eax, [edx + 4]
    add eax, eax
    jo .error
    mov edx, [esp + 12]
    mov dword [edx], 1
    mov [edx + 4], eax
    xor eax, eax
    ret
.error:
    mov eax, 1
    ret
align 4, db 0
descriptor: dd 0x59504453, 1, 20, 1, 0
exports: dd 0, 0
export_name: db 'double_value', 0
%endif
