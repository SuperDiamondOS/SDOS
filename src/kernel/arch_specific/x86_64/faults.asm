[BITS 64]
section .text
extern panic64
global isr64_no_error_rsp
%assign n 0
%rep 32
global isr64_%+n
isr64_%+n:
%if n != 8 && n != 10 && n != 11 && n != 12 && n != 13 && n != 14 && n != 17 && n != 21 && n != 29 && n != 30
    push qword 0
%else
    ; Every vector uses IST 1, so the frame starts at the same address: when
    ; rsp is 5 words below the top, "int n" (software) pushed no error code.
    cmp rsp,[rel isr64_no_error_rsp]
    jne isr64_e%+n
    push qword 0
isr64_e%+n:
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
    mov rbx,rsp
    and rsp,-16
    call panic64        ; returns only if the program handles its fault itself
    mov rsp,rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp,16          ; vector, error code
    iretq
section .data
align 8
isr64_no_error_rsp: dq 0
section .rodata
global isr64_table
isr64_table:
%assign n 0
%rep 32
    dq isr64_%+n
%assign n n+1
%endrep
section .note.GNU-stack noalloc noexec nowrite progbits
