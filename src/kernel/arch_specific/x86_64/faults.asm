[BITS 64]
section .text
extern panic64
%assign n 0
%rep 32
global isr64_%+n
isr64_%+n:
%if n != 8 && n != 10 && n != 11 && n != 12 && n != 13 && n != 14 && n != 17 && n != 21 && n != 29 && n != 30
    push qword 0
%endif
    push qword n
    jmp fault_common64
%assign n n+1
%endrep
fault_common64:
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi,rsp
    and rsp,-16
    call panic64
    cli
.halt: hlt
    jmp .halt
section .rodata
global isr64_table
isr64_table:
%assign n 0
%rep 32
    dq isr64_%+n
%assign n n+1
%endrep
section .note.GNU-stack noalloc noexec nowrite progbits
