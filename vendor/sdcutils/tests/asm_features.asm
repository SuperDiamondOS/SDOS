; SDC_ASM_COMPILER test: sdcutils_build.sh test runs it with sdcrun and
; compares the output with asm_features.expected.
%include "SDOSAPI.INC"
%define NEWLINE 10
bits 64
default rel

COUNT equ 5

section .text
global _start
_start:
    push rbx
    push r12
    push r13
    mov rbx, rdi                    ; KernelApi*
    lea rdi, [title]
    call [rbx + API_print]

    ; sum 1..COUNT with loop, print as a digit
    xor eax, eax
    mov ecx, COUNT
.sum:
    add eax, ecx
    loop .sum
    call print_number               ; 15

    ; table lookup with scaled index
    lea rsi, [table]
    mov ecx, 3
    mov eax, [rsi + rcx*4]
    call print_number               ; 40

    ; 64-bit immediates, shifts, imul, div
    mov rax, 0x123456789
    shr rax, 20
    call print_number               ; 4660
    mov eax, 7
    imul eax, eax, 6
    call print_number               ; 42
    mov eax, 1000
    xor edx, edx
    mov ecx, 7
    div ecx
    mov eax, edx
    call print_number               ; 6

    ; conditional jumps, setcc, cmov
    mov eax, 5
    cmp eax, 3
    setg al
    movzx eax, al
    call print_number               ; 1
    mov eax, 10
    mov ecx, 99
    cmp eax, ecx
    cmovl eax, ecx
    call print_number               ; 99

    ; bytes, words, movsx
    mov byte [scratch], -2
    movsx eax, byte [scratch]
    neg eax
    call print_number               ; 2
    mov word [scratch], 0x1234
    movzx eax, word [scratch]
    call print_number               ; 4660

    ; absolute pointer in data (relocation) and a string loop
    mov rdi, [message_pointer]
    call [rbx + API_print]
    mov r12, message
    xor r13d, r13d
.count:
    cmp byte [r12 + r13], 0
    je .counted
    inc r13
    jmp .count
.counted:
    mov rax, r13
    call print_number               ; 6

    ; rep stosb into .bss, then check
    lea rdi, [buffer]
    mov al, 'z'
    mov ecx, 3
    rep stosb
    mov byte [buffer + 3], NEWLINE
    lea rdi, [buffer]
    call [rbx + API_print]

    ; times-filled data
    mov eax, [filled + 8]
    call print_number               ; 7

    pop r13
    pop r12
    pop rbx
    ret

; rax -> decimal on the console (uses rbx = KernelApi*)
print_number:
    push rbp
    mov rbp, rsp
    sub rsp, 32
    lea rdi, [rbp - 1]
    mov byte [rdi], 0
    mov byte [rdi - 1], NEWLINE
    dec rdi
    mov ecx, 10
.digit:
    xor edx, edx
    div rcx
    add dl, '0'
    dec rdi
    mov [rdi], dl
    test rax, rax
    jnz .digit
    call [rbx + API_print]
    leave
    ret

section .rodata
title:          db "asm features", NEWLINE, 0
message:        db `hello\n`, 0
table:          dd 10, 20, 30, 40, 50
message_pointer: dq message
filled:         times 4 dd 7

section .bss
scratch:        resq 1
buffer:         resb 16
