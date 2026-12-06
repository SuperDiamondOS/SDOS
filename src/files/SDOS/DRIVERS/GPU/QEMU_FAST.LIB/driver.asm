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

; QEMU Standard VGA rendering accelerator. The adapter exposes a linear
; framebuffer rather than a 3D engine, so its useful fast path is wide,
; position-independent rectangle transfer and fill code.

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
dw 4

EXPORT 1, "gpu_driver_api", gpu_driver_api
EXPORT 2, "gpu_probe", gpu_probe
EXPORT 3, "gpu_blit_rect", gpu_blit_rect
EXPORT 4, "gpu_fill_rect", gpu_fill_rect

align 16, db 0

gpu_driver_api:
    mov eax, 1
    ret

gpu_probe:
    ; The callbacks receive the selected display adapter's framebuffer and
    ; stride, so the wide-copy engine is safe for both BGA LFB and VGA memory.
    mov eax, 1
    ret

; void gpu_blit_rect(dst, dst_stride, src, src_stride, x, y, w, h)
gpu_blit_rect:
%if SDOS_BITS = 64
    ; System V AMD64: width/height follow the six register arguments.
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    mov r10d, esi
    mov r11d, ecx
    movsxd rax, r9d
    imul rax, r10
    add rax, r8
    add rdi, rax
    mov rsi, rdx
    movsxd rax, r9d
    imul rax, r11
    add rax, r8
    add rsi, rax
    mov ebx, [rbp + 16]
    mov r12d, [rbp + 24]
    cld
.row:
    test r12d, r12d
    jle .done
    mov ecx, ebx
    shr ecx, 3
    rep movsq
    mov ecx, ebx
    and ecx, 7
    rep movsb
    sub rdi, rbx
    add rdi, r10
    sub rsi, rbx
    add rsi, r11
    dec r12d
    jmp .row
.done:
    pop r12
    pop rbx
    pop rbp
    ret
%else
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    cld
    mov eax, [ebp + 28]
    imul eax, [ebp + 12]
    add eax, [ebp + 24]
    mov edi, [ebp + 8]
    add edi, eax
    mov eax, [ebp + 28]
    imul eax, [ebp + 20]
    add eax, [ebp + 24]
    mov esi, [ebp + 16]
    add esi, eax
    mov edx, [ebp + 36]
.blit_row:
    test edx, edx
    jz .blit_done
    mov ebx, [ebp + 32]
    mov ecx, ebx
    shr ecx, 2
    rep movsd
    mov ecx, ebx
    and ecx, 3
    rep movsb
    sub edi, ebx
    add edi, [ebp + 12]
    sub esi, ebx
    add esi, [ebp + 20]
    dec edx
    jmp .blit_row
.blit_done:
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

; void gpu_fill_rect(dst, dst_stride, x, y, w, h, color)
%endif
gpu_fill_rect:
%if SDOS_BITS = 64
    mov r10d, esi
    movsxd rax, ecx
    imul rax, r10
    add rax, rdx
    add rdi, rax
    movzx eax, byte [rsp + 8]
    imul eax, eax, 0x01010101
    mov edx, eax
    shl rdx, 32
    or rax, rdx
    cld
.row:
    test r9d, r9d
    jle .done
    mov ecx, r8d
    shr ecx, 3
    rep stosq
    mov ecx, r8d
    and ecx, 7
    rep stosb
    sub rdi, r8
    add rdi, r10
    dec r9d
    jmp .row
.done:
    ret
%else
    push ebp
    mov ebp, esp
    push ebx
    push edi
    cld
    mov eax, [ebp + 20]
    imul eax, [ebp + 12]
    add eax, [ebp + 16]
    mov edi, [ebp + 8]
    add edi, eax
    movzx eax, byte [ebp + 32]
    imul eax, eax, 0x01010101
    mov edx, [ebp + 28]
.fill_row:
    test edx, edx
    jz .fill_done
    mov ebx, [ebp + 24]
    mov ecx, ebx
    shr ecx, 2
    rep stosd
    mov ecx, ebx
    and ecx, 3
    rep stosb
    sub edi, ebx
    add edi, [ebp + 12]
    dec edx
    jmp .fill_row
.fill_done:
    pop edi
    pop ebx
    pop ebp
    ret
%endif
